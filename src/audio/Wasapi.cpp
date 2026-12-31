#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include "audio/Wasapi.h"

#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl/implements.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>

namespace ar {
Tick monotonicNow() noexcept {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
} // namespace ar

namespace ar::win {
namespace {
struct FreeCom {
    void operator()(void* p) const noexcept { CoTaskMemFree(p); }
};
struct Prop {
    PROPVARIANT v{};
    Prop(IPropertyStore* store, REFPROPERTYKEY key) {
        if (store) {
            store->GetValue(key, &v);
        }
    }
    ~Prop() { PropVariantClear(&v); }
    Prop(const Prop&) = delete;
    std::wstring text() const { return v.vt == VT_LPWSTR && v.pwszVal ? v.pwszVal : L""; }
};
struct Realtime {
    DWORD index{};
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    ~Realtime() {
        if (task) {
            AvRevertMmThreadCharacteristics(task);
        }
    }
};
class Notifications final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IMMNotificationClient> {
    std::shared_ptr<Notification> events_;
    HRESULT changed() noexcept {
        events_->dirty.store(true, std::memory_order_release);
        events_->wake.send();
        return S_OK;
    }

public:
    explicit Notifications(std::shared_ptr<Notification> events) : events_(std::move(events)) {}
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return changed(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole, LPCWSTR) override {
        return flow == eRender ? changed() : S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override {
        if (IsEqualPropertyKey(key, PKEY_Device_FriendlyName) ||
            IsEqualPropertyKey(key, PKEY_AudioEngine_DeviceFormat) ||
            IsEqualPropertyKey(key, PKEY_DeviceInterface_FriendlyName)) {
            return changed();
        }
        return S_OK;
    }
};

Id deviceId(IMMDevice* dev) {
    wchar_t* p = nullptr;
    if (!dev || FAILED(dev->GetId(&p)) || !p) {
        return {};
    }
    std::unique_ptr<wchar_t, FreeCom> id(p);
    return id.get();
}
Device readDevice(IMMDevice* dev, const Id& defaultId) {
    Device d;
    d.id = deviceId(dev);
    d.isDefault = d.id == defaultId;
    ComPtr<IPropertyStore> store;
    dev->OpenPropertyStore(STGM_READ, &store);
    d.name = Prop(store.Get(), PKEY_Device_FriendlyName).text();
    d.interfaceName = Prop(store.Get(), PKEY_DeviceInterface_FriendlyName).text();
    if (d.name.empty()) {
        d.name = d.interfaceName.empty() ? L"音频输出设备" : d.interfaceName;
    }
    Prop prop(store.Get(), PKEY_AudioEndpoint_FormFactor);
    const auto form = prop.v.vt == VT_UI4 ? prop.v.ulVal : static_cast<ULONG>(UnknownFormFactor);
    std::wstring connection = d.interfaceName + L" " + d.name;
    std::transform(connection.begin(), connection.end(), connection.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (connection.find(L"bluetooth") != Id::npos || connection.find(L"蓝牙") != Id::npos) {
        d.kind = DeviceKind::Bluetooth;
    } else if (form == Headphones || form == Headset) {
        d.kind = DeviceKind::Headphones;
    } else if (form == DigitalAudioDisplayDevice) {
        d.kind = DeviceKind::Display;
    } else if (form == SPDIF || form == UnknownDigitalPassthrough) {
        d.kind = DeviceKind::Digital;
    }
    Prop mix(store.Get(), PKEY_AudioEngine_DeviceFormat);
    if (mix.v.vt == VT_BLOB && mix.v.blob.pBlobData && mix.v.blob.cbSize >= sizeof(WAVEFORMATEX)) {
        WAVEFORMATEX fmt;
        std::memcpy(&fmt, mix.v.blob.pBlobData, sizeof(fmt));
        d.rate = fmt.nSamplesPerSec;
        d.channels = fmt.nChannels;
    }
    return d;
}
ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> result;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&result)), "Enum");
    return result;
}
ComPtr<IMMDevice> resolve(const Id& id) {
    ComPtr<IMMDevice> device;
    auto e = enumerator();
    check(e->GetDevice(id.c_str(), &device), "GetDevice");
    DWORD state = 0;
    check(device->GetState(&state), "DeviceState");
    if (!(state & DEVICE_STATE_ACTIVE)) {
        throw Failure{"DeviceState", AUDCLNT_E_DEVICE_INVALIDATED};
    }
    ComPtr<IMMEndpoint> endpoint;
    check(device.As(&endpoint), "Endpoint");
    EDataFlow flow = eAll;
    check(endpoint->GetDataFlow(&flow), "DataFlow");
    if (flow != eRender) {
        throw Failure{"DataFlow", AUDCLNT_E_WRONG_ENDPOINT_TYPE};
    }
    return device;
}
ComPtr<IAudioClient> activate(IMMDevice* dev) {
    ComPtr<IAudioClient> client;
    check(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                        reinterpret_cast<void**>(client.GetAddressOf())),
          "Activate");
    return client;
}
std::unique_ptr<WAVEFORMATEX, FreeCom> mixFormat(IAudioClient* client) {
    WAVEFORMATEX* raw = nullptr;
    check(client->GetMixFormat(&raw), "GetMixFormat");
    if (!raw) {
        throw Failure{"GetMixFormat", E_POINTER};
    }
    return std::unique_ptr<WAVEFORMATEX, FreeCom>(raw);
}
unsigned currentPeriod(IAudioClient* client, const Format& format) {
    ComPtr<IAudioClient3> c3;
    if (SUCCEEDED(client->QueryInterface(IID_PPV_ARGS(&c3)))) {
        WAVEFORMATEX* raw = nullptr;
        UINT32 actual = 0;
        const auto hr = c3->GetCurrentSharedModeEnginePeriod(&raw, &actual);
        CoTaskMemFree(raw);
        if (SUCCEEDED(hr) && actual && actual <= format.rate) {
            return actual;
        }
    }
    REFERENCE_TIME hns = 0;
    check(client->GetDevicePeriod(&hns, nullptr), "GetDevicePeriod");
    return static_cast<unsigned>(
        std::clamp<REFERENCE_TIME>((hns * format.rate + 5'000'000) / 10'000'000, 1, format.rate));
}

