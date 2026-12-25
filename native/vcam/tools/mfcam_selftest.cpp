// Selftest in-proc untuk idcam_mfcam.dll. Memuat DLL, membuat sumber media lewat class factory (tanpa Frame Server), lalu memeriksa kontrak
// Media Foundation yang tidak dapat diuji dengan g++: aktivasi, negosiasi tipe media, aliran peristiwa, sampel dengan cap waktu/durasi yang benar,
// Start/Stop berulang, isi frame dari memori bersama, Shutdown, dan tidak adanya objek yang bocor (DllCanUnloadNow).
// Hasilnya HANYA berarti sesuatu bila dijalankan di Windows 11; kode keluar bukan nol bila ada pemeriksaan yang gagal.
#include "mfcam_selftest.h"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "../src/mf_format.h"
#include "../src/mf_ids.h"
#include "../src/protocol.h"

using Microsoft::WRL::ComPtr;
using namespace idcam;
using namespace idcam::mf;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const wchar_t* what, HRESULT hr = S_OK)
{
    g_checks++;
    if (ok) return;
    g_failures++;
    if (FAILED(hr)) std::wprintf(L"  GAGAL: %ls (hr=0x%08lX)\n", what, static_cast<unsigned long>(hr));
    else std::wprintf(L"  GAGAL: %ls\n", what);
}

#define CHECK(cond) Check((cond), L## #cond)
#define CHECK_HR(expr)                         \
    do {                                       \
        const HRESULT hr_ = (expr);            \
        Check(SUCCEEDED(hr_), L## #expr, hr_); \
    } while (0)

using DllGetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
using DllCanUnloadNowFn = HRESULT(STDAPICALLTYPE*)();

/// Mengambil peristiwa berikutnya; menunggu sampai <paramref name="timeoutMs"/>. S_OK bila ada.
HRESULT NextEvent(IMFMediaEventGenerator* generator, DWORD timeoutMs, ComPtr<IMFMediaEvent>* event)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;)
    {
        const HRESULT hr = generator->GetEvent(MF_EVENT_FLAG_NO_WAIT, event->ReleaseAndGetAddressOf());
        if (hr != MF_E_NO_EVENTS_AVAILABLE) return hr;
        if (GetTickCount64() >= deadline) return MF_E_NO_EVENTS_AVAILABLE;
        Sleep(1);
    }
}

MediaEventType TypeOf(IMFMediaEvent* ev)
{
    MediaEventType t = MEUnknown;
    ev->GetType(&t);
    return t;
}

/// Menunggu peristiwa bertipe tertentu (peristiwa lain yang datang lebih dulu dibuang). False bila habis waktu.
bool WaitFor(IMFMediaEventGenerator* generator, MediaEventType type, DWORD timeoutMs, ComPtr<IMFMediaEvent>* out)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;)
    {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        ComPtr<IMFMediaEvent> ev;
        if (FAILED(NextEvent(generator, static_cast<DWORD>(deadline - now), &ev))) return false;
        if (TypeOf(ev.Get()) == type)
        {
            *out = ev;
            return true;
        }
    }
}


class TestRequestToken final : public IUnknown
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (!IsEqualIID(riid, IID_IUnknown)) return E_NOINTERFACE;
        *ppv = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG value = --refs_;
        if (value == 0) delete this;
        return value;
    }
private:
    std::atomic<ULONG> refs_{1};
};

struct Collected
{
    std::vector<LONGLONG> times;
    std::vector<LONGLONG> durations;
    std::vector<UINT32> discontinuities;
    std::vector<DWORD> lengths;
    std::vector<BYTE> firstCenterY;   // Y di tengah frame (khusus NV12), satu per sampel
    bool sourceStartedFirst = false;
    bool streamStartedFirst = false;
    bool newStreamEvent = false;
    bool updatedStreamEvent = false;
    bool firstTokenRoundTrip = false;
};

