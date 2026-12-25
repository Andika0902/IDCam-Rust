// Filter sumber DirectShow untuk IDCam Virtual Camera, ditulis langsung di atas antarmuka COM DirectShow (tanpa pustaka BaseClasses).
//
// Alur: aplikasi tujuan (OBS, Discord, peramban) membuat filter ini lewat COM, menghubungkan pin capture ke pin masukannya, lalu menjalankan graph.
// Selama graph berjalan, satu thread khusus mengambil frame terbaru dari memori bersama IDCam setiap 1/fps detik, mengubahnya ke ukuran dan format yang
// dinegosiasikan (YUY2 atau RGB24), dan mengirimkannya lewat IMemInputPin::Receive. Tanpa frame dari IDCam, yang dikirim adalah layar "menunggu kamera".
#include "vcam_filter.h"

#include <windows.h>
#include <cstdio>
#include <dshow.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

#include "frame_ops.h"
#ifdef IDCAM_RUST_PIXELS
#include "rust_pixels.h"
#endif
#include "frame_source.h"
#include "slate.h"
#include "vcam_ids.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace idcam {

namespace {

// GUID dideklarasikan lokal agar tidak bergantung pada urutan tautan strmiids/uuid.
constexpr GUID kGuidNull = {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}};
constexpr GUID kMajorVideo = {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kSubtypeYuy2 = {0x32595559, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kSubtypeRgb24 = {0xe436eb7d, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
constexpr GUID kFormatVideoInfo = {0x05589f80, 0xc356, 0x11ce, {0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a}};
constexpr GUID kPinCategoryCapture = {0xfb6c4281, 0x0353, 0x11d1, {0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba}};
constexpr GUID kPropSetPin = {0x9b00f101, 0x1567, 0x11d1, {0xb3, 0xf1, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5}};
constexpr DWORD kPropPinCategory = 0;   // AMPROPERTY_PIN_CATEGORY
constexpr DWORD kSupportGet = 0x1;      // KSPROPERTY_SUPPORT_GET
constexpr DWORD kFourccYuy2 = 0x32595559;
constexpr const wchar_t* kPinId = L"Capture";

struct FormatEntry
{
    PixelFormat format;
    int width;
    int height;
    int fps;
};

// Urutan = urutan preferensi yang ditawarkan ke aplikasi tujuan: 1920x1080 @ 60 FPS lebih dulu (default).
#ifdef IDCAM_RUST_PIXELS
constexpr int kFormatCount = 48;
const std::array<FormatEntry, kFormatCount> kFormats = [] {
    std::array<FormatEntry, kFormatCount> formats{};
    for (size_t i = 0; i < formats.size(); ++i) {
        IdcamDsMode m{};
        if (!idcam_ds_mode_at(i, &m)) break;
        formats[i] = {m.pixel == 1 ? PixelFormat::Yuy2 : PixelFormat::Rgb24,
            static_cast<int>(m.width), static_cast<int>(m.height), static_cast<int>(m.fps)};
    }
    return formats;
}();
#else
constexpr FormatEntry kFormats[] = {
    {PixelFormat::Yuy2, 1920, 1080, 60}, {PixelFormat::Yuy2, 1920, 1080, 30},
    {PixelFormat::Yuy2, 1280, 720, 60},  {PixelFormat::Yuy2, 1280, 720, 30},
    {PixelFormat::Yuy2, 1440, 1080, 60}, {PixelFormat::Yuy2, 1440, 1080, 30},
    {PixelFormat::Yuy2, 960, 720, 60},   {PixelFormat::Yuy2, 960, 720, 30},
    {PixelFormat::Yuy2, 1080, 1080, 60}, {PixelFormat::Yuy2, 1080, 1080, 30},
    {PixelFormat::Yuy2, 720, 720, 60},   {PixelFormat::Yuy2, 720, 720, 30},
    {PixelFormat::Yuy2, 480, 480, 60},   {PixelFormat::Yuy2, 480, 480, 30},
    {PixelFormat::Yuy2, 640, 480, 60},   {PixelFormat::Yuy2, 640, 480, 30},
    {PixelFormat::Yuy2, 2400, 1080, 60}, {PixelFormat::Yuy2, 2400, 1080, 30},
    {PixelFormat::Yuy2, 2340, 1080, 60}, {PixelFormat::Yuy2, 2340, 1080, 30},
    {PixelFormat::Yuy2, 1600, 720, 60}, {PixelFormat::Yuy2, 1600, 720, 30},
    {PixelFormat::Yuy2, 1560, 720, 60}, {PixelFormat::Yuy2, 1560, 720, 30},
    {PixelFormat::Rgb24, 1920, 1080, 60}, {PixelFormat::Rgb24, 1920, 1080, 30},
    {PixelFormat::Rgb24, 1280, 720, 60},  {PixelFormat::Rgb24, 1280, 720, 30},
    {PixelFormat::Rgb24, 1440, 1080, 60}, {PixelFormat::Rgb24, 1440, 1080, 30},
    {PixelFormat::Rgb24, 960, 720, 60},   {PixelFormat::Rgb24, 960, 720, 30},
    {PixelFormat::Rgb24, 1080, 1080, 60}, {PixelFormat::Rgb24, 1080, 1080, 30},
    {PixelFormat::Rgb24, 720, 720, 60},   {PixelFormat::Rgb24, 720, 720, 30},
    {PixelFormat::Rgb24, 480, 480, 60},   {PixelFormat::Rgb24, 480, 480, 30},
    {PixelFormat::Rgb24, 640, 480, 60},   {PixelFormat::Rgb24, 640, 480, 30},
    {PixelFormat::Rgb24, 2400, 1080, 60}, {PixelFormat::Rgb24, 2400, 1080, 30},
    {PixelFormat::Rgb24, 2340, 1080, 60}, {PixelFormat::Rgb24, 2340, 1080, 30},
    {PixelFormat::Rgb24, 1600, 720, 60}, {PixelFormat::Rgb24, 1600, 720, 30},
    {PixelFormat::Rgb24, 1560, 720, 60}, {PixelFormat::Rgb24, 1560, 720, 30},
};
constexpr int kFormatCount = static_cast<int>(sizeof(kFormats) / sizeof(kFormats[0]));
#endif

LONG SampleSize(const FormatEntry& e) { return static_cast<LONG>(ImageSize(e.format, e.width, e.height)); }

/// Membuat AM_MEDIA_TYPE (CoTaskMemAlloc) untuk satu entri; pemanggil membebaskannya dengan FreeMediaTypeDeep.
AM_MEDIA_TYPE* NewMediaType(const FormatEntry& e)
{
    auto* mt = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (mt == nullptr) return nullptr;
    ZeroMemory(mt, sizeof(*mt));
    auto* vih = static_cast<VIDEOINFOHEADER*>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
    if (vih == nullptr)
    {
        CoTaskMemFree(mt);
        return nullptr;
    }
    ZeroMemory(vih, sizeof(*vih));

    const LONG size = SampleSize(e);
    vih->rcSource = RECT{0, 0, e.width, e.height};
    vih->rcTarget = RECT{0, 0, e.width, e.height};
    vih->dwBitRate = static_cast<DWORD>(std::min<uint64_t>(UINT32_MAX, static_cast<uint64_t>(size) * 8 * static_cast<uint64_t>(e.fps)));
    vih->AvgTimePerFrame = 10000000LL / e.fps;
    BITMAPINFOHEADER& bi = vih->bmiHeader;
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = e.width;
    bi.biHeight = e.height;   // YUY2: atas ke bawah; RGB24: bawah ke atas (keduanya dengan nilai positif)
    bi.biPlanes = 1;
    bi.biBitCount = e.format == PixelFormat::Yuy2 ? 16 : 24;
    bi.biCompression = e.format == PixelFormat::Yuy2 ? kFourccYuy2 : BI_RGB;
    bi.biSizeImage = static_cast<DWORD>(size);

    mt->majortype = kMajorVideo;
    mt->subtype = e.format == PixelFormat::Yuy2 ? kSubtypeYuy2 : kSubtypeRgb24;
    mt->bFixedSizeSamples = TRUE;
    mt->bTemporalCompression = FALSE;
    mt->lSampleSize = static_cast<ULONG>(size);
    mt->formattype = kFormatVideoInfo;
    mt->pUnk = nullptr;
    mt->cbFormat = sizeof(VIDEOINFOHEADER);
    mt->pbFormat = reinterpret_cast<BYTE*>(vih);
    return mt;
}

void FreeMediaTypeDeep(AM_MEDIA_TYPE* mt)
{
    if (mt == nullptr) return;
    if (mt->pbFormat != nullptr) CoTaskMemFree(mt->pbFormat);
    if (mt->pUnk != nullptr) mt->pUnk->Release();
    CoTaskMemFree(mt);
}

/// Mencari entri tabel yang cocok dengan tipe media yang diajukan lawan koneksi. -1 bila tidak didukung.
int FindFormat(const AM_MEDIA_TYPE* mt)
{
    if (mt == nullptr || mt->pbFormat == nullptr) return -1;
    if (!IsEqualGUID(mt->majortype, kMajorVideo) || !IsEqualGUID(mt->formattype, kFormatVideoInfo)) return -1;
    if (mt->cbFormat < sizeof(VIDEOINFOHEADER)) return -1;

    PixelFormat format;
    if (IsEqualGUID(mt->subtype, kSubtypeYuy2)) format = PixelFormat::Yuy2;
    else if (IsEqualGUID(mt->subtype, kSubtypeRgb24)) format = PixelFormat::Rgb24;
    else return -1;

    const auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(mt->pbFormat);
    const LONG width = vih->bmiHeader.biWidth;
    const LONG height = vih->bmiHeader.biHeight;
    if (height <= 0) return -1;   // tinggi negatif (atas-ke-bawah) tidak ditawarkan; menerimanya akan membalik gambar

    const REFERENCE_TIME interval = vih->AvgTimePerFrame;
#ifdef IDCAM_RUST_PIXELS
    if (width <= 0) return -1;
    return idcam_ds_find_mode(format == PixelFormat::Yuy2 ? 1u : 3u,
        static_cast<uint32_t>(width), static_cast<uint32_t>(height), interval);
#else
    for (int i = 0; i < kFormatCount; i++)
    {
        const FormatEntry& e = kFormats[i];
        if (e.format != format || e.width != width || e.height != height) continue;
        if (interval == 0)
        {
            if (e.fps == 60) return i;   // interval tidak ditentukan: ambil frame rate tertinggi
            continue;
        }
        const REFERENCE_TIME mine = 10000000LL / e.fps;
        const REFERENCE_TIME delta = interval > mine ? interval - mine : mine - interval;
        if (delta <= 3000) return i;
    }
    return -1;
#endif
}

class CsLock
{
public:
    explicit CsLock(CRITICAL_SECTION* cs) : cs_(cs) { EnterCriticalSection(cs_); }
    ~CsLock() { LeaveCriticalSection(cs_); }
    CsLock(const CsLock&) = delete;
    CsLock& operator=(const CsLock&) = delete;

private:
    CRITICAL_SECTION* cs_;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------

/// Menghasilkan isi frame keluaran: frame IDCam bila ada penulis hidup, kalau tidak layar tunggu. Hasil terakhir disimpan agar frame yang tidak berubah
/// tidak dikonversi ulang.
class FrameRenderer
{
public:
    uint64_t UniqueFrames() const { return uniqueFrames_; }
    uint64_t UpdatedReads() const { return updatedReads_; }
    uint64_t UnchangedReads() const { return unchangedReads_; }
    uint64_t TornReads() const { return tornReads_; }
    uint64_t EmptyReads() const { return emptyReads_; }
    uint32_t FrameCounter() const { return source_.IsOpen() ? source_.Reader().LatestFrameCounter() : 0; }
    uint32_t FrameAgeMs() const
    {
        uint32_t age = 0;
        if (source_.IsOpen()) source_.Reader().LatestFrameAgeMs(static_cast<uint32_t>(GetTickCount64()), age);
        return age;
    }
    const wchar_t* MappingScope() const { return source_.MappingScope(); }
    bool HasLiveFrame() const { return haveFrame_; }

    void Render(const FormatEntry& e, uint8_t* out)
    {
        const uint32_t now = static_cast<uint32_t>(GetTickCount64());

        if (!triedOpen_ || static_cast<uint32_t>(now - lastOpenTry_) >= 500)
        {
            triedOpen_ = true;
            lastOpenTry_ = now;
            source_.TryOpen();
        }

        bool changed = false;
        const bool alive = source_.IsOpen() && source_.Reader().WriterAlive(now);
        if (source_.IsOpen() && !alive)
        {
            // Penulis berhenti atau mati: lepaskan pemetaan agar penulis berikutnya dibaca dari awal.
            source_.Close();
            lastOpenTry_ = now;
        }

        if (alive)
        {
            const FrameReader::Result read = source_.Reader().Read(raw_, rawWidth_, rawHeight_);
            switch (read)
            {
            case FrameReader::Result::Updated:
                haveFrame_ = true;
                changed = true;
                uniqueFrames_++;
                updatedReads_++;
                break;
            case FrameReader::Result::Unchanged: unchangedReads_++; break;
            case FrameReader::Result::Torn: tornReads_++; break;
            case FrameReader::Result::NoFrame: emptyReads_++; break;
            }
            // Kesegaran: detak hanya membuktikan penulis hidup. Frame yang umurnya melewati batas tidak ditampilkan terus; frame baru langsung dipakai.
            if (haveFrame_ && source_.Reader().LatestFrameStale(now))
            {
                haveFrame_ = false;
                changed = true;
            }
        }
        else if (haveFrame_)
        {
            haveFrame_ = false;
            changed = true;
        }

        const bool formatChanged = !cacheValid_ || e.width != cacheWidth_ || e.height != cacheHeight_ || e.format != cacheFormat_;
        if (changed || formatChanged)
        {
            canvas_.resize(static_cast<size_t>(e.width) * e.height * 4);
            if (haveFrame_)
            {
                ScaleToCanvas(raw_.data(), rawWidth_, rawHeight_, canvas_.data(), e.width, e.height, scratch_);
            }
            else
            {
                if (slateWidth_ != e.width || slateHeight_ != e.height)
                {
                    BuildNoSignalSlate(e.width, e.height, slate_);
                    slateWidth_ = e.width;
                    slateHeight_ = e.height;
                }
                if (slate_.size() == canvas_.size()) std::memcpy(canvas_.data(), slate_.data(), canvas_.size());
                else FillBgra(canvas_.data(), static_cast<size_t>(e.width) * e.height, 0x22, 0x28, 0x31);
            }
            cache_.resize(ImageSize(e.format, e.width, e.height));
            ConvertBgra(e.format, canvas_.data(), e.width, e.height, cache_.data());
            cacheValid_ = true;
            cacheWidth_ = e.width;
            cacheHeight_ = e.height;
            cacheFormat_ = e.format;
        }
        std::memcpy(out, cache_.data(), cache_.size());
    }

private:
    FrameSource source_;
    uint64_t uniqueFrames_ = 0;
    uint64_t updatedReads_ = 0, unchangedReads_ = 0, tornReads_ = 0, emptyReads_ = 0;
    std::vector<uint8_t> raw_, canvas_, slate_, cache_;
    std::vector<int> scratch_;
    int rawWidth_ = 0, rawHeight_ = 0;
    bool haveFrame_ = false;
    bool triedOpen_ = false;
    uint32_t lastOpenTry_ = 0;
    bool cacheValid_ = false;
    int cacheWidth_ = 0, cacheHeight_ = 0;
    PixelFormat cacheFormat_ = PixelFormat::Yuy2;
    int slateWidth_ = 0, slateHeight_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------

class Pin;

class Filter : public IBaseFilter, public IAMFilterMiscFlags
{
public:
    Filter();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    // IPersist
    STDMETHODIMP GetClassID(CLSID* pClassID) override
    {
        if (pClassID == nullptr) return E_POINTER;
        *pClassID = kClsidVirtualCamera;
        return S_OK;
    }

    // IMediaFilter
    STDMETHODIMP Stop() override;
    STDMETHODIMP Pause() override;
    STDMETHODIMP Run(REFERENCE_TIME tStart) override;
    STDMETHODIMP GetState(DWORD dwMilliSecsTimeout, FILTER_STATE* State) override;
    STDMETHODIMP SetSyncSource(IReferenceClock* pClock) override;
    STDMETHODIMP GetSyncSource(IReferenceClock** pClock) override;

    // IBaseFilter
    STDMETHODIMP EnumPins(IEnumPins** ppEnum) override;
    STDMETHODIMP FindPin(LPCWSTR Id, IPin** ppPin) override;
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* pInfo) override;
    STDMETHODIMP JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) override;
    STDMETHODIMP QueryVendorInfo(LPWSTR* pVendorInfo) override { (void)pVendorInfo; return E_NOTIMPL; }

    // IAMFilterMiscFlags
    STDMETHODIMP_(ULONG) GetMiscFlags() override { return AM_FILTER_MISC_FLAGS_IS_SOURCE; }

    // Dipakai pin.
    CRITICAL_SECTION cs;          // melindungi state, graph, name (boleh dimasuki ulang oleh thread yang sama)
    CRITICAL_SECTION clockCs;     // melindungi clock dan startTime; tidak pernah dipegang saat memanggil keluar
    FILTER_STATE state = State_Stopped;
    IFilterGraph* graph = nullptr;   // tidak di-AddRef (aturan DirectShow)
    wchar_t name[MAX_FILTER_NAME] = {};
    IReferenceClock* clock = nullptr;
    REFERENCE_TIME startTime = 0;
    Pin* pin = nullptr;

private:
    ~Filter();
    LONG refs_ = 1;
};

class Pin : public IPin, public IAMStreamConfig, public IKsPropertySet
{
public:
    explicit Pin(Filter* owner) : owner_(owner) {}
    ~Pin() { Teardown(); }

    // IUnknown: seluruh hitungan referensi milik filter, sehingga menyimpan pin berarti menyimpan filter.
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPin)) *ppv = static_cast<IPin*>(this);
        else if (IsEqualIID(riid, IID_IAMStreamConfig)) *ppv = static_cast<IAMStreamConfig*>(this);
        else if (IsEqualIID(riid, IID_IKsPropertySet)) *ppv = static_cast<IKsPropertySet*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return owner_->AddRef(); }
    STDMETHODIMP_(ULONG) Release() override { return owner_->Release(); }

    // IPin
    STDMETHODIMP Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) override;
    STDMETHODIMP ReceiveConnection(IPin*, const AM_MEDIA_TYPE*) override { return VFW_E_INVALID_DIRECTION; }
    STDMETHODIMP Disconnect() override;
    STDMETHODIMP ConnectedTo(IPin** pPin) override;
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* pmt) override;
    STDMETHODIMP QueryPinInfo(PIN_INFO* pInfo) override;
    STDMETHODIMP QueryDirection(PIN_DIRECTION* pPinDir) override
    {
        if (pPinDir == nullptr) return E_POINTER;
        *pPinDir = PINDIR_OUTPUT;
        return S_OK;
    }
    STDMETHODIMP QueryId(LPWSTR* Id) override;
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* pmt) override { return FindFormat(pmt) >= 0 ? S_OK : S_FALSE; }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** ppEnum) override;
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return E_UNEXPECTED; }
    STDMETHODIMP BeginFlush() override { return E_UNEXPECTED; }
    STDMETHODIMP EndFlush() override { return E_UNEXPECTED; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return E_UNEXPECTED; }

    // IAMStreamConfig
    STDMETHODIMP SetFormat(AM_MEDIA_TYPE* pmt) override;
    STDMETHODIMP GetFormat(AM_MEDIA_TYPE** ppmt) override;
    STDMETHODIMP GetNumberOfCapabilities(int* piCount, int* piSize) override;
    STDMETHODIMP GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt, BYTE* pSCC) override;

    // IKsPropertySet
    STDMETHODIMP Set(REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData, DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                     DWORD* pcbReturned) override;
    STDMETHODIMP QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD* pTypeSupport) override;

    // Dipanggil filter saat Pause (Active) dan Stop (Inactive).
    HRESULT Active();
    HRESULT Inactive();

    IPin* AsPin() { return static_cast<IPin*>(this); }