bool tryLowPeriod(IAudioClient* client, WAVEFORMATEX* mix) {
    ComPtr<IAudioClient3> c3;
    if (FAILED(client->QueryInterface(IID_PPV_ARGS(&c3)))) {
        return false;
    }
    UINT32 normal = 0, step = 0, lo = 0, hi = 0;
    if (FAILED(c3->GetSharedModeEnginePeriod(mix, &normal, &step, &lo, &hi))) {
        return false;
    }
    const auto wanted = choosePeriod(mix->nSamplesPerSec, normal, step, lo, hi);
    if (!wanted) {
        return false;
    }
    return SUCCEEDED(c3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, wanted, mix, nullptr));
}
struct Started {
    IAudioClient* client;
    explicit Started(IAudioClient* p) : client(p) { check(client->Start(), "Start"); }
    ~Started() { client->Stop(); }
    Started(const Started&) = delete;
};
unsigned streamSize(IAudioClient* stream, const Format& fmt) {
    UINT32 size = 0;
    check(stream->GetBufferSize(&size), "GetBufferSize");
    if (!size || size > fmt.rate * 2) {
        throw Failure{"BufferSize", E_INVALIDARG};
    }
    return size;
}
} // namespace

unsigned choosePeriod(unsigned rate, unsigned normal, unsigned step, unsigned lo, unsigned hi) noexcept {
    if (!step || !lo || !rate || normal < lo || hi < lo || normal > hi) {
        return 0;
    }
    const auto first = (uint64_t(lo) + step - 1) / step;
    const auto last = normal / step;
    if (first > last) {
        return 0;
    }
    // Closest supported period to 5 ms, respecting the minimum and granularity.
    const auto units = (uint64_t(rate) + uint64_t(100) * step) / (uint64_t(200) * step);
    return unsigned(std::clamp<uint64_t>(units, first, last) * step);
}

