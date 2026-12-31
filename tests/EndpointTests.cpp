#include "Checks.h"
#include "AudioEngine.h"
#include "audio/Wasapi.h"
#include "SilentPlayback.h"

#include <ks.h>
#include <ksmedia.h>
#include <psapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <chrono>
#include <iostream>
#include <string_view>
#include <thread>

using namespace ar;
using namespace std::chrono_literals;
namespace {
template <class Predicate> Snapshot waitFor(Router& engine, Predicate predicate, int timeoutMs = 4000) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    do {
        auto view = engine.snapshot();
        if (predicate(view)) {
            return view;
        }
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Timed out waiting for session state");
}
void model() {
    CHECK(win::choosePeriod(48000, 480, 1, 48, 480) == 240);
    CHECK(win::choosePeriod(48000, 480, 32, 32, 480) == 256);
    CHECK(win::choosePeriod(96000, 960, 96, 672, 960) == 672);
    CHECK(win::choosePeriod(44100, 441, 1, 1, 441) == 221);
    CHECK(win::choosePeriod(48000, 480, 0, 100, 500) == 0);
    CHECK(win::choosePeriod(48000, 480, 512, 128, 512) == 0);
    CHECK(win::choosePeriod(48000, 480, 128, 480, 256) == 0);
    Plan p{1, L"A", {{L"A", 100}, {L"B", 121}, {L"C", -1}, {L"", 42}}};
    p.normalize();
    CHECK(p.enabled() && p.outputs.size() == 2);
    CHECK(p.outputs.at(L"B") == 100 && p.outputs.at(L"C") == 0);
    p.outputs.clear();
    p.normalize();
    CHECK(!p.enabled() && p.source.empty());
    WAVEFORMATEXTENSIBLE wf{};
    wf.Format = {WAVE_FORMAT_EXTENSIBLE, 2, 48000, 384000, 8, 32, 22};
    wf.Samples.wValidBitsPerSample = 24;
    wf.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    wf.dwChannelMask = 3;
    auto parsed = win::parseFormat(&wf.Format);
    CHECK(parsed.validBits == 24 && parsed.sample == Sample::Pcm32);
    wf.Format.nBlockAlign = 5;
    bool rejected = false;
    try {
        win::parseFormat(&wf.Format);
    } catch (Failure& f) {
        rejected = f.code == AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    CHECK(rejected);
    // These IDs cannot be selected in Windows. No real audio endpoint is opened.
    AudioEngine engine({});
    auto first = waitFor(engine, [](auto& s) { return s.listed; });
    CHECK(first.generation == 0);
    engine.apply({5, L"fake-source", {{L"fake-target", 100}}});
    auto missing = waitFor(engine, [](auto& s) { return s.generation == 5; });
    CHECK(missing.source.phase == Phase::Offline);
    CHECK(missing.outputs.at(L"fake-target").phase == Phase::Offline);
    engine.suspend(true);
    waitFor(engine, [](auto& s) { return s.suspended; });
    engine.apply({6});
    engine.suspend(false);
    auto stopped = waitFor(engine, [](auto& s) { return !s.suspended && s.generation == 6; });
    CHECK(stopped.source.phase == Phase::Idle && stopped.outputs.empty());
    for (uint64_t n = 7; n < 507; n++) {
        engine.apply({n, L"fake-source", {{L"fake-target", 50}}});
        engine.apply({n + 1000});
    }
    waitFor(engine, [](auto& s) { return s.generation == 1506 && s.outputs.empty(); });
}
void describe(const Line& line) {
    std::cout << " state=" << int(line.phase) << " stage=" << line.failure.stage << " result=" << std::hex
              << static_cast<unsigned long>(line.failure.code) << std::dec << " rate=" << line.format.rate
              << " channels=" << line.format.channels << " period=" << line.period
              << " capacity=" << line.buffer << " low=" << line.lowPeriod;
    if (line.stats) {
        const auto& m = *line.stats;
        std::cout << " frames=" << m.frames.load() << " packets=" << m.packets.load()
                  << " missed=" << m.underflows.load() << " drops=" << m.dropped.load()
                  << " breaks=" << m.interruptions.load() << " ppm=" << m.ppm.load()
                  << " swr=" << m.converting.load() << " mmcss=" << m.mmcss.load();
    }
    std::cout << std::endl;
}

// Explicit hardware checks. Submit all-zero buffers to keep an otherwise idle
// source clock running. All target volumes stay at zero and no audio is saved.

void hardware(unsigned seconds, unsigned cycles) {
    win::Apartment apartment;
    AudioEngine engine({});
    auto view = waitFor(engine, [](auto& s) { return s.listed; });
    CHECK(view.devices.size() >= 2);
    const auto first = view.devices[0].id, second = view.devices[1].id;
    DWORD baselineHandles = 0;
    size_t baselineBytes = 0;
    uint64_t gaps = 0, drops = 0;
    for (unsigned run = 0; run < cycles; run++) {
        const auto& in = (run % 2) ? first : second;
        const auto& out = (run % 2) ? second : first;
        SilentPlayback silence(in);
        const uint64_t gen = 2 * run + 1;
        const auto mode = (run % 4 >= 2) ? LatencyMode::Stable : LatencyMode::Automatic;
        engine.apply({gen, in, {{out, 0}, {in, 0}}, mode});
        auto live = waitFor(engine, [&](auto& state) {
            if (state.generation != gen) {
                return false;
            }
            if (state.source.failure) {
                describe(state.source);
                throw state.source.failure;
            }
            auto& line = state.outputs.at(out);
            if (line.failure) {
                describe(line);
                throw line.failure;
            }
            return state.source.live() && line.live();
        });
        CHECK(live.outputs.size() == 1);
        auto end =
            std::chrono::steady_clock::now() + (seconds ? std::chrono::milliseconds(seconds * 1000) : 160ms);
        while (std::chrono::steady_clock::now() < end) {
            silence.write();
            std::this_thread::sleep_for(8ms);
        }
        view = engine.snapshot();
        const auto& dest = view.outputs.at(out);
        if (run < 4 || run + 1 == cycles || !dest.live() || !dest.stats->frames) {
            std::cout << "Cycle " << run + 1 << (mode == LatencyMode::Stable ? " stable" : " auto")
                      << " source";
            describe(view.source);
            std::cout << "  output";
            describe(dest);
        }
        CHECK(view.source.live() && dest.live());
        CHECK(view.source.stats->frames && dest.stats->frames);
        CHECK(dest.stats->converting || view.source.format.rate == dest.format.rate);
        gaps += dest.stats->underflows;
        drops += dest.stats->dropped;
        engine.apply({gen + 1});
        waitFor(engine, [&](auto& s) { return s.generation == gen + 1 && s.outputs.empty(); });
        if (cycles >= 100 && (run == 19 || run + 1 == cycles)) {
            std::this_thread::sleep_for(500ms);
            PROCESS_MEMORY_COUNTERS_EX mem{};
            DWORD handles = 0;
            CHECK(GetProcessHandleCount(GetCurrentProcess(), &handles));
            CHECK(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),
                                       sizeof(mem)));
            std::cout << "after " << run + 1 << " starts: private_mib=" << mem.PrivateUsage / 1048576.
                      << " handles=" << handles << std::endl;
            if (run == 19) {
                baselineBytes = mem.PrivateUsage;
                baselineHandles = handles;
            } else {
                CHECK(handles <= baselineHandles + 12);
                CHECK(mem.PrivateUsage <= baselineBytes + 4 * 1024 * 1024);
            }
        }
    }
    std::cout << "Cycles: " << cycles << ", reported underflows=" << gaps << " dropped=" << drops << std::endl;
}
void switching() {
    win::Apartment apt;
    AudioEngine engine({});
    auto view = waitFor(engine, [](auto& s) { return s.listed; });
    CHECK(view.devices.size() >= 2);
    auto src = view.devices.at(0).id, dst = view.devices.at(1).id;
    SilentPlayback zeros(src);
    const Id missing = L"no-such-endpoint";
    Plan p{3, src, {{dst, 0}, {missing, 0}}};
    engine.apply(p);
    auto ready = [&](const Snapshot& s) {
        auto it = s.outputs.find(dst);
        return s.source.live() && it != s.outputs.end() && it->second.live();
    };
    auto initial = waitFor(engine, ready);
    CHECK(initial.outputs.at(missing).phase == Phase::Offline);
    auto a = initial.source.stats, b = initial.outputs.at(dst).stats;
    uint64_t submitted = b->frames;
    for (int i = 0; i < 20; ++i) {
        zeros.write();
        if (i % 2) {
            p.outputs.erase(missing);
        } else {
            p.outputs[missing] = 0;
        }
        engine.apply(p);
        if (i == 10) {
            engine.refresh();
        }
        waitFor(engine, [&](auto& s) { return s.outputs.contains(missing) == p.outputs.contains(missing); });
        const auto current = engine.snapshot();
        CHECK(current.source.stats == a && current.outputs.at(dst).stats == b);
        std::this_thread::sleep_for(10ms);
    }
    CHECK(b->frames > submitted);
    engine.retry(dst);
    auto changed = waitFor(engine, [&](const Snapshot& s) { return ready(s) && s.outputs.at(dst).stats != b; });
    CHECK(changed.source.stats == a);
    engine.suspend(true);
    waitFor(engine, [](auto& s) { return s.suspended && s.outputs.empty(); });
    engine.suspend(false);
    auto awake = waitFor(engine, ready);
    CHECK(awake.source.stats != a && awake.outputs.at(dst).stats != b);
    engine.suspend(true);
    engine.apply({4});
    engine.suspend(false);
    waitFor(engine, [](auto& s) { return s.generation == 4 && !s.suspended && s.outputs.empty(); });
    engine.refresh();
    std::this_thread::sleep_for(250ms);
    CHECK(engine.snapshot().source.phase == Phase::Idle);
    std::cout
        << "Active route preserved across 20 edits; isolated reconnect, suspend/resume, stop while suspended OK"
        << std::endl;
}
// Run only in a separate test directory containing this executable and no
// FFmpeg DLLs. Exercise actual worker errors without altering installed files.
void missingRuntime() {
    wchar_t path[32768]{};
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    CHECK(n && n < 32768);
    auto folder = std::wstring(path, n);
    folder.resize(folder.find_last_of(L"\\/") + 1);
    CHECK(GetFileAttributesW((folder + L"swresample-5.dll").c_str()) == INVALID_FILE_ATTRIBUTES);
    AudioEngine engine({});
    auto catalog = waitFor(engine, [](auto& s) { return s.listed; });
    CHECK(catalog.devices.size() >= 2);
    const Id& src = catalog.devices[0].id;
    const Id& dst = catalog.devices[1].id;
    const Plan route{1, src, {{dst, 0}}};
    auto failed = [&](const Snapshot& s) {
        const auto it = s.outputs.find(dst);
        return it != s.outputs.end() && it->second.failure.stage == "Resampler" &&
               it->second.phase == Phase::Failed && !s.source.live();
    };
    engine.apply(route);
    auto f = waitFor(engine, failed);
    CHECK(f.outputs.at(dst).retries == 1);
    engine.retry(dst);
    waitFor(engine, [&](auto& s) { return s.source.live() || s.source.phase == Phase::Starting; });
    waitFor(engine, failed);
    engine.apply({2});
    waitFor(engine, [](auto& s) { return s.generation == 2 && s.outputs.empty(); });
    std::this_thread::sleep_for(850ms);
    auto idle = engine.snapshot();
    CHECK(idle.outputs.empty() && idle.source.phase == Phase::Idle);
    auto again = route;
    again.generation = 3;
    engine.apply(again);
    waitFor(engine, [&](const Snapshot& s) { return failed(s) && s.outputs.at(dst).retries == 3; }, 6000);
    std::this_thread::sleep_for(5600ms);
    f = engine.snapshot();
    CHECK(failed(f) && f.outputs.at(dst).retries == 3);
    engine.apply({4});
    waitFor(engine, [](auto& s) { return s.generation == 4 && s.outputs.empty(); });
    std::cout << "Missing FFmpeg: reported target failure, released source, honored stop, bounded retries"
              << std::endl;
}
struct Pacer {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    ~Pacer() {
        if (timer) {
            CloseHandle(timer);
        }
    }
    void wait(Tick deadline) {
        const auto remaining = deadline - monotonicNow();
        if (remaining < 100) {
            return;
        }
        LARGE_INTEGER delay{};
        delay.QuadPart = -remaining / 100;
        if (timer && SetWaitableTimer(timer, &delay, 0, nullptr, nullptr, FALSE)) {
            CHECK(WaitForSingleObject(timer, 1000) == WAIT_OBJECT_0);
        } else {
            std::this_thread::sleep_for(std::chrono::nanoseconds(remaining));
        }
    }
};
struct Distribution {
    std::vector<Tick> data;
    void print(const char* label) {
        if (data.empty()) {
            return;
        }
        std::sort(data.begin(), data.end());
        std::cout << label << " (ms) n=" << data.size() << " p50=" << data[data.size() / 2] / 1e6
                  << " p95=" << data[data.size() * 95 / 100] / 1e6
                  << " p99=" << data[data.size() * 99 / 100] / 1e6 << " max=" << data.back() / 1e6 << std::endl;
    }
};
void dual(unsigned seconds, bool precise) {
    win::Apartment apartment;
    auto notification = std::make_shared<win::Notification>();
    win::Directory directory(notification);
    auto devices = directory.list();
    CHECK(devices.size() >= 2);
    win::Event wake;
    win::Worker left(devices[0].id, wake), right(devices[1].id, wake);
    const win::SourceInfo synth{Format{}, 480, 960};
    for (auto* w : {&left, &right}) {
        w->startOutput(synth, LatencyMode::Automatic, 0);
    }
    for (int i = 0; i < 400 && (!left.status().live() || !right.status().live()); i++) {
        if (left.exited() || right.exited()) {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    CHECK(left.status().live() && right.status().live());
    std::array<float, 960> data{};
    auto feed1 = left.feed(), feed2 = right.feed();
    auto a = left.status().stats, b = right.status().stats;
    Distribution gaps, age1, age2;
    Pacer pacer;
    const auto initial = ar::monotonicNow();
    Tick prev = initial;
    for (unsigned i = 0; i < seconds * 100; ++i) {
        auto deadline = initial + Tick(i) * 10 * ms;
        if (precise) {
            pacer.wait(deadline);
        } else {
            std::this_thread::sleep_for(std::chrono::nanoseconds(deadline - monotonicNow()));
        }
        auto now = ar::monotonicNow();
        if (i) {
            gaps.data.push_back(now - prev);
        }
        prev = now;
        feed1->push(data.data(), 480, now);
        feed2->push(data.data(), 480, now);
        if (i > 20) {
            age1.data.push_back(a->queueAge.load());
            age2.data.push_back(b->queueAge.load());
        }
    }
    gaps.print("input gap");
    age1.print("output 1 first contributing block age");
    age2.print("output 2 first contributing block age");
    for (auto* w : {&left, &right}) {
        auto line = w->status();
        describe(line);
        CHECK(line.live() && line.stats->frames > line.format.rate * seconds * 9 / 10);
        w->stop();
    }
}

// Hardware loopback probe. Send only this process's deterministic low-level test
// data, never route audio collected by these clients. Match in memory, discard
// each 10 ms window, and report only numeric timing and hit counts.
struct Marker {
    static constexpr int chips = 60;
    static constexpr float level = 0.000002f; // -114 dBFS, below one signed PCM16 step
    std::array<int, chips> signs{};
    Marker() {
        uint32_t seed = 0x39e27a41;
        for (auto& k : signs) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            k = (seed & 1) ? 1 : -1;
        }
    }
    void write(std::array<float, 960>& data) const {
        for (int i = 0; i < 480; i++) {
            data[i * 2] = data[i * 2 + 1] = level * signs[i / 8];
        }
    }
};
struct CommitLog final : win::CommitMeter {
    std::array<Tick, 2048> onsets{};
    std::atomic<unsigned> size{};
    Tick prev = 0;
    void submit(Tick t, float v) noexcept override {
        if (v < Marker::level * .5f || t - prev < 30 * ms) {
            return;
        }
        unsigned i = size.load(std::memory_order_relaxed);
        if (i >= onsets.size()) {
            return;
        }
        prev = t;
        onsets[i] = t;
        size.store(i + 1, std::memory_order_release);
    }
};
struct Probe {
    CommitLog commits;
    win::Worker output, loopback;
    win::Feed input;
    unsigned sampleRate = 0, channels = 0, pos = 0;
    std::array<unsigned, Marker::chips> offsets{};
    std::vector<float> window, slab;
    std::vector<Tick> matches;
    double best = 0;
    Probe(const Id& id, win::Event& wake) : output(id, wake), loopback(id, wake) {
        output.startOutput({Format{}, 480, 960}, LatencyMode::Automatic, 100, &commits);
    }
    static Line ready(win::Worker& w) {
        for (int i = 0; i < 400; i++) {
            auto status = w.status();
            if (status.live()) {
                return status;
            }
            if (status.failure) {
                throw status.failure;
            }
            std::this_thread::sleep_for(10ms);
        }
        throw std::runtime_error("monitor did not open");
    }
    void begin() {
        ready(output);
        loopback.startCapture();
        auto f = ready(loopback).format;
        sampleRate = f.rate;
        for (size_t i = 0; i < offsets.size(); ++i) {
            offsets[i] = static_cast<unsigned>((i * f.rate + 3000) / 6000);
        }
        channels = f.channels;
        input = std::make_shared<FrameQueue>(f.rate / 5, channels);
        window.resize(f.rate / 100);
        slab.resize(channels);
        loopback.setFeeds({input});
    }
    void poll(const Marker& marker) {
        while (input->available()) {
            const auto t = input->firstStamp();
            const auto n = input->pop(slab.data(), 1);
            if (!n) {
                break;
            }
            window[pos++] = slab[0];
            if (pos == window.size()) {
                pos = 0;
            }
            if (!matches.empty() && t - matches.back() < 30 * ms) {
                continue;
            }
            double dot = 0, energy = 0;
            for (size_t i = 0; i < offsets.size(); ++i) {
                auto idx = pos + offsets[i];
                if (idx >= window.size()) {
                    idx -= static_cast<unsigned>(window.size());
                }
                double v = window[idx];
                dot += v * marker.signs[i];
                energy += v * v;
            }
            if (energy < 1.e-19) {
                continue;
            }
            double match = std::abs(dot) / std::sqrt(energy * Marker::chips);
            best = std::max(match, best);
            if (match > .80) {
                matches.push_back(t);
            }
        }
    }
    void finish(const std::vector<Tick>& sent) {
        std::cout << "Synthetic marker monitor: " << sampleRate << " Hz, " << matches.size() << "/"
                  << sent.size() << " best_score=" << best << " monitor_drops=" << input->dropped()
                  << std::endl;
        auto view = output.status();
        describe(view);
        output.stop();
        loopback.stop();
        Distribution latency, edge;
        if (commits.size.load() == sent.size()) {
            for (size_t i = 0; i < sent.size(); ++i) {
                edge.data.push_back(commits.onsets[i] - sent[i]);
            }
            edge.print("marker push to first matching WASAPI commit");
        }
        if (matches.size() == sent.size()) {
            for (size_t i = 0; i < matches.size(); ++i) {
                latency.data.push_back(matches[i] - sent[i]);
            }
            latency.print("source push to local loopback match (includes marker duration)");
        }
    }
};
void markerProbe(unsigned count) {
    win::Apartment apartment;
    auto notify = std::make_shared<win::Notification>();
    win::Directory dir(notify);
    auto devices = dir.list();
    CHECK(devices.size() >= 2);
    win::Event wake;
    Marker mark;
    Probe one(devices[0].id, wake), two(devices[1].id, wake);
    one.begin();
    two.begin();
    Pacer timer;
    std::array<float, 960> packet{};
    std::vector<Tick> sent;
    const auto start = ar::monotonicNow();
    for (unsigned i = 0; i < 50 + count * 10 + 30; ++i) {
        timer.wait(start + Tick(i) * 10 * ms);
        auto tick = ar::monotonicNow();
        if (i >= 50 && i < 50 + count * 10 && i % 10 == 0) {
            mark.write(packet);
            sent.push_back(tick);
        } else {
            packet.fill(0.f);
        }
        one.output.feed()->push(packet.data(), 480, tick);
        two.output.feed()->push(packet.data(), 480, tick);
        one.poll(mark);
        two.poll(mark);
    }
    one.finish(sent);
    two.finish(sent);
    CHECK(one.commits.size == count && two.commits.size == count);
    CHECK(one.matches.size() == count && two.matches.size() == count);
    Distribution skew;
    for (size_t i = 0; i < count; ++i) {
        skew.data.push_back(std::abs(one.matches[i] - two.matches[i]));
    }
    skew.print("absolute inter-endpoint loopback notification skew");
}
// Fan a genuine WASAPI loopback capture into an actual muted target and an
// isolated in-memory consumer. Stall the latter, then withdraw it; the physical
// renderer must keep its original client and receive the same timeline.
void captureFanout() {
    win::Apartment apt;
    auto events = std::make_shared<win::Notification>();
    win::Directory directory(events);
    const auto catalog = directory.list();
    CHECK(catalog.size() >= 2);
    win::Event wake;
    SilentPlayback silent(catalog[0].id);
    win::Worker src(catalog[0].id, wake), out(catalog[1].id, wake);
    src.startCapture();
    auto from = Probe::ready(src);
    out.startOutput({from.format, from.period, from.buffer}, LatencyMode::Automatic, 0);
    auto active = Probe::ready(out);
    auto monitor = std::make_shared<FrameQueue>(from.format.rate / 8, from.format.channels);
    const auto healthy = out.feed();
    src.setFeeds({healthy, monitor});
    auto initial = monotonicNow();
    Tick previous = 0;
    uint64_t observed = 0;
    bool removed = false, returned = false;
    unsigned intervals = 0;
    for (;;) {
        const auto tick = monotonicNow() - initial;
        if (tick > 6000 * ms) {
            break;
        }
        silent.write();
        if (tick < 1000 * ms || tick > 1600 * ms) {
            unsigned n = monitor->available();
            if (n) {
                observed += n;
                monitor->discard(n);
            }
        }
        if (!removed && tick > 2800 * ms) {
            src.setFeeds({healthy});
            removed = true;
        }
        if (!returned && tick > 4000 * ms) {
            src.setFeeds({healthy, monitor});
            returned = true;
        }
        if (tick - previous > 400 * ms) {
            previous = tick;
            CHECK(out.status().stats == active.stats);
            CHECK(active.stats->lastSubmit.load() > monotonicNow() - 150 * ms);
            ++intervals;
        }
        std::this_thread::sleep_for(10ms);
    }
    src.stop();
    out.stop();
    std::cout << "One hardware source, one hardware output and one stalled memory consumer. "
              << "checks=" << intervals << " source frames=" << from.stats->frames
              << " monitored frames=" << observed << " monitor excess=" << monitor->dropped()
              << " actual target frames=" << active.stats->frames << " target drops=" << active.stats->dropped
              << " target gaps=" << active.stats->underflows << std::endl;
    CHECK(monitor->dropped() > 0 && observed > 3 * from.format.rate);
    CHECK(active.stats->frames > 5 * active.format.rate && !active.stats->dropped && !active.stats->underflows);
}
void inspect() {
    AudioEngine engine({});
    auto view = waitFor(engine, [](auto& s) { return s.listed; });
    CHECK(!view.directoryError);
    std::cout << "Active render endpoints: " << view.devices.size() << " notifications=" << view.watching
              << std::endl;
    unsigned i = 0;
    for (const auto& d : view.devices) {
        std::cout << "endpoint " << ++i << " kind=" << int(d.kind) << " default=" << d.isDefault
                  << " nominal=" << d.rate << " channels=" << d.channels << std::endl;
    }
}
} // namespace
int main(int argc, char** argv) try {
    std::string_view mode = argc > 1 ? argv[1] : "--model";
    if (mode == "--model") {
        model();
    } else if (mode == "--list") {
        inspect();
    } else if (mode == "--switch") {
        switching();
    } else if (mode == "--missing-runtime") {
        missingRuntime();
    } else if (mode == "--fanout") {
        captureFanout();
    } else if (mode == "--markers") {
        markerProbe(argc > 2 ? std::clamp(std::atoi(argv[2]), 5, 2000) : 30);
    } else if (mode == "--silent") {
        hardware(argc > 2 ? std::clamp(std::atoi(argv[2]), 0, 600) : 3,
                 argc > 3 ? std::clamp(std::atoi(argv[3]), 1, 200) : 4);
    } else if (mode == "--dual") {
        dual(argc > 2 ? std::clamp(std::atoi(argv[2]), 1, 600) : 5,
             argc < 4 || std::string_view(argv[3]) != "--coarse");
    } else {
        throw std::invalid_argument(
            "Expected --model, --list, --switch, --fanout, --silent, --markers or --dual");
    }
    std::cout << assertions << " checks passed" << std::endl;
    return 0;
} catch (const Failure& f) {
    std::cerr << f.stage << " HRESULT=" << std::hex << f.code << std::endl;
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
