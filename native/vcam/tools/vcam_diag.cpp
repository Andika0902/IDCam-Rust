// Alat diagnosis mandiri untuk "IDCam Virtual Camera". TIDAK bergantung pada aplikasi IDCam: memeriksa DLL, pendaftaran COM, enumerasi DirectShow,
// pembuatan filter, pin, tipe media, graph, dan penerimaan frame (placeholder bila IDCam tidak menulis). Hanya MEMBACA registri; tidak mengubah apa pun.
//
// Dibangun untuk x64 dan x86 (idcam_vcam_diag.exe). Setiap bitness menguji tampilan registri dan DLL miliknya sendiri, sama seperti aplikasi tujuan
// dengan bitness itu. Kode keluar: 0 bila tidak ada FAIL, 1 bila ada FAIL, 2 untuk argumen salah.
//
//   idcam_vcam_diag.exe [--dll <jalur idcam_vcam.dll>] [--seconds N] [--no-stream]
#include <windows.h>
#include <dshow.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "device_select.h"

namespace {

constexpr GUID kClsid = {0x9d2c1f4a, 0x6b7e, 0x4e83, {0xa1, 0x5c, 0x3b, 0x8f, 0x5d, 0x0a, 0x7e, 0x21}};
constexpr const wchar_t* kClsidString = L"{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}";
constexpr const wchar_t* kFriendlyName = L"IDCam Virtual Camera";
constexpr const wchar_t* kCategoryString = L"{860BB310-5D01-11D0-BD3B-00A0C911CE86}";
constexpr const wchar_t* kSharedMemoryName = L"Global\\IDCam.VirtualCamera.Frames.v2";
constexpr GUID kClsidNullRenderer = {0xc1f400a4, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
constexpr GUID kSubtypeYuy2 = {0x32595559, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kSubtypeRgb24 = {0xe436eb7d, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}};
constexpr DWORD kFourccYuy2 = 0x32595559;

#if defined(_WIN64)
constexpr const wchar_t* kArch = L"x64";
constexpr WORD kExpectedMachine = IMAGE_FILE_MACHINE_AMD64;
#else
constexpr const wchar_t* kArch = L"x86";
constexpr WORD kExpectedMachine = IMAGE_FILE_MACHINE_I386;
#endif

int g_pass = 0, g_fail = 0, g_warn = 0, g_skip = 0;

// Rantai bukti berurutan. Setiap tahap hanya lulus bila bukti tahap itu sendiri ada; tahap pertama yang gagal menunjukkan lokasi masalah.
enum Stage { kStageCom = 0, kStageEnumeration, kStageBind, kStageStreaming, kStageCount };
enum class StageState { NotRun, Pass, Fail, Skip };
StageState g_stage[kStageCount] = {};
const wchar_t* const kStageNames[kStageCount] = {L"COM activation (CoCreateInstance lewat registri)", L"DirectShow enumeration (CLSID IDCam terlihat)",
                                                  L"filter dibuat dari moniker (BindToObject)", L"streaming placeholder (frame diterima)"};
const wchar_t* const kStageHints[kStageCount] = {
    L"pendaftaran COM/DLL: periksa baris registri, arsitektur DLL, dan LoadLibrary di atas",
    L"entri perangkat di kategori Video Capture Sources: CLSID/FriendlyName pada kunci Instance, atau hive yang tidak dilihat proses ini",
    L"moniker terlihat tetapi filter tidak dapat dibuat: InprocServer32 untuk CLSID di moniker bermasalah",
    L"filter dibuat tetapi tidak mengirim frame: negosiasi pin/allocator atau thread streaming"};
void SetStage(Stage stage, StageState state) { g_stage[stage] = state; }

void Report(const wchar_t* status, const wchar_t* check, const std::wstring& message)
{
    if (wcscmp(status, L"PASS") == 0) g_pass++;
    else if (wcscmp(status, L"FAIL") == 0) g_fail++;
    else if (wcscmp(status, L"WARN") == 0) g_warn++;
    else if (wcscmp(status, L"SKIP") == 0) g_skip++;
    wprintf(L"[%-4s] %-26s %s\n", status, check, message.c_str());
    fflush(stdout);
}

std::wstring Hex(HRESULT hr)
{
    wchar_t buffer[32] = {};
    swprintf_s(buffer, L"0x%08X", static_cast<unsigned>(hr));
    return buffer;
}

std::wstring Num(long long value) { return std::to_wstring(value); }

template <typename T>
void SafeRelease(T*& p)
{
    if (p != nullptr) { p->Release(); p = nullptr; }
}

void FreeMediaType(AM_MEDIA_TYPE* mt)
{
    if (mt == nullptr) return;
    if (mt->pbFormat != nullptr) CoTaskMemFree(mt->pbFormat);
    if (mt->pUnk != nullptr) mt->pUnk->Release();
    CoTaskMemFree(mt);
}

bool FileExists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring Expand(const std::wstring& value)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD n = ExpandEnvironmentStringsW(value.c_str(), buffer, static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])));
    return (n == 0 || n > sizeof(buffer) / sizeof(buffer[0])) ? value : std::wstring(buffer);
}

bool ReadRegString(HKEY root, const std::wstring& path, const wchar_t* name, std::wstring* out)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    wchar_t buffer[MAX_PATH * 2] = {};
    DWORD bytes = static_cast<DWORD>(sizeof(buffer) - sizeof(wchar_t));
    DWORD type = 0;
    const LONG r = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(buffer), &bytes);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    *out = buffer;
    return true;
}

std::vector<std::wstring> SubKeys(HKEY root, const std::wstring& path)
{
    std::vector<std::wstring> names;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) return names;
    for (DWORD i = 0;; i++)
    {
        wchar_t name[256] = {};
        DWORD length = 256;
        if (RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        names.emplace_back(name, length);
    }
    RegCloseKey(key);
    return names;
}

std::wstring ReadProp(IPropertyBag* bag, const wchar_t* name)
{
    VARIANT v;
    VariantInit(&v);
    std::wstring result;
    if (SUCCEEDED(bag->Read(name, &v, nullptr)) && v.vt == VT_BSTR && v.bstrVal != nullptr) result = v.bstrVal;
    VariantClear(&v);
    return result;
}