private:
    HRESULT TryConnect(IPin* receive, int index);
    HRESULT NegotiateAllocator(IPin* receive);
    void ReleaseConnection();
    void Teardown();
    REFERENCE_TIME CurrentStreamTime(int64_t startQpc, int64_t freq);
    DWORD StreamLoop();
    static DWORD WINAPI ThreadEntry(LPVOID self) { return static_cast<Pin*>(self)->StreamLoop(); }

    Filter* owner_;
    IPin* connected_ = nullptr;
    IMemInputPin* memInput_ = nullptr;
    IMemAllocator* allocator_ = nullptr;
    int connectedIndex_ = -1;
    int preferred_ = -1;
    HANDLE thread_ = nullptr;
    HANDLE stop_ = nullptr;
    bool threadHoldsOwnerRef_ = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------

#ifdef IDCAM_RUST_PIXELS
using MakeTypeCallback = void* (WINAPI *)(int);
using FreeTypeCallback = void (WINAPI *)(void*);
extern "C" HRESULT WINAPI idcam_ds_enum_create(void* pin, const int* order, size_t count,
                                                MakeTypeCallback make, FreeTypeCallback freeType, void** out);
void* WINAPI MakeEnumType(int index) { return NewMediaType(kFormats[index]); }
void WINAPI FreeEnumType(void* type) { FreeMediaTypeDeep(static_cast<AM_MEDIA_TYPE*>(type)); }
#else
class PinEnumerator : public IEnumPins
{
public:
    PinEnumerator(Filter* filter, ULONG index) : filter_(filter), index_(index)
    {
        filter_->AddRef();
        AddObject();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumPins))
        {
            *ppv = static_cast<IEnumPins*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    STDMETHODIMP Next(ULONG cPins, IPin** ppPins, ULONG* pcFetched) override
    {
        if (ppPins == nullptr) return E_POINTER;
        if (cPins > 1 && pcFetched == nullptr) return E_INVALIDARG;
        ULONG fetched = 0;
        if (index_ < 1 && cPins >= 1)
        {
            ppPins[0] = filter_->pin->AsPin();
            ppPins[0]->AddRef();
            index_++;
            fetched = 1;
        }
        if (pcFetched != nullptr) *pcFetched = fetched;
        return fetched == cPins ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG cPins) override
    {
        index_ += cPins;
        return index_ <= 1 ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override
    {
        index_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumPins** ppEnum) override
    {
        if (ppEnum == nullptr) return E_POINTER;
        *ppEnum = new (std::nothrow) PinEnumerator(filter_, index_);
        return *ppEnum != nullptr ? S_OK : E_OUTOFMEMORY;
    }

private:
    ~PinEnumerator()
    {
        filter_->Release();
        ReleaseObject();
    }
    Filter* filter_;
    ULONG index_;
    LONG refs_ = 1;
};

class MediaTypeEnumerator : public IEnumMediaTypes
{
public:
    MediaTypeEnumerator(Filter* filter, std::vector<int> order, size_t position) : filter_(filter), order_(std::move(order)), position_(position)
    {
        filter_->AddRef();
        AddObject();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumMediaTypes))
        {
            *ppv = static_cast<IEnumMediaTypes*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    STDMETHODIMP Next(ULONG cMediaTypes, AM_MEDIA_TYPE** ppMediaTypes, ULONG* pcFetched) override
    {
        if (ppMediaTypes == nullptr) return E_POINTER;
        if (cMediaTypes > 1 && pcFetched == nullptr) return E_INVALIDARG;
        ULONG fetched = 0;
        while (fetched < cMediaTypes && position_ < order_.size())
        {
            AM_MEDIA_TYPE* mt = NewMediaType(kFormats[order_[position_]]);
            if (mt == nullptr)
            {
                for (ULONG i = 0; i < fetched; i++) FreeMediaTypeDeep(ppMediaTypes[i]);
                if (pcFetched != nullptr) *pcFetched = 0;
                return E_OUTOFMEMORY;
            }
            ppMediaTypes[fetched++] = mt;
            position_++;
        }
        if (pcFetched != nullptr) *pcFetched = fetched;
        return fetched == cMediaTypes ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG cMediaTypes) override
    {
        position_ += cMediaTypes;
        return position_ <= order_.size() ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override
    {
        position_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumMediaTypes** ppEnum) override
    {
        if (ppEnum == nullptr) return E_POINTER;
        *ppEnum = new (std::nothrow) MediaTypeEnumerator(filter_, order_, position_);
        return *ppEnum != nullptr ? S_OK : E_OUTOFMEMORY;
    }

private:
    ~MediaTypeEnumerator()
    {
        filter_->Release();
        ReleaseObject();
    }
    Filter* filter_;
    std::vector<int> order_;
    size_t position_;
    LONG refs_ = 1;
};
#endif

// ---------------------------------------------------------------------------------------------------------------------------------------------------
// Filter

Filter::Filter()
{
    InitializeCriticalSection(&cs);
    InitializeCriticalSection(&clockCs);
    wcsncpy_s(name, MAX_FILTER_NAME, kFriendlyName, _TRUNCATE);
    pin = new Pin(this);
    AddObject();
}

Filter::~Filter()
{
    if (pin != nullptr)
    {
        pin->Inactive();
        delete pin;
        pin = nullptr;
    }
    if (clock != nullptr)
    {
        clock->Release();
        clock = nullptr;
    }
    DeleteCriticalSection(&clockCs);
    DeleteCriticalSection(&cs);
    ReleaseObject();
}

STDMETHODIMP Filter::QueryInterface(REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPersist) || IsEqualIID(riid, IID_IMediaFilter) || IsEqualIID(riid, IID_IBaseFilter))
        *ppv = static_cast<IBaseFilter*>(this);
    else if (IsEqualIID(riid, IID_IAMFilterMiscFlags))
        *ppv = static_cast<IAMFilterMiscFlags*>(this);
    else
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

STDMETHODIMP Filter::Stop()
{
    // Thread pin dihentikan di luar kunci: thread itu tidak boleh menunggu kunci filter, dan Stop menunggunya selesai.
    const HRESULT hr = pin->Inactive();
    {
        CsLock lock(&cs);
        state = State_Stopped;
    }
    return hr;
}

STDMETHODIMP Filter::Pause()
{
    FILTER_STATE previous;
    {
        CsLock lock(&cs);
        previous = state;
    }
    if (previous == State_Stopped)
    {
        const HRESULT hr = pin->Active();
        if (FAILED(hr)) return hr;
    }
    CsLock lock(&cs);
    state = State_Paused;
    return S_OK;
}

STDMETHODIMP Filter::Run(REFERENCE_TIME tStart)
{
    FILTER_STATE previous;
    {
        CsLock lock(&cs);
        previous = state;
    }
    if (previous == State_Stopped)
    {
        const HRESULT hr = pin->Active();
        if (FAILED(hr)) return hr;
    }
    {
        CsLock lock(&clockCs);
        startTime = tStart;
    }
    CsLock lock(&cs);
    state = State_Running;
    return S_OK;
}

STDMETHODIMP Filter::GetState(DWORD, FILTER_STATE* State)
{
    if (State == nullptr) return E_POINTER;
    CsLock lock(&cs);
    *State = state;
    // Sumber langsung tidak bisa "menyiapkan" frame saat Pause: beri tahu graph agar tidak menunggu preroll.
    return state == State_Paused ? VFW_S_CANT_CUE : S_OK;
}

STDMETHODIMP Filter::SetSyncSource(IReferenceClock* pClock)
{
    CsLock lock(&clockCs);
    if (clock != nullptr) clock->Release();
    clock = pClock;
    if (clock != nullptr) clock->AddRef();
    return S_OK;
}

STDMETHODIMP Filter::GetSyncSource(IReferenceClock** pClock)
{
    if (pClock == nullptr) return E_POINTER;
    CsLock lock(&clockCs);
    *pClock = clock;
    if (clock != nullptr) clock->AddRef();
    return S_OK;
}

STDMETHODIMP Filter::EnumPins(IEnumPins** ppEnum)
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_ds_enum_create(pin->AsPin(), nullptr, 0, nullptr, nullptr, reinterpret_cast<void**>(ppEnum));
#else
    if (ppEnum == nullptr) return E_POINTER;
    *ppEnum = new (std::nothrow) PinEnumerator(this, 0);
    return *ppEnum != nullptr ? S_OK : E_OUTOFMEMORY;
#endif
}

