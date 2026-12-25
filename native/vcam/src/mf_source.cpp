// Sumber media Media Foundation untuk IDCam Virtual Camera (dimuat oleh Windows Frame Server lewat MFCreateVirtualCamera).
//
// Kontrak yang dipenuhi (lihat docs/09-media-foundation.md untuk alasan dan batas):
//  - IMFMediaSourceEx + IMFGetService + IKsControl + IMFSampleAllocatorControl pada sumber; IMFMediaStream2 pada stream.
//  - Satu stream capture dengan daftar tipe media (NV12/YUY2/RGB32 x 640x480/1280x720/1920x1080 x 30/60 fps) dan tipe saat ini.
//  - Antrean peristiwa (IMFMediaEventQueue) di sumber dan stream: MENewStream/MEUpdatedStream, MESourceStarted/Stopped, MEStreamStarted/Stopped, MEMediaSample.
//  - Satu thread per stream yang memenuhi RequestSample secara FIFO, dipacu FrameClock (cap waktu naik tegas, durasi tepat), dan di-join pada Stop/Shutdown.
//  - Satu sampel per frame dengan IMFMediaBuffer sendiri (masa pakai buffer mengikuti hitungan referensi, bukan ditimpa penulis berikutnya).
//  - Frame dibaca dari memori bersama IDCam yang sama dengan filter DirectShow. Tanpa frame: layar "menunggu kamera".
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <avrt.h>
#include <wrl/client.h>
#include <cstdio>

#include <atomic>
#include <algorithm>
#include <cstdint>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

#include "mf_feed_win.h"
#include "mf_format.h"
#include "mf_ids.h"
#include "mf_renderer.h"
#include "mf_timing.h"
#include "mf_token_queue.h"
#ifdef IDCAM_RUST_PIXELS
#include "rust_token_queue.h"
#endif
#include "slate.h"

using Microsoft::WRL::ComPtr;

namespace idcam::mf {

namespace {

// PINNAME_VIDEO_CAPTURE (ksmedia.h); dideklarasikan lokal agar tidak bergantung pada urutan tautan.
constexpr GUID kPinNameVideoCapture = {0xfb6c4281, 0x0353, 0x11d1, {0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba}};
constexpr DWORD kStreamId = 0;

void TraceHr(const wchar_t* stage, HRESULT hr)
{
    wchar_t message[320] = {};
    swprintf_s(message, L"[IDCam MF] %ls: HRESULT=0x%08lX\\n", stage, static_cast<unsigned long>(hr));
    OutputDebugStringW(message);
}

void TraceMessage(const wchar_t* message)
{
    OutputDebugStringW(message);
}

const GUID& SubtypeOf(Pixel pixel)
{
    return pixel == Pixel::Nv12 ? MFVideoFormat_NV12 : (pixel == Pixel::Yuy2 ? MFVideoFormat_YUY2 : MFVideoFormat_RGB32);
}

#ifdef IDCAM_RUST_PIXELS
extern "C" HRESULT WINAPI idcam_mf_make_type(size_t index, void** out);
extern "C" int32_t WINAPI idcam_mf_type_index(void* type);
using CreateSourceCallback = HRESULT (WINAPI *)(REFIID, void**);
extern "C" HRESULT WINAPI idcam_mf_create_activate(CreateSourceCallback, REFIID, void**);
#endif

HRESULT MakeMediaType(const Mode& mode, IMFMediaType** out)
{
#ifdef IDCAM_RUST_PIXELS
    const int index = idcam_mf_find_mode(static_cast<uint32_t>(mode.pixel), mode.width, mode.height, mode.fps, 1);
    if (index < 0) return E_INVALIDARG;
    return idcam_mf_make_type(static_cast<size_t>(index), reinterpret_cast<void**>(out));
#else
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;

    const UINT32 bytes = static_cast<UINT32>(FrameBytes(mode.pixel, mode.width, mode.height));
    const bool yuv = mode.pixel != Pixel::Rgb32;

    hr = t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = t->SetGUID(MF_MT_SUBTYPE, SubtypeOf(mode.pixel));
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(mode.width), static_cast<UINT32>(mode.height));
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(mode.fps), 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE_RANGE_MIN, static_cast<UINT32>(mode.fps), 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE_RANGE_MAX, static_cast<UINT32>(mode.fps), 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_SAMPLE_SIZE, bytes);
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(Stride(mode.pixel, mode.width)));   // positif = atas ke bawah
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(
        std::min<uint64_t>(UINT32_MAX, static_cast<uint64_t>(bytes) * 8 * static_cast<uint64_t>(mode.fps))));
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, yuv ? MFNominalRange_16_235 : MFNominalRange_0_255);
    if (SUCCEEDED(hr) && yuv)
    {
        hr = t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);   // sama dengan konversi di mf_convert.cpp
        if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_SMPTE170M);
    }
    if (FAILED(hr)) return hr;

    *out = t.Detach();
    return S_OK;
#endif
}