std::wstring ClassPath(const std::wstring& clsid) { return L"Software\\Classes\\CLSID\\" + clsid; }

// ---------------------------------------------------------------------------------------------------------------------------------------------------
// Sink penerima frame: satu pin masukan minimal. Menghitung frame dan memeriksa isinya. Tidak butuh filter graph.

class SinkPin : public IPin, public IMemInputPin
{
public:
    std::atomic<long> frames{0};
    std::atomic<long> firstSize{0};
    std::atomic<int> firstUniform{-1};   // 1 = semua byte sama (frame kosong), 0 = bervariasi
    int width = 0, height = 0;
    GUID subtype = {};

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPin)) *ppv = static_cast<IPin*>(this);
        else if (IsEqualIID(riid, IID_IMemInputPin)) *ppv = static_cast<IMemInputPin*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    // IPin
    STDMETHODIMP Connect(IPin*, const AM_MEDIA_TYPE*) override { return E_UNEXPECTED; }
    STDMETHODIMP ReceiveConnection(IPin* connector, const AM_MEDIA_TYPE* pmt) override
    {
        if (connector == nullptr || pmt == nullptr) return E_POINTER;
        if (QueryAccept(pmt) != S_OK) return VFW_E_TYPE_NOT_ACCEPTED;
        const auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(pmt->pbFormat);
        width = vih->bmiHeader.biWidth;
        height = vih->bmiHeader.biHeight;
        subtype = pmt->subtype;
        if (connected_ != nullptr) connected_->Release();
        connected_ = connector;
        connected_->AddRef();
        return S_OK;
    }
    STDMETHODIMP Disconnect() override
    {
        SafeRelease(connected_);
        return S_OK;
    }
    STDMETHODIMP ConnectedTo(IPin** pin) override
    {
        if (pin == nullptr) return E_POINTER;
        *pin = connected_;
        if (connected_ == nullptr) return VFW_E_NOT_CONNECTED;
        connected_->AddRef();
        return S_OK;
    }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    STDMETHODIMP QueryPinInfo(PIN_INFO* info) override
    {
        if (info == nullptr) return E_POINTER;
        info->pFilter = nullptr;
        info->dir = PINDIR_INPUT;
        wcscpy_s(info->achName, L"Sink");
        return S_OK;
    }
    STDMETHODIMP QueryDirection(PIN_DIRECTION* dir) override
    {
        if (dir == nullptr) return E_POINTER;
        *dir = PINDIR_INPUT;
        return S_OK;
    }
    STDMETHODIMP QueryId(LPWSTR* id) override
    {
        if (id == nullptr) return E_POINTER;
        *id = static_cast<LPWSTR>(CoTaskMemAlloc(8 * sizeof(wchar_t)));
        if (*id == nullptr) return E_OUTOFMEMORY;
        wcscpy_s(*id, 8, L"Sink");
        return S_OK;
    }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* pmt) override
    {
        if (pmt == nullptr || pmt->pbFormat == nullptr) return S_FALSE;
        if (!IsEqualGUID(pmt->majortype, MEDIATYPE_Video) || !IsEqualGUID(pmt->formattype, FORMAT_VideoInfo)) return S_FALSE;
        return pmt->cbFormat >= sizeof(VIDEOINFOHEADER) ? S_OK : S_FALSE;
    }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes**) override { return E_NOTIMPL; }
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return S_OK; }
    STDMETHODIMP BeginFlush() override { return S_OK; }
    STDMETHODIMP EndFlush() override { return S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

    // IMemInputPin
    STDMETHODIMP GetAllocator(IMemAllocator** allocator) override
    {
        if (allocator == nullptr) return E_POINTER;
        *allocator = nullptr;
        return VFW_E_NO_ALLOCATOR;   // pengirim membuat allocator sendiri
    }
    STDMETHODIMP NotifyAllocator(IMemAllocator*, BOOL) override { return S_OK; }
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    STDMETHODIMP Receive(IMediaSample* sample) override
    {
        if (sample == nullptr) return E_POINTER;
        if (frames.fetch_add(1) == 0)
        {
            firstSize = sample->GetActualDataLength();
            BYTE* data = nullptr;
            if (SUCCEEDED(sample->GetPointer(&data)) && data != nullptr && firstSize > 0)
            {
                bool uniform = true;
                for (long i = 1; i < firstSize; i++)
                    if (data[i] != data[0]) { uniform = false; break; }
                firstUniform = uniform ? 1 : 0;
            }
        }
        return S_OK;
    }
    STDMETHODIMP ReceiveMultiple(IMediaSample** samples, long count, long* processed) override
    {
        long done = 0;
        for (; done < count; done++)
            if (Receive(samples[done]) != S_OK) break;
        if (processed != nullptr) *processed = done;
        return done == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP ReceiveCanBlock() override { return S_FALSE; }

private:
    ~SinkPin() { SafeRelease(connected_); }
    LONG refs_ = 1;
    IPin* connected_ = nullptr;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------

struct Options
{
    std::wstring dll;
    int seconds = 3;
    bool stream = true;
};

IPin* FindOutputPin(IBaseFilter* filter)
{
    IEnumPins* pins = nullptr;
    if (FAILED(filter->EnumPins(&pins)) || pins == nullptr) return nullptr;
    IPin* result = nullptr;
    IPin* pin = nullptr;
    ULONG fetched = 0;
    while (pins->Next(1, &pin, &fetched) == S_OK)
    {
        PIN_DIRECTION dir;
        if (SUCCEEDED(pin->QueryDirection(&dir)) && dir == PINDIR_OUTPUT && result == nullptr) result = pin;
        else pin->Release();
        pin = nullptr;
    }
    pins->Release();
    return result;
}

IPin* FindInputPin(IBaseFilter* filter)
{
    IEnumPins* pins = nullptr;
    if (FAILED(filter->EnumPins(&pins)) || pins == nullptr) return nullptr;
    IPin* result = nullptr;
    IPin* pin = nullptr;
    ULONG fetched = 0;
    while (pins->Next(1, &pin, &fetched) == S_OK)
    {
        PIN_DIRECTION dir;
        if (SUCCEEDED(pin->QueryDirection(&dir)) && dir == PINDIR_INPUT && result == nullptr) result = pin;
        else pin->Release();
        pin = nullptr;
    }
    pins->Release();
    return result;
}

/// 1-2. Lokasi DLL, arsitektur, dan isi registri pada tampilan proses ini.
std::wstring CheckFilesAndRegistry(const Options& options, std::wstring* effectiveDll)
{
    struct Hive { HKEY key; const wchar_t* name; };
    const Hive hives[] = {{HKEY_CURRENT_USER, L"HKCU"}, {HKEY_LOCAL_MACHINE, L"HKLM"}};
    std::wstring effective;
    for (const Hive& hive : hives)
    {
        std::wstring server;
        const bool hasServer = ReadRegString(hive.key, ClassPath(kClsidString) + L"\\InprocServer32", nullptr, &server);
        std::wstring instanceClsid;
        const bool hasInstance = ReadRegString(hive.key, ClassPath(kCategoryString) + L"\\Instance\\" + kClsidString, L"CLSID", &instanceClsid);
        std::wstring line = std::wstring(hive.name) + L" (" + kArch + L"): ";
        if (!hasServer && !hasInstance) line += L"tidak terdaftar";
        else
        {
            line += hasServer ? (L"InprocServer32=" + server + (FileExists(Expand(server)) ? L" [berkas ada]" : L" [BERKAS TIDAK ADA]")) : L"InprocServer32 tidak ada";
            line += hasInstance ? L"; entri perangkat ada" : L"; entri perangkat TIDAK ada";
        }
        Report(L"INFO", L"registri", line);
        if (effective.empty() && hasServer) effective = Expand(server);   // HKCU lebih dulu, seperti COM untuk proses biasa
    }

    std::wstring dll = options.dll;
    if (dll.empty()) dll = effective;
    *effectiveDll = dll;

    // Pemeriksaan 1: berkas DLL.
    if (dll.empty())
    {
        Report(L"FAIL", L"DLL ada", L"tidak ada jalur DLL: CLSID IDCam tidak terdaftar pada tampilan registri " + std::wstring(kArch) + L" dan --dll tidak diberikan");
        return dll;
    }
    if (!FileExists(dll)) Report(L"FAIL", L"DLL ada", L"berkas tidak ditemukan: " + dll);
    else Report(L"PASS", L"DLL ada", dll);

    // Pemeriksaan 2: arsitektur DLL.
    if (FileExists(dll))
    {
        HANDLE file = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        WORD machine = 0;
        bool ok = false;
        if (file != INVALID_HANDLE_VALUE)
        {
            IMAGE_DOS_HEADER dos = {};
            DWORD read = 0;
            if (ReadFile(file, &dos, sizeof(dos), &read, nullptr) && read == sizeof(dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
                SetFilePointer(file, dos.e_lfanew, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER)
            {
                DWORD signature = 0;
                IMAGE_FILE_HEADER header = {};
                if (ReadFile(file, &signature, sizeof(signature), &read, nullptr) && read == sizeof(signature) && signature == IMAGE_NT_SIGNATURE &&
                    ReadFile(file, &header, sizeof(header), &read, nullptr) && read == sizeof(header))
                {
                    machine = header.Machine;
                    ok = true;
                }
            }
            CloseHandle(file);
        }
        const wchar_t* name = machine == IMAGE_FILE_MACHINE_AMD64 ? L"x64" : (machine == IMAGE_FILE_MACHINE_I386 ? L"x86" : L"tidak dikenal");
        if (!ok) Report(L"FAIL", L"arsitektur DLL", L"header PE tidak terbaca (berkas rusak atau bukan DLL)");
        else if (machine != kExpectedMachine) Report(L"FAIL", L"arsitektur DLL", std::wstring(L"DLL ") + name + L", alat ini " + kArch + L": proses " + kArch + L" tidak dapat memuatnya");
        else Report(L"PASS", L"arsitektur DLL", std::wstring(L"DLL ") + name + L" cocok dengan proses " + kArch);
    }
    return dll;
}

/// Pendaftaran milik pihak lain yang tampak sisa IDCam lama: hanya dilaporkan, tidak pernah diubah.
void CheckStaleEntries()
{
    struct Hive { HKEY key; const wchar_t* name; };
    const Hive hives[] = {{HKEY_CURRENT_USER, L"HKCU"}, {HKEY_LOCAL_MACHINE, L"HKLM"}};
    int stale = 0;
    for (const Hive& hive : hives)
    {
        for (const std::wstring& instance : SubKeys(hive.key, ClassPath(kCategoryString) + L"\\Instance"))
        {
            std::wstring friendly, clsid;
            ReadRegString(hive.key, ClassPath(kCategoryString) + L"\\Instance\\" + instance, L"FriendlyName", &friendly);
            ReadRegString(hive.key, ClassPath(kCategoryString) + L"\\Instance\\" + instance, L"CLSID", &clsid);
            if (friendly.find(L"IDCam") == std::wstring::npos) continue;   // jangan menyentuh/melaporkan kamera lain
            std::wstring server;
            const bool hasServer = !clsid.empty() && ReadRegString(hive.key, ClassPath(clsid) + L"\\InprocServer32", nullptr, &server);
            const bool missing = !hasServer || !FileExists(Expand(server));
            if (_wcsicmp(clsid.c_str(), kClsidString) == 0 && !missing) continue;
            stale++;
            Report(L"WARN", L"entri kamera IDCam", std::wstring(hive.name) + L" instance " + instance + L" '" + friendly + L"' CLSID=" + clsid +
                (hasServer ? (L" -> " + server + (missing ? L" [BERKAS TIDAK ADA]" : L"")) : L" -> tanpa InprocServer32") +
                (_wcsicmp(clsid.c_str(), kClsidString) == 0 ? L"" : L" (bukan CLSID IDCam saat ini)"));
        }
    }
    if (stale == 0) Report(L"PASS", L"tanpa entri usang", L"tidak ada entri kategori kamera 'IDCam' yang menunjuk ke berkas hilang atau CLSID lain");
}

/// 3-4. Memuat DLL langsung dan memeriksa kontrak ekspor COM.
void CheckLoadAndExports(const std::wstring& dll)
{
    if (dll.empty() || !FileExists(dll)) { Report(L"SKIP", L"memuat DLL", L"tidak ada berkas DLL"); return; }
    HMODULE module = LoadLibraryW(dll.c_str());
    if (module == nullptr)
    {
        const DWORD error = GetLastError();
        Report(L"FAIL", L"memuat DLL", L"LoadLibrary gagal, kode Win32 " + Num(error) + (error == ERROR_BAD_EXE_FORMAT ? L" (arsitektur tidak cocok)" : (error == ERROR_MOD_NOT_FOUND ? L" (dependensi DLL tidak ditemukan)" : L"")));
        return;
    }
    Report(L"PASS", L"memuat DLL", L"LoadLibrary berhasil");

    const char* required[] = {"DllGetClassObject", "DllCanUnloadNow", "DllRegisterServer", "DllUnregisterServer", "DllInstall"};
    std::wstring missing;
    for (const char* name : required)
        if (GetProcAddress(module, name) == nullptr) missing += L" " + std::wstring(name, name + strlen(name));
    if (!missing.empty()) Report(L"FAIL", L"ekspor COM", L"ekspor tidak ada:" + missing);
    else Report(L"PASS", L"ekspor COM", L"kelima ekspor ada (DllGetClassObject, DllCanUnloadNow, DllRegisterServer, DllUnregisterServer, DllInstall)");

    using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
    auto getClassObject = reinterpret_cast<GetClassObjectFn>(GetProcAddress(module, "DllGetClassObject"));
    if (getClassObject != nullptr)
    {
        IClassFactory* factory = nullptr;
        const HRESULT hr = getClassObject(kClsid, IID_IClassFactory, reinterpret_cast<void**>(&factory));
        IClassFactory* wrong = nullptr;
        const GUID other = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
        const HRESULT hrOther = getClassObject(other, IID_IClassFactory, reinterpret_cast<void**>(&wrong));
        if (FAILED(hr) || factory == nullptr) Report(L"FAIL", L"DllGetClassObject", L"CLSID IDCam ditolak oleh DLL, HRESULT " + Hex(hr) + L" (CLSID di DLL berbeda dari yang diharapkan)");
        else if (hrOther != CLASS_E_CLASSNOTAVAILABLE) Report(L"FAIL", L"DllGetClassObject", L"CLSID asing seharusnya CLASS_E_CLASSNOTAVAILABLE, didapat " + Hex(hrOther));
        else Report(L"PASS", L"DllGetClassObject", L"class factory untuk CLSID IDCam tersedia; CLSID asing ditolak");
        if (factory != nullptr)
        {
            IBaseFilter* filter = nullptr;
            IEnumPins* pins = nullptr;
            IPin* pin = nullptr;
            IEnumMediaTypes* types = nullptr;
            AM_MEDIA_TYPE* media = nullptr;
            HRESULT test = factory->CreateInstance(nullptr, IID_IBaseFilter, reinterpret_cast<void**>(&filter));
            if (SUCCEEDED(test)) test = filter->EnumPins(&pins);
            if (SUCCEEDED(test)) test = pins->Next(1, &pin, nullptr);
            if (SUCCEEDED(test)) test = pin->EnumMediaTypes(&types);
            if (SUCCEEDED(test)) test = types->Next(1, &media, nullptr);
            if (test == S_OK && media != nullptr) Report(L"PASS", L"enumerator DLL", L"pin dan tipe media dari DLL yang dipilih berhasil dibaca");
            else Report(L"FAIL", L"enumerator DLL", L"enumerasi gagal, HRESULT " + Hex(test));
            FreeMediaType(media);
            SafeRelease(types); SafeRelease(pin); SafeRelease(pins); SafeRelease(filter);
        }
        SafeRelease(factory);
        SafeRelease(wrong);
    }
    // Modul sengaja tidak dilepas: filter yang dibuat berikutnya memakai DLL yang sama.
}

IBaseFilter* g_filter = nullptr;

/// 5. Aktivasi COM lewat registri (seperti aplikasi tujuan).
void CheckComActivation()
{
    IBaseFilter* filter = nullptr;
    const HRESULT hr = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, reinterpret_cast<void**>(&filter));
    if (FAILED(hr) || filter == nullptr)
    {
        std::wstring hint;
        if (hr == REGDB_E_CLASSNOTREG) hint = L" (CLSID tidak terdaftar pada tampilan registri " + std::wstring(kArch) + L" untuk pengguna ini)";
        else if (hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT)) hint = L" (DLL yang terdaftar tidak ada atau berbeda arsitektur)";
        Report(L"FAIL", L"aktivasi COM", L"CoCreateInstance gagal, HRESULT " + Hex(hr) + hint);
        SetStage(kStageCom, StageState::Fail);
        return;
    }
    Report(L"PASS", L"aktivasi COM", L"CoCreateInstance(CLSID IDCam, IBaseFilter) berhasil");
    SetStage(kStageCom, StageState::Pass);
    g_filter = filter;
}

/// Jalur server (InprocServer32) sebuah CLSID menurut tampilan HKCR gabungan proses ini; kosong bila tidak ada.
std::wstring ServerOf(const std::wstring& clsid)
{
    std::wstring server;
    if (clsid.empty() || !ReadRegString(HKEY_CLASSES_ROOT, L"CLSID\\" + clsid + L"\\InprocServer32", nullptr, &server)) return L"";
    return Expand(server);
}

/// 6. Enumerasi DirectShow. Perangkat diidentifikasi lewat CLSID, bukan FriendlyName: entri lama bernama sama dilaporkan sebagai LAMA dan tidak pernah
/// dipilih, sehingga tidak menimbulkan FAIL palsu. Mengembalikan moniker (AddRef) entri CLSID IDCam saat ini, atau nullptr.
IMoniker* CheckDirectShowEnumeration()
{
    ICreateDevEnum* devices = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_ICreateDevEnum, reinterpret_cast<void**>(&devices));
    if (FAILED(hr) || devices == nullptr)
    {
        Report(L"FAIL", L"enumerasi DirectShow", L"SystemDeviceEnum tidak dapat dibuat, HRESULT " + Hex(hr));
        SetStage(kStageEnumeration, StageState::Fail);
        return nullptr;
    }
    IEnumMoniker* monikers = nullptr;
    hr = devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0);
    devices->Release();
    if (FAILED(hr))
    {
        Report(L"FAIL", L"enumerasi DirectShow", L"CreateClassEnumerator gagal, HRESULT " + Hex(hr));
        SetStage(kStageEnumeration, StageState::Fail);
        return nullptr;
    }
    if (hr == S_FALSE || monikers == nullptr)
    {
        Report(L"FAIL", L"IDCam terlihat", L"kategori Video Capture Sources kosong: tidak ada kamera DirectShow sama sekali yang terlihat oleh proses " + std::wstring(kArch));
        SetStage(kStageEnumeration, StageState::Fail);
        return nullptr;
    }

    std::vector<idcam::diag::DeviceEntry> entries;
    std::vector<IMoniker*> found;   // sejajar dengan entries
    IMoniker* moniker = nullptr;
    ULONG fetched = 0;
    while (monikers->Next(1, &moniker, &fetched) == S_OK)
    {
        idcam::diag::DeviceEntry entry;
        IPropertyBag* bag = nullptr;
        std::wstring path;
        if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag, reinterpret_cast<void**>(&bag))) && bag != nullptr)
        {
            entry.name = ReadProp(bag, L"FriendlyName");
            entry.clsid = ReadProp(bag, L"CLSID");
            path = ReadProp(bag, L"DevicePath");
            bag->Release();
        }
        Report(L"INFO", L"kamera terlihat", (entry.name.empty() ? L"(tanpa FriendlyName)" : entry.name) + (entry.clsid.empty() ? L"" : L"  CLSID=" + entry.clsid) + (path.empty() ? L"  (tanpa DevicePath)" : L""));
        entries.push_back(entry);
        found.push_back(moniker);   // kepemilikan berpindah ke found
        moniker = nullptr;
    }
    monikers->Release();

    const idcam::diag::Selection sel = idcam::diag::Select(entries, kClsidString, kFriendlyName);

    // Entri lama: dilaporkan jelas, dibedakan dari yang baru, tidak pernah dipilih.
    for (const int i : sel.legacyDuplicates)
    {
        const std::wstring server = ServerOf(entries[i].clsid);
        Report(L"WARN", L"entri LAMA (nama sama)", L"'" + entries[i].name + L"' CLSID=" + entries[i].clsid + L" bukan CLSID IDCam saat ini (" + kClsidString + L"); server: " +
            (server.empty() ? L"tidak terdaftar" : server + (FileExists(server) ? L"" : L" [BERKAS TIDAK ADA]")) + L". Diabaikan; bersihkan dengan scripts\\clean-stale-vcam.ps1");
    }
    for (const int i : sel.legacyOther)
        Report(L"WARN", L"entri lama lain", L"'" + entries[i].name + L"' CLSID=" + entries[i].clsid + L" (nama memuat IDCam, CLSID bukan IDCam saat ini); diabaikan");
    for (const int i : sel.nameOnlyNoClsid)
        Report(L"WARN", L"entri tanpa CLSID", L"'" + entries[i].name + L"' tidak punya properti CLSID pada moniker; tidak dapat diidentifikasi, diabaikan");

    IMoniker* chosen = nullptr;
    if (sel.currentIndex < 0)
    {
        std::wstring hint;
        if (!sel.legacyDuplicates.empty()) hint = L" Ada " + Num(static_cast<long long>(sel.legacyDuplicates.size())) + L" entri bernama sama tetapi ber-CLSID lain (lama); CLSID IDCam saat ini tidak terdaftar sebagai perangkat.";
        Report(L"FAIL", L"IDCam terlihat", L"CLSID " + std::wstring(kClsidString) + L" TIDAK ada di antara " + Num(static_cast<long long>(entries.size())) + L" kamera DirectShow yang terlihat oleh proses " + kArch + L"." + hint);
        SetStage(kStageEnumeration, StageState::Fail);
    }
    else
    {
        const std::wstring& name = entries[sel.currentIndex].name;
        std::wstring detail = L"CLSID IDCam saat ini terlihat sebagai '" + name + L"'";
        if (!sel.legacyDuplicates.empty()) detail += L"; " + Num(static_cast<long long>(sel.legacyDuplicates.size())) + L" entri lama bernama sama diabaikan";
        if (sel.currentCount > 1) Report(L"WARN", L"IDCam terlihat", L"CLSID IDCam muncul " + Num(sel.currentCount) + L" kali; memakai yang pertama");
        if (!sel.currentNameMatches)
            Report(L"FAIL", L"IDCam terlihat", detail + L", tetapi FriendlyName bukan '" + std::wstring(kFriendlyName) + L"' (aplikasi akan menampilkan nama yang salah)");
        else
        {
            Report(L"PASS", L"IDCam terlihat", detail);
            SetStage(kStageEnumeration, StageState::Pass);
        }
        if (!sel.currentNameMatches) SetStage(kStageEnumeration, StageState::Fail);
        chosen = found[sel.currentIndex];
        chosen->AddRef();
    }
    for (IMoniker* m : found) m->Release();
    return chosen;
}