STDMETHODIMP Filter::FindPin(LPCWSTR Id, IPin** ppPin)
{
    if (ppPin == nullptr) return E_POINTER;
    *ppPin = nullptr;
    if (Id == nullptr || wcscmp(Id, kPinId) != 0) return VFW_E_NOT_FOUND;
    *ppPin = pin->AsPin();
    (*ppPin)->AddRef();
    return S_OK;
}

STDMETHODIMP Filter::QueryFilterInfo(FILTER_INFO* pInfo)
{
    if (pInfo == nullptr) return E_POINTER;
    CsLock lock(&cs);
    wcsncpy_s(pInfo->achName, MAX_FILTER_NAME, name, _TRUNCATE);
    pInfo->pGraph = graph;
    if (graph != nullptr) graph->AddRef();
    return S_OK;
}

STDMETHODIMP Filter::JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName)
{
    CsLock lock(&cs);
    graph = pGraph;   // sengaja tidak di-AddRef: graph memegang filter, bukan sebaliknya
    if (pName != nullptr) wcsncpy_s(name, MAX_FILTER_NAME, pName, _TRUNCATE);
    else name[0] = L'\0';
    return S_OK;
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------
// Pin: koneksi

STDMETHODIMP Pin::Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt)
{
    if (pReceivePin == nullptr) return E_POINTER;
    CsLock lock(&owner_->cs);
    if (connected_ != nullptr) return VFW_E_ALREADY_CONNECTED;
    if (owner_->state != State_Stopped) return VFW_E_NOT_STOPPED;

    const bool fullySpecified = pmt != nullptr && !IsEqualGUID(pmt->majortype, kGuidNull) && !IsEqualGUID(pmt->subtype, kGuidNull) &&
                                !IsEqualGUID(pmt->formattype, kGuidNull) && pmt->pbFormat != nullptr;
    if (fullySpecified)
    {
        const int index = FindFormat(pmt);
        if (index < 0) return VFW_E_TYPE_NOT_ACCEPTED;
        return TryConnect(pReceivePin, index);
    }

    // Urutan percobaan: format pilihan aplikasi (SetFormat) dulu, lalu tabel sesuai urutan preferensi. Jenis utama/subtipe yang sudah ditentukan lawan dihormati.
    std::vector<int> order;
    if (preferred_ >= 0) order.push_back(preferred_);
    for (int i = 0; i < kFormatCount; i++)
        if (i != preferred_) order.push_back(i);

    HRESULT last = VFW_E_NO_ACCEPTABLE_TYPES;
    for (int index : order)
    {
        if (pmt != nullptr && !IsEqualGUID(pmt->majortype, kGuidNull) && !IsEqualGUID(pmt->majortype, kMajorVideo)) return VFW_E_TYPE_NOT_ACCEPTED;
        if (pmt != nullptr && !IsEqualGUID(pmt->subtype, kGuidNull))
        {
            const GUID& subtype = kFormats[index].format == PixelFormat::Yuy2 ? kSubtypeYuy2 : kSubtypeRgb24;
            if (!IsEqualGUID(pmt->subtype, subtype)) continue;
        }
        const HRESULT hr = TryConnect(pReceivePin, index);
        if (SUCCEEDED(hr)) return S_OK;
        last = hr;
    }
    return last;
}