/// Memulai sumber, membaca <paramref name="want"/> sampel, mencatat sifat tiap sampel. <paramref name="tick"/> dipanggil tiap putaran polling.
bool StartAndCollect(IMFMediaSource* source, IMFPresentationDescriptor* pd, const Mode& mode, int want, Collected* out, ComPtr<IMFMediaStream>* streamOut, const std::function<void()>& tick, IUnknown* firstToken = nullptr)
{
    PROPVARIANT empty;
    PropVariantInit(&empty);
    HRESULT hr = source->Start(pd, &GUID_NULL, &empty);
    Check(SUCCEEDED(hr), L"IMFMediaSource::Start", hr);
    if (FAILED(hr)) return false;

    // Peristiwa sumber mengikuti kontrak Frame Server: MESourceStarted lalu MENewStream/MEUpdatedStream.
    ComPtr<IMFMediaStream> stream;
    bool started = false;
    bool firstSourceEvent = true;
    const ULONGLONG deadline = GetTickCount64() + 3000;
    while ((!started || stream == nullptr) && GetTickCount64() < deadline)
    {
        ComPtr<IMFMediaEvent> ev;
        if (FAILED(NextEvent(source, 100, &ev))) continue;
        const MediaEventType t = TypeOf(ev.Get());
        if (firstSourceEvent)
        {
            out->sourceStartedFirst = (t == MESourceStarted);
            firstSourceEvent = false;
        }
        if (t == MESourceStarted) started = true;
        else if (t == MENewStream || t == MEUpdatedStream)
        {
            (t == MENewStream ? out->newStreamEvent : out->updatedStreamEvent) = true;
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(ev->GetValue(&value)) && value.vt == VT_UNKNOWN && value.punkVal != nullptr) value.punkVal->QueryInterface(IID_PPV_ARGS(&stream));
            PropVariantClear(&value);
        }
    }
    Check(started, L"MESourceStarted diterima");
    Check(out->sourceStartedFirst, L"MESourceStarted adalah event sumber pertama");
    Check(stream != nullptr, L"stream diterima lewat MENewStream/MEUpdatedStream");
    if (!started || stream == nullptr) return false;

    // Media Foundation adalah pull model: minta sampel pertama, lalu minta satu lagi setelah setiap sampel diterima.
    // Peristiwa stream: MEStreamStarted harus pertama, lalu MEMediaSample.
    hr = stream->RequestSample(firstToken);
    Check(SUCCEEDED(hr), L"RequestSample pertama", hr);
    if (FAILED(hr)) return false;
    bool first = true;
    const size_t expectedBytes = FrameBytes(mode.pixel, mode.width, mode.height);
    const ULONGLONG sampleDeadline = GetTickCount64() + 4000 + static_cast<ULONGLONG>(want) * 1000 / static_cast<ULONGLONG>(mode.fps) * 3;
    while (static_cast<int>(out->times.size()) < want && GetTickCount64() < sampleDeadline)
    {
        if (tick) tick();
        ComPtr<IMFMediaEvent> ev;
        if (FAILED(NextEvent(stream.Get(), 20, &ev))) continue;
        const MediaEventType t = TypeOf(ev.Get());
        if (first)
        {
            out->streamStartedFirst = (t == MEStreamStarted);
            first = false;
        }
        if (t != MEMediaSample) continue;

        PROPVARIANT value;
        PropVariantInit(&value);
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(ev->GetValue(&value)) && value.vt == VT_UNKNOWN && value.punkVal != nullptr) value.punkVal->QueryInterface(IID_PPV_ARGS(&sample));
        PropVariantClear(&value);
        if (sample == nullptr) continue;
        if (out->times.empty() && firstToken != nullptr)
        {
            ComPtr<IUnknown> returnedToken;
            const HRESULT tokenHr = sample->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&returnedToken));
            out->firstTokenRoundTrip = SUCCEEDED(tokenHr) && returnedToken.Get() == firstToken;
            Check(out->firstTokenRoundTrip, L"token RequestSample dikembalikan pada sampel", tokenHr);
        }

        LONGLONG time = 0, duration = 0;
        UINT32 discontinuity = 0;
        sample->GetSampleTime(&time);
        sample->GetSampleDuration(&duration);
        sample->GetUINT32(MFSampleExtension_Discontinuity, &discontinuity);

        ComPtr<IMFMediaBuffer> buffer;
        BYTE* data = nullptr;
        DWORD maxLength = 0, length = 0;
        BYTE centerY = 0;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && SUCCEEDED(buffer->Lock(&data, &maxLength, &length)))
        {
            if (mode.pixel == Pixel::Nv12 && length >= expectedBytes) centerY = data[static_cast<size_t>(mode.height / 2) * mode.width + mode.width / 2];
            buffer->Unlock();
        }
        out->times.push_back(time);
        out->durations.push_back(duration);
        out->discontinuities.push_back(discontinuity);
        out->lengths.push_back(length);
        out->firstCenterY.push_back(centerY);
        if (static_cast<int>(out->times.size()) < want)
        {
            hr = stream->RequestSample(nullptr);
            if (FAILED(hr))
            {
                Check(false, L"RequestSample berikutnya", hr);
                break;
            }
        }
    }
    *streamOut = stream;
    return static_cast<int>(out->times.size()) >= want;
}