/// Mengurai tipe media menjadi indeks mode. -1 bila bukan salah satu yang ditawarkan.
int ModeIndexOf(IMFMediaType* type)
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_mf_type_index(type);
#else
    if (type == nullptr) return -1;
    GUID major = {}, subtype = {};
    if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) || !IsEqualGUID(major, MFMediaType_Video)) return -1;
    if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype))) return -1;

    Pixel pixel;
    if (IsEqualGUID(subtype, MFVideoFormat_NV12)) pixel = Pixel::Nv12;
    else if (IsEqualGUID(subtype, MFVideoFormat_YUY2)) pixel = Pixel::Yuy2;
    else if (IsEqualGUID(subtype, MFVideoFormat_RGB32)) pixel = Pixel::Rgb32;
    else return -1;

    UINT32 w = 0, h = 0, num = 0, den = 0;
    if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h))) return -1;
    if (FAILED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den))) return -1;
    return FindMode(pixel, static_cast<int>(w), static_cast<int>(h), num, den);
#endif
}

HRESULT ModeOfDescriptor(IMFStreamDescriptor* sd, int* index)
{
    ComPtr<IMFMediaTypeHandler> handler;
    HRESULT hr = sd->GetMediaTypeHandler(&handler);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaType> current;
    hr = handler->GetCurrentMediaType(&current);
    if (FAILED(hr)) return hr;
    const int i = ModeIndexOf(current.Get());
    if (i < 0) return MF_E_INVALIDMEDIATYPE;
    *index = i;
    return S_OK;
}

PROPVARIANT TimeVariant(int64_t hns)
{
    PROPVARIANT pv;
    PropVariantInit(&pv);
    pv.vt = VT_I8;
    pv.hVal.QuadPart = hns;
    return pv;
}

HRESULT KsNotFound(ULONG* bytesReturned)
{
    if (bytesReturned != nullptr) *bytesReturned = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);   // tidak ada properti kamera (fokus, zoom, dll) yang didukung
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------

class MfSource;

class MfStream final : public IMFMediaStream2
{
public:
    MfStream(IMFMediaSource* source, IMFStreamDescriptor* descriptor, IMFMediaEventQueue* events)
        : source_(source), descriptor_(descriptor), events_(events), renderer_(feed_, [](int w, int h, std::vector<uint8_t>& out) { BuildNoSignalSlate(w, h, out); })
    {
        wake_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);   // manual-reset: membangunkan thread pengirim dari penantian jatuh tempo
        AddObject();
    }

    bool IsReady() const { return wake_ != nullptr; }

    ~MfStream()
    {
        Shutdown();
        if (wake_ != nullptr) CloseHandle(wake_);
        ReleaseObject();
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFMediaEventGenerator) || IsEqualIID(riid, IID_IMFMediaStream) || IsEqualIID(riid, IID_IMFMediaStream2))
            *ppv = static_cast<IMFMediaStream2*>(this);
        else
        {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    // IMFMediaEventGenerator: diteruskan ke antrean milik stream.
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** ev) override { return events_->GetEvent(flags, ev); }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* state) override { return events_->BeginGetEvent(cb, state); }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** ev) override { return events_->EndGetEvent(result, ev); }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID ext, HRESULT status, const PROPVARIANT* value) override
    {
        return events_->QueueEventParamVar(type, ext, status, value);
    }

    // IMFMediaStream
    STDMETHODIMP GetMediaSource(IMFMediaSource** source) override
    {
        if (source == nullptr) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_ || source_ == nullptr) return MF_E_SHUTDOWN;
        return source_.CopyTo(source);
    }
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** sd) override
    {
        if (sd == nullptr) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        return descriptor_.CopyTo(sd);
    }
    STDMETHODIMP RequestSample(IUnknown* token) override
    {
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (!running_) return MF_E_MEDIA_SOURCE_WRONGSTATE;
        // Media Foundation memakai pull model: setiap sampel harus memenuhi satu RequestSample.
        // Token yang diterima tidak pernah dibuang diam-diam; request saat PAUSED tetap diantrikan sampai RUNNING.
        // Antrean dibatasi (kMaxPendingTokens): klien yang meminta jauh lebih cepat daripada kecepatan frame ditolak secara eksplisit
        // (backpressure terlihat) alih-alih membiarkan antrean dan keterlambatan tumbuh tanpa batas.
        try
        {
            if (!tokens_.Push(ComPtr<IUnknown>(token)))   // ComPtr menambah referensi; token boleh null
            {
                if ((tokens_.Overflow() & (tokens_.Overflow() - 1)) == 0)   // log pada 1, 2, 4, 8, ... agar tidak membanjiri
                {
                    wchar_t msg[160] = {};
                    swprintf_s(msg, L"[IDCam MF] RequestSample ditolak: antrean token penuh (%zu). Total ditolak=%llu\n", tokens_.Capacity(), static_cast<unsigned long long>(tokens_.Overflow()));
                    OutputDebugStringW(msg);
                }
                return MF_E_NOTACCEPTING;
            }
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        ++acceptedRequests_;
        if (acceptedRequests_ <= 8 || (acceptedRequests_ % 120) == 0)
        {
            wchar_t message[192] = {};
            swprintf_s(message, L"[IDCam MF] RequestSample diterima: total=%llu, antrean=%zu\\n",
                       static_cast<unsigned long long>(acceptedRequests_), tokens_.Size());
            OutputDebugStringW(message);
        }
        cv_.notify_one();
        return S_OK;
    }

    // IMFMediaStream2
    STDMETHODIMP SetStreamState(MF_STREAM_STATE state) override
    {
        switch (state)
        {
        case MF_STREAM_STATE_RUNNING:
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
            paused_ = false;
            cv_.notify_all();
            return S_OK;
        }
        case MF_STREAM_STATE_PAUSED:
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
            if (!running_) return MF_E_INVALID_STATE_TRANSITION;
            paused_ = true;
            cv_.notify_all();
            Wake();
            return S_OK;
        }
        case MF_STREAM_STATE_STOPPED:
            return Stop();
        default:
            return E_INVALIDARG;
        }
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* state) override
    {
        if (state == nullptr) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        *state = !running_ ? MF_STREAM_STATE_STOPPED : (paused_ ? MF_STREAM_STATE_PAUSED : MF_STREAM_STATE_RUNNING);
        return S_OK;
    }

    /// Memulai (atau memulai ulang dengan mode baru). Mengembalikan waktu mulai (100 ns) lewat <paramref name="startedAt"/>.
    HRESULT Start(const Mode& mode, int64_t* startedAt)
    {
        std::lock_guard<std::mutex> control(control_);
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
        }
        StopThreadLocked();

        TraceMessage(L"[IDCam MF] MfStream::Start masuk\\n");
        const int64_t start = MFGetSystemTime();
        {
            std::lock_guard<std::mutex> lock(m_);
            tokens_.Clear();
            running_ = true;
            paused_ = false;
        }

        // Source::Start mengantrekan MESourceStarted, MENewStream/MEUpdatedStream, lalu MEStreamStarted
        // sesuai urutan kontrak Frame Server sebelum klien dapat meminta sampel.
        HRESULT hr = S_OK;
        try
        {
            thread_ = std::thread([this, mode, start] { Run(mode, start); });
        }
        catch (...)
        {
            hr = E_OUTOFMEMORY;
        }
        if (FAILED(hr))
        {
            TraceHr(L"MfStream::Start membuat worker gagal", hr);
            std::lock_guard<std::mutex> lock(m_);
            running_ = false;
            return hr;
        }
        TraceMessage(L"[IDCam MF] MfStream::Start worker aktif\\n");
        if (startedAt != nullptr) *startedAt = start;
        return S_OK;
    }

    HRESULT Stop()
    {
        std::lock_guard<std::mutex> control(control_);
        bool wasRunning;
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
            wasRunning = running_;
        }
        StopThreadLocked();
        if (wasRunning) events_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
        return S_OK;
    }

    void Shutdown()
    {
        std::lock_guard<std::mutex> control(control_);
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return;
            shutdown_ = true;
        }
        StopThreadLocked();
        events_->Shutdown();
        std::lock_guard<std::mutex> lock(m_);
        tokens_.Clear();
        source_.Reset();   // memutus siklus sumber <-> stream
    }

