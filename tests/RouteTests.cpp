#include "Checks.h"
#include "audio/Pipeline.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numeric>
#include <memory>
#include <thread>
#include <vector>

using namespace ar;
namespace {
void formats() {
    for (auto kind : {Sample::Pcm16, Sample::Pcm24, Sample::Pcm32, Sample::Float}) {
        Format f;
        f.sample = kind;
        for (uint16_t bits : std::array<uint16_t, 3>{16, 24, 32}) {
            f.validBits = bits;
            if (!f.valid()) {
                continue;
            }
            std::array<float, 8> src = {-1.0f, -.75f, -.1f, 0, .18f, .901f, .99999f, 1.0f}, result{};
            std::array<uint8_t, 32> bytes{};
            encode(f, src.data(), bytes.data(), 4);
            decode(f, bytes.data(), result.data(), 4);
            for (size_t i = 0; i < 8; i++) {
                CHECK(std::abs(src[i] - result[i]) <= .000035f);
            }
        }
    }
    const Format st{}, mono{48000, 1, 4}, sur{48000, 6, 0x3f}, side{48000, 6, 0x60f};
    CHECK(!Format{48000, 2, 4}.valid());
    CHECK(!Format{0, 2, 3}.valid());
    CHECK(!Format{48000, 10, 0x3ff}.valid());
    float a[] = {.25f, -.5f, 0, 0, 0, 0}, b[8] = {};
    ChannelMap(st, sur).apply(a, b, 1);
    CHECK(b[0] == .25f && b[1] == -.5f && peak(b + 2, 4) == 0);
    ChannelMap(st, mono).apply(a, b, 1);
    CHECK(std::abs(b[0] + .125f) < 1e-6f);
    ChannelMap(mono, st).apply(a, b, 1);
    CHECK(b[0] == .25f && b[1] == .25f);
    ChannelMap down(sur, st);
    for (int i = 0; i < 6; i++) {
        float ch[6] = {};
        ch[i] = 1;
        down.apply(ch, b, 1);
        CHECK((b[0] > 0) == (i == 0 || i == 2 || i == 4));
        CHECK((b[1] > 0) == (i == 1 || i == 2 || i == 5));
    }
    float full[] = {1, 1, 1, 1, 1, 1};
    down.apply(full, b, 1);
    CHECK(peak(b, 2) <= 1.000001f);
    ChannelMap(sur, side).apply(full, b, 1);
    CHECK(b[4] == 1 && b[5] == 1);
}
void queues() {
    FrameQueue invalid(9600, 6);
    bool mismatch = false;
    try {
        Pipeline p(invalid, {}, {}, 480, 480, 480, LatencyMode::Automatic);
    } catch (const std::invalid_argument&) {
        mismatch = true;
    }
    CHECK(mismatch);
    FrameQueue q(8, 2);
    float a[16], b[16];
    std::iota(a, a + 16, 0.0f);
    CHECK(q.push(a, 5, 10));
    CHECK(q.pop(b, 4) == 4);
    CHECK(q.push(a, 7, 20));
    CHECK(!q.push(a, 1, 30));
    CHECK(q.available() == 8 && q.firstStamp() == 10 && q.lastStamp() == 20 && q.dropped() == 1);
    CHECK(q.pop(b, 8) == 8);
    CHECK(b[0] == 8 && b[1] == 9 && !std::memcmp(b + 2, a, sizeof(float) * 14));
    CHECK(!q.available());
    constexpr int iterations = 20000;
    FrameQueue ring(129, 1);
    std::thread producer([&] {
        for (int i = 0; i < iterations; i++) {
            float samples[13];
            for (int k = 0; k < 13; k++) {
                samples[k] = float(i * 13 + k);
            }
            while (!ring.push(samples, 13, i + 1)) {
                std::this_thread::yield();
            }
        }
    });
    bool intact = true;
    for (int i = 0; i < iterations * 13;) {
        unsigned n = ring.pop(b, 9);
        if (!n) {
            std::this_thread::yield();
        }
        for (unsigned k = 0; k < n; k++) {
            intact &= b[k] == float(i++);
        }
    }
    producer.join();
    CHECK(intact && !ring.available());
}
void fanout() {
    constexpr unsigned n = 480;
    FrameQueue fast(6144, 2), slow(6144, 2);
    Pipeline a(fast, {}, {}, n, n, n, LatencyMode::Automatic);
    Pipeline b(slow, {}, {}, n, n, n, LatencyMode::Automatic);
    float packet[n * 2], out[n * 2], other[n * 2];
    for (int i = 1; i <= 500; ++i) {
        std::fill_n(packet, n * 2, float(i) / 500);
        Tick t = i * 10 * ms;
        CHECK(fast.push(packet, n, t));
        slow.push(packet, n, t);
        auto wrote = a.render(out, n, 1, t + ms);
        if (i >= 4) {
            CHECK(wrote == n);
            CHECK(out[0] == float(i - 2) / 500 && out[959] == out[0]);
        }
        if (i < 50 || i >= 100) {
            const auto count = b.render(other, n, 1, t + ms);
            if (i >= 105) {
                CHECK(count == n && out[0] == other[0]);
            }
        }
    }
    CHECK(!a.metrics().converting && a.metrics().underflows == 0 && !fast.dropped());
    CHECK(slow.dropped() > 0 && b.metrics().interruptions > 0);
    CHECK(b.metrics().bufferedFrames <= 3 * n);
    a.render(out, n, 0, 5011 * ms);
    CHECK(!peak(out + n, n));
    a.render(out, n, 0, 5021 * ms);
    CHECK(peak(out, n * 2) == 0);
    a.render(out, n, 1, 5031 * ms);
    CHECK(peak(out, n * 2) == 0);
    a.render(out, n, 1, 61021 * ms);
    CHECK(a.metrics().underflows == 0);
}
void conversion() {
    for (unsigned channels = 1; channels <= 8; channels++) {
        for (auto rates : {std::pair{44100u, 48000u}, std::pair{48000u, 44100u}, std::pair{96000u, 48000u}}) {
            auto [in, out] = rates;
            Format src{in, uint16_t(channels), Format::defaultMask(channels)};
            Format dst{out, src.channels, src.mask};
            FrameQueue q(in / 4, channels);
            Pipeline p(q, src, dst, in / 100, out / 100, out / 100, LatencyMode::Automatic);
            std::vector<float> packet(size_t(in / 100) * channels), buf(size_t(out / 100) * channels);
            for (unsigned i = 0; i < in / 100; i++) {
                packet[i * channels] = .4f * float(std::sin(2 * 3.141592653589793 * 1000 * i / in));
            }
            int crossings = 0;
            float prev = 0;
            for (int block = 1; block <= 101; block++) {
                auto t = block * 10 * ms;
                CHECK(q.push(packet.data(), in / 100, t));
                const auto n = p.render(buf.data(), out / 100, 1, t + ms);
                if (block >= 4) {
                    CHECK(n == out / 100);
                    CHECK(peak(buf.data(), buf.size()) <= .41f);
                    for (unsigned k = 0; k < n; k++) {
                        float v = buf[k * channels];
                        if (prev <= 0 && v > 0) {
                            crossings++;
                        }
                        prev = v;
                        for (unsigned c = 1; c < channels; c++) {
                            if (std::abs(buf[k * channels + c]) > .00001f) {
                                throw std::runtime_error("crosstalk");
                            }
                        }
                    }
                }
            }
            CHECK(std::abs(crossings - 980) <= 2);
            CHECK(p.metrics().converting && p.metrics().underflows == 0);
        }
    }
}
void shortSignals() {
    for (unsigned dest : {44100u, 48000u, 96000u}) {
        const unsigned step = dest / 100;
        FrameQueue queue(6144, 2);
        Pipeline pipe(queue, {}, {dest, 2, 3}, 480, step, step, LatencyMode::Automatic);
        float in[960]{}, out[1920]{};
        // A single 10 ms burst followed by a source that stops generating events.
        in[0] = .6f;
        in[2 * 479 + 1] = .5f;
        CHECK(queue.push(in, 480, 100 * ms));
        unsigned total = 0;
        float left = 0, right = 0;
        for (int i = 0; i < 10; ++i) {
            auto n = pipe.render(out, step, 1, (100 + i * 10) * ms);
            total += n;
            for (unsigned j = 0; j < step; ++j) {
                left = std::max(left, std::abs(out[2 * j]));
                right = std::max(right, std::abs(out[2 * j + 1]));
            }
        }
        std::cout << "burst: " << dest << " frames=" << total << " left=" << left << " right=" << right
                  << std::endl;
        CHECK(total == step && left > .2f && right > .2f);
        CHECK(!pipe.metrics().underflows);
    }
}
void packetMatrix() {
    struct Case {
        unsigned src, dst, block;
    };
    const std::array rates{Case{44100, 48000, 256}, Case{48000, 44100, 220},  Case{96000, 48000, 240},
                           Case{48000, 96000, 672}, Case{48000, 192000, 192}, Case{192000, 44100, 441},
                           Case{48000, 16000, 160}, Case{16000, 48000, 128},  Case{48000, 8000, 80},
                           Case{8000, 48000, 48},   Case{44100, 44100, 147},  Case{32000, 96000, 256}};
    for (auto [src, dst, block] : rates) {
        // Test non-integral packet boundaries and post-silence restarts.
        FrameQueue q(src / 4, 2);
        Pipeline lane(q, {src, 2, 3}, {dst, 2, 3}, src / 100, block, block, LatencyMode::Automatic);
        std::vector<float> samples(size_t(src / 100) * 2, .125f), out(size_t(block) * 2);
        for (unsigned packets : {1u, 2u, 3u, 9u, 27u, 100u}) {
            Tick start = Tick(packets) * 3'000 * ms;
            const double period = 1e9 * block / dst;
            unsigned fed = 0;
            uint64_t produced = 0;
            for (unsigned i = 0; i * period < (packets + 20) * 1.e7; ++i) {
                auto stamp = start + Tick(i * period);
                while (fed < packets && start + Tick(fed) * 10 * ms <= stamp) {
                    CHECK(q.push(samples.data(), src / 100, start + Tick(fed) * 10 * ms));
                    ++fed;
                }
                produced += lane.render(out.data(), block, 1, stamp);
            }
            auto wanted = uint64_t(packets) * dst / 100;
            if (produced + 1 < wanted || produced > wanted + 1) {
                throw std::runtime_error(
                    "Packet tail " + std::to_string(src) + " -> " + std::to_string(dst) +
                    " block=" + std::to_string(block) + " packets=" + std::to_string(packets) +
                    " produced=" + std::to_string(produced) + " expected=" + std::to_string(wanted));
            }
            CHECK(!q.available() && !lane.metrics().underflows);
        }
    }
}
// Independent virtual endpoint clocks, advancing without sleeping. The audio
// packets still pass through the actual queue, volume stage and FFmpeg DLL.
void clockTest(int ppm, unsigned seconds, unsigned outPeriod = 240, bool jitter = false) {
    constexpr unsigned srcPeriod = 480;
    FrameQueue q(6144, 2);
    Pipeline p(q, {}, {}, srcPeriod, outPeriod, outPeriod, LatencyMode::Automatic);
    float in[960], out[1920];
    std::fill_n(in, 960, .25f);
    const double interval = 1e9 * outPeriod / (48000 * (1 + ppm / 1e6));
    long long next = 0;
    Tick t0 = 1000 * ms;
    double head = 0, tail = 0;
    unsigned nh = 0, nt = 0;
    const unsigned end = static_cast<unsigned>(seconds * 1e9 / interval);
    uint32_t rng = 17;
    for (unsigned i = 0; i < end; i++) {
        rng = 1664525 * rng + 1013904223;
        Tick perturb = jitter ? int(rng % 800000) - 400000 : 0;
        Tick time = t0 + Tick(i * interval) + ms + perturb;
        while (t0 + next * 10 * ms <= time) {
            if (!q.push(in, srcPeriod, t0 + next * 10 * ms)) {
                throw std::runtime_error("overflow");
            }
            ++next;
        }
        auto n = p.render(out, outPeriod, 1, time);
        const double elapsed = i * interval / 1e9;
        if (elapsed > 1 && (n != outPeriod || std::abs(out[n * 2 - 1] - .25f) > .001f)) {
            throw std::runtime_error("gap in drift test at " + std::to_string(elapsed) +
                                     " n=" + std::to_string(n) +
                                     " ready=" + std::to_string(p.metrics().bufferedFrames) +
                                     " value=" + std::to_string(n ? out[n * 2 - 1] : 0));
        }
        const double lag = (time - p.metrics().firstInputStamp) / 1e6;
        if (elapsed > 10 && elapsed < seconds * .25) {
            head += lag;
            ++nh;
        }
        if (elapsed > seconds * .75) {
            tail += lag;
            ++nt;
        }
    }
    const auto& s = p.metrics();
    std::cout << "clock: " << seconds << " s, " << ppm << " ppm, period=" << outPeriod << " jitter=" << jitter
              << " correction=" << s.correctionPpm << " lag delta=" << tail / nt - head / nh
              << " ms gap=" << s.underflows << " trim=" << s.trimmed << std::endl;
    CHECK(std::abs(tail / nt - head / nh) < 5.0);
    CHECK(!s.trimmed && !s.underflows);
    if (!jitter) {
        CHECK(std::abs(s.correctionPpm - ppm) < 15);
    }
    if (!ppm && !jitter) {
        CHECK(!s.converting);
    }
}
void longFanout(unsigned seconds, unsigned count) {
    struct Target {
        unsigned rate, step;
        int ppm;
        double next = 0;
        FrameQueue q{9600, 2};
        Pipeline pipe;
        uint64_t signals = 0;
        bool high = false;
        Target(unsigned hz, unsigned period, int drift)
            : rate(hz), step(period), ppm(drift),
              pipe(q, {}, {rate, 2, 3}, 480, step, step, LatencyMode::Automatic) {}
    };
    Target first(48000, 256, 0), second(44100, 441, 200), third(96000, 672, -200), fourth(48000, 480, -350);
    const std::array<Target*, 4> targets{&first, &second, &third, &fourth};
    float packet[960], out[1920];
    const auto start = std::chrono::steady_clock::now();
    for (unsigned n = 0; n < seconds * 100; n++) {
        const Tick now = 1000000000LL + Tick(n) * 10 * ms;
        // A unique 100 ms envelope, plus a constant right channel to expose
        // interruptions independently of block boundaries or output rates.
        const float left = (n % 100) < 10 ? .75f : 0.f;
        for (unsigned k = 0; k < 480; k++) {
            packet[2 * k] = left;
            packet[2 * k + 1] = .25f;
        }
        for (unsigned i = 0; i < count; i++) {
            auto& target = *targets[i];
            if (!target.q.push(packet, 480, now)) {
                throw std::runtime_error("fanout overflow");
            }
            const auto duration = 1e9 * target.step / (target.rate * (1 + target.ppm / 1.e6));
            while (target.next < (n + 1) * 1.e7) {
                auto produced = target.pipe.render(out, target.step, 1, 1000000000LL + Tick(target.next));
                if (n > 10 && (produced != target.step || std::abs(out[2 * target.step - 1] - .25f) > .002f)) {
                    throw std::runtime_error("fanout gap on " + std::to_string(i) + " at " + std::to_string(n));
                }
                if (out[0] > .5f && !target.high) {
                    ++target.signals;
                }
                target.high = out[0] > .5f;
                target.next += duration;
            }
        }
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "Concurrent timeline: " << seconds << " seconds x " << count << " targets in " << wall
              << " wall seconds" << std::endl;
    for (unsigned i = 0; i < count; i++) {
        const auto& t = *targets[i];
        const auto& m = t.pipe.metrics();
        std::cout << t.rate << " Hz, drift=" << t.ppm << " ppm, servo=" << m.correctionPpm
                  << " ppm, signals=" << t.signals << " out=" << m.rendered << " frames, gaps=" << m.underflows
                  << " trim=" << m.trimmed << " lost=" << t.q.dropped() << " fill=" << m.bufferedFrames
                  << std::endl;
        CHECK(t.signals == seconds);
        CHECK(!t.q.dropped() && !m.trimmed && !m.underflows);
        CHECK(std::abs(m.correctionPpm - t.ppm) <= 15);
    }
}
} // namespace
int main(int argc, char** argv) try {
    formats();
    queues();
    fanout();
    conversion();
    shortSignals();
    packetMatrix();
    const unsigned secs = argc > 1 ? std::max(90, std::atoi(argv[1])) : 90;
    clockTest(0, 90);
    clockTest(200, secs);
    clockTest(-200, secs);
    clockTest(400, 120, 480, true);
    clockTest(-400, 120, 240, true);
    longFanout(argc > 2 ? std::clamp(std::atoi(argv[2]), 90, 86400) : 90, 4);
    std::cout << assertions << " checks passed" << std::endl;
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