HRESULT Pin::TryConnect(IPin* receive, int index)
{
    AM_MEDIA_TYPE* mt = NewMediaType(kFormats[index]);
    if (mt == nullptr) return E_OUTOFMEMORY;

    if (receive->QueryAccept(mt) != S_OK)
    {
        FreeMediaTypeDeep(mt);
        return VFW_E_TYPE_NOT_ACCEPTED;
    }

    connected_ = receive;
    connected_->AddRef();
    connectedIndex_ = index;

    HRESULT hr = receive->ReceiveConnection(AsPin(), mt);
    FreeMediaTypeDeep(mt);
    if (FAILED(hr))
    {
        ReleaseConnection();
        return hr;
    }

    hr = NegotiateAllocator(receive);
    if (FAILED(hr))
    {
        receive->Disconnect();
        ReleaseConnection();
        return hr;
    }
    return S_OK;
}

HRESULT Pin::NegotiateAllocator(IPin* receive)
{
    IMemInputPin* input = nullptr;
    HRESULT hr = receive->QueryInterface(IID_IMemInputPin, reinterpret_cast<void**>(&input));
    if (FAILED(hr)) return hr;

    const LONG imageSize = SampleSize(kFormats[connectedIndex_]);
    ALLOCATOR_PROPERTIES wanted{};
    input->GetAllocatorRequirements(&wanted);   // E_NOTIMPL berarti tidak ada syarat; nilai tetap nol

    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = wanted.cBuffers > 4 ? wanted.cBuffers : 4;
    request.cbBuffer = wanted.cbBuffer > imageSize ? wanted.cbBuffer : imageSize;
    request.cbAlign = wanted.cbAlign > 0 ? wanted.cbAlign : 1;
    request.cbPrefix = wanted.cbPrefix;

    auto configure = [&](IMemAllocator* candidate) -> bool {
        ALLOCATOR_PROPERTIES actual{};
        if (FAILED(candidate->SetProperties(&request, &actual))) return false;
        return actual.cbBuffer >= imageSize && actual.cBuffers >= 1;
    };

    IMemAllocator* allocator = nullptr;
    if (SUCCEEDED(input->GetAllocator(&allocator)) && allocator != nullptr)
    {
        if (!configure(allocator))
        {
            allocator->Release();
            allocator = nullptr;
        }
    }
    else
    {
        allocator = nullptr;
    }

    if (allocator == nullptr)
    {
        hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER, IID_IMemAllocator, reinterpret_cast<void**>(&allocator));
        if (FAILED(hr) || allocator == nullptr)
        {
            input->Release();
            return FAILED(hr) ? hr : E_FAIL;
        }
        if (!configure(allocator))
        {
            allocator->Release();
            input->Release();
            return VFW_E_BUFFER_OVERFLOW;
        }
    }

    hr = input->NotifyAllocator(allocator, FALSE);
    if (FAILED(hr))
    {
        allocator->Release();
        input->Release();
        return hr;
    }

    allocator_ = allocator;
    memInput_ = input;
    return S_OK;
}