/// 7. Membuat filter dari moniker yang benar dan memastikan instansnya memang ber-CLSID IDCam.
IBaseFilter* CheckBindFromMoniker(IMoniker* moniker)
{
    IBaseFilter* filter = nullptr;
    HRESULT hr = moniker->BindToObject(nullptr, nullptr, IID_IBaseFilter, reinterpret_cast<void**>(&filter));
    if (FAILED(hr) || filter == nullptr)
    {
        Report(L"FAIL", L"filter dari moniker", L"BindToObject gagal, HRESULT " + Hex(hr) + L" (entri terlihat tetapi filter tidak dapat dibuat: DLL/CLSID di registri bermasalah)");
        SetStage(kStageBind, StageState::Fail);
        return nullptr;
    }
    CLSID actual = {};
    hr = filter->GetClassID(&actual);
    if (FAILED(hr) || !IsEqualCLSID(actual, kClsid))
    {
        Report(L"FAIL", L"filter dari moniker", L"BindToObject berhasil tetapi CLSID instans bukan CLSID IDCam (GetClassID HRESULT " + Hex(hr) + L")");
        SetStage(kStageBind, StageState::Fail);
        SafeRelease(filter);
        return nullptr;
    }
    Report(L"PASS", L"filter dari moniker", L"BindToObject(IBaseFilter) berhasil; GetClassID = CLSID IDCam");
    SetStage(kStageBind, StageState::Pass);
    return filter;
}