Format parseFormat(const WAVEFORMATEX* wf) {
    if (!wf) {
        throw Failure{"Format", E_POINTER};
    }
    Format f{wf->nSamplesPerSec, wf->nChannels, Format::defaultMask(wf->nChannels), Sample::Float,
             wf->wBitsPerSample};
    WORD tag = wf->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        auto ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
        if (ext->dwChannelMask) {
            f.mask = ext->dwChannelMask;
        }
        if (ext->Samples.wValidBitsPerSample) {
            f.validBits = ext->Samples.wValidBitsPerSample;
        }
        if (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) {
            tag = WAVE_FORMAT_IEEE_FLOAT;
        } else if (ext->SubFormat == KSDATAFORMAT_SUBTYPE_PCM) {
            tag = WAVE_FORMAT_PCM;
        }
    }
    if (tag == WAVE_FORMAT_PCM && wf->wBitsPerSample == 16) {
        f.sample = Sample::Pcm16;
    } else if (tag == WAVE_FORMAT_PCM && wf->wBitsPerSample == 24) {
        f.sample = Sample::Pcm24;
    } else if (tag == WAVE_FORMAT_PCM && wf->wBitsPerSample == 32) {
        f.sample = Sample::Pcm32;
    } else if (tag != WAVE_FORMAT_IEEE_FLOAT || wf->wBitsPerSample != 32) {
        throw Failure{"Format", AUDCLNT_E_UNSUPPORTED_FORMAT};
    }
    if (!f.valid() || wf->nBlockAlign != f.bytes() * f.channels) {
        throw Failure{"Layout", AUDCLNT_E_UNSUPPORTED_FORMAT};
    }
    return f;
}
Directory::Directory(std::shared_ptr<Notification> events) : enumerator_(enumerator()) {
    listener_ = Microsoft::WRL::Make<Notifications>(std::move(events));
    registered_ = listener_ && SUCCEEDED(enumerator_->RegisterEndpointNotificationCallback(listener_.Get()));
}
Directory::~Directory() {
    if (registered_) {
        enumerator_->UnregisterEndpointNotificationCallback(listener_.Get());
    }
}
std::vector<Device> Directory::list() {
    std::vector<Device> result;
    ComPtr<IMMDevice> def;
    enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &def);
    const auto defId = deviceId(def.Get());
    ComPtr<IMMDeviceCollection> endpoints;
    check(enumerator_->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &endpoints), "List");
    UINT n = 0;
    check(endpoints->GetCount(&n), "Count");
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(endpoints->Item(i, &dev))) {
            continue;
        }
        auto d = readDevice(dev.Get(), defId);
        if (!d.id.empty()) {
            result.push_back(std::move(d));
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const Device& a, const Device& b) {
        if (a.name != b.name) {
            return a.name < b.name;
        }
        return a.id < b.id;
    });
    return result;
}

Worker::Worker(Id endpoint, Event& wake) : id(std::move(endpoint)), wake_(wake) {
    line_.phase = Phase::Starting;
    line_.stats = stats_;
}
Worker::~Worker() {
    stop();
    if (thread_.joinable()) {
        thread_.join();
    }
}
void Worker::startCapture() {
    thread_ = std::thread(&Worker::run, this, true, SourceInfo{}, LatencyMode::Automatic);
}
void Worker::startOutput(SourceInfo s, LatencyMode mode, int volume, CommitMeter* meter) {
    if (!s.format.valid() || !s.period || s.period > s.format.rate) {
        throw Failure{"SourceFormat", AUDCLNT_E_UNSUPPORTED_FORMAT};
    }
    commitMeter_ = meter;
    setVolume(volume);
    queue_ = std::make_shared<FrameQueue>(std::max(s.format.rate / 5, 16 * s.period), s.format.channels);
    thread_ = std::thread(&Worker::run, this, false, s, mode);
}
void Worker::setFeeds(Feeds feeds) {
    {
        std::lock_guard lock(mutex_);
        pending_.swap(feeds);
        newFeeds_ = true;
    }
    changed_.send();
}
void Worker::applyFeeds() {
    // Consumed only on a routing change. The controller destroys the previous
    // vector on its next update, outside the capture callback.
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        changed_.send();
        return;
    }
    if (newFeeds_) {
        active_.swap(pending_);
    }
    newFeeds_ = false;
}
Line Worker::status() const {
    std::lock_guard lock(mutex_);
    return line_;
}
void Worker::ready(Format fmt, unsigned period, unsigned buffer, bool low) {
    std::lock_guard lock(mutex_);
    line_.format = fmt;
    line_.period = period;
    line_.buffer = buffer;
    line_.lowPeriod = low;
    line_.phase = Phase::Live;
    wake_.send();
}
void Worker::run(bool capture, SourceInfo info, LatencyMode mode) noexcept {
    Failure problem;
    try {
        Apartment apartment;
        if (!cancelled()) {
            if (capture) {
                captureLoop();
            } else {
                outputLoop(info, mode);
            }
        }
    } catch (const Failure& failure) {
        problem = failure;
    } catch (const std::bad_alloc&) {
        problem = {"Memory", E_OUTOFMEMORY};
    } catch (const std::invalid_argument&) {
        problem = {"Layout", AUDCLNT_E_UNSUPPORTED_FORMAT};
    } catch (const std::exception&) {
        problem = {"Resampler", E_FAIL};
    } catch (...) {
        problem = {"Worker", E_FAIL};
    }
    {
        std::lock_guard lock(mutex_);
        line_.phase = problem ? Phase::Failed : Phase::Idle;
        line_.failure = std::move(problem);
    }
    exited_.store(true, std::memory_order_release);
    wake_.send();
}