private:
    /// Menghentikan thread pengirim dan menunggunya selesai. Pemanggil memegang control_ (bukan m_, karena thread mengambil m_).
    void StopThreadLocked()
    {
        {
            std::lock_guard<std::mutex> lock(m_);
            running_ = false;
        }
        cv_.notify_all();
        Wake();
        if (thread_.joinable()) thread_.join();
        std::lock_guard<std::mutex> lock(m_);
        tokens_.Clear();
    }

    void Wake()
    {
        if (wake_ != nullptr) SetEvent(wake_);
    }

    /// Menunggu sampai <paramref name="dueHns"/> (waktu MFGetSystemTime). Mengembalikan false bila dibangunkan oleh Stop/Pause/Shutdown.
    /// Mengapa bukan cv_.wait_for: pada Windows wait_for dibulatkan ke granularitas timer sistem (~15,6 ms secara default), sehingga periode 16,67 ms
    /// menjadi ~31 ms (30 FPS) kecuali ada yang menaikkan resolusi timer global. Waitable timer resolusi tinggi (Windows 10 1803+) tidak mengubah
    /// pengaturan sistem; bila tidak tersedia dipakai timer biasa lalu spin singkat berbatas untuk sisa waktu.
    bool WaitUntil(HANDLE timer, bool highRes, int64_t dueHns)
    {
        const int64_t margin = highRes ? 3000 : 25000;   // 0,3 ms / 2,5 ms sebelum jatuh tempo dipakai spin
        for (;;)
        {
            const int64_t remaining = dueHns - MFGetSystemTime();
            if (remaining <= 0) return true;
            if (remaining > margin)
            {
                LARGE_INTEGER due;
                due.QuadPart = -(remaining - margin);   // relatif, satuan 100 ns
                if (timer == nullptr || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                {
                    if (WaitForSingleObject(wake_, 1) == WAIT_OBJECT_0) return false;
                    continue;
                }
                HANDLE handles[2] = {wake_, timer};
                const DWORD r = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                if (r == WAIT_OBJECT_0) return false;
                continue;
            }
            // Spin berbatas (<= margin): periksa sinyal bangun tanpa menahan kunci.
            if (WaitForSingleObject(wake_, 0) == WAIT_OBJECT_0) return false;
            YieldProcessor();
        }
    }

    void Run(Mode mode, int64_t start)
    {
        TraceMessage(L"[IDCam MF] Worker Run dimulai\\n");
        FrameClock clock;
        clock.Reset(start, mode.fps);
        bool first = true;

        // Timer resolusi tinggi milik thread ini (tidak mengubah resolusi timer global). Hak yang dibutuhkan hanya SYNCHRONIZE|TIMER_MODIFY_STATE.
        bool highRes = true;
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, SYNCHRONIZE | TIMER_MODIFY_STATE);
        if (timer == nullptr)
        {
            highRes = false;
            timer = CreateWaitableTimerExW(nullptr, nullptr, 0, SYNCHRONIZE | TIMER_MODIFY_STATE);
        }

        // MMCSS hanya untuk thread pengirim ini; kegagalan (mis. kebijakan proses Frame Server) tidak fatal.
        DWORD mmcssTask = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Capture", &mmcssTask);

        uint64_t delivered = 0;
        int64_t statStart = MFGetSystemTime();
        uint64_t statUnique = 0;
        uint64_t jitterSumHns = 0;
        uint64_t jitterSamples = 0;
        uint64_t jitterMaxHns = 0;

        for (;;)
        {
            ComPtr<IUnknown> token;
            {
                std::unique_lock<std::mutex> lock(m_);
                cv_.wait(lock, [this] { return !running_ || shutdown_ || (!paused_ && !tokens_.Empty()); });
                if (!running_ || shutdown_) break;
                ResetEvent(wake_);   // di bawah kunci: sinyal Stop/Pause setelah titik ini tidak akan hilang
            }

            // Jangan membuat sampel tanpa permintaan. Saat jeda, request tetap berada di antrean.
            const int64_t due = clock.DueTime();
            if (due > MFGetSystemTime())
            {
                if (!WaitUntil(timer, highRes, due))
                {
                    std::lock_guard<std::mutex> lock(m_);
                    if (!running_ || shutdown_) break;
                    continue;   // dijeda: kembali menunggu RUNNING
                }
            }

            {
                std::lock_guard<std::mutex> lock(m_);
                if (!running_ || shutdown_) break;
                if (paused_ || !tokens_.Pop(token)) continue;
            }

            const int64_t deliveredAt = MFGetSystemTime();
            const uint64_t jitter = deliveredAt > due ? static_cast<uint64_t>(deliveredAt - due) : 0;
            jitterSumHns += jitter;
            jitterSamples++;
            if (jitter > jitterMaxHns) jitterMaxHns = jitter;
            const auto tick = clock.Take(deliveredAt);
            const HRESULT hr = Deliver(mode, tick, first, token.Get());
            first = false;
            if (FAILED(hr))
            {
                TraceHr(L"Deliver gagal", hr);
                // Kesalahan asinkron harus dikirim melalui MEError; jangan terus memompa sampel rusak.
                const HRESULT eventHr = events_->QueueEventParamVar(MEError, GUID_NULL, hr, nullptr);
                if (FAILED(eventHr)) TraceHr(L"QueueEvent MEError gagal", eventHr);
                std::lock_guard<std::mutex> state(m_);
                running_ = false;
                tokens_.Clear();
                cv_.notify_all();
                break;
            }

            delivered++;
            const int64_t now = MFGetSystemTime();
            if (now - statStart >= 50000000LL)   // setiap 5 detik: satu baris diagnostik untuk DebugView/log
            {
                const auto& st = renderer_.GetStats();
                size_t highWater = 0;
                uint64_t overflow = 0;
                {
                    std::lock_guard<std::mutex> lock(m_);
                    highWater = tokens_.HighWater();
                    overflow = tokens_.Overflow();
                }
                const double secs = static_cast<double>(now - statStart) / 1e7;
                wchar_t msg[400] = {};
                const double jitterAvgMs = jitterSamples == 0 ? 0.0 : static_cast<double>(jitterSumHns) / static_cast<double>(jitterSamples) / 10000.0;
                const double jitterMaxMs = static_cast<double>(jitterMaxHns) / 10000.0;
                swprintf_s(msg, L"[IDCam MF] %dx%d@%d: terkirim %.1f/s, frame unik %.1f/s, umur=%u ms, basi=%llu, token maks=%zu/8, ditolak=%llu, jam terlewat=%llu, jitter rata/maks=%.3f/%.3f ms\n",
                           mode.width, mode.height, mode.fps, static_cast<double>(delivered) / secs, static_cast<double>(st.uniqueFrames - statUnique) / secs,
                           st.lastAgeMs, static_cast<unsigned long long>(st.staleEvents), highWater, static_cast<unsigned long long>(overflow),
                           static_cast<unsigned long long>(skipped_), jitterAvgMs, jitterMaxMs);
                OutputDebugStringW(msg);
                statStart = now;
                delivered = 0;
                statUnique = st.uniqueFrames;
                jitterSumHns = 0;
                jitterSamples = 0;
                jitterMaxHns = 0;
            }
            skipped_ += tick.dropped;
        }

        if (mmcss != nullptr) AvRevertMmThreadCharacteristics(mmcss);
        if (timer != nullptr) CloseHandle(timer);
    }

    HRESULT Deliver(const Mode& mode, const FrameClock::Tick& tick, bool discontinuity, IUnknown* token)
    {
        const size_t frameBytes = FrameBytes(mode.pixel, mode.width, mode.height);
        if (frameBytes == 0 || frameBytes > MAXDWORD) return E_INVALIDARG;
        const DWORD bytes = static_cast<DWORD>(frameBytes);

        // Buffer per-sample sengaja tidak dipakai ulang: MEMediaSample menyerahkan referensi ke consumer
        // Frame Server yang boleh menahannya setelah Deliver kembali. Pool buatan sendiri tanpa callback
        // pelepasan sample akan menimpa frame yang masih dimiliki consumer. Pooling perlu allocator MF resmi.
        ComPtr<IMFMediaBuffer> buffer;
        HRESULT hr = MFCreateMemoryBuffer(bytes, &buffer);
        if (FAILED(hr)) { TraceHr(L"Deliver/MFCreateMemoryBuffer", hr); return hr; }

        BYTE* data = nullptr;
        DWORD maxLength = 0;
        hr = buffer->Lock(&data, &maxLength, nullptr);
        if (FAILED(hr)) { TraceHr(L"Deliver/IMFMediaBuffer::Lock", hr); return hr; }
        if (data == nullptr || maxLength < bytes)
        {
            const HRESULT unlockHr = buffer->Unlock();
            return FAILED(unlockHr) ? unlockHr : MF_E_BUFFERTOOSMALL;
        }
        HRESULT renderHr = S_OK;
        try
        {
            renderer_.Render(mode, data, static_cast<uint32_t>(GetTickCount64()));
        }
        catch (const std::bad_alloc&)
        {
            renderHr = E_OUTOFMEMORY;
        }
        catch (...)
        {
            renderHr = E_FAIL;
        }
        const HRESULT unlockHr = buffer->Unlock();
        if (FAILED(renderHr)) { TraceHr(L"Deliver/FrameRenderer::Render", renderHr); return renderHr; }
        if (FAILED(unlockHr)) { TraceHr(L"Deliver/IMFMediaBuffer::Unlock", unlockHr); return unlockHr; }
        hr = buffer->SetCurrentLength(bytes);
        if (FAILED(hr)) { TraceHr(L"Deliver/SetCurrentLength", hr); return hr; }

        ComPtr<IMFSample> sample;
        hr = MFCreateSample(&sample);
        if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
        if (SUCCEEDED(hr)) hr = sample->SetSampleTime(tick.time);
        if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(tick.duration);
        if (SUCCEEDED(hr)) hr = sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        if (SUCCEEDED(hr) && (discontinuity || tick.dropped > 0)) hr = sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
        if (SUCCEEDED(hr) && token != nullptr) hr = sample->SetUnknown(MFSampleExtension_Token, token);
        if (FAILED(hr)) { TraceHr(L"Deliver/construct IMFSample", hr); return hr; }

        hr = events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
        if (FAILED(hr)) TraceHr(L"Deliver/QueueEvent MEMediaSample", hr);
        return hr;
    }

    std::atomic<ULONG> refs_{1};
    std::mutex control_;   // menserialkan Start/Stop/Shutdown; thread pengirim tidak pernah mengambilnya
    std::mutex m_;         // melindungi keadaan di bawah
    ComPtr<IMFMediaSource> source_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<IMFMediaEventQueue> events_;
    MappingFeed feed_;
    FrameRenderer renderer_;   // hanya dipakai thread pengirim
