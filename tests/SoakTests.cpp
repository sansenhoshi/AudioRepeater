// Non-audible, wall-clock endurance test. No device capture or playback.
// Run as "soak_tests <seconds> [stable]". The only output is numeric telemetry.
#include "audio/Pipeline.h"
#include <windows.h>
#include <avrt.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
using namespace ar;
Tick now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
struct Clock {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    DWORD index{};
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &index);
    ~Clock() {
        if (timer) {
            CloseHandle(timer);
        }
        if (mmcss) {
            AvRevertMmThreadCharacteristics(mmcss);
        }
    }
    void wait(Tick stamp) const {
        auto remaining = stamp - now();
        if (remaining <= 0) {
            return;
        }
        LARGE_INTEGER interval{};
        interval.QuadPart = -std::max<Tick>(1, remaining / 100);
        if (timer && SetWaitableTimer(timer, &interval, 0, nullptr, nullptr, FALSE)) {
            if (WaitForSingleObject(timer, INFINITE) != WAIT_OBJECT_0) {
                std::terminate();
            }
        } else {
            std::this_thread::sleep_for(std::chrono::nanoseconds(remaining));
        }
    }
};
struct Lane {
    const unsigned rate, block;
    const int speed;
    FrameQueue q{9600, 2};
    std::atomic<uint64_t> committed{}, gaps{}, trim{}, markers{}, delayed{}, restarts{};
    std::atomic<int> ppm{};
    std::atomic<unsigned> water{};
    std::array<std::atomic<uint64_t>, 128> ages{}, markerLatency{};
    std::atomic<Tick> markerTime{};
    std::jthread thread;
    Lane(unsigned r, unsigned n, int drift) : rate(r), block(n), speed(drift) {}
    void start(Tick start, LatencyMode mode) {
        thread = std::jthread([this, start, mode](std::stop_token stopping) {
            Pipeline pipe(q, {}, {rate, 2, 3}, 480, block, block, mode);
            Clock clock;
            float out[2048]{};
            const auto period = std::llround(1.e9 * block / (rate * (1 + speed / 1.e6)));
            bool high = false;
            Tick t = start + ms;
            while (!stopping.stop_requested()) {
                clock.wait(t);
                auto tick = now();
                if (tick - t > period) {
                    ++delayed;
                }
                if (tick - t > 200 * ms) {
                    t = tick;
                    ++restarts;
                }
                t += period;
                auto n = pipe.render(out, block, 1, tick);
                const auto& m = pipe.metrics();
                if (n) {
                    for (unsigned i = 0; i < n; i++) {
                        if (out[2 * i] > .5f && !high) {
                            ++markers;
                            const auto age = now() - markerTime.load();
                            ++markerLatency[std::clamp<Tick>(age / ms, 0, 127)];
                        }
                        high = out[2 * i] > .5f;
                    }
                    ++ages[std::clamp<Tick>((tick - m.firstInputStamp) / ms, 0, 127)];
                }
                if (m.trimmed != trim.load() || m.underflows != gaps.load()) {
                    std::cerr << "event rate=" << rate << " t_ms=" << ((tick - start) / ms)
                              << " avail=" << m.bufferedFrames << " reserve=" << m.prefillFrames
                              << " last_source_delta=" << (tick - q.lastStamp()) / 1e6
                              << " discontinuities=" << q.breaks() << " gap=" << m.underflows
                              << " trim=" << m.trimmed << std::endl;
                }
                committed = m.rendered;
                gaps = m.underflows;
                trim = m.trimmed;
                water = m.bufferedFrames;
                ppm = m.correctionPpm;
            }
        });
    }
    static unsigned p95(const std::array<std::atomic<uint64_t>, 128>& values) {
        uint64_t total = 0, sum = 0;
        for (const auto& n : values) {
            total += n.load();
        }
        for (unsigned i = 0; i < values.size(); ++i) {
            sum += values[i].load();
            if (sum * 100 >= 95 * total) {
                return i + 1;
            }
        }
        return 128;
    }
    void log() const {
        std::cout << "  " << rate << "Hz out=" << committed << " markers=" << markers << " gaps=" << gaps
                  << " trim=" << trim << " dropped=" << q.dropped() << " ppm=" << ppm << " level=" << water
                  << " block_p95_lt_ms=" << p95(ages) << " marker_p95_lt_ms=" << p95(markerLatency)
                  << " late=" << delayed << " resume=" << restarts << '\n';
    }
};
void reportUsage(double elapsed) {
    auto h = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS_EX mem{};
    GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
    FILETIME a, b, k, u;
    GetProcessTimes(h, &a, &b, &k, &u);
    auto secs = [](const FILETIME& t) {
        return (double(t.dwHighDateTime) * 4294967296. + t.dwLowDateTime) / 10000000.;
    };
    DWORD handles = 0;
    GetProcessHandleCount(h, &handles);
    std::cout << "t=" << std::fixed << std::setprecision(1) << elapsed
              << "s private_mib=" << mem.PrivateUsage / 1048576. << " handles=" << handles
              << " core_pct=" << std::setprecision(3) << 100 * (secs(k) + secs(u)) / elapsed << '\n';
}
} // namespace
int main(int argc, char** argv) {
    using namespace ar;
    const int seconds = argc > 1 ? std::clamp(std::atoi(argv[1]), 3, 86400) : 60;
    const bool stable = argc > 2 && std::string_view(argv[2]) == "stable";
    auto mode = stable ? LatencyMode::Stable : LatencyMode::Automatic;
    Lane a(48000, 256, 0), b(44100, 441, 150);
    auto start = now() + 200 * ms;
    a.start(start, mode);
    b.start(start, mode);
    Clock clock;
    std::array<float, 960> signal{};
    std::cout << "wall-clock synthetic 48k stereo -> 48k + 44.1k, duration=" << seconds
              << "s, mode=" << (stable ? "stable" : "automatic") << std::endl;
    Tick next = start;
    uint64_t paused = 0, late = 0;
    const auto loops = seconds * 100;
    for (int i = 0; i < loops; i++) {
        clock.wait(next);
        const auto tick = now();
        if (tick - next > 10 * ms) {
            ++late;
        }
        if (tick - next > 200 * ms) {
            next = tick;
            a.q.discontinuity();
            b.q.discontinuity();
            ++paused;
        }
        next += 10 * ms;
        if (i % 100 == 0 || i % 100 == 10) {
            for (unsigned j = 0; j < 480; j++) {
                signal[j * 2] = i % 100 == 0 ? .75f : 0.f;
                signal[j * 2 + 1] = .125f;
            }
        }
        if (i % 100 == 0) {
            a.markerTime = tick;
            b.markerTime = tick;
        }
        a.q.push(signal.data(), 480, tick);
        b.q.push(signal.data(), 480, tick);
        if (i + 1 == loops || (i + 1) % 6000 == 0 || i == 999) {
            reportUsage((tick - start) * 1.e-9);
            a.log();
            b.log();
            std::cout << "  source_late=" << late << " resume=" << paused << std::endl;
        }
    }
    a.thread.request_stop();
    b.thread.request_stop();
    a.thread.join();
    b.thread.join();
    const bool good = a.markers == static_cast<uint64_t>(seconds) &&
                      b.markers == static_cast<uint64_t>(seconds) && !a.gaps && !b.gaps && !a.trim && !b.trim &&
                      !a.q.dropped() && !b.q.dropped();
    std::cout << (good ? "continuous" : "discontinuity detected") << std::endl;
    return good ? 0 : 2;
}