void Worker::captureLoop() {
    auto device = resolve(id);
    auto client = activate(device.Get());
    auto mix = mixFormat(client.Get());
    const Format fmt = parseFormat(mix.get());
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                             AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, mix.get(),
                             nullptr),
          "Loopback");
    check(client->SetEventHandle(audio_.get()), "SetEvent");
    const auto capacity = streamSize(client.Get(), fmt);
    const unsigned period = currentPeriod(client.Get(), fmt);
    ComPtr<IAudioCaptureClient> capture;
    check(client->GetService(IID_PPV_ARGS(&capture)), "CaptureService");
    std::vector<float> scratch(size_t(capacity) * fmt.channels);
    if (cancelled()) {
        return;
    }
    Realtime priority;
    stats_->mmcss = priority.task != nullptr;
    Started session(client.Get());
    ready(fmt, period, capacity, false);
    HANDLE wait[] = {cancel_.get(), changed_.get(), audio_.get()};
    for (;;) {
        const auto which = WaitForMultipleObjects(3, wait, FALSE, 2000);
        if (which == WAIT_OBJECT_0) {
            return;
        }
        if (which == WAIT_OBJECT_0 + 1) {
            applyFeeds();
            continue;
        }
        if (which != WAIT_OBJECT_0 + 2 && which != WAIT_TIMEOUT) {
            lastError("CaptureWait");
        }
        // Loopback produces no events on many idle devices. A timeout only
        // probes GetNextPacketSize for invalidation, it isn't itself a failure.
        for (;;) {
            UINT32 size = 0;
            check(capture->GetNextPacketSize(&size), "NextPacket");
            if (!size || cancelled()) {
                break;
            }
            BYTE* data = nullptr;
            UINT32 n = 0;
            DWORD flags = 0;
            UINT64 pos = 0, qpc = 0;
            const HRESULT hr = capture->GetBuffer(&data, &n, &flags, &pos, &qpc);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) {
                break;
            }
            check(hr, "CaptureRead");
            const Tick now = monotonicNow();
            if (n > capacity) {
                capture->ReleaseBuffer(n);
                throw Failure{"CaptureSize", AUDCLNT_E_BUFFER_SIZE_ERROR};
            }
            const size_t samples = size_t(n) * fmt.channels;
            if (!data || flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                std::fill_n(scratch.data(), samples, 0.f);
            } else {
                decode(fmt, data, scratch.data(), n);
            }
            check(capture->ReleaseBuffer(n), "CaptureRelease");
            if (!n) {
                break;
            }
            // Many drivers tag the first packet as discontinuous by design.
            const bool broken =
                stats_->packets.load() != 0 && (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
            if (broken) {
                ++stats_->interruptions;
            }
            if (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) {
                ++stats_->badTimestamps;
            }
            const float level = peak(scratch.data(), samples);
            stats_->peak.store(std::max(level, stats_->peak.load(std::memory_order_relaxed) * .88f),
                               std::memory_order_relaxed);
            stats_->lastPacket = now;
            if (level > 0.00001f) {
                stats_->lastSignal = now;
            }
            ++stats_->packets;
            stats_->frames += n;
            for (auto& queue : active_) {
                if (broken) {
                    queue->discontinuity();
                }
                queue->push(scratch.data(), n, now);
            }
            if (WaitForSingleObject(changed_.get(), 0) == WAIT_OBJECT_0) {
                applyFeeds();
            }
        }
    }
}

