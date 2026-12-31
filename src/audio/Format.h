#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ar {
enum class Sample { Float, Pcm16, Pcm24, Pcm32 };
struct Format {
    uint32_t rate = 48000;
    uint16_t channels = 2;
    uint32_t mask = 3;
    Sample sample = Sample::Float;
    uint16_t validBits = 32;

    unsigned bytes() const noexcept;
    bool valid() const noexcept;
    static uint32_t defaultMask(unsigned channels) noexcept;
    bool operator==(const Format&) const = default;
};

void decode(const Format& f, const uint8_t* input, float* output, uint32_t frames) noexcept;
void encode(const Format& f, const float* input, uint8_t* output, uint32_t frames) noexcept;
float peak(const float* samples, size_t count) noexcept;

class ChannelMap {
public:
    ChannelMap(const Format& src, const Format& dst);
    bool identity() const noexcept { return same_; }
    void apply(const float* src, float* dst, uint32_t frames) const noexcept;

private:
    bool same_;
    unsigned in_, out_;
    std::array<std::array<float, 8>, 8> weights_{};
};
} // namespace ar