/// 8. Pin keluaran.
IPin* CheckPin(IBaseFilter* filter)
{
    IEnumPins* pins = nullptr;
    if (FAILED(filter->EnumPins(&pins)) || pins == nullptr) { Report(L"FAIL", L"pin keluaran", L"EnumPins gagal"); return nullptr; }
    int count = 0;
    IPin* pin = nullptr;
    ULONG fetched = 0;
    while (pins->Next(1, &pin, &fetched) == S_OK) { count++; pin->Release(); pin = nullptr; }
    pins->Release();

    IPin* output = FindOutputPin(filter);
    if (output == nullptr) { Report(L"FAIL", L"pin keluaran", L"filter tidak memiliki pin keluaran (jumlah pin " + Num(count) + L")"); return nullptr; }

    std::wstring detail = L"jumlah pin " + Num(count) + L", arah OUTPUT";
    IKsPropertySet* props = nullptr;
    bool captureCategory = false;
    if (SUCCEEDED(output->QueryInterface(IID_IKsPropertySet, reinterpret_cast<void**>(&props))) && props != nullptr)
    {
        GUID category = {};
        DWORD returned = 0;
        if (SUCCEEDED(props->Get(AMPROPSETID_Pin, 0 /* AMPROPERTY_PIN_CATEGORY */, nullptr, 0, &category, sizeof(category), &returned)))
            captureCategory = IsEqualGUID(category, PIN_CATEGORY_CAPTURE) != FALSE;
        props->Release();
    }
    IAMStreamConfig* config = nullptr;
    const bool hasConfig = SUCCEEDED(output->QueryInterface(IID_IAMStreamConfig, reinterpret_cast<void**>(&config))) && config != nullptr;
    SafeRelease(config);

    if (!captureCategory) Report(L"FAIL", L"pin keluaran", detail + L"; kategori pin BUKAN PIN_CATEGORY_CAPTURE (aplikasi tidak akan menganggapnya kamera)");
    else if (!hasConfig) Report(L"FAIL", L"pin keluaran", detail + L"; IAMStreamConfig tidak tersedia");
    else Report(L"PASS", L"pin keluaran", detail + L", kategori CAPTURE, IAMStreamConfig tersedia");
    return output;
}

