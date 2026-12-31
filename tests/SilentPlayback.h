#pragma once
#include "audio/Wasapi.h"
#include <cstring>
namespace ar {
struct SilentPlayback {
    win::ComPtr<IAudioClient> client;
    win::ComPtr<IAudioRenderClient> device;
    UINT32 capacity = 0;
    unsigned bytes = 0;
    explicit SilentPlayback(const Id& id) {
        win::ComPtr<IMMDeviceEnumerator> catalog;
        win::ComPtr<IMMDevice> endpoint;
        win::check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&catalog)),
                   "enum");
        win::check(catalog->GetDevice(id.c_str(), &endpoint), "device");
        win::check(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                      reinterpret_cast<void**>(client.GetAddressOf())),
                   "activate");
        WAVEFORMATEX* wave = nullptr;
        win::check(client->GetMixFormat(&wave), "mix");
        bytes = wave->nBlockAlign;
        const auto hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_NOPERSIST, 100 * 10000,
                                           0, wave, nullptr);
        CoTaskMemFree(wave);
        win::check(hr, "initialize");
        win::check(client->GetBufferSize(&capacity), "size");
        win::check(client->GetService(IID_PPV_ARGS(&device)), "service");
        write();
        win::check(client->Start(), "start");
    }
    void write() {
        UINT32 padding = 0;
        win::check(client->GetCurrentPadding(&padding), "padding");
        if (padding >= capacity) {
            return;
        }
        const auto count = capacity - padding;
        BYTE* data = nullptr;
        win::check(device->GetBuffer(count, &data), "write");
        std::memset(data, 0, size_t(count) * bytes);
        win::check(device->ReleaseBuffer(count, 0), "commit");
    }
    ~SilentPlayback() { client->Stop(); }
};
} // namespace ar