void Worker::outputLoop(SourceInfo source, LatencyMode mode) {
    auto device = resolve(id);
    auto client = activate(device.Get());
    auto mix = mixFormat(client.Get());
    auto fmt = parseFormat(mix.get());
    const bool low = mode == LatencyMode::Automatic && tryLowPeriod(client.Get(), mix.get());
    if (!low) {
        // Do not re-initialize an IAudioClient after a rejected period.
        if (mode == LatencyMode::Automatic) {
            client.Reset();
            client = activate(device.Get());
            mix = mixFormat(client.Get());
            fmt = parseFormat(mix.get());
        }
        check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, mix.get(),
                                 nullptr),
              "RenderInit");
    }
    check(client->SetEventHandle(audio_.get()), "SetEvent");
    const auto capacity = streamSize(client.Get(), fmt);
    const auto period = std::min(capacity, currentPeriod(client.Get(), fmt));
    const auto depth = std::min(capacity, mode == LatencyMode::Stable ? 2 * period : period + fmt.rate / 500);
    ComPtr<IAudioRenderClient> render;
    check(client->GetService(IID_PPV_ARGS(&render)), "RenderService");
    Pipeline pipe(*queue_, source.format, fmt, source.period, period, depth, mode);
    std::vector<float> samples(size_t(depth) * fmt.channels);
    if (cancelled()) {
        return;
    }
    BYTE* ptr = nullptr;
    check(render->GetBuffer(depth, &ptr), "Prime");
    check(render->ReleaseBuffer(depth, AUDCLNT_BUFFERFLAGS_SILENT), "PrimeRelease");
    Realtime priority;
    stats_->mmcss = priority.task != nullptr;
    Started session(client.Get());
    ready(fmt, period, capacity, low);
    HANDLE wait[] = {cancel_.get(), audio_.get()};
    for (;;) {
        DWORD which = WaitForMultipleObjects(2, wait, FALSE, 2500);
        if (which == WAIT_OBJECT_0) {
            return;
        }
        if (which == WAIT_TIMEOUT) {
            throw Failure{"RenderTimeout", HRESULT_FROM_WIN32(ERROR_TIMEOUT)};
        }
        if (which != WAIT_OBJECT_0 + 1) {
            lastError("RenderWait");
        }
        UINT32 padding = 0;
        check(client->GetCurrentPadding(&padding), "Padding");
        if (padding >= depth) {
            continue;
        }
        const auto count = depth - padding;
        const float gain = gain_.load(std::memory_order_relaxed);
        const auto produced = pipe.render(samples.data(), count, gain, monotonicNow());
        if (cancelled()) {
            return;
        }
        check(render->GetBuffer(count, &ptr), "RenderWrite");
        const bool silent =
            !produced || (gain == 0 && peak(samples.data(), size_t(produced) * fmt.channels) == 0);
        if (!silent) {
            encode(fmt, samples.data(), ptr, count);
        }
        check(render->ReleaseBuffer(count, silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0), "RenderRelease");
        const auto& m = pipe.metrics();
        const Tick tick = monotonicNow();
        if (commitMeter_) {
            commitMeter_->submit(tick, peak(samples.data(), size_t(produced) * fmt.channels));
        }
        if (produced) {
            stats_->lastSubmit = tick;
            ++stats_->packets;
            if (m.firstInputStamp) {
                stats_->queueAge = tick - m.firstInputStamp;
            }
        }
        stats_->frames = m.rendered;
        stats_->dropped = m.trimmed + queue_->dropped();
        stats_->underflows = m.underflows;
        stats_->interruptions = m.interruptions;
        stats_->padding = padding;
        stats_->fill = m.bufferedFrames;
        stats_->reserve = m.prefillFrames;
        stats_->ppm = m.correctionPpm;
        stats_->converting = m.converting;
    }
}
} // namespace ar::win
