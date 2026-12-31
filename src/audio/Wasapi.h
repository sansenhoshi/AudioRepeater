#pragma once
#include "AudioEngine.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

namespace ar::win {
using Microsoft::WRL::ComPtr;

inline void check(HRESULT hr, const char* stage) {
    if (FAILED(hr)) {
        throw Failure{stage, hr};
    }
}
inline void lastError(const char* stage) {
    check(HRESULT_FROM_WIN32(GetLastError()), stage);
    throw Failure{stage, E_FAIL};
}
class Apartment {
public:
    Apartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM"); }
    ~Apartment() { CoUninitialize(); }
    Apartment(const Apartment&) = delete;
};
class Event {
public:
    explicit Event(bool manual = false) : handle_(CreateEventW(nullptr, manual, FALSE, nullptr)) {
        if (!handle_) {
            lastError("CreateEvent");
        }
    }
    ~Event() { CloseHandle(handle_); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    HANDLE get() const noexcept { return handle_; }
    void send() const noexcept { SetEvent(handle_); }

private:
    HANDLE handle_;
};
struct Notification {
    Event wake;
    std::atomic<bool> dirty{};
};
class Directory {
public:
    explicit Directory(std::shared_ptr<Notification> events);
    ~Directory();
    Directory(const Directory&) = delete;
    std::vector<Device> list();
    bool watching() const { return registered_; }

private:
    ComPtr<IMMDeviceEnumerator> enumerator_;
    ComPtr<IMMNotificationClient> listener_;
    bool registered_ = false;
};
Format parseFormat(const WAVEFORMATEX* wf);
// 0 asks the caller to fall back to the endpoint's normal shared period.
unsigned choosePeriod(unsigned rate, unsigned normal, unsigned step, unsigned lo, unsigned hi) noexcept;

struct SourceInfo {
    Format format;
    unsigned period = 0, buffer = 0;
};
using Feed = std::shared_ptr<FrameQueue>;
using Feeds = std::vector<Feed>;
// Optional, allocation-free telemetry for integration tests. Reports only
// commit time and peak amplitude. Configure before starting the worker.
struct CommitMeter {
    virtual void submit(Tick timestamp, float peak) noexcept = 0;

protected:
    ~CommitMeter() = default;
};

// One object owns one COM apartment, one endpoint and its render or capture services.
// No COM interface crosses the worker boundary.
class Worker final {
public:
    Worker(Id endpoint, Event& wake);
    ~Worker();
    Worker(const Worker&) = delete;
    void startCapture();
    void startOutput(SourceInfo source, LatencyMode mode, int volume, CommitMeter* meter = nullptr);
    void setFeeds(Feeds feeds);
    void setVolume(int percent) { gain_ = float(percent) / 100.f; }
    void stop() noexcept { cancel_.send(); }
    bool exited() const noexcept { return exited_.load(std::memory_order_acquire); }
    Line status() const;
    Feed feed() const { return queue_; }
    const Id id;

private:
    void run(bool capture, SourceInfo source, LatencyMode mode) noexcept;
    void captureLoop();
    void outputLoop(SourceInfo source, LatencyMode mode);
    void ready(Format fmt, unsigned period, unsigned buffer, bool low);
    void applyFeeds();
    bool cancelled() const noexcept { return WaitForSingleObject(cancel_.get(), 0) == WAIT_OBJECT_0; }
    Event& wake_;
    Event cancel_{true}, changed_, audio_;
    std::thread thread_;
    std::atomic<bool> exited_{false};
    mutable std::mutex mutex_;
    Feeds pending_, active_;
    bool newFeeds_ = false;
    std::atomic<float> gain_{1.0f};
    Feed queue_;
    CommitMeter* commitMeter_ = nullptr;
    std::shared_ptr<LiveStats> stats_ = std::make_shared<LiveStats>();
    Line line_;
};
} // namespace ar::win