/// 9. Tipe media yang ditawarkan.
void CheckMediaTypes(IPin* output)
{
    IEnumMediaTypes* types = nullptr;
    if (FAILED(output->EnumMediaTypes(&types)) || types == nullptr) { Report(L"FAIL", L"tipe media", L"EnumMediaTypes gagal"); return; }
    int count = 0, bad = 0, rejected = 0;
    std::wstring firstProblem;
    AM_MEDIA_TYPE* mt = nullptr;
    ULONG fetched = 0;
    while (types->Next(1, &mt, &fetched) == S_OK)
    {
        count++;
        std::wstring problem;
        if (!IsEqualGUID(mt->majortype, MEDIATYPE_Video)) problem = L"majortype bukan video";
        else if (!IsEqualGUID(mt->formattype, FORMAT_VideoInfo) || mt->pbFormat == nullptr || mt->cbFormat < sizeof(VIDEOINFOHEADER)) problem = L"format bukan VIDEOINFOHEADER yang utuh";
        else
        {
            const auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(mt->pbFormat);
            const BITMAPINFOHEADER& bi = vih->bmiHeader;
            const bool yuy2 = IsEqualGUID(mt->subtype, kSubtypeYuy2);
            const bool rgb24 = IsEqualGUID(mt->subtype, kSubtypeRgb24);
            const long width = bi.biWidth, height = bi.biHeight;
            if (!yuy2 && !rgb24) problem = L"subtype tidak dikenal";
            else if (width <= 0 || height <= 0) problem = L"ukuran tidak valid";
            else
            {
                const DWORD expected = yuy2 ? static_cast<DWORD>(width * height * 2) : static_cast<DWORD>(((width * 3 + 3) & ~3L) * height);
                if (bi.biSizeImage != expected) problem = L"biSizeImage " + Num(bi.biSizeImage) + L" != " + Num(expected);
                else if (mt->lSampleSize != expected) problem = L"lSampleSize tidak sama dengan ukuran gambar";
                else if (bi.biBitCount != (yuy2 ? 16 : 24)) problem = L"biBitCount salah";
                else if (yuy2 && bi.biCompression != kFourccYuy2) problem = L"biCompression YUY2 salah";
                else if (rgb24 && bi.biCompression != BI_RGB) problem = L"biCompression RGB24 salah";
                else if (vih->AvgTimePerFrame <= 0) problem = L"AvgTimePerFrame tidak valid";
            }
        }
        if (!problem.empty()) { bad++; if (firstProblem.empty()) firstProblem = L"tipe #" + Num(count) + L": " + problem; }
        if (output->QueryAccept(mt) != S_OK) rejected++;   // QueryAccept pin keluaran harus menerima tipe yang ia tawarkan sendiri
        FreeMediaType(mt);
        mt = nullptr;
    }
    types->Release();

    IAMStreamConfig* config = nullptr;
    int capabilities = -1;
    if (SUCCEEDED(output->QueryInterface(IID_IAMStreamConfig, reinterpret_cast<void**>(&config))) && config != nullptr)
    {
        int n = 0, size = 0;
        if (SUCCEEDED(config->GetNumberOfCapabilities(&n, &size))) capabilities = n;
        config->Release();
    }

    if (count == 0) Report(L"FAIL", L"tipe media", L"filter tidak menawarkan tipe media apa pun");
    else if (bad > 0) Report(L"FAIL", L"tipe media", Num(bad) + L" dari " + Num(count) + L" tipe tidak konsisten; " + firstProblem);
    else if (rejected > 0) Report(L"FAIL", L"tipe media", Num(rejected) + L" tipe yang ditawarkan ditolak oleh QueryAccept pin sendiri");
    else if (capabilities != count) Report(L"FAIL", L"tipe media", L"EnumMediaTypes " + Num(count) + L" tipe, tetapi IAMStreamConfig melaporkan " + Num(capabilities));
    else Report(L"PASS", L"tipe media", Num(count) + L" tipe media valid dan konsisten (subtype, ukuran buffer, bit, kompresi, interval frame); IAMStreamConfig sama");
}