void CheckSamples(const Collected& c, const Mode& mode)
{
    const int n = static_cast<int>(c.times.size());
    CHECK(n > 0);
    const LONGLONG frame = FrameDurationHns(mode.fps);
    const DWORD expected = static_cast<DWORD>(FrameBytes(mode.pixel, mode.width, mode.height));
    for (int i = 0; i < n; i++)
    {
        CHECK(c.lengths[i] == expected);
        CHECK(c.durations[i] == frame || c.durations[i] == frame + 1);
        if (i > 0)
        {
            CHECK(c.times[i] > c.times[i - 1]);   // cap waktu naik tegas
            const LONGLONG delta = c.times[i] - c.times[i - 1];
            if (c.discontinuities[i] == 0) CHECK(delta == c.durations[i - 1]);   // tanpa lompatan: sambung tanpa celah dan tumpang tindih
            else CHECK(delta > c.durations[i - 1]);                                // frame yang dilewati ditandai diskontinuitas
        }
    }
    CHECK(c.discontinuities.empty() || c.discontinuities[0] == 1);   // sampel pertama setelah Start ditandai diskontinuitas
}

/// Stop: MESourceStopped di sumber, MEStreamStopped di stream, lalu tidak ada sampel lagi.
void StopAndVerify(IMFMediaSource* source, IMFMediaStream* stream)
{
    const HRESULT hr = source->Stop();
    Check(SUCCEEDED(hr), L"IMFMediaSource::Stop", hr);
    ComPtr<IMFMediaEvent> ev;
    CHECK(WaitFor(source, MESourceStopped, 3000, &ev));
    CHECK(WaitFor(stream, MEStreamStopped, 3000, &ev));

    int stray = 0;
    const ULONGLONG until = GetTickCount64() + 150;
    while (GetTickCount64() < until)
    {
        ComPtr<IMFMediaEvent> extra;
        if (SUCCEEDED(NextEvent(stream, 10, &extra)) && TypeOf(extra.Get()) == MEMediaSample) stray++;
    }
    Check(stray == 0, L"tidak ada sampel setelah MEStreamStopped");
}

HRESULT SetMode(IMFPresentationDescriptor* pd, int modeIndex)
{
    ComPtr<IMFStreamDescriptor> sd;
    BOOL selected = FALSE;
    HRESULT hr = pd->GetStreamDescriptorByIndex(0, &selected, &sd);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaTypeHandler> handler;
    hr = sd->GetMediaTypeHandler(&handler);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaType> type;
    hr = handler->GetMediaTypeByIndex(static_cast<DWORD>(modeIndex), &type);
    if (FAILED(hr)) return hr;
    return handler->SetCurrentMediaType(type.Get());
}

