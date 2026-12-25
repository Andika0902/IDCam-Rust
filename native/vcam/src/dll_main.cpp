// Titik masuk DLL: class factory COM dan pendaftaran. Pendaftaran bawaan (regsvr32) adalah PER PENGGUNA (HKCU) sehingga tidak butuh hak administrator;
// DllInstall dengan argumen "machine" mendaftar untuk semua pengguna (HKLM, butuh administrator).
//
// Aturan pendaftaran:
//  - Setiap hive (HKCU atau HKLM) ditulis dan dibaca ulang sendiri-sendiri. Tidak ada operasi yang bekerja lewat tampilan HKCR gabungan, sehingga
//    pendaftaran satu hive tidak dapat mengubah atau menghapus hive lain.
//  - Hasil setiap penulisan diperiksa. Bila ada yang gagal atau hasil baca ulang tidak cocok, kunci yang baru ditulis dibatalkan dan HRESULT
//    kegagalan dikembalikan ke regsvr32 (kode keluar bukan nol), bukan dilaporkan sukses.
//  - Data filter opsional (IFilterMapper2) hanya ditulis untuk HKLM; lihat RegisterFilterData.
#include <windows.h>
#include <dshow.h>

#include <atomic>
#include <cstdio>
#include <cwchar>
#include <new>
#include <string>

#include "vcam_filter.h"
#include "vcam_ids.h"

namespace {

HMODULE g_module = nullptr;
std::atomic<long> g_objects{0};
#ifdef IDCAM_RUST_PIXELS
using CreateCallback = HRESULT (WINAPI *)(IUnknown*, REFIID, void**);
extern "C" HRESULT WINAPI idcam_factory_get(REFIID, void**, CreateCallback);
extern "C" int WINAPI idcam_factory_unlocked();
extern "C" HRESULT WINAPI idcam_ds_registration(HMODULE, int, int);
extern "C" HRESULT WINAPI idcam_com_get(REFCLSID, REFIID, void**, int, CreateCallback);
extern "C" HRESULT WINAPI idcam_com_can_unload();
extern "C" intptr_t WINAPI idcam_object_count();
extern "C" void WINAPI idcam_object_add();
extern "C" void WINAPI idcam_object_release();
HRESULT WINAPI CreateFilter(IUnknown*, REFIID iid, void** out)
{
    return idcam::CreateVirtualCameraFilter(iid, out);
}
#else
std::atomic<long> g_locks{0};
#endif

constexpr DWORD kMeritDoNotUse = 0x200000;
constexpr GUID kMajorVideo = {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kGuidNull = {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}};

#ifndef IDCAM_RUST_PIXELS
class Factory : public IClassFactory
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppv = static_cast<IClassFactory*>(this);
            return S_OK;   // objek statis: hitungan referensi tidak berarti
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override
    {
        if (ppv == nullptr) return E_POINTER;
        *ppv = nullptr;
        if (outer != nullptr) return CLASS_E_NOAGGREGATION;
        return idcam::CreateVirtualCameraFilter(riid, ppv);
    }
    STDMETHODIMP LockServer(BOOL lock) override
    {
        if (lock) ++g_locks; else --g_locks;
        return S_OK;
    }
};

Factory g_factory;
#endif

#ifndef IDCAM_RUST_PIXELS
HRESULT SetString(HKEY key, const wchar_t* name, const wchar_t* value)
{
    const DWORD bytes = static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t));
    return HRESULT_FROM_WIN32(RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value), bytes));
}

HRESULT CreateKey(HKEY root, const std::wstring& path, HKEY* key)
{
    return HRESULT_FROM_WIN32(RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, key, nullptr));
}

std::wstring ClassKey() { return std::wstring(L"Software\\Classes\\CLSID\\") + idcam::kClsidString; }
std::wstring InstanceKey()
{
    return std::wstring(L"Software\\Classes\\CLSID\\") + idcam::kVideoInputCategoryString + L"\\Instance\\" + idcam::kClsidString;
}

void Trace(const wchar_t* what, HRESULT hr)
{
    wchar_t line[256] = {};
    swprintf_s(line, L"IDCam vcam: %s (hr=0x%08X)\n", what, static_cast<unsigned>(hr));
    OutputDebugStringW(line);
}

HRESULT DeleteTree(HKEY root, const std::wstring& path)
{
    const LONG r = RegDeleteTreeW(root, path.c_str());
    if (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND || r == ERROR_PATH_NOT_FOUND) return S_OK;   // kunci yang memang tidak ada bukan kegagalan
    return HRESULT_FROM_WIN32(r);
}