/// 10. Filter dalam graph DirectShow sungguhan, tersambung ke Null Renderer lalu dijalankan.
void CheckGraph(IBaseFilter* filter)
{
    IGraphBuilder* graph = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, reinterpret_cast<void**>(&graph));
    if (FAILED(hr) || graph == nullptr) { Report(L"FAIL", L"graph", L"FilterGraph tidak dapat dibuat, HRESULT " + Hex(hr)); return; }

    IBaseFilter* renderer = nullptr;
    IPin* out = nullptr;
    IPin* in = nullptr;
    IMediaControl* control = nullptr;
    std::wstring failure;

    hr = graph->AddFilter(filter, kFriendlyName);
    if (FAILED(hr)) failure = L"AddFilter(IDCam) gagal, HRESULT " + Hex(hr);
    if (failure.empty())
    {
        hr = CoCreateInstance(kClsidNullRenderer, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, reinterpret_cast<void**>(&renderer));
        if (FAILED(hr) || renderer == nullptr) failure = L"Null Renderer tidak dapat dibuat, HRESULT " + Hex(hr);
        else if (FAILED(hr = graph->AddFilter(renderer, L"Null Renderer"))) failure = L"AddFilter(Null Renderer) gagal, HRESULT " + Hex(hr);
    }
    if (failure.empty())
    {
        out = FindOutputPin(filter);
        in = FindInputPin(renderer);
        if (out == nullptr || in == nullptr) failure = L"pin tidak ditemukan";
        else if (FAILED(hr = graph->ConnectDirect(out, in, nullptr))) failure = L"ConnectDirect gagal, HRESULT " + Hex(hr) + L" (negosiasi tipe media/allocator ditolak)";
    }
    if (failure.empty())
    {
        if (FAILED(hr = graph->QueryInterface(IID_IMediaControl, reinterpret_cast<void**>(&control))) || control == nullptr) failure = L"IMediaControl tidak tersedia";
        else if (FAILED(hr = control->Run())) failure = L"Run gagal, HRESULT " + Hex(hr);
        else
        {
            OAFilterState state = State_Stopped;
            hr = control->GetState(3000, &state);
            Sleep(800);   // beri waktu thread pengirim frame berjalan
            if (FAILED(hr)) failure = L"GetState gagal, HRESULT " + Hex(hr);
            else if (state != State_Running) failure = L"graph tidak mencapai State_Running";
            control->Stop();
        }
    }
    if (failure.empty()) Report(L"PASS", L"graph", L"filter masuk graph, tersambung ke Null Renderer, Run lalu Stop berhasil");
    else Report(L"FAIL", L"graph", failure);

    SafeRelease(control);
    SafeRelease(in);
    SafeRelease(out);
    if (renderer != nullptr) { graph->RemoveFilter(renderer); SafeRelease(renderer); }
    graph->RemoveFilter(filter);
    SafeRelease(graph);
}