// ---- Penulis memori bersama untuk tes (protokol yang sama dengan SharedFrameWriter C#) ----
class TestWriter
{
public:
    explicit TestWriter(const std::wstring& name)
    {
        map_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, static_cast<DWORD>(kTotalSize >> 32), static_cast<DWORD>(kTotalSize & 0xFFFFFFFFu), name.c_str());
        if (map_ == nullptr) return;
        base_ = static_cast<BYTE*>(MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, 0));
        if (base_ == nullptr) return;
        Store(kOffVersion, kVersion);
        Store(kOffSlotCount, kSlotCount);
        Store(kOffSlotCapacity, kSlotCapacity);
        Store(kOffHeaderSize, kHeaderSize);
        Store(kOffFps, 30);
        Store(kOffHeartbeat, static_cast<uint32_t>(GetTickCount64()));
        Store(kOffMagic, kMagic);
        Store(kOffActive, 1);
    }
    ~TestWriter()
    {
        if (base_ != nullptr) UnmapViewOfFile(base_);
        if (map_ != nullptr) CloseHandle(map_);
    }
    bool Ok() const { return base_ != nullptr; }

    void Heartbeat() { Store(kOffHeartbeat, static_cast<uint32_t>(GetTickCount64())); }
    void SetActive(bool active) { Store(kOffActive, active ? 1u : 0u); }

    void WriteSolid(int w, int h, BYTE r, BYTE g, BYTE b)
    {
        const uint32_t slot = next_++ % kSlotCount;
        const uint32_t desc = kOffDescriptors + slot * kDescriptorSize;
        uint32_t seq = Load(desc + kDescSeq);
        if ((seq & 1u) == 0) ++seq;
        Store(desc + kDescSeq, seq);
        Store(desc + kDescWidth, static_cast<uint32_t>(w));
        Store(desc + kDescHeight, static_cast<uint32_t>(h));
        Store(desc + kDescStride, static_cast<uint32_t>(w) * 4);
        Store(desc + kDescTimestamp, static_cast<uint32_t>(GetTickCount64()));
        BYTE* pixels = base_ + kHeaderSize + static_cast<size_t>(slot) * kSlotCapacity;
        for (size_t i = 0; i < static_cast<size_t>(w) * h; i++)
        {
            pixels[i * 4 + 0] = b;
            pixels[i * 4 + 1] = g;
            pixels[i * 4 + 2] = r;
            pixels[i * 4 + 3] = 255;
        }
        Store(desc + kDescSeq, seq + 1);
        Store(kOffLatestSlot, slot);
        Store(kOffFrameCounter, Load(kOffFrameCounter) + 1);
        Heartbeat();
    }

private:
    void Store(uint32_t off, uint32_t v) { InterlockedExchange(reinterpret_cast<volatile LONG*>(base_ + off), static_cast<LONG>(v)); }
    uint32_t Load(uint32_t off) { return static_cast<uint32_t>(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(base_ + off), 0, 0)); }

    HANDLE map_ = nullptr;
    BYTE* base_ = nullptr;
    uint32_t next_ = 0;
};

}  // namespace

