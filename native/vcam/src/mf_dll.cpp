// Titik masuk idcam_mfcam.dll: class factory COM dan registrasi.
//
// Berbeda dari filter DirectShow (HKCU atau HKLM), sumber Media Foundation dimuat oleh layanan Windows Frame Server (akun LocalService),
// yang tidak membaca HKCU pengguna. Karena itu registrasi COM-nya HANYA ke HKLM (butuh administrator) dan DLL harus berada di lokasi yang
// dapat dibaca LocalService (mis. C:\Program Files\IDCam\vcam), bukan di %LOCALAPPDATA%.
//
// Seperti dll_main.cpp: hasil setiap penulisan diperiksa dan dibaca ulang; bila gagal, kunci yang baru ditulis dibatalkan dan HRESULT kegagalan
// dikembalikan (kode keluar regsvr32 bukan nol). Registrasi tidak pernah dilaporkan sukses bila belum benar-benar tertulis.
#include <windows.h>
#include <mfidl.h>
#include <olectl.h>

#include <atomic>
#include <cwchar>
#include <new>
#include <string>

#include "mf_ids.h"
#include "mf_format.h"

#ifdef IDCAM_RUST_PIXELS
extern "C" intptr_t WINAPI idcam_object_count();
extern "C" void WINAPI idcam_object_add();
extern "C" void WINAPI idcam_object_release();
#endif

namespace idcam::mf {
namespace {
#ifndef IDCAM_RUST_PIXELS
std::atomic<long> g_objects{0};
#endif
}
#ifdef IDCAM_RUST_PIXELS
long ObjectCount() { return static_cast<long>(idcam_object_count()); }
void AddObject() { idcam_object_add(); }
void ReleaseObject() { idcam_object_release(); }
#else
long ObjectCount() { return g_objects.load(); }
void AddObject() { ++g_objects; }
void ReleaseObject() { --g_objects; }
#endif
}  // namespace idcam::mf

namespace {

HMODULE g_module = nullptr;
#ifdef IDCAM_RUST_PIXELS
using CreateCallback = HRESULT (WINAPI *)(IUnknown*, REFIID, void**);
extern "C" HRESULT WINAPI idcam_factory_get(REFIID, void**, CreateCallback);
extern "C" int WINAPI idcam_factory_unlocked();
extern "C" HRESULT WINAPI idcam_mf_registration(HMODULE, int);
extern "C" HRESULT WINAPI idcam_com_get(REFCLSID, REFIID, void**, int, CreateCallback);
extern "C" HRESULT WINAPI idcam_com_can_unload();
HRESULT WINAPI CreateSource(IUnknown*, REFIID iid, void** out)
{
    if (IsEqualIID(iid, IID_IMFActivate)) return idcam::mf::CreateActivate(iid, out);
    return idcam::mf::CreateMediaSource(iid, out);
}
#else
std::atomic<long> g_locks{0};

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
        // Frame Server dapat meminta IMFActivate atau langsung sumber media; keduanya didukung.
        if (IsEqualIID(riid, IID_IMFActivate)) return idcam::mf::CreateActivate(riid, ppv);
        return idcam::mf::CreateMediaSource(riid, ppv);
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
std::wstring ClassKey() { return std::wstring(L"Software\\Classes\\CLSID\\") + idcam::mf::kClsidString; }

HRESULT SetString(HKEY key, const wchar_t* name, const wchar_t* value)
{
    const DWORD bytes = static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t));
    return HRESULT_FROM_WIN32(RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value), bytes));
}

HRESULT ReadString(const std::wstring& path, const wchar_t* name, std::wstring* out)
{
    HKEY key = nullptr;
    LONG r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key);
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

HRESULT RemoveRegistration()
{
    const LONG r = RegDeleteTreeW(HKEY_LOCAL_MACHINE, ClassKey().c_str());
    if (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND || r == ERROR_PATH_NOT_FOUND) return S_OK;
    return HRESULT_FROM_WIN32(r);
}

HRESULT WriteRegistration(const wchar_t* modulePath)
{
    HKEY key = nullptr;
    LONG r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, ClassKey().c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (r != ERROR_SUCCESS) return HRESULT_FROM_WIN32(r);   // ERROR_ACCESS_DENIED bila bukan administrator
    HRESULT hr = SetString(key, nullptr, idcam::mf::kFriendlyName);
    RegCloseKey(key);
    if (FAILED(hr)) return hr;

    const std::wstring inproc = ClassKey() + L"\\InprocServer32";
    r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, inproc.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (r != ERROR_SUCCESS) return HRESULT_FROM_WIN32(r);
    hr = SetString(key, nullptr, modulePath);
    if (SUCCEEDED(hr)) hr = SetString(key, L"ThreadingModel", L"Both");
    RegCloseKey(key);
    return hr;
}

HRESULT VerifyRegistration(const wchar_t* modulePath)
{
    std::wstring value;
    HRESULT hr = ReadString(ClassKey() + L"\\InprocServer32", nullptr, &value);
    if (FAILED(hr)) return hr;
    if (_wcsicmp(value.c_str(), modulePath) != 0) return SELFREG_E_CLASS;
    hr = ReadString(ClassKey() + L"\\InprocServer32", L"ThreadingModel", &value);
    if (FAILED(hr)) return hr;
    return _wcsicmp(value.c_str(), L"Both") == 0 ? S_OK : SELFREG_E_CLASS;
}

#endif
}  // namespace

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
    return idcam_com_get(clsid, riid, ppv, 1, CreateSource);
#else
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(clsid, idcam::mf::kClsidMediaSource)) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
#endif
}

STDAPI DllCanUnloadNow()
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_com_can_unload();
#else
    return (idcam::mf::ObjectCount() == 0 && g_locks.load() == 0) ? S_OK : S_FALSE;
#endif
}

STDAPI DllRegisterServer()
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_mf_registration(g_module, 1);
#else
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(g_module, path, MAX_PATH);
    if (length == 0) return HRESULT_FROM_WIN32(GetLastError());
    if (length >= MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);

    HRESULT hr = WriteRegistration(path);
    if (SUCCEEDED(hr)) hr = VerifyRegistration(path);
    if (FAILED(hr))
    {
        OutputDebugStringW(L"IDCam mfcam: pendaftaran gagal; membatalkan kunci yang sudah ditulis\n");
        RemoveRegistration();   // jangan tinggalkan pendaftaran setengah jadi
    }
    return hr;
#endif
}

STDAPI DllUnregisterServer()
{
#ifdef IDCAM_RUST_PIXELS
    return idcam_mf_registration(g_module, 0);
#else
    return RemoveRegistration();
#endif
}