/// 11-12. Koneksi langsung ke sink, jalankan, hitung frame yang diterima.
void CheckStreaming(const Options& options, IMoniker* moniker)
{
    // Filter dibuat dari moniker yang sama dengan enumerasi, supaya bukti streaming terikat pada perangkat yang benar-benar terlihat.
    // Tanpa moniker (enumerasi gagal), dipakai CoCreateInstance dan hal itu dicatat; tahap rantai tetap memakai hasil sebenarnya.
    IBaseFilter* filter = nullptr;
    HRESULT hr = S_OK;
    if (moniker != nullptr) hr = moniker->BindToObject(nullptr, nullptr, IID_IBaseFilter, reinterpret_cast<void**>(&filter));
    else
    {
        hr = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, reinterpret_cast<void**>(&filter));
        Report(L"INFO", L"streaming", L"tanpa moniker: filter dibuat lewat CoCreateInstance, bukan lewat enumerasi");
    }
    if (FAILED(hr) || filter == nullptr)
    {
        Report(L"FAIL", L"streaming", L"filter tidak dapat dibuat, HRESULT " + Hex(hr));
        SetStage(kStageStreaming, StageState::Fail);
        return;
    }

    IPin* out = FindOutputPin(filter);
    auto* sink = new SinkPin();
    std::wstring failure;
    if (out == nullptr) failure = L"pin keluaran tidak ditemukan";
    else if (FAILED(hr = out->Connect(sink, nullptr))) failure = L"Connect ke sink gagal, HRESULT " + Hex(hr);
    else
    {
        if (FAILED(hr = filter->Pause())) failure = L"Pause gagal, HRESULT " + Hex(hr);
        else if (FAILED(hr = filter->Run(0))) failure = L"Run gagal, HRESULT " + Hex(hr);
        else
        {
            Sleep(static_cast<DWORD>(options.seconds) * 1000);
            filter->Stop();
        }
        out->Disconnect();
        sink->Disconnect();
    }

    if (failure.empty())
    {
        const long frames = sink->frames.load();
        const long minimum = options.seconds * 10;   // jauh di bawah 30 FPS agar tidak rapuh pada mesin lambat
        const wchar_t* format = IsEqualGUID(sink->subtype, kSubtypeYuy2) ? L"YUY2" : (IsEqualGUID(sink->subtype, kSubtypeRgb24) ? L"RGB24" : L"?");
        const std::wstring summary = Num(frames) + L" frame dalam " + Num(options.seconds) + L" dtk, " + Num(sink->width) + L"x" + Num(sink->height) + L" " + format +
                                     L", ukuran frame pertama " + Num(sink->firstSize.load()) + L" byte";
        if (frames < minimum) { Report(L"FAIL", L"streaming", summary + L"; terlalu sedikit (minimal " + Num(minimum) + L")"); SetStage(kStageStreaming, StageState::Fail); }
        else { Report(L"PASS", L"streaming", summary); SetStage(kStageStreaming, StageState::Pass); }

        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, kSharedMemoryName);
        const bool writerPresent = mapping != nullptr;
        if (mapping != nullptr) CloseHandle(mapping);
        if (sink->firstUniform.load() == 1) Report(L"WARN", L"frame placeholder", L"frame pertama berisi byte yang seragam: layar tunggu seharusnya bergambar");
        else if (sink->firstUniform.load() == 0)
            Report(L"PASS", L"frame placeholder", writerPresent ? L"frame berisi gambar; penulis IDCam terdeteksi, jadi ini mungkin frame nyata" : L"frame berisi gambar (layar 'menunggu kamera'); tidak ada penulis IDCam, perangkat tetap bekerja tanpa ponsel");
        else Report(L"WARN", L"frame placeholder", L"isi frame tidak dapat diperiksa");
    }
    else { Report(L"FAIL", L"streaming", failure); SetStage(kStageStreaming, StageState::Fail); }

    SafeRelease(out);
    sink->Release();
    SafeRelease(filter);
}

