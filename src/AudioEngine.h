#pragma once
#include "audio/Pipeline.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ar {
using Id = std::wstring;

enum class DeviceKind { Speaker, Headphones, Display, Bluetooth, Digital };
struct Device {
    Id id;
    std::wstring name, interfaceName;
    DeviceKind kind = DeviceKind::Speaker;
    bool isDefault = false;
    unsigned rate = 0;
    unsigned channels = 0;
    bool operator==(const Device&) const = default;
};
struct Plan {
    uint64_t generation = 0;
    Id source;
    std::map<Id, int> outputs; // local attenuation in percent
    LatencyMode mode = LatencyMode::Automatic;
    bool enabled() const { return !source.empty() && !outputs.empty(); }
    void normalize();
};
struct Failure {
    std::string stage;
    long code = 0;
    explicit operator bool() const { return code < 0; }
};
enum class Phase { Idle, Starting, Live, Offline, Failed };
struct LiveStats {
    std::atomic<uint64_t> frames{}, packets{}, dropped{}, underflows{}, interruptions{}, badTimestamps{};
    std::atomic<unsigned> fill{}, padding{}, reserve{};
    std::atomic<int> ppm{};
    std::atomic<bool> converting{}, mmcss{};
    std::atomic<float> peak{};
    std::atomic<Tick> lastPacket{}, lastSignal{}, lastSubmit{}, queueAge{};
};
struct Line {
    Phase phase = Phase::Idle;
    Failure failure;
    Format format{};
    unsigned period = 0, buffer = 0, retries = 0;
    bool lowPeriod = false;
    std::shared_ptr<LiveStats> stats;
    bool live() const { return phase == Phase::Live; }
};
struct Snapshot {
    uint64_t generation = 0;
    bool listed = false, suspended = false, watching = false;
    Failure directoryError;
    std::vector<Device> devices;
    Line source;
    std::map<Id, Line> outputs;
};

Tick monotonicNow() noexcept;
class Router {
public:
    virtual ~Router() = default;
    virtual void apply(Plan requested) = 0;
    virtual void refresh() = 0;
    virtual void retry(const Id& id) = 0;
    virtual void suspend(bool sleep) = 0;
    virtual Snapshot snapshot() const = 0;
};

class AudioEngine final : public Router {
public:
    // notified is called on the control thread, never on a real-time thread.
    explicit AudioEngine(std::function<void()> notified);
    ~AudioEngine() override;
    void apply(Plan requested) override;
    void refresh() override;
    void retry(const Id& id) override;
    void suspend(bool sleep) override;
    Snapshot snapshot() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace ar