/// Menulis kelas COM dan entri perangkat pada kategori "Video Capture Sources" langsung ke <paramref name="root"/>.
HRESULT WriteRegistration(HKEY root, const wchar_t* modulePath)
{
    HKEY key = nullptr;
    HRESULT hr = CreateKey(root, ClassKey(), &key);
    if (FAILED(hr)) return hr;
    hr = SetString(key, nullptr, idcam::kFriendlyName);
    RegCloseKey(key);
    if (FAILED(hr)) return hr;

    hr = CreateKey(root, ClassKey() + L"\\InprocServer32", &key);
    if (FAILED(hr)) return hr;
    hr = SetString(key, nullptr, modulePath);
    if (SUCCEEDED(hr)) hr = SetString(key, L"ThreadingModel", L"Both");
    RegCloseKey(key);
    if (FAILED(hr)) return hr;

    // Kunci ini cukup bagi ICreateDevEnum untuk menampilkan dan membuat kamera (CLSID + FriendlyName).
    hr = CreateKey(root, InstanceKey(), &key);
    if (FAILED(hr)) return hr;
    hr = SetString(key, L"CLSID", idcam::kClsidString);
    if (SUCCEEDED(hr)) hr = SetString(key, L"FriendlyName", idcam::kFriendlyName);
    RegCloseKey(key);
    return hr;
}

HRESULT ReadString(HKEY root, const std::wstring& path, const wchar_t* name, std::wstring* out)
{
    HKEY key = nullptr;
    LONG r = RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key);
    if (r != ERROR_SUCCESS) return HRESULT_FROM_WIN32(r);
    wchar_t buffer[MAX_PATH + 1] = {};
    DWORD bytes = MAX_PATH * sizeof(wchar_t);
    DWORD type = 0;
    r = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(buffer), &bytes);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) return HRESULT_FROM_WIN32(r);
    if (type != REG_SZ) return SELFREG_E_CLASS;
    *out = buffer;
    return S_OK;
}

/// Membaca ulang apa yang baru ditulis, supaya kegagalan yang tidak dilaporkan API (mis. virtualisasi atau kebijakan) tidak lolos.
HRESULT VerifyRegistration(HKEY root, const wchar_t* modulePath)
{
    std::wstring value;
    HRESULT hr = ReadString(root, ClassKey() + L"\\InprocServer32", nullptr, &value);
    if (FAILED(hr)) return hr;
    if (_wcsicmp(value.c_str(), modulePath) != 0) return SELFREG_E_CLASS;

    hr = ReadString(root, InstanceKey(), L"CLSID", &value);
    if (FAILED(hr)) return hr;
    if (_wcsicmp(value.c_str(), idcam::kClsidString) != 0) return SELFREG_E_CLASS;

    hr = ReadString(root, InstanceKey(), L"FriendlyName", &value);
    if (FAILED(hr)) return hr;
    return value == idcam::kFriendlyName ? S_OK : SELFREG_E_CLASS;
}

/// Data pemeta filter yang mungkin ditulis RegisterFilterData: kunci "Filter\\{clsid}" dan entri kategori filter lama (CLSID_LegacyAmFilterCategory).
/// Keduanya dinamai CLSID IDCam, jadi menghapusnya tidak menyentuh filter lain.
std::wstring FilterDataKey() { return std::wstring(L"Software\\Classes\\Filter\\") + idcam::kClsidString; }
std::wstring LegacyInstanceKey()
{
    return std::wstring(L"Software\\Classes\\CLSID\\{083863F1-70DE-11D0-BD40-00A0C911CE86}\\Instance\\") + idcam::kClsidString;
}

HRESULT RemoveRegistration(HKEY root)
{
    // Cabang dulu, kunci CLSID terakhir. Semua kunci dinamai CLSID IDCam. Kegagalan pertama dikembalikan, tetapi semua kunci tetap dicoba.
    HRESULT first = S_OK;
    const std::wstring keys[] = {InstanceKey(), LegacyInstanceKey(), FilterDataKey(), ClassKey()};
    for (const std::wstring& key : keys)
    {
        const HRESULT hr = DeleteTree(root, key);
        if (FAILED(hr) && SUCCEEDED(first)) first = hr;
    }
    return first;
}

