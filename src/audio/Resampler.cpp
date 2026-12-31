#include "audio/Resampler.h"

#include <windows.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ar {
namespace {
struct SwrContext;
struct Module {
    HMODULE handle{};
    explicit Module(const wchar_t* file) {
        std::wstring path(32768, L'\0');
        DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!len || len >= path.size()) {
            throw std::runtime_error("Executable directory not found");
        }
        path.resize(path.rfind(L'\\', len) + 1);
        handle = LoadLibraryExW((path + file).c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!handle) {
            throw std::runtime_error("Missing FFmpeg 7 runtime");
        }
    }
    ~Module() {
        if (handle) {
            FreeLibrary(handle);
        }
    }
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;
    template <class Fn> Fn fn(const char* name) const {
        auto symbol = GetProcAddress(handle, name);
        if (!symbol) {
            throw std::runtime_error("Incompatible FFmpeg runtime");
        }
        static_assert(sizeof(Fn) == sizeof(symbol));
        Fn f;
        std::memcpy(&f, &symbol, sizeof(f));
        return f;
    }
};

// Only documented public entry points in libavutil 59 / libswresample 5.
// The libraries supplied with Qt on Windows don't include headers or import libs.
struct Api {
    Module av{L"avutil-59.dll"}, sw{L"swresample-5.dll"};
    using S = SwrContext;
    using Opt = int (*)(void*, const char*, const char*, int);
    using Alloc = S* (*)();
    using Free = void (*)(S**);
    using Init = int (*)(S*);
    using Convert = int (*)(S*, uint8_t**, int, const uint8_t**, int);
    using Delay = int64_t (*)(S*, int64_t);
    using Adjust = int (*)(S*, int, int);
    using Version = unsigned (*)();
    Opt set = av.fn<Opt>("av_opt_set");
    Alloc alloc = sw.fn<Alloc>("swr_alloc");
    Free free = sw.fn<Free>("swr_free");
    Init init = sw.fn<Init>("swr_init");
    Convert convert = sw.fn<Convert>("swr_convert");
    Delay delay = sw.fn<Delay>("swr_get_delay");
    Adjust adjust = sw.fn<Adjust>("swr_set_compensation");
    Api() {
        if ((sw.fn<Version>("swresample_version")() >> 16) != 5 ||
            (av.fn<Version>("avutil_version")() >> 16) != 59) {
            throw std::runtime_error("Expected FFmpeg 7 ABI");
        }
    }
};
const Api& api() {
    static const Api table;
    return table;
}
void check(int result) {
    if (result < 0) {
        throw std::runtime_error("libswresample conversion failed");
    }
}
} // namespace
struct Resampler::Context {
    const Api& table = api();
    SwrContext* sw = table.alloc();
    ~Context() { table.free(&sw); }
};

Resampler::Resampler(uint32_t inRate, uint32_t outRate, unsigned channels, unsigned maxInput)
    : context_(nullptr), inRate_(inRate), outRate_(outRate) {
    auto ctx = std::make_unique<Context>();
    if (!ctx->sw) {
        throw std::bad_alloc();
    }
    auto set = [&](const char* key, const std::string& value) {
        check(ctx->table.set(ctx->sw, key, value.c_str(), 0));
    };
    // The channel matrix has already run. Use identical layouts so swr never remixes.
    std::string layout = std::to_string(channels) + "c";
    set("in_chlayout", layout);
    set("out_chlayout", layout);
    set("in_sample_fmt", "flt");
    set("out_sample_fmt", "flt");
    set("in_sample_rate", std::to_string(inRate));
    set("out_sample_rate", std::to_string(outRate));
    set("swr_flags", "res");
    check(ctx->table.init(ctx->sw));
    // Reserve filter history before playback. Direct routes never call swr_convert
    // on their samples. Reset after priming to discard all synthetic history.
    const unsigned capacity = unsigned((uint64_t(maxInput) * outRate + inRate - 1) / inRate) + 128;
    std::vector<float> in(size_t(maxInput) * channels, 0), out(size_t(capacity) * channels);
    const auto* src = reinterpret_cast<const uint8_t*>(in.data());
    auto* dst = reinterpret_cast<uint8_t*>(out.data());
    check(ctx->table.convert(ctx->sw, &dst, int(capacity), &src, int(maxInput)));
    check(ctx->table.init(ctx->sw));
    context_ = ctx.release();
}
Resampler::~Resampler() {
    delete context_;
}
void Resampler::reset() {
    check(context_->table.init(context_->sw));
    adjustment_ = 0;
    untilRefresh_ = 0;
}
void Resampler::adjust(int ppm) {
    ppm = std::clamp(ppm, -500, 500);
    if (ppm == adjustment_ && (!ppm || untilRefresh_ > 0)) {
        return;
    }
    // delta frames over one million frames gives one-ppm resolution.
    check(context_->table.adjust(context_->sw, ppm, 1000000));
    adjustment_ = ppm;
    untilRefresh_ = std::min<int64_t>(500000, 5LL * outRate_);
}
unsigned Resampler::retained() const noexcept {
    return static_cast<unsigned>(std::max<int64_t>(0, context_->table.delay(context_->sw, inRate_)));
}
unsigned Resampler::convert(const float* input, unsigned frames, float* output, unsigned capacity) {
    const auto* src = reinterpret_cast<const uint8_t*>(input);
    auto* dst = reinterpret_cast<uint8_t*>(output);
    const int n = context_->table.convert(context_->sw, &dst, int(capacity), &src, int(frames));
    check(n);
    untilRefresh_ -= n;
    return static_cast<unsigned>(n);
}
unsigned Resampler::drain(float* output, unsigned capacity) {
    auto* dst = reinterpret_cast<uint8_t*>(output);
    const int n = context_->table.convert(context_->sw, &dst, int(capacity), nullptr, 0);
    check(n);
    return static_cast<unsigned>(n);
}
} // namespace ar
