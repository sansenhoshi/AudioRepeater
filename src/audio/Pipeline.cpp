#include "audio/Pipeline.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace ar {
FrameQueue::FrameQueue(unsigned capacity, unsigned channels)
    : capacity_(capacity), channels_(channels), samples_(size_t(capacity) * channels), stamps_(capacity) {
    if (!capacity || !channels) {
        throw std::invalid_argument("Empty audio queue");
    }
}
bool FrameQueue::push(const float* data, unsigned frames, Tick arrival) noexcept {
    const uint64_t w = written_.load(std::memory_order_relaxed);
    const uint64_t used = w - read_.load(std::memory_order_acquire);
    if (frames > capacity_ - used) {
        dropped_.fetch_add(frames, std::memory_order_relaxed);
        discontinuity();
        return false;
    }
    const size_t offset = w % capacity_;
    const size_t first = std::min<size_t>(frames, capacity_ - offset);
    std::memcpy(samples_.data() + offset * channels_, data, first * channels_ * sizeof(float));
    std::fill_n(stamps_.data() + offset, first, arrival);
    if (frames > first) {
        std::memcpy(samples_.data(), data + first * channels_, (frames - first) * channels_ * sizeof(float));
        std::fill_n(stamps_.data(), frames - first, arrival);
    }
    written_.store(w + frames, std::memory_order_release);
    return true;
}
unsigned FrameQueue::available() const noexcept {
    const uint64_t r = read_.load(std::memory_order_relaxed);
    return static_cast<unsigned>(written_.load(std::memory_order_acquire) - r);
}
Tick FrameQueue::firstStamp() const noexcept {
    return available() ? stamps_[read_.load(std::memory_order_relaxed) % capacity_] : 0;
}
Tick FrameQueue::lastStamp() const noexcept {
    const auto w = written_.load(std::memory_order_acquire);
    return w == read_.load(std::memory_order_relaxed) ? 0 : stamps_[(w - 1) % capacity_];
}
unsigned FrameQueue::pop(float* out, unsigned frames) noexcept {
    const uint64_t r = read_.load(std::memory_order_relaxed);
    frames = std::min(frames, available());
    const size_t offset = r % capacity_;
    const size_t first = std::min<size_t>(frames, capacity_ - offset);
    std::memcpy(out, samples_.data() + offset * channels_, first * channels_ * sizeof(float));
    if (frames > first) {
        std::memcpy(out + first * channels_, samples_.data(), (frames - first) * channels_ * sizeof(float));
    }
    read_.store(r + frames, std::memory_order_release);
    return frames;
}
void FrameQueue::discard(unsigned frames) noexcept {
    read_.store(read_.load(std::memory_order_relaxed) + std::min(frames, available()),
                std::memory_order_release);
}

int DriftControl::update(double seconds, double buffered) {
    if (seconds <= 0 || seconds > .25) {
        reset();
        return 0;
    }
    if (age_ == 0) {
        mean_ = buffered;
    }
    age_ += seconds;
    mean_ += std::min(1.0, seconds / .35) * (buffered - mean_);
    // Calibrate the device phase during warm-up rather than forcing unrelated
    // endpoint clocks to land on a particular packet boundary.
    if (age_ <= 1.0) {
        baseline_ = mean_;
        return 0;
    }
    const double errorMs = std::clamp((mean_ - baseline_) * 1000.0, -8.0, 8.0);
    if (!engaged_) {
        sustained_ = std::abs(errorMs) > .65 ? sustained_ + seconds : 0;
        if (sustained_ < .55) {
            return 0;
        }
        engaged_ = true;
    }
    integral_ = std::clamp(integral_ + errorMs * seconds * 11.0, -480.0, 480.0);
    const double target = std::clamp(-180.0 * errorMs - integral_, -500.0, 500.0);
    ppm_ += std::clamp(target - ppm_, -seconds * 140, seconds * 140);
    return static_cast<int>(std::lround(ppm_));
}

