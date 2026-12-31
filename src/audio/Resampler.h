#pragma once
#include <cstdint>

namespace ar {
// The app ships the two FFmpeg 7 shared libraries, with their public C ABI.
// FFmpeg structs stay opaque; all memory is allocated and freed by the library.
class Resampler {
public:
    Resampler(uint32_t inRate, uint32_t outRate, unsigned channels, unsigned maxInput);
    ~Resampler();
    Resampler(const Resampler&) = delete;
    Resampler& operator=(const Resampler&) = delete;
    void reset();
    void adjust(int ppm);
    unsigned retained() const noexcept;
    unsigned convert(const float* input, unsigned frames, float* output, unsigned capacity);
    unsigned drain(float* output, unsigned capacity);

private:
    struct Context;
    Context* context_;
    uint32_t inRate_, outRate_;
    int adjustment_ = 0;
    int64_t untilRefresh_ = 0;
};
} // namespace ar