namespace {

/// Semua ComPtr hidup di dalam fungsi ini, sehingga sudah dilepas saat DllCanUnloadNow diperiksa.
void RunChecks(DllGetClassObjectFn getClassObject)
{
        std::wprintf(L"  [1] aktivasi COM\n");
        ComPtr<IClassFactory> factory;
        CHECK_HR(getClassObject(idcam::mf::kClsidMediaSource, IID_PPV_ARGS(&factory)));
        {
            ComPtr<IClassFactory> wrong;
            const GUID other = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
            CHECK(getClassObject(other, IID_PPV_ARGS(&wrong)) == CLASS_E_CLASSNOTAVAILABLE);
        }
        if (factory == nullptr) return;

        ComPtr<IMFMediaSource> source;
        CHECK_HR(factory->CreateInstance(nullptr, IID_PPV_ARGS(&source)));
        if (source == nullptr) return;
        ComPtr<IMFMediaSourceEx> sourceEx;
        ComPtr<IMFGetService> getService;
        ComPtr<IKsControl> ksControl;
        ComPtr<IMFSampleAllocatorControl> allocator;
        CHECK_HR(source.As(&sourceEx));
        CHECK_HR(source.As(&getService));
        CHECK_HR(source.As(&ksControl));
        CHECK_HR(source.As(&allocator));

        {   // via IMFActivate
            ComPtr<IMFActivate> activate;
            CHECK_HR(factory->CreateInstance(nullptr, IID_PPV_ARGS(&activate)));
            if (activate != nullptr)
            {
                ComPtr<IMFMediaSource> activated;
                CHECK_HR(activate->ActivateObject(IID_PPV_ARGS(&activated)));
                CHECK(activated != nullptr);
                // Frame Server contract requires these IMFActivate methods to be E_NOTIMPL.
                CHECK(activate->ShutdownObject() == E_NOTIMPL);
                CHECK(activate->DetachObject() == E_NOTIMPL);
                DWORD activatedCharacteristics = 0;
                CHECK_HR(activated->GetCharacteristics(&activatedCharacteristics));
                CHECK((activatedCharacteristics & MFMEDIASOURCE_IS_LIVE) != 0);
                if (activated != nullptr) CHECK_HR(activated->Shutdown());
            }
        }

        std::wprintf(L"  [2] deskriptor dan negosiasi tipe media\n");
        DWORD characteristics = 0;
        CHECK_HR(source->GetCharacteristics(&characteristics));
        CHECK((characteristics & MFMEDIASOURCE_IS_LIVE) != 0);

        ComPtr<IMFAttributes> sourceAttributes;
        CHECK_HR(sourceEx->GetSourceAttributes(&sourceAttributes));
        ComPtr<IMFPresentationDescriptor> pd;
        CHECK_HR(source->CreatePresentationDescriptor(&pd));
        if (pd == nullptr) return;
        DWORD streams = 0;
        CHECK_HR(pd->GetStreamDescriptorCount(&streams));
        CHECK(streams == 1);

        ComPtr<IMFStreamDescriptor> sd;
        BOOL selected = FALSE;
        CHECK_HR(pd->GetStreamDescriptorByIndex(0, &selected, &sd));
        CHECK(selected == TRUE);
        ComPtr<IMFMediaTypeHandler> handler;
        CHECK_HR(sd->GetMediaTypeHandler(&handler));
        DWORD typeCount = 0;
        CHECK_HR(handler->GetMediaTypeCount(&typeCount));
        CHECK(typeCount == static_cast<DWORD>(kModeCount));
        GUID category = {};
        CHECK_HR(sd->GetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, &category));
        UINT32 shared = 0;
        CHECK_HR(sd->GetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, &shared));
        CHECK(shared == 1);

        for (DWORD i = 0; i < typeCount; i++)
        {
            ComPtr<IMFMediaType> type;
            CHECK_HR(handler->GetMediaTypeByIndex(i, &type));
            if (type == nullptr) continue;
            UINT32 w = 0, h = 0, num = 0, den = 0, size = 0;
            MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &num, &den);
            type->GetUINT32(MF_MT_SAMPLE_SIZE, &size);
            CHECK(w == static_cast<UINT32>(kModes[i].width) && h == static_cast<UINT32>(kModes[i].height));
            CHECK(num == static_cast<UINT32>(kModes[i].fps) && den == 1);
            CHECK(size == FrameBytes(kModes[i].pixel, kModes[i].width, kModes[i].height));
            CHECK(handler->IsMediaTypeSupported(type.Get(), nullptr) == S_OK);
        }
        {   // Kebijakan mode IDCam: hanya kombinasi yang ditawarkan yang diterima.
            CHECK(FindMode(Pixel::Nv12, 1920, 1080, 60, 1) == kDefaultMode);   // default: 1080p60
            CHECK(FindMode(Pixel::Nv12, 1280, 720, 30, 1) >= 0);
            CHECK(FindMode(Pixel::Nv12, 1281, 721, 30, 1) < 0);
            CHECK(FindMode(Pixel::Nv12, 1280, 720, 25, 1) < 0);
            CHECK(FindMode(Pixel::Nv12, 1280, 720, 30, 0) < 0);
        }
        ComPtr<IMFMediaType> current;
        CHECK_HR(handler->GetCurrentMediaType(&current));

        std::wprintf(L"  [3] aliran sampel, cap waktu, durasi (NV12 1920x1080@60 default, tanpa IDCam: layar tunggu)\n");
        CHECK_HR(SetMode(pd.Get(), kDefaultMode));
        ComPtr<IMFMediaStream> stream;
        {
            Collected c;
            ComPtr<IUnknown> requestToken;
            requestToken.Attach(new TestRequestToken());
            const bool ok = StartAndCollect(source.Get(), pd.Get(), kModes[kDefaultMode], 30, &c, &stream, nullptr, requestToken.Get());
            CHECK(ok);
            CHECK(c.firstTokenRoundTrip);
            CHECK(c.streamStartedFirst);
            CHECK(c.newStreamEvent && !c.updatedStreamEvent);
            CheckSamples(c, kModes[kDefaultMode]);
            if (c.times.size() >= 2)
            {
                const LONGLONG span = c.times.back() - c.times.front();
                CHECK(span >= static_cast<LONGLONG>(c.times.size() - 1) * FrameDurationHns(kModes[kDefaultMode].fps));   // tidak lebih cepat dari waktu nyata
                // Pacing 60 FPS nyata: 30 sampel harus selesai < 0,75 s (30 FPS akibat timer 15,6 ms akan memakan ~1 s).
                CHECK(span < 7500000LL);
            }
            if (stream != nullptr)
            {
                ComPtr<IMFMediaStream2> stream2;
                CHECK_HR(stream.As(&stream2));
                if (stream2 != nullptr)
                {
                    CHECK_HR(stream2->SetStreamState(MF_STREAM_STATE_PAUSED));
                    CHECK_HR(stream->RequestSample(nullptr));   // request saat jeda harus tetap diantrikan
                    Sleep(100);
                    ComPtr<IMFMediaEvent> pausedEvent;
                    CHECK(stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &pausedEvent) == MF_E_NO_EVENTS_AVAILABLE);
                    CHECK_HR(stream2->SetStreamState(MF_STREAM_STATE_RUNNING));
                    CHECK(WaitFor(stream.Get(), MEMediaSample, 2000, &pausedEvent));
                }
                StopAndVerify(source.Get(), stream.Get());
            }
        }

        std::wprintf(L"  [4] isi frame dari memori bersama IDCam (NV12 640x480@30)\n");
        {
            const int mode640 = FindMode(Pixel::Nv12, 640, 480, 30, 1);
            CHECK(kModes[mode640].pixel == Pixel::Nv12 && kModes[mode640].width == 640 && kModes[mode640].fps == 30);
            const std::wstring name = L"Local\\IDCam.MfSelfTest." + std::to_wstring(GetCurrentProcessId());
            TestWriter writer(name);
            CHECK(writer.Ok());
            if (writer.Ok())
            {
                SetEnvironmentVariableW(L"IDCAM_VCAM_SHM_NAME", name.c_str());
                CHECK_HR(SetMode(pd.Get(), mode640));
                writer.WriteSolid(640, 480, 255, 0, 0);   // merah: Y NV12 sekitar 82
                Collected c;
                ComPtr<IMFMediaStream> s2;
                const bool ok = StartAndCollect(source.Get(), pd.Get(), kModes[mode640], 20, &c, &s2, [&] { writer.WriteSolid(640, 480, 255, 0, 0); });
                CHECK(ok);
                CheckSamples(c, kModes[mode640]);
                CHECK(c.updatedStreamEvent && !c.newStreamEvent);   // Start kedua: MEUpdatedStream
                int live = 0;
                for (BYTE y : c.firstCenterY)
                    if (y >= 79 && y <= 85) live++;
                CHECK(live >= 10);   // frame IDCam (merah) sampai ke sampel MF
                if (s2 != nullptr) StopAndVerify(source.Get(), s2.Get());

                // Penulis berhenti: kembali ke layar tunggu (bukan merah).
                writer.SetActive(false);
                Collected c2;
                ComPtr<IMFMediaStream> s3;
                StartAndCollect(source.Get(), pd.Get(), kModes[mode640], 20, &c2, &s3, nullptr);
                int stillRed = 0;
                for (size_t i = 5; i < c2.firstCenterY.size(); i++)
                    if (c2.firstCenterY[i] >= 79 && c2.firstCenterY[i] <= 85) stillRed++;
                CHECK(stillRed == 0);
                if (s3 != nullptr) StopAndVerify(source.Get(), s3.Get());
                SetEnvironmentVariableW(L"IDCAM_VCAM_SHM_NAME", nullptr);
            }
        }

        std::wprintf(L"  [5] Start/Stop berulang (20x, ganti mode)\n");
        for (int round = 0; round < 20; round++)
        {
            const int index = (round % 2 == 0) ? FindMode(Pixel::Nv12, 1280, 720, 30, 1) : FindMode(Pixel::Nv12, 640, 480, 60, 1);
            CHECK_HR(SetMode(pd.Get(), index));
            Collected c;
            ComPtr<IMFMediaStream> s;
            const bool ok = StartAndCollect(source.Get(), pd.Get(), kModes[index], 3, &c, &s, nullptr);
            CHECK(ok);
            CheckSamples(c, kModes[index]);
            if (s != nullptr) StopAndVerify(source.Get(), s.Get());
        }
        CHECK(source->Pause() == MF_E_INVALID_STATE_TRANSITION);   // sumber live tidak dapat dijeda

        std::wprintf(L"  [6] Shutdown\n");
        CHECK_HR(source->Shutdown());
        ComPtr<IMFMediaEvent> afterShutdown;
        CHECK(source->GetEvent(MF_EVENT_FLAG_NO_WAIT, &afterShutdown) == MF_E_SHUTDOWN);
        CHECK(source->Start(pd.Get(), &GUID_NULL, nullptr) == MF_E_SHUTDOWN);
        ComPtr<IMFPresentationDescriptor> pd2;
        CHECK(source->CreatePresentationDescriptor(&pd2) == MF_E_SHUTDOWN);
        if (stream != nullptr)
        {
            ComPtr<IMFMediaEvent> ev;
            CHECK(stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &ev) == MF_E_SHUTDOWN);
        }
}

}  // namespace

