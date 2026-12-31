#include "AudioEngine.h"
#include "audio/Wasapi.h"

#include <algorithm>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace ar {
void Plan::normalize() {
    outputs.erase(source);
    outputs.erase(Id{});
    for (auto& [id, volume] : outputs) {
        volume = std::clamp(volume, 0, 100);
    }
    if (!enabled()) {
        source.clear();
        outputs.clear();
    }
}

namespace {
using win::Worker;
constexpr Tick retryDelay[] = {600 * ms, 2000 * ms, 5000 * ms};
struct Slot {
    std::unique_ptr<Worker> worker;
    Line line;
    Tick retryAt = 0, openedAt = 0;
    unsigned attempts = 0;
    void failed(Failure failure, Tick now) {
        if (openedAt && now - openedAt > 10000 * ms) {
            attempts = 0;
        }
        openedAt = 0;
        line.phase = Phase::Failed;
        line.failure = std::move(failure);
        retryAt = attempts < std::size(retryDelay) ? now + retryDelay[attempts++] : 0;
        line.retries = attempts;
    }
    bool permitted(Tick now) const {
        return worker || line.phase != Phase::Failed || (retryAt && retryAt <= now);
    }
};
struct Commands {
    Plan plan;
    bool refresh = true, suspended = false, reset = false;
    std::set<Id> retry;
};
} // namespace
struct AudioEngine::Impl {
    std::shared_ptr<win::Notification> events = std::make_shared<win::Notification>();
    std::function<void()> notify;
    mutable std::mutex mutex;
    Snapshot saved;
    Commands request;
    bool exiting = false;
    std::thread controller;

    // Only the controller touches the following routing state.
    Plan plan;
    std::map<Id, Slot> outputs;
    Slot source;
    std::vector<std::unique_ptr<Worker>> retiring;
    win::Feeds published;
    Snapshot view;
    Tick rescanAt = 0;
    bool paused = false;