void Usage()
{
    wprintf(L"idcam_vcam_diag [--dll <jalur idcam_vcam.dll>] [--seconds N] [--no-stream]\n"
            L"  Menguji IDCam Virtual Camera secara mandiri (proses %s). Hanya membaca registri.\n"
            L"  Kode keluar: 0 = tidak ada FAIL, 1 = ada FAIL, 2 = argumen salah.\n", kArch);
}

}  // namespace

int wmain(int argc, wchar_t** argv)
{
    Options options;
    for (int i = 1; i < argc; i++)
    {
        const std::wstring arg = argv[i];
        if (arg == L"--dll" && i + 1 < argc) options.dll = argv[++i];
        else if (arg == L"--seconds" && i + 1 < argc) options.seconds = _wtoi(argv[++i]);
        else if (arg == L"--no-stream") options.stream = false;
        else { Usage(); return 2; }
    }
    if (options.seconds < 1 || options.seconds > 60) { Usage(); return 2; }

    wprintf(L"IDCam Virtual Camera - diagnosis (proses %s)\n", kArch);
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init)) { Report(L"FAIL", L"COM", L"CoInitializeEx gagal, HRESULT " + Hex(init)); return 1; }

    std::wstring dll;
    CheckFilesAndRegistry(options, &dll);
    CheckStaleEntries();
    CheckLoadAndExports(dll);
    CheckComActivation();
    SafeRelease(g_filter);   // instans pemeriksaan aktivasi tidak dipakai lagi; langkah berikut membuat sendiri

    IMoniker* moniker = CheckDirectShowEnumeration();
    IBaseFilter* filter = moniker != nullptr ? CheckBindFromMoniker(moniker) : nullptr;
    if (filter != nullptr)
    {
        IPin* output = CheckPin(filter);
        if (output != nullptr) CheckMediaTypes(output);
        else Report(L"SKIP", L"tipe media", L"tidak ada pin keluaran");
        SafeRelease(output);
        CheckGraph(filter);
        SafeRelease(filter);
    }
    else
    {
        if (moniker == nullptr) SetStage(kStageBind, StageState::Skip);
        Report(L"SKIP", L"pin/tipe media/graph", L"filter tidak dapat diperoleh dari enumerasi");
    }
    if (options.stream) CheckStreaming(options, moniker);
    else { SetStage(kStageStreaming, StageState::Skip); Report(L"SKIP", L"streaming", L"dilewati (--no-stream)"); }
    SafeRelease(moniker);

    // Rantai bukti: tahap pertama yang tidak lulus adalah lokasi masalah yang paling mungkin.
    wprintf(L"\nRANTAI BUKTI (berurutan):\n");
    int firstBad = -1;
    for (int i = 0; i < kStageCount; i++)
    {
        const wchar_t* label = g_stage[i] == StageState::Pass ? L"PASS" : g_stage[i] == StageState::Fail ? L"FAIL" : g_stage[i] == StageState::Skip ? L"SKIP" : L"TIDAK DIJALANKAN";
        wprintf(L"  %d. %-52s %s\n", i + 1, kStageNames[i], label);
        if (firstBad < 0 && g_stage[i] == StageState::Fail) firstBad = i;
    }
    if (firstBad >= 0) wprintf(L"  => Masalah pertama pada tahap %d: %s\n", firstBad + 1, kStageHints[firstBad]);
    else if (g_stage[kStageStreaming] == StageState::Pass && g_stage[kStageCom] == StageState::Pass && g_stage[kStageEnumeration] == StageState::Pass && g_stage[kStageBind] == StageState::Pass)
        wprintf(L"  => Seluruh rantai lulus: COM activation -> enumerasi -> filter -> streaming.\n");
    else wprintf(L"  => Rantai tidak lengkap (ada tahap yang dilewati); lihat baris SKIP di atas.\n");

    wprintf(L"\nRingkasan (%s): %d PASS, %d FAIL, %d WARN, %d SKIP\n", kArch, g_pass, g_fail, g_warn, g_skip);
    CoUninitialize();
    return g_fail > 0 ? 1 : 0;
}
