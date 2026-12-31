#include "audio/Format.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace ar {
unsigned Format::bytes() const noexcept {
    return sample == Sample::Pcm16 ? 2u : sample == Sample::Pcm24 ? 3u : 4u;
}
uint32_t Format::defaultMask(unsigned count) noexcept {
    // Standard Windows speaker bit positions, in increasing interleaved order.
    constexpr uint32_t masks[] = {0, 4, 3, 7, 0x33, 0x37, 0x3f, 0x70f, 0x63f};
    return count <= 8 ? masks[count] : 0;
}
bool Format::valid() const noexcept {
    return rate >= 8000 && rate <= 384000 && channels >= 1 && channels <= 8 &&
           std::popcount(mask) == channels && !(mask & ~0x7ffu) && validBits > 0 && validBits <= bytes() * 8 &&
           (sample != Sample::Float || validBits == 32);
}
void decode(const Format& f, const uint8_t* input, float* output, uint32_t frames) noexcept {
    const auto n = static_cast<size_t>(frames) * f.channels;
    if (f.sample == Sample::Float) {
        std::memcpy(output, input, n * sizeof(float));
        return;
    }
    // WAVEFORMATEXTENSIBLE stores valid PCM bits left-aligned in the container.
    const unsigned bytes = f.bytes(), shift = 32 - bytes * 8;
    for (size_t i = 0; i < n; ++i) {
        uint32_t u = 0;
        std::memcpy(&u, input + i * bytes, bytes);
        output[i] = static_cast<float>(std::bit_cast<int32_t>(u << shift)) / 2147483648.0f;
    }
}
void encode(const Format& f, const float* input, uint8_t* output, uint32_t frames) noexcept {
    const auto n = static_cast<size_t>(frames) * f.channels;
    if (f.sample == Sample::Float) {
        std::memcpy(output, input, n * sizeof(float));
        return;
    }
    const unsigned bytes = f.bytes(), bits = f.validBits;
    const int64_t scale = int64_t{1} << (bits - 1);
    for (size_t i = 0; i < n; ++i) {
        const float x = std::isfinite(input[i]) ? std::clamp(input[i], -1.0f, 1.0f) : 0.0f;
        const auto v = std::clamp<int64_t>(std::llround(double(x) * double(scale)), -scale, scale - 1);
        const uint32_t packed = static_cast<uint32_t>(v) << (bytes * 8 - bits);
        std::memcpy(output + i * bytes, &packed, bytes);
    }
}
float peak(const float* samples, size_t n) noexcept {
    float a = 0;
    for (size_t i = 0; i < n; i++) {
        a = std::max(a, std::abs(samples[i]));
    }
    return a;
}

ChannelMap::ChannelMap(const Format& src, const Format& dst)
    : same_(src.mask == dst.mask), in_(src.channels), out_(dst.channels) {
    if (!src.valid() || !dst.valid()) {
        throw std::invalid_argument("Unsupported PCM layout");
    }
    if (same_) {
        return;
    }
    constexpr unsigned L = 1, R = 2, C = 4, LFE = 8, BL = 16, BR = 32, BC = 256, SL = 512, SR = 1024;
    auto channel = [](unsigned mask, unsigned i) {
        while (i--) {
            mask &= mask - 1;
        }
        return mask & (0u - mask);
    };
    for (unsigned o = 0; o < out_; o++) {
        const auto to = channel(dst.mask, o);
        float sum = 0;
        for (unsigned i = 0; i < in_; i++) {
            const auto from = channel(src.mask, i);
            const bool left = from == BL || from == SL || from == 64;
            const bool right = from == BR || from == SR || from == 128;
            float w = 0;
            if (out_ == 1) {
                w = from == LFE ? 0.0f : from == C ? 1.0f : from == L || from == R ? .70710678f : .5f;
            } else if (in_ == 1) {
                w = (to == L || to == R) ? 1.0f : 0.0f;
            } else if (from == to) {
                w = 1;
            } else if (!(dst.mask & from)) {
                if (from == C && (to == L || to == R)) {
                    w = .70710678f;
                }
                if (from == BC && (to == L || to == R)) {
                    w = .5f;
                }
                if (left && (to == SL || to == BL)) {
                    w = 1;
                }
                if (right && (to == SR || to == BR)) {
                    w = 1;
                }
                if (left && to == L && !(dst.mask & (SL | BL))) {
                    w = .70710678f;
                }
                if (right && to == R && !(dst.mask & (SR | BR))) {
                    w = .70710678f;
                }
            }
            weights_[o][i] = w;
            sum += w;
        }
        if (sum > 1) {
            for (auto& w : weights_[o]) {
                w /= sum;
            }
        }
    }
}
void ChannelMap::apply(const float* src, float* dst, uint32_t frames) const noexcept {
    if (same_) {
        std::memcpy(dst, src, size_t(frames) * in_ * sizeof(float));
        return;
    }
    for (uint32_t k = 0; k < frames; ++k, src += in_, dst += out_) {
        for (unsigned o = 0; o < out_; o++) {
            float sum = 0;
            for (unsigned i = 0; i < in_; i++) {
                sum += weights_[o][i] * src[i];
            }
            dst[o] = sum;
        }
    }
}
} // namespace ar