    explicit Impl(std::function<void()> callback) : notify(std::move(callback)) {
        controller = std::thread([this] { run(); });
    }
    ~Impl() {
        {
            std::lock_guard lock(mutex);
            exiting = true;
        }
        events->wake.send();
        if (controller.joinable()) {
            controller.join();
        }
    }
    void publish() {
        {
            std::lock_guard lock(mutex);
            saved = view;
        }
        if (notify) {
            notify();
        }
    }
    void detach(Slot& slot) {
        if (slot.worker) {
            slot.worker->stop();
            retiring.push_back(std::move(slot.worker));
        }
    }
    void reset(Slot& slot) {
        detach(slot);
        slot = Slot{};
    }
    void clearOutputs() {
        for (auto& [id, slot] : outputs) {
            detach(slot);
        }
        outputs.clear();
        published.clear();
    }
    void teardown() {
        reset(source);
        clearOutputs();
    }
    bool present(const Id& id) const {
        return std::any_of(view.devices.begin(), view.devices.end(),
                           [&](const Device& d) { return d.id == id; });
    }
    void receive(Slot& slot, Tick now) {
        if (!slot.worker) {
            return;
        }
        slot.line = slot.worker->status();
        slot.line.retries = slot.attempts;
        if (slot.line.phase == Phase::Failed) {
            auto error = slot.line.failure;
            detach(slot);
            slot.failed(std::move(error), now);
            if (!rescanAt) {
                rescanAt = now + 200 * ms;
            }
        } else if (slot.line.live() && !slot.openedAt) {
            slot.openedAt = now;
        }
    }
    void replaceDevices(std::vector<Device> current, Commands& command) {
        // A volume or default-device notification must not rebuild running
        // outputs. An actual format change invalidates just that endpoint.
        for (const auto& dev : current) {
            auto prev = std::find_if(view.devices.begin(), view.devices.end(),
                                     [&](const Device& other) { return other.id == dev.id; });
            if (prev == view.devices.end()) {
                continue;
            }
            if ((dev.rate && prev->rate && dev.rate != prev->rate) ||
                (dev.channels && prev->channels && dev.channels != prev->channels)) {
                command.retry.insert(dev.id);
            }
        }
        view.devices = std::move(current);
    }
    void launch(Slot& slot, const Id& id, Tick now, bool capture, int gain = 0) {
        if (slot.worker || !slot.permitted(now)) {
            return;
        }
        slot.retryAt = 0;
        try {
            auto worker = std::make_unique<Worker>(id, events->wake);
            if (capture) {
                worker->startCapture();
            } else {
                // Some drivers accept a short period but reject Start or never
                // signal a render event. A retry only relaxes that destination.
                const auto mode = slot.attempts ? LatencyMode::Stable : plan.mode;
                worker->startOutput({source.line.format, source.line.period, source.line.buffer}, mode, gain);
            }
            slot.worker = std::move(worker);
            slot.line = {};
            slot.line.phase = Phase::Starting;
            slot.line.retries = slot.attempts;
        } catch (const Failure& ex) {
            slot.failed(ex, now);
        } catch (...) {
            slot.failed({"CreateWorker", E_OUTOFMEMORY}, now);
        }
    }
    void reconcile(const Commands& cmd, Tick now) {
        if (cmd.reset || plan.generation != cmd.plan.generation || plan.source != cmd.plan.source ||
            plan.mode != cmd.plan.mode || paused != cmd.suspended) {
            teardown();
        }
        paused = cmd.suspended;
        plan = cmd.plan;
        view.generation = plan.generation;
        view.suspended = paused;
        view.source = {};
        view.outputs.clear();
        if (paused || !plan.enabled()) {
            return;
        }

        if (!present(plan.source)) {
            teardown();
            view.source.phase = Phase::Offline;
            for (const auto& [id, gain] : plan.outputs) {
                view.outputs[id].phase = present(id) ? Phase::Idle : Phase::Offline;
            }
            return;
        }
        if (cmd.retry.contains(plan.source) || (cmd.refresh && source.line.phase == Phase::Failed)) {
            teardown();
        }
        receive(source, now);
        if (source.line.phase == Phase::Failed) {
            clearOutputs();
        }
        for (auto it = outputs.begin(); it != outputs.end();) {
            if (!plan.outputs.contains(it->first)) {
                detach(it->second);
                it = outputs.erase(it);
            } else {
                ++it;
            }
        }
        bool anyPossible = false;
        for (const auto& [id, gain] : plan.outputs) {
            auto& slot = outputs[id];
            if (!present(id)) {
                reset(slot);
                slot.line.phase = Phase::Offline;
            } else {
                if (cmd.retry.contains(id) || slot.line.phase == Phase::Offline ||
                    (cmd.refresh && slot.line.phase == Phase::Failed)) {
                    reset(slot);
                }
                receive(slot, now);
                if (slot.worker) {
                    slot.worker->setVolume(gain);
                }
                if (slot.permitted(now)) {
                    anyPossible = true;
                }
            }
        }
        if (!anyPossible) {
            // No live or immediately startable target. Never capture in the
            // background solely to wait for an unplugged device to return.
            reset(source);
            published.clear();
        } else {
            launch(source, plan.source, now, true);
            if (source.worker && source.line.live()) {
                win::Feeds feeds;
                for (auto& [id, slot] : outputs) {
                    if (slot.line.phase == Phase::Offline) {
                        continue;
                    }
                    launch(slot, id, now, false, plan.outputs.at(id));
                    if (slot.worker && slot.line.live()) {
                        feeds.push_back(slot.worker->feed());
                    }
                }
                if (feeds != published) {
                    source.worker->setFeeds(feeds);
                    published = std::move(feeds);
                }
            }
        }
        view.source = source.line;
        for (const auto& [id, slot] : outputs) {
            view.outputs[id] = slot.line;
        }
    }
    void run() noexcept {
        try {
            win::Apartment apartment;
            std::unique_ptr<win::Directory> directory;
            Tick poll = 0;
            for (;;) {
                Commands cmd;
                {
                    std::lock_guard lock(mutex);
                    if (exiting) {
                        break;
                    }
                    cmd = request;
                    request.reset = request.refresh = false;
                    request.retry.clear();
                }
                std::erase_if(retiring, [](const auto& w) { return w->exited(); });
                auto now = monotonicNow();
                if (events->dirty.exchange(false) && !rescanAt) {
                    rescanAt = now + 120 * ms;
                }
                if (cmd.refresh || !view.listed || (rescanAt && now >= rescanAt) || (poll && now >= poll)) {
                    rescanAt = 0;
                    try {
                        if (!directory) {
                            directory = std::make_unique<win::Directory>(events);
                        }
                        replaceDevices(directory->list(), cmd);
                        view.directoryError = {};
                        view.watching = directory->watching();
                        poll = view.watching ? 0 : now + 5000 * ms;
                    } catch (const Failure& e) {
                        directory.reset();
                        view.directoryError = e;
                        view.devices.clear();
                        view.watching = false;
                        poll = now + 3000 * ms;
                    }
                    view.listed = true;
                }
                reconcile(cmd, monotonicNow());
                publish();
                Tick next = 0;
                auto consider = [&](Tick stamp) {
                    if (stamp && (!next || stamp < next)) {
                        next = stamp;
                    }
                };
                consider(poll);
                consider(rescanAt);
                if (!paused && plan.enabled()) {
                    consider(source.retryAt);
                    if (!source.worker || source.line.live()) {
                        for (auto& [id, slot] : outputs) {
                            consider(slot.retryAt);
                        }
                    }
                }
                auto wait =
                    next ? static_cast<DWORD>(std::clamp<Tick>((next - monotonicNow() + ms - 1) / ms, 1, 10000))
                         : INFINITE;
                if (WaitForSingleObject(events->wake.get(), wait) == WAIT_FAILED) {
                    win::lastError("ControllerWait");
                }
            }
        } catch (const Failure& e) {
            view.directoryError = e;
        } catch (...) {
            view.directoryError = {"Controller", E_UNEXPECTED};
        }
        teardown();
        retiring.clear();
        if (view.directoryError) {
            view.listed = true;
            view.source = {};
            view.outputs.clear();
            view.devices.clear();
            publish();
        }
    }
};

AudioEngine::AudioEngine(std::function<void()> notified) : impl_(std::make_unique<Impl>(std::move(notified))) {
}
AudioEngine::~AudioEngine() = default;
void AudioEngine::apply(Plan plan) {
    plan.normalize();
    {
        std::lock_guard lock(impl_->mutex);
        impl_->request.plan = std::move(plan);
    }
    impl_->events->wake.send();
}
void AudioEngine::refresh() {
    {
        std::lock_guard lock(impl_->mutex);
        impl_->request.refresh = true;
    }
    impl_->events->wake.send();
}
void AudioEngine::retry(const Id& id) {
    {
        std::lock_guard lock(impl_->mutex);
        impl_->request.retry.insert(id);
        impl_->events->dirty = true;
    }
    impl_->events->wake.send();
}
void AudioEngine::suspend(bool sleep) {
    {
        std::lock_guard lock(impl_->mutex);
        auto& req = impl_->request;
        req.suspended = sleep;
        req.reset = true;
        req.refresh = !sleep;
    }
    impl_->events->wake.send();
}
Snapshot AudioEngine::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->saved;
}
} // namespace ar