namespace {
unsigned toSource(unsigned n, Format src, Format dst) {
    return static_cast<unsigned>((uint64_t(n) * src.rate + dst.rate - 1) / dst.rate);
}
} // namespace
Pipeline::Pipeline(FrameQueue& queue, Format src, Format dst, unsigned sourcePeriod, unsigned targetPeriod,
                   unsigned maxRenderFrames, LatencyMode mode)
    : queue_(queue), src_(src), dst_(dst), matrix_(src, dst),
      period_(std::max({1u, sourcePeriod, toSource(targetPeriod, src, dst)})), maxOutput_(maxRenderFrames),
      margin_(std::max(40u, toSource(40, src, dst))), maxInput_(toSource(maxOutput_, src, dst) + margin_ + 2),
      baseReserve_(period_ * (mode == LatencyMode::Stable ? 3u : 1u) +
                   std::max(margin_, src.rate / 250)), // 4 ms for clock acquisition and FIR look-ahead
      reserve_(baseReserve_), raw_(size_t(maxInput_) * src.channels), mapped_(size_t(maxInput_) * dst.channels),
      swr_(src.rate, dst.rate, dst.channels, maxInput_), converting_(src.rate != dst.rate) {
    if (queue.channels() != src.channels) {
        throw std::invalid_argument("Queue and source channels differ");
    }
    if (!maxOutput_ || queue.capacity() < baseReserve_ + toSource(maxOutput_, src, dst)) {
        throw std::invalid_argument("Audio queue too short");
    }
    stats_.prefillFrames = baseReserve_;
    stats_.converting = converting_;
}
void Pipeline::restart() {
    if (converting_) {
        swr_.reset();
    }
    converting_ = src_.rate != dst_.rate;
    primed_ = false;
    draining_ = false;
    gain_ = 0;
    stats_.correctionPpm = 0;
    stats_.converting = converting_;
    servo_.reset();
}
void Pipeline::applyGain(float* data, unsigned frames, float target) {
    target = std::clamp(target, 0.0f, 1.0f);
    if (target == 1.0f && gain_ == 1.0f) {
        return;
    }
    const unsigned ramp = std::min(frames, std::max(1u, dst_.rate / 500));
    const float step = ramp ? (target - gain_) / float(ramp) : 0;
    for (unsigned i = 0; i < frames; i++) {
        if (i + 1 < ramp) {
            gain_ += step;
        } else {
            gain_ = target;
        }
        for (unsigned c = 0; c < dst_.channels; c++) {
            *data++ *= gain_;
        }
    }
    gain_ = target;
}