/// Data filter (pin dan tipe media) lewat pemeta filter bawaan. IFilterMapper2 menulis lewat tampilan HKCR gabungan, jadi hive tujuannya tidak
/// dapat dipastikan; karena itu hanya dipakai saat mendaftar untuk semua pengguna. Entri perangkat sudah lengkap tanpa data ini
/// (ICreateDevEnum hanya butuh CLSID dan FriendlyName), sehingga kegagalan di sini dicatat dan dikembalikan ke pemanggil sebagai peringatan,
/// tetapi tidak membatalkan pendaftaran.
HRESULT RegisterFilterData()
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HRESULT hr = E_FAIL;
    IFilterMapper2* mapper = nullptr;
    hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_IFilterMapper2, reinterpret_cast<void**>(&mapper));
    if (SUCCEEDED(hr) && mapper != nullptr)
    {
        REGPINTYPES types = {&kMajorVideo, &kGuidNull};
        REGFILTERPINS pins = {const_cast<LPWSTR>(L"Capture"), FALSE, TRUE, FALSE, FALSE, nullptr, nullptr, 1, &types};
        REGFILTER2 filter = {};
        filter.dwVersion = 1;
        filter.dwMerit = kMeritDoNotUse;
        filter.cPins = 1;
        filter.rgPins = &pins;
        hr = mapper->RegisterFilter(idcam::kClsidVirtualCamera, idcam::kFriendlyName, nullptr, &CLSID_VideoInputDeviceCategory, nullptr, &filter);
        mapper->Release();
    }
    if (FAILED(hr)) Trace(L"IFilterMapper2::RegisterFilter gagal (data filter opsional tidak tertulis)", hr);
    if (SUCCEEDED(init)) CoUninitialize();
    return hr;
}

HRESULT RegisterIn(HKEY root)
{
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(g_module, path, MAX_PATH);
    if (length == 0) return HRESULT_FROM_WIN32(GetLastError());
    if (length >= MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);

    HRESULT hr = WriteRegistration(root, path);
    if (SUCCEEDED(hr)) hr = VerifyRegistration(root, path);
    if (FAILED(hr))
    {
        Trace(L"pendaftaran gagal; membatalkan kunci yang sudah ditulis", hr);
        RemoveRegistration(root);   // jangan tinggalkan pendaftaran setengah jadi
        return hr;
    }

    if (root == HKEY_LOCAL_MACHINE) RegisterFilterData();
    return S_OK;
}

HRESULT UnregisterIn(HKEY root)
{
    // Hanya menghapus kunci milik IDCam di hive yang diminta. Tidak memakai IFilterMapper2::UnregisterFilter, karena bekerja pada tampilan HKCR
    // gabungan dan dapat menghapus pendaftaran di hive lain.
    const HRESULT hr = RemoveRegistration(root);
    if (FAILED(hr)) Trace(L"pelepasan pendaftaran gagal", hr);
    return hr;
}
#endif

}  // namespace

namespace idcam {
#ifdef IDCAM_RUST_PIXELS
long ObjectCount() { return static_cast<long>(idcam_object_count()); }
void AddObject() { idcam_object_add(); }
void ReleaseObject() { idcam_object_release(); }
#else
long ObjectCount() { return g_objects.load(); }
void AddObject() { ++g_objects; }
void ReleaseObject() { --g_objects; }
#endif
}  // namespace idcam

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* ppv)
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_com_get(clsid, riid, ppv, 0, CreateFilter);
#else
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(clsid, idcam::kClsidVirtualCamera)) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
#endif
}

STDAPI DllCanUnloadNow()
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_com_can_unload();
#else
    return (g_objects.load() == 0 && g_locks.load() == 0) ? S_OK : S_FALSE;
#endif
}

HRESULT RegisterSelected(bool install, HKEY root)
{
#ifdef IDCAM_RUST_PIXELS
    const bool machine = root == HKEY_LOCAL_MACHINE;
    return idcam_ds_registration(g_module, install ? 1 : 0, machine ? 1 : 0);
#else
    return install ? RegisterIn(root) : UnregisterIn(root);
#endif
}

STDAPI DllRegisterServer() { return RegisterSelected(true, HKEY_CURRENT_USER); }
STDAPI DllUnregisterServer() { return RegisterSelected(false, HKEY_CURRENT_USER); }

// regsvr32 /n /i:machine idcam_vcam.dll        -> semua pengguna (administrator)
// regsvr32 /u /n /i:machine idcam_vcam.dll     -> lepas untuk semua pengguna
STDAPI DllInstall(BOOL install, LPCWSTR command)
{
    HKEY root = nullptr;
    if (command == nullptr || command[0] == L'\0' || _wcsicmp(command, L"user") == 0) root = HKEY_CURRENT_USER;
    else if (_wcsicmp(command, L"machine") == 0) root = HKEY_LOCAL_MACHINE;
    else return E_INVALIDARG;   // argumen tak dikenal tidak boleh diam-diam jatuh ke HKCU
    return RegisterSelected(install != FALSE, root);
}