#ifdef IDCAM_RUST_PIXELS
    RustTokenQueue tokens_;
#else
    TokenQueue<ComPtr<IUnknown>> tokens_;
#endif
    HANDLE wake_ = nullptr;
    uint64_t skipped_ = 0;   // hanya dipakai thread pengirim
    uint64_t acceptedRequests_ = 0; // dilindungi m_
    std::condition_variable cv_;
    std::thread thread_;
    bool running_ = false;
    bool paused_ = false;
    bool shutdown_ = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------

class MfSource final : public IMFMediaSourceEx, public IMFGetService, public IKsControl, public IMFSampleAllocatorControl
{
public:
    MfSource() { AddObject(); }

    ~MfSource()
    {
        Shutdown();
        ReleaseObject();
    }

    HRESULT Init()
    {
        HRESULT hr = MFCreateEventQueue(&events_);
        if (FAILED(hr)) return hr;

        hr = MFCreateAttributes(&attributes_, 4);
        if (SUCCEEDED(hr)) hr = attributes_->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, kFriendlyName);
        if (SUCCEEDED(hr)) hr = attributes_->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (FAILED(hr)) return hr;

        ComPtr<IMFMediaType> types[kModeCount];
        IMFMediaType* raw[kModeCount] = {};
        for (int i = 0; i < kModeCount; i++)
        {
            hr = MakeMediaType(kModes[i], &types[i]);
            if (FAILED(hr)) return hr;
            raw[i] = types[i].Get();
        }