unsigned Pipeline::render(float* out, unsigned frames, float volume, Tick now) {
    if (frames > maxOutput_) {
        throw std::invalid_argument("Render request exceeds capacity");
    }
    if (!frames) {
        return 0;
    }
    const unsigned need = toSource(frames, src_, dst_);
    const auto last = queue_.lastStamp();
    const auto gap = queue_.breaks();
    unsigned ready = queue_.available();
    stats_.firstInputStamp = 0;
    stats_.bufferedFrames = ready;
    const auto periodNs = Tick(period_) * 1000000000LL / src_.rate;
    if (last) {
        lastArrival_ = last;
    }
    const double age = double(std::clamp<Tick>(now - lastArrival_, 0, periodNs)) / 1e9;
    const bool stale = last && now - last > std::max<Tick>(periodNs * 6, 80 * ms);
    const bool backlog = ready > reserve_ + need + 3 * period_;
    if (gap != seenBreaks_ || stale || backlog) {
        seenBreaks_ = gap;
        const unsigned trim = stale ? ready : (ready > reserve_ + need ? ready - reserve_ - need : 0u);
        queue_.discard(trim);
        stats_.trimmed += trim;
        ++stats_.interruptions;
        restart();
        ready -= trim;
    }
    if (draining_) {
        // The last normal call can fill the entire destination while leaving
        // filter history in swr. Flush again on the next render event.
        const unsigned tail = swr_.drain(out, frames);
        applyGain(out, tail, volume);
        stats_.rendered += tail;
        if (tail < frames) {
            std::fill(out + size_t(tail) * dst_.channels, out + size_t(frames) * dst_.channels, 0.0f);
            restart();
        }
        return tail;
    }
    if (!primed_) {
        if (lastShortfall_ && last && last > lastShortfall_) {
            // An idle loopback endpoint can stop generating packets. Only count
            // a missed period if data returns promptly, not after normal silence.
            if (last - lastShortfall_ <= periodNs * 3) {
                ++stats_.underflows;
                burst_ = (now - lastChange_ < 5'000 * ms) ? burst_ + 1 : 1;
                if (burst_ >= 2) {
                    const unsigned cap = queue_.capacity() - toSource(maxOutput_, src_, dst_);
                    reserve_ = std::min({reserve_ + period_, baseReserve_ + 4 * period_, cap});
                    burst_ = 0;
                }
                lastChange_ = now;
            }
            lastShortfall_ = 0;
        }
        // The next capture packet is already partway through its period. Count
        // that phase only toward the jitter budget, never as readable samples.
        // A very short notification may be the only packet. Let it through
        // once the prefill time has elapsed, even if the source goes idle.
        stats_.prefillFrames = reserve_;
        const bool timedOut = ready && now - queue_.firstStamp() >= Tick(reserve_) * 1000000000LL / src_.rate;
        if (!timedOut && (ready < need + margin_ || ready + age * src_.rate < need + reserve_)) {
            std::fill_n(out, size_t(frames) * dst_.channels, 0.0f);
            return 0;
        }
        if (!stats_.rendered) {
            gain_ = std::clamp(volume, 0.f, 1.f);
        }
        primed_ = true;
    }

    if (reserve_ > baseReserve_ && now - lastChange_ > 30'000 * ms) {
        // Ease excess latency away using the drift controller, without
        // deleting a block of sound when the scheduler settles down.
        const auto step = std::min({period_, reserve_ - baseReserve_, std::max(1u, src_.rate / 500)});
        reserve_ -= step;
        servo_.reduceTarget(double(step) / src_.rate);
        lastChange_ = now;
    }
    stats_.prefillFrames = reserve_;
    const auto held = converting_ ? swr_.retained() : 0;
    const double level = (double(ready) + held - need) / src_.rate + age;
    stats_.correctionPpm = servo_.update(double(frames) / dst_.rate, level);
    const bool activating = !converting_ && stats_.correctionPpm != 0;
    if (activating) {
        converting_ = true;
    }
    stats_.converting = converting_;
    const unsigned wanted = converting_ ? (need + margin_ > held ? need + margin_ - held : 0u) : need;
    const unsigned take = std::min(wanted, ready);
    stats_.firstInputStamp = queue_.firstStamp();

    float* input = converting_ ? mapped_.data() : out;
    if (matrix_.identity()) {
        queue_.pop(input, take);
    } else {
        queue_.pop(raw_.data(), take);
        matrix_.apply(raw_.data(), input, take);
    }
    unsigned produced = take;
    if (converting_) {
        swr_.adjust(stats_.correctionPpm);
        produced = swr_.convert(input, take, out, frames);
        if (activating) {
            const unsigned fade = std::min({64u, take, produced});
            for (unsigned f = 0; f < fade; f++) {
                float alpha = float(f + 1) / float(fade);
                for (unsigned c = 0; c < dst_.channels; c++) {
                    size_t i = size_t(f) * dst_.channels + c;
                    out[i] = input[i] + alpha * (out[i] - input[i]);
                }
            }
        }
    }
    const bool exhausted = produced < frames;
    if (exhausted && converting_) {
        produced += swr_.drain(out + size_t(produced) * dst_.channels, frames - produced);
    }
    applyGain(out, produced, volume);
    stats_.rendered += produced;
    if (exhausted) {
        std::fill(out + size_t(produced) * dst_.channels, out + size_t(frames) * dst_.channels, 0.0f);
        if (produced == frames && converting_) {
            draining_ = true;
        } else {
            lastShortfall_ = now;
            restart();
        }
    }
    return produced;
}
} // namespace ar