void Pin::ReleaseConnection()
{
    if (allocator_ != nullptr) { allocator_->Release(); allocator_ = nullptr; }
    if (memInput_ != nullptr) { memInput_->Release(); memInput_ = nullptr; }
    if (connected_ != nullptr) { connected_->Release(); connected_ = nullptr; }
    connectedIndex_ = -1;
}

void Pin::Teardown()
{
    Inactive();
    ReleaseConnection();
}

STDMETHODIMP Pin::Disconnect()
{
    CsLock lock(&owner_->cs);
    if (thread_ != nullptr) return VFW_E_NOT_STOPPED;
    if (connected_ == nullptr) return S_FALSE;
    ReleaseConnection();
    return S_OK;
}

STDMETHODIMP Pin::ConnectedTo(IPin** pPin)
{
    if (pPin == nullptr) return E_POINTER;
    CsLock lock(&owner_->cs);
    *pPin = connected_;
    if (connected_ == nullptr) return VFW_E_NOT_CONNECTED;
    connected_->AddRef();
    return S_OK;
}

STDMETHODIMP Pin::ConnectionMediaType(AM_MEDIA_TYPE* pmt)
{
    if (pmt == nullptr) return E_POINTER;
    CsLock lock(&owner_->cs);
    ZeroMemory(pmt, sizeof(*pmt));
    if (connected_ == nullptr || connectedIndex_ < 0) return VFW_E_NOT_CONNECTED;
    AM_MEDIA_TYPE* created = NewMediaType(kFormats[connectedIndex_]);
    if (created == nullptr) return E_OUTOFMEMORY;
    *pmt = *created;       // pmt mengambil alih pbFormat
    CoTaskMemFree(created);
    return S_OK;
}