        hr = MFCreateStreamDescriptor(kStreamId, kModeCount, raw, &descriptor_);
        if (FAILED(hr)) return hr;

        ComPtr<IMFMediaTypeHandler> handler;
        hr = descriptor_->GetMediaTypeHandler(&handler);
        if (SUCCEEDED(hr)) hr = handler->SetCurrentMediaType(raw[kDefaultMode]);
        if (SUCCEEDED(hr)) hr = descriptor_->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, kPinNameVideoCapture);
        if (SUCCEEDED(hr)) hr = descriptor_->SetUINT32(MF_DEVICESTREAM_STREAM_ID, kStreamId);
        if (SUCCEEDED(hr)) hr = descriptor_->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
        if (SUCCEEDED(hr)) hr = descriptor_->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
        if (FAILED(hr)) return hr;

        ComPtr<IMFMediaEventQueue> streamEvents;
        hr = MFCreateEventQueue(&streamEvents);
        if (FAILED(hr)) return hr;

        auto* stream = new (std::nothrow) MfStream(static_cast<IMFMediaSourceEx*>(this), descriptor_.Get(), streamEvents.Get());
        if (stream == nullptr) return E_OUTOFMEMORY;
        if (!stream->IsReady())
        {
            stream->Release();
            return HRESULT_FROM_WIN32(GetLastError() == ERROR_SUCCESS ? ERROR_NOT_ENOUGH_MEMORY : GetLastError());
        }
        stream_.Attach(stream);   // refcount awal 1 dipindahkan ke ComPtr
        return S_OK;
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFMediaEventGenerator) || IsEqualIID(riid, IID_IMFMediaSource) || IsEqualIID(riid, IID_IMFMediaSourceEx))
            *ppv = static_cast<IMFMediaSourceEx*>(this);
        else if (IsEqualIID(riid, IID_IMFGetService))
            *ppv = static_cast<IMFGetService*>(this);
        else if (IsEqualIID(riid, __uuidof(IKsControl)))
            *ppv = static_cast<IKsControl*>(this);
        else if (IsEqualIID(riid, IID_IMFSampleAllocatorControl))
            *ppv = static_cast<IMFSampleAllocatorControl*>(this);
        else
        {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    // IMFMediaEventGenerator
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** ev) override
    {
        ComPtr<IMFMediaEventQueue> queue;
        HRESULT hr = CopyQueue(&queue);
        if (FAILED(hr)) return hr;
        return queue->GetEvent(flags, ev);   // tanpa mengunci: GetEvent dapat memblokir
    }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* state) override
    {
        ComPtr<IMFMediaEventQueue> queue;
        HRESULT hr = CopyQueue(&queue);
        return FAILED(hr) ? hr : queue->BeginGetEvent(cb, state);
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** ev) override
    {
        ComPtr<IMFMediaEventQueue> queue;
        HRESULT hr = CopyQueue(&queue);
        return FAILED(hr) ? hr : queue->EndGetEvent(result, ev);
    }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID ext, HRESULT status, const PROPVARIANT* value) override
    {
        ComPtr<IMFMediaEventQueue> queue;
        HRESULT hr = CopyQueue(&queue);
        return FAILED(hr) ? hr : queue->QueueEventParamVar(type, ext, status, value);
    }

    // IMFMediaSource
    STDMETHODIMP GetCharacteristics(DWORD* characteristics) override
    {
        if (characteristics == nullptr) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        *characteristics = MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_DOES_NOT_USE_NETWORK;
        return S_OK;
    }

    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** pd) override
    {
        if (pd == nullptr) return E_POINTER;
        *pd = nullptr;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;

        IMFStreamDescriptor* descriptors[1] = {descriptor_.Get()};
        ComPtr<IMFPresentationDescriptor> result;
        HRESULT hr = MFCreatePresentationDescriptor(1, descriptors, &result);
        if (SUCCEEDED(hr)) hr = result->SelectStream(0);
        if (FAILED(hr)) return hr;
        *pd = result.Detach();
        return S_OK;
    }

    STDMETHODIMP Start(IMFPresentationDescriptor* pd, const GUID* timeFormat, const PROPVARIANT* startPosition) override
    {
        TraceMessage(L"[IDCam MF] IMFMediaSource::Start masuk\\n");
        if (pd == nullptr) return E_POINTER;
        if (timeFormat != nullptr && !IsEqualGUID(*timeFormat, GUID_NULL)) return MF_E_UNSUPPORTED_TIME_FORMAT;
        if (startPosition != nullptr && startPosition->vt != VT_EMPTY && startPosition->vt != VT_I8) return MF_E_UNSUPPORTED_TIME_FORMAT;

        ComPtr<MfStream> stream;
        bool firstStart;
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
            stream = stream_;
            firstStart = !announced_;
        }
        if (stream == nullptr) return MF_E_SHUTDOWN;

        // Cari stream 0 yang dipilih di PD dari klien. Tipe media saat ini dibaca dari deskriptor milik PD itu (klien dapat mengklonnya).
        DWORD count = 0;
        HRESULT hr = pd->GetStreamDescriptorCount(&count);
        if (FAILED(hr)) return hr;
        ComPtr<IMFStreamDescriptor> selected;
        for (DWORD i = 0; i < count && selected == nullptr; i++)
        {
            BOOL isSelected = FALSE;
            ComPtr<IMFStreamDescriptor> sd;
            if (FAILED(pd->GetStreamDescriptorByIndex(i, &isSelected, &sd)) || !isSelected) continue;
            DWORD id = 0;
            if (SUCCEEDED(sd->GetStreamIdentifier(&id)) && id == kStreamId) selected = sd;
        }
        if (selected == nullptr) return MF_E_INVALIDREQUEST;

        int modeIndex = -1;
        hr = ModeOfDescriptor(selected.Get(), &modeIndex);
        if (FAILED(hr)) return hr;

        int64_t startedAt = 0;
        wchar_t modeMessage[160] = {};
        swprintf_s(modeMessage, L"[IDCam MF] Start memilih mode %dx%d@%d\\n",
                   kModes[modeIndex].width, kModes[modeIndex].height, kModes[modeIndex].fps);
        OutputDebugStringW(modeMessage);
        hr = stream->Start(kModes[modeIndex], &startedAt);
        if (FAILED(hr)) { TraceHr(L"IMFMediaSource::Start -> MfStream::Start", hr); return hr; }

        ComPtr<IMFMediaEventQueue> queue;
        hr = CopyQueue(&queue);
        PROPVARIANT pv = TimeVariant(startedAt);
        // Urutan event ini diwajibkan oleh kontrak Frame Server custom media source.
        if (SUCCEEDED(hr)) hr = queue->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &pv);
        if (FAILED(hr)) TraceHr(L"QueueEvent MESourceStarted", hr);
        if (SUCCEEDED(hr))
            hr = queue->QueueEventParamUnk(firstStart ? MENewStream : MEUpdatedStream, GUID_NULL, S_OK, static_cast<IMFMediaStream*>(stream.Get()));
        if (FAILED(hr)) TraceHr(L"QueueEvent MENewStream/MEUpdatedStream", hr);
        if (SUCCEEDED(hr)) hr = stream->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, &pv);
        if (FAILED(hr)) TraceHr(L"QueueEvent MEStreamStarted", hr);
        if (FAILED(hr))
        {
            stream->Stop();
            return hr;
        }
        TraceMessage(L"[IDCam MF] IMFMediaSource::Start selesai S_OK\\n");
        {
            std::lock_guard<std::mutex> lock(m_);
            announced_ = true;
        }
        return S_OK;
    }

    STDMETHODIMP Stop() override
    {
        ComPtr<MfStream> stream;
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
            stream = stream_;
        }
        if (stream == nullptr) return MF_E_SHUTDOWN;
        HRESULT hr = stream->Stop();
        if (FAILED(hr)) return hr;
        ComPtr<IMFMediaEventQueue> queue;
        hr = CopyQueue(&queue);
        if (FAILED(hr)) return hr;
        return queue->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
    }

    STDMETHODIMP Pause() override
    {
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        return MF_E_INVALID_STATE_TRANSITION;   // sumber live: jeda tidak didukung
    }

    STDMETHODIMP Shutdown() override
    {
        ComPtr<MfStream> stream;
        ComPtr<IMFMediaEventQueue> queue;
        {
            std::lock_guard<std::mutex> lock(m_);
            if (shutdown_) return MF_E_SHUTDOWN;
            shutdown_ = true;
            stream = std::move(stream_);
            queue = events_;
        }
        if (stream != nullptr) stream->Shutdown();   // di luar kunci: Shutdown stream menunggu thread-nya
        if (queue != nullptr) queue->Shutdown();
        return S_OK;
    }

    // IMFMediaSourceEx
    STDMETHODIMP GetSourceAttributes(IMFAttributes** attributes) override
    {
        if (attributes == nullptr) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        return attributes_.CopyTo(attributes);
    }
    STDMETHODIMP GetStreamAttributes(DWORD streamId, IMFAttributes** attributes) override
    {
        if (attributes == nullptr) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_) return MF_E_SHUTDOWN;
        if (streamId != kStreamId) return MF_E_INVALIDSTREAMNUMBER;
        return descriptor_->QueryInterface(IID_PPV_ARGS(attributes));   // IMFStreamDescriptor adalah IMFAttributes
    }
    STDMETHODIMP SetD3DManager(IUnknown*) override { return E_NOTIMPL; }   // sumber memakai buffer system-memory

    // IMFGetService
    STDMETHODIMP GetService(REFGUID, REFIID, LPVOID* ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        return MF_E_UNSUPPORTED_SERVICE;
    }

    // IKsControl: tidak ada properti, metode, atau peristiwa KS yang dipublikasikan.
    STDMETHODIMP KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override { return KsNotFound(bytesReturned); }
    STDMETHODIMP KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override { return KsNotFound(bytesReturned); }
    STDMETHODIMP KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG* bytesReturned) override { return KsNotFound(bytesReturned); }

    // IMFSampleAllocatorControl: stream mengalokasikan bufernya sendiri.
    STDMETHODIMP SetDefaultAllocator(DWORD, IUnknown*) override { return S_OK; }
    STDMETHODIMP GetAllocatorUsage(DWORD outputStreamId, DWORD* inputStreamId, MFSampleAllocatorUsage* usage) override
    {
        if (inputStreamId == nullptr || usage == nullptr) return E_POINTER;
        if (outputStreamId != kStreamId) return MF_E_INVALIDSTREAMNUMBER;
        *inputStreamId = outputStreamId;
        *usage = MFSampleAllocatorUsage_UsesCustomAllocator;
        return S_OK;
    }

