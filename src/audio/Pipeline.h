#pragma once
#include "audio/Format.h"
#include "audio/Resampler.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace ar {
using Tick = int64_t; // nanoseconds, monotonic
constexpr Tick ms = 1000000;
enum class LatencyMode { Automatic, Stable };

// Intentional padding keeps the producer and consumer indices on different cache lines.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class FrameQueue final {
public:
    FrameQueue(unsigned capacity, unsigned channels);
    FrameQueue(const FrameQueue&) = delete;
    FrameQueue& operator=(const FrameQueue&) = delete;
    // Single writer: capture. Never waits for the consumer or overwrites unread frames.
    bool push(const float* data, unsigned frames, Tick arrival) noexcept;
    void discontinuity() noexcept { breaks_.fetch_add(1, std::memory_order_release); }
    // Single reader: one device's render worker.
    unsigned available() const noexcept;
    unsigned pop(float* out, unsigned frames) noexcept;
    void discard(unsigned frames) noexcept;
    Tick firstStamp() const noexcept;
    Tick lastStamp() const noexcept;
    uint64_t breaks() const noexcept { return breaks_.load(std::memory_order_acquire); }
    uint64_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
    unsigned capacity() const noexcept { return capacity_; }
    unsigned channels() const noexcept { return channels_; }

private:
    const unsigned capacity_, channels_;
    std::vector<float> samples_;
    std::vector<Tick> stamps_;
    alignas(64) std::atomic<uint64_t> written_{0};
    std::atomic<uint64_t> breaks_{0}, dropped_{0};
    alignas(64) std::atomic<uint64_t> read_{0};
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

struct Metrics {
    uint64_t underflows = 0, trimmed = 0, rendered = 0, interruptions = 0;
    unsigned bufferedFrames = 0, prefillFrames = 0;
    int correctionPpm = 0;
    bool converting = false;
    Tick firstInputStamp = 0;
};

// Input water level, expressed in source seconds. A positive error requires
// consuming more input per output frame, i.e. a negative compensation.
class DriftControl {
public:
    int update(double seconds, double buffered);
    void reset() noexcept { *this = {}; }
    void reduceTarget(double seconds) noexcept { baseline_ = std::max(0.0, baseline_ - seconds); }

private:
    double mean_ = 0, baseline_ = 0, age_ = 0, integral_ = 0, ppm_ = 0, sustained_ = 0;
    bool engaged_ = false;
};

class Pipeline {
public:
    Pipeline(FrameQueue& queue, Format src, Format dst, unsigned sourcePeriod, unsigned targetPeriod,
             unsigned maxRenderFrames, LatencyMode mode);
    // Always fills 'frames', padding only this target with silence if necessary.
    unsigned render(float* output, unsigned frames, float volume, Tick now);
    const Metrics& metrics() const noexcept { return stats_; }

private:
    FrameQueue& queue_;
    const Format src_, dst_;
    ChannelMap matrix_;
    const unsigned period_, maxOutput_, margin_, maxInput_, baseReserve_;
    unsigned reserve_;
    std::vector<float> raw_, mapped_;
    Resampler swr_;
    DriftControl servo_;
    Metrics stats_;
    bool primed_ = false, converting_ = false, draining_ = false;
    uint64_t seenBreaks_ = 0;
    float gain_ = 0;
    Tick lastShortfall_ = 0, lastChange_ = 0, lastArrival_ = 0;
    unsigned burst_ = 0;
    void restart();
    void applyGain(float* samples, unsigned frames, float target);
};
} // namespace ar