STDMETHODIMP Pin::QueryPinInfo(PIN_INFO* pInfo)
{
    if (pInfo == nullptr) return E_POINTER;
    pInfo->pFilter = static_cast<IBaseFilter*>(owner_);
    pInfo->pFilter->AddRef();
    pInfo->dir = PINDIR_OUTPUT;
    wcsncpy_s(pInfo->achName, MAX_PIN_NAME, kPinId, _TRUNCATE);
    return S_OK;
}

STDMETHODIMP Pin::QueryId(LPWSTR* Id)
{
    if (Id == nullptr) return E_POINTER;
    const size_t bytes = (wcslen(kPinId) + 1) * sizeof(wchar_t);
    *Id = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
    if (*Id == nullptr) return E_OUTOFMEMORY;
    std::memcpy(*Id, kPinId, bytes);
    return S_OK;
}

STDMETHODIMP Pin::EnumMediaTypes(IEnumMediaTypes** ppEnum)
{
    if (ppEnum == nullptr) return E_POINTER;
    std::vector<int> order;
    {
        CsLock lock(&owner_->cs);
        if (preferred_ >= 0) order.push_back(preferred_);
        for (int i = 0; i < kFormatCount; i++)
            if (i != preferred_) order.push_back(i);
    }
#ifdef IDCAM_RUST_PIXELS
    return idcam_ds_enum_create(AsPin(), order.data(), order.size(), MakeEnumType, FreeEnumType, reinterpret_cast<void**>(ppEnum));
#else
    *ppEnum = new (std::nothrow) MediaTypeEnumerator(owner_, std::move(order), 0);
    return *ppEnum != nullptr ? S_OK : E_OUTOFMEMORY;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------
// Pin: IAMStreamConfig dan IKsPropertySet

STDMETHODIMP Pin::SetFormat(AM_MEDIA_TYPE* pmt)
{
    if (pmt == nullptr)
    {
        CsLock lock(&owner_->cs);
        preferred_ = -1;
        return S_OK;
    }
    const int index = FindFormat(pmt);
    if (index < 0) return VFW_E_INVALIDMEDIATYPE;

    IFilterGraph* graph = nullptr;
    bool reconnect = false;
    {
        CsLock lock(&owner_->cs);
        if (connected_ != nullptr)
        {
            if (owner_->state != State_Stopped) return VFW_E_NOT_STOPPED;
            if (connectedIndex_ == index)
            {
                preferred_ = index;
                return S_OK;
            }
            reconnect = true;
            graph = owner_->graph;
            if (graph != nullptr) graph->AddRef();
        }
        preferred_ = index;
    }
    if (!reconnect) return S_OK;
    if (graph == nullptr) return S_OK;   // akan dipakai pada koneksi berikutnya
    const HRESULT hr = graph->Reconnect(AsPin());
    graph->Release();
    return hr;
}

STDMETHODIMP Pin::GetFormat(AM_MEDIA_TYPE** ppmt)
{
    if (ppmt == nullptr) return E_POINTER;
    int index;
    {
        CsLock lock(&owner_->cs);
        index = connectedIndex_ >= 0 ? connectedIndex_ : (preferred_ >= 0 ? preferred_ : 0);
    }
    *ppmt = NewMediaType(kFormats[index]);
    return *ppmt != nullptr ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP Pin::GetNumberOfCapabilities(int* piCount, int* piSize)
{
    if (piCount == nullptr || piSize == nullptr) return E_POINTER;
    *piCount = kFormatCount;
    *piSize = static_cast<int>(sizeof(VIDEO_STREAM_CONFIG_CAPS));
    return S_OK;
}

STDMETHODIMP Pin::GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt, BYTE* pSCC)
{
    if (ppmt == nullptr || pSCC == nullptr) return E_POINTER;
    if (iIndex < 0 || iIndex >= kFormatCount) return S_FALSE;
    const FormatEntry& e = kFormats[iIndex];

    *ppmt = NewMediaType(e);
    if (*ppmt == nullptr) return E_OUTOFMEMORY;

    auto* caps = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS*>(pSCC);
    ZeroMemory(caps, sizeof(*caps));
    caps->guid = kFormatVideoInfo;
    caps->VideoStandard = 0;
    caps->InputSize = SIZE{e.width, e.height};
    caps->MinCroppingSize = SIZE{e.width, e.height};
    caps->MaxCroppingSize = SIZE{e.width, e.height};
    caps->CropGranularityX = e.width;
    caps->CropGranularityY = e.height;
    caps->CropAlignX = 1;
    caps->CropAlignY = 1;
    caps->MinOutputSize = SIZE{e.width, e.height};
    caps->MaxOutputSize = SIZE{e.width, e.height};
    caps->OutputGranularityX = 0;
    caps->OutputGranularityY = 0;
    caps->StretchTapsX = 0;
    caps->StretchTapsY = 0;
    caps->ShrinkTapsX = 0;
    caps->ShrinkTapsY = 0;
    caps->MinFrameInterval = 10000000LL / e.fps;
    caps->MaxFrameInterval = 10000000LL / e.fps;
    const LONG bitsPerSecond = static_cast<LONG>(static_cast<int64_t>(SampleSize(e)) * 8 * e.fps);
    caps->MinBitsPerSecond = bitsPerSecond;
    caps->MaxBitsPerSecond = bitsPerSecond;
    return S_OK;
}

STDMETHODIMP Pin::Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID, DWORD, LPVOID pPropData, DWORD cbPropData, DWORD* pcbReturned)
{
    if (!IsEqualGUID(guidPropSet, kPropSetPin)) return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    if (dwPropID != kPropPinCategory) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (pcbReturned != nullptr) *pcbReturned = sizeof(GUID);
    if (pPropData == nullptr) return S_OK;
    if (cbPropData < sizeof(GUID)) return E_UNEXPECTED;
    std::memcpy(pPropData, &kPinCategoryCapture, sizeof(GUID));
    return S_OK;
}