private:
    HRESULT CopyQueue(IMFMediaEventQueue** out)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (shutdown_ || events_ == nullptr) return MF_E_SHUTDOWN;
        return events_.CopyTo(out);
    }

    std::atomic<ULONG> refs_{1};
    std::mutex m_;
    ComPtr<IMFMediaEventQueue> events_;
    ComPtr<IMFAttributes> attributes_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<MfStream> stream_;
    bool announced_ = false;
    bool shutdown_ = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------

/// IMFActivate yang menghasilkan sumber di atas. Atribut disimpan di IMFAttributes bawaan dan diteruskan.
#ifndef IDCAM_RUST_PIXELS
class MfActivate final : public IMFActivate
{
public:
    MfActivate() { AddObject(); }
    ~MfActivate()
    {
        source_.Reset();
        ReleaseObject();
    }

    HRESULT Init() { return MFCreateAttributes(&attributes_, 4); }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAttributes) || IsEqualIID(riid, IID_IMFActivate)) *ppv = static_cast<IMFActivate*>(this);
        else
        {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    // IMFActivate
    STDMETHODIMP ActivateObject(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        std::lock_guard<std::mutex> lock(m_);
        if (source_ == nullptr)
        {
            ComPtr<IUnknown> created;
            HRESULT hr = CreateMediaSource(IID_IUnknown, reinterpret_cast<void**>(created.GetAddressOf()));
            if (FAILED(hr)) return hr;
            ComPtr<IMFMediaSourceEx> mediaSource;
            hr = created.As(&mediaSource);
            if (FAILED(hr)) return hr;
            ComPtr<IMFAttributes> sourceAttributes;
            hr = mediaSource->GetSourceAttributes(&sourceAttributes);
            if (FAILED(hr)) return hr;
            // IMFActivate dan IMFMediaSource memakai objek atribut terpisah; semua atribut aktivasi
            // (mis. symbolic link/kategori yang disediakan Frame Server) harus diteruskan ke sumber.
            hr = attributes_->CopyAllItems(sourceAttributes.Get());
            if (FAILED(hr)) return hr;
            source_ = created;
        }
        return source_.CopyTo(riid, ppv);
    }
    // Frame Server contract: IMFActivate::ShutdownObject and DetachObject must return E_NOTIMPL.
    // Lifetime and shutdown of the activated IMFMediaSource are owned by the caller.
    STDMETHODIMP ShutdownObject() override { return E_NOTIMPL; }
    STDMETHODIMP DetachObject() override { return E_NOTIMPL; }

    // IMFAttributes: diteruskan ke penyimpanan atribut.
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return attributes_->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return attributes_->GetItemType(k, t); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return attributes_->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r) override { return attributes_->Compare(o, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return attributes_->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return attributes_->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { return attributes_->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { return attributes_->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* n) override { return attributes_->GetStringLength(k, n); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR s, UINT32 n, UINT32* len) override { return attributes_->GetString(k, s, n, len); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* s, UINT32* len) override { return attributes_->GetAllocatedString(k, s, len); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* n) override { return attributes_->GetBlobSize(k, n); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 n, UINT32* len) override { return attributes_->GetBlob(k, b, n, len); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* n) override { return attributes_->GetAllocatedBlob(k, b, n); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID r, LPVOID* p) override { return attributes_->GetUnknown(k, r, p); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return attributes_->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return attributes_->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return attributes_->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return attributes_->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return attributes_->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return attributes_->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return attributes_->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return attributes_->SetString(k, v); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 n) override { return attributes_->SetBlob(k, b, n); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* u) override { return attributes_->SetUnknown(k, u); }
    STDMETHODIMP LockStore() override { return attributes_->LockStore(); }
    STDMETHODIMP UnlockStore() override { return attributes_->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* n) override { return attributes_->GetCount(n); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return attributes_->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes* dest) override { return attributes_->CopyAllItems(dest); }

private:
    std::atomic<ULONG> refs_{1};
    std::mutex m_;
    ComPtr<IMFAttributes> attributes_;
    ComPtr<IUnknown> source_;
};
#endif

}  // namespace

HRESULT CreateMediaSource(REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    // Frame Server memanggil MFStartup sendiri; di proses uji, pemanggil yang memanggilnya. Panggilan berulang aman (dihitung referensinya).
    auto* source = new (std::nothrow) MfSource();
    if (source == nullptr) return E_OUTOFMEMORY;
    ComPtr<IMFMediaSourceEx> holder;
    holder.Attach(source);   // refcount awal 1 dimiliki holder
    const HRESULT hr = source->Init();
    if (FAILED(hr)) return hr;
    return holder.CopyTo(riid, ppv);
}

HRESULT CreateActivate(REFIID riid, void** ppv)
{
#ifdef IDCAM_RUST_PIXELS
    // The Rust activation object creates the source only when ActivateObject is called.
    return idcam_mf_create_activate([](REFIID iid, void** out) -> HRESULT { return CreateMediaSource(iid, out); }, riid, ppv);
#else
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    auto* activate = new (std::nothrow) MfActivate();
    if (activate == nullptr) return E_OUTOFMEMORY;
    ComPtr<IMFActivate> holder;
    holder.Attach(activate);
    const HRESULT hr = activate->Init();
    if (FAILED(hr)) return hr;
    return holder.CopyTo(riid, ppv);
#endif
}

}  // namespace idcam::mf