int RunMfSelfTest(const wchar_t* dllPath)
{
    g_checks = 0;
    g_failures = 0;
    std::wprintf(L"IDCam Media Foundation - selftest (%ls)\n", dllPath);

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr))
    {
        std::wprintf(L"  GAGAL: MFStartup (0x%08lX)\n", static_cast<unsigned long>(hr));
        return 1;
    }

    const HMODULE module = LoadLibraryW(dllPath);
    if (module == nullptr)
    {
        std::wprintf(L"  GAGAL: LoadLibrary %ls (%lu)\n", dllPath, GetLastError());
        MFShutdown();
        return 1;
    }
    const auto getClassObject = reinterpret_cast<DllGetClassObjectFn>(GetProcAddress(module, "DllGetClassObject"));
    const auto canUnload = reinterpret_cast<DllCanUnloadNowFn>(GetProcAddress(module, "DllCanUnloadNow"));
    CHECK(getClassObject != nullptr && canUnload != nullptr);
    if (getClassObject == nullptr || canUnload == nullptr)
    {
        FreeLibrary(module);
        MFShutdown();
        return 1;
    }

    RunChecks(getClassObject);

    // Semua objek sudah dilepas: DLL tidak boleh punya objek hidup tersisa (deteksi kebocoran referensi).
    std::wprintf(L"  [7] tidak ada objek yang bocor\n");
    CHECK(canUnload() == S_OK);
    FreeLibrary(module);
    MFShutdown();

    std::wprintf(L"  %d pemeriksaan, %d gagal\n", g_checks, g_failures);
    return g_failures;
}