STDMETHODIMP Pin::QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD* pTypeSupport)
{
    if (!IsEqualGUID(guidPropSet, kPropSetPin)) return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    if (dwPropID != kPropPinCategory) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (pTypeSupport != nullptr) *pTypeSupport = kSupportGet;
    return S_OK;
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------
// Pin: thread pengirim frame

HRESULT Pin::Active()
{
    if (connected_ == nullptr || allocator_ == nullptr || memInput_ == nullptr) return S_OK;   // pin tidak terhubung: tidak ada yang dikirim
    if (thread_ != nullptr) return S_OK;

    HRESULT hr = allocator_->Commit();
    if (FAILED(hr)) return hr;

    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_ == nullptr)
    {
        const HRESULT failure = HRESULT_FROM_WIN32(GetLastError());
        allocator_->Decommit();
        return failure;
    }
    // Thread memakai Pin dan Filter sampai benar-benar selesai. Tahan referensi
    // Filter sampai Inactive berhasil join; jika penghentian gagal, objek tidak
    // boleh dihancurkan sementara thread masih mengaksesnya.
    owner_->AddRef();
    thread_ = CreateThread(nullptr, 0, &Pin::ThreadEntry, this, 0, nullptr);
    if (thread_ == nullptr)
    {
        const HRESULT failure = HRESULT_FROM_WIN32(GetLastError());
        owner_->Release();
        CloseHandle(stop_);
        stop_ = nullptr;
        allocator_->Decommit();
        return failure;
    }
    threadHoldsOwnerRef_ = true;
    return S_OK;
}

HRESULT Pin::Inactive()
{
    if (thread_ == nullptr) return S_OK;

    // Jangan menutup handle atau melepas koneksi jika thread belum selesai.
    // Thread memakai this, allocator_, memInput_, dan connected_ sampai keluar.
    if (!SetEvent(stop_)) return HRESULT_FROM_WIN32(GetLastError());
    const HRESULT decommitResult = allocator_ != nullptr ? allocator_->Decommit() : S_OK;
    const DWORD waitResult = WaitForSingleObject(thread_, INFINITE);
    if (waitResult != WAIT_OBJECT_0)
        return HRESULT_FROM_WIN32(waitResult == WAIT_FAILED ? GetLastError() : ERROR_GEN_FAILURE);

    CloseHandle(thread_);
    CloseHandle(stop_);
    thread_ = nullptr;
    stop_ = nullptr;
    const bool releaseOwner = threadHoldsOwnerRef_;
    threadHoldsOwnerRef_ = false;
    if (releaseOwner) owner_->Release();
    return FAILED(decommitResult) ? decommitResult : S_OK;
}

REFERENCE_TIME Pin::CurrentStreamTime(int64_t startQpc, int64_t freq)
{
    IReferenceClock* clock = nullptr;
    REFERENCE_TIME start = 0;
    {
        CsLock lock(&owner_->clockCs);
        clock = owner_->clock;
        if (clock != nullptr) clock->AddRef();
        start = owner_->startTime;
    }

    REFERENCE_TIME stamp = -1;
    if (clock != nullptr)
    {
        REFERENCE_TIME now = 0;
        if (SUCCEEDED(clock->GetTime(&now))) stamp = now - start;
        clock->Release();
    }
    if (stamp < 0)
    {
        LARGE_INTEGER counter;
        QueryPerformanceCounter(&counter);
        stamp = (counter.QuadPart - startQpc) * 10000000LL / freq;
    }
    return stamp < 0 ? 0 : stamp;
}

DWORD Pin::StreamLoop()
{
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    const FormatEntry format = kFormats[connectedIndex_];   // tidak berubah selama pin aktif
    const LONG imageSize = SampleSize(format);
    const REFERENCE_TIME frameLength = 10000000LL / format.fps;

    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER origin;
    QueryPerformanceCounter(&origin);
    const int64_t qpcInterval = freq.QuadPart / format.fps;
    int64_t next = origin.QuadPart;

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    bool raisedResolution = false;
    if (timer == nullptr)
    {
        timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        timeBeginPeriod(1);
        raisedResolution = true;
    }

    FrameRenderer renderer;
    connected_->NewSegment(0, 0x7FFFFFFFFFFFFFFFLL, 1.0);

    bool first = true;
    uint64_t sent = 0, statUnique = 0;
    uint64_t statUpdated = 0, statUnchanged = 0, statTorn = 0, statEmpty = 0;
    int64_t statQpc = origin.QuadPart;
    while (true)
    {
        // Menunggu sampai waktu frame berikutnya, atau sampai diminta berhenti.
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const int64_t remaining = next - now.QuadPart;
        if (remaining > 0)
        {
            bool stopped = false;
            LARGE_INTEGER due;
            due.QuadPart = -(remaining * 10000000LL / freq.QuadPart);
            if (due.QuadPart == 0) due.QuadPart = -1;
            if (timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            {
                HANDLE handles[2] = {stop_, timer};
                stopped = WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0;
            }
            else
            {
                stopped = WaitForSingleObject(stop_, static_cast<DWORD>(remaining * 1000 / freq.QuadPart)) == WAIT_OBJECT_0;
            }
            if (stopped) break;
        }
        else if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0)
        {
            break;
        }

        IMediaSample* sample = nullptr;
        HRESULT hr = allocator_->GetBuffer(&sample, nullptr, nullptr, 0);
        if (FAILED(hr) || sample == nullptr) break;   // allocator di-Decommit: berhenti

        BYTE* data = nullptr;
        if (FAILED(sample->GetPointer(&data)) || data == nullptr || sample->GetSize() < imageSize)
        {
            sample->Release();
            break;
        }

        renderer.Render(format, data);
        sample->SetActualDataLength(imageSize);

        // IMediaSample::SetTime takes mutable REFERENCE_TIME pointers.
        // Keep these local timestamps mutable for the DirectShow API.
        REFERENCE_TIME start = CurrentStreamTime(origin.QuadPart, freq.QuadPart);
        REFERENCE_TIME end = start + frameLength;
        sample->SetTime(&start, &end);
        sample->SetSyncPoint(TRUE);
        sample->SetPreroll(FALSE);
        sample->SetDiscontinuity(first ? TRUE : FALSE);
        first = false;

        hr = memInput_->Receive(sample);
        sample->Release();
        if (hr != S_OK) break;   // S_FALSE: hilir meminta berhenti; kegagalan: sambungan bermasalah

        sent++;
        QueryPerformanceCounter(&now);
        if (now.QuadPart - statQpc >= freq.QuadPart * 5)
        {
            const double secs = static_cast<double>(now.QuadPart - statQpc) / static_cast<double>(freq.QuadPart);
            wchar_t msg[512] = {};
            swprintf_s(msg, L"[IDCam DS] %dx%d@%d: hilir %.1f/s, frame unik %.1f/s, map=%ls, counter=%lu, umur=%lu ms, Read(updated/unchanged/torn/empty)=%llu/%llu/%llu/%llu, isi=%ls\n", format.width, format.height, format.fps,
                       static_cast<double>(sent) / secs, static_cast<double>(renderer.UniqueFrames() - statUnique) / secs, renderer.MappingScope(), renderer.FrameCounter(), renderer.FrameAgeMs(),
                       static_cast<unsigned long long>(renderer.UpdatedReads() - statUpdated), static_cast<unsigned long long>(renderer.UnchangedReads() - statUnchanged),
                       static_cast<unsigned long long>(renderer.TornReads() - statTorn), static_cast<unsigned long long>(renderer.EmptyReads() - statEmpty), renderer.HasLiveFrame() ? L"frame IDCam" : L"layar tunggu");
            OutputDebugStringW(msg);
            statQpc = now.QuadPart;
            statUnique = renderer.UniqueFrames();
            statUpdated = renderer.UpdatedReads();
            statUnchanged = renderer.UnchangedReads();
            statTorn = renderer.TornReads();
            statEmpty = renderer.EmptyReads();
            sent = 0;
        }

        next += qpcInterval;
        QueryPerformanceCounter(&now);
        if (now.QuadPart - next > qpcInterval * 3) next = now.QuadPart;   // tertinggal jauh: lanjut dari sekarang, jangan kirim frame susulan beruntun
    }

    if (timer != nullptr) CloseHandle(timer);
    if (raisedResolution) timeEndPeriod(1);
    if (SUCCEEDED(comResult)) CoUninitialize();
    return 0;
}

}  // namespace

HRESULT CreateVirtualCameraFilter(REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    Filter* filter = new (std::nothrow) Filter();
    if (filter == nullptr) return E_OUTOFMEMORY;
    const HRESULT hr = filter->QueryInterface(riid, ppv);
    filter->Release();
    return hr;
}

}  // namespace idcam
