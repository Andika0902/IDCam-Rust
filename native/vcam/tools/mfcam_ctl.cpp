// idcam_mfcam_ctl.exe: pasang, lepas, periksa, dan uji kamera virtual Media Foundation IDCam (Windows 11).
//
//   idcam_mfcam_ctl status                 periksa OS, API, registrasi COM, dan enumerasi (tidak mengubah apa pun)
//   idcam_mfcam_ctl install [--dll <path>] [--defer-probe] administrator: daftarkan COM dan buat kamera virtual
//   idcam_mfcam_ctl uninstall              administrator: lepas kamera virtual dan hapus registrasi COM
//   idcam_mfcam_ctl probe                  buka kamera lewat Windows Frame Server (seperti aplikasi lain) dan baca sampel
//   idcam_mfcam_ctl selftest [--dll <path>] uji kontrak sumber media secara in-proc
//
// Kode keluar: 0 = sukses (atau registrasi terlihat saat --defer-probe); 1 = pemeriksaan gagal; 2 = argumen/izin salah; 3 = OS/API tidak mendukung.
// Default install memverifikasi sampel Frame Server. --defer-probe hanya untuk deployment sebelum IDCam mulai streaming.
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "../src/mf_format.h"
#include "../src/mf_ids.h"
#include "mfcam_selftest.h"

using Microsoft::WRL::ComPtr;

namespace {

using PfnCreateVirtualCamera = HRESULT(WINAPI*)(MFVirtualCameraType, MFVirtualCameraLifetime, MFVirtualCameraAccess, LPCWSTR, LPCWSTR, const GUID*, ULONG, IMFVirtualCamera**);

std::wstring ExeDirectory()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    const size_t slash = s.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : s.substr(0, slash);
}

std::wstring ArgValue(int argc, wchar_t** argv, const wchar_t* name)
{
    for (int i = 2; i + 1 < argc; i++)
        if (_wcsicmp(argv[i], name) == 0) return argv[i + 1];
    return L"";
}

bool HasFlag(int argc, wchar_t** argv, const wchar_t* name)
{
    for (int i = 2; i < argc; i++)
        if (_wcsicmp(argv[i], name) == 0) return true;
    return false;
}

bool IsElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != 0 && elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

DWORD WindowsBuild()
{
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) return 0;
    const auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (fn == nullptr) return 0;
    OSVERSIONINFOW info = {};
    info.dwOSVersionInfoSize = sizeof(info);
    return fn(&info) == 0 ? info.dwBuildNumber : 0;
}

/// MFCreateVirtualCamera dimuat dinamis supaya alat ini tetap berjalan (dan melapor) di Windows yang tidak memilikinya.
PfnCreateVirtualCamera LoadCreateVirtualCamera()
{
    const HMODULE module = LoadLibraryW(L"mfsensorgroup.dll");
    if (module == nullptr) return nullptr;
    return reinterpret_cast<PfnCreateVirtualCamera>(GetProcAddress(module, "MFCreateVirtualCamera"));
}

/// True bila Media Foundation Virtual Camera tersedia. Syarat: Windows 11 (build >= 22000) DAN fungsi ada. Alasan dicetak.
bool CheckSupport(PfnCreateVirtualCamera* fn)
{
    const DWORD build = WindowsBuild();
    std::wprintf(L"  Windows build        : %lu\n", build);
    if (build < 22000)
    {
        std::wprintf(L"  MFCreateVirtualCamera: TIDAK TERSEDIA (butuh Windows 11, build >= 22000). Gunakan backend DirectShow.\n");
        return false;
    }
    *fn = LoadCreateVirtualCamera();
    std::wprintf(L"  MFCreateVirtualCamera: %ls\n", *fn != nullptr ? L"tersedia" : L"TIDAK ditemukan di mfsensorgroup.dll");
    return *fn != nullptr;
}

std::wstring RegisteredDllPath()
{
    std::wstring key = std::wstring(L"Software\\Classes\\CLSID\\") + idcam::mf::kClsidString + L"\\InprocServer32";
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return L"";
    wchar_t buffer[MAX_PATH + 1] = {};
    DWORD bytes = MAX_PATH * sizeof(wchar_t);
    DWORD type = 0;
    const LONG r = RegQueryValueExW(k, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(buffer), &bytes);
    RegCloseKey(k);
    return (r == ERROR_SUCCESS && type == REG_SZ) ? buffer : L"";
}

bool FileExists(const std::wstring& path)
{
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

/// Daftar kamera video yang terlihat lewat Media Foundation (jalur yang dipakai Windows Camera, Chrome MF, Teams, dll).
std::vector<std::wstring> EnumerateCameraNames(std::vector<ComPtr<IMFActivate>>* activates = nullptr)
{
    std::vector<std::wstring> names;
    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 1))) return names;
    attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFEnumDeviceSources(attributes.Get(), &devices, &count))) return names;
    for (UINT32 i = 0; i < count; i++)
    {
        LPWSTR name = nullptr;
        UINT32 length = 0;
        if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length)) && name != nullptr)
        {
            names.emplace_back(name);
            CoTaskMemFree(name);
        }
        else names.emplace_back(L"");
        if (activates != nullptr) activates->emplace_back(devices[i]);
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    return names;
}

int FindIdCam(const std::vector<std::wstring>& names)
{
    const std::wstring expected = idcam::mf::kFriendlyName;
    const std::wstring platformSuffix = L" Windows Virtual Camera";
    for (size_t i = 0; i < names.size(); i++)
    {
        // MFCreateVirtualCamera menambahkan suffix resmi ini ke FriendlyName.
        // Cocokkan nama dasar saja jika diikuti suffix persis; jangan cocokkan prefix kamera lain.
        if (_wcsicmp(names[i].c_str(), expected.c_str()) == 0) return static_cast<int>(i);
        if (names[i].size() > expected.size() && _wcsnicmp(names[i].c_str(), expected.c_str(), expected.size()) == 0)
        {
            std::wstring suffix = names[i].substr(expected.size());
            while (!suffix.empty() && (suffix.front() == L' ' || suffix.front() == L'(' || suffix.front() == L')' || suffix.front() == L'-' || suffix.front() == L':')) suffix.erase(suffix.begin());
            while (!suffix.empty() && (suffix.back() == L' ' || suffix.back() == L'(' || suffix.back() == L')' || suffix.back() == L'-' || suffix.back() == L':')) suffix.pop_back();
            if (_wcsicmp(suffix.c_str(), platformSuffix.c_str() + 1) == 0) return static_cast<int>(i);
        }
    }
    return -1;
}

/// Membuka kamera IDCam lewat Frame Server dan membaca sampel. True bila minimal <paramref name="wanted"/> sampel diterima.
bool ProbeThroughFrameServer(int wanted, int timeoutMs)
{
    std::vector<ComPtr<IMFActivate>> activates;
    const std::vector<std::wstring> names = EnumerateCameraNames(&activates);
    const int index = FindIdCam(names);
    if (index < 0)
    {
        std::wprintf(L"  probe: kamera \"%ls\" tidak terlihat oleh Media Foundation.\n", idcam::mf::kFriendlyName);
        return false;
    }

    ComPtr<IMFMediaSource> source;
    HRESULT hr = activates[static_cast<size_t>(index)]->ActivateObject(IID_PPV_ARGS(&source));
    if (FAILED(hr))
    {
        std::wprintf(L"  probe: ActivateObject gagal (0x%08lX)\n", static_cast<unsigned long>(hr));
        return false;
    }
    std::wprintf(L"  probe: ActivateObject berhasil\n");

    // Gunakan source reader tanpa video-processing MFT. Kamera sudah menawarkan
    // tipe native NV12/YUY2/RGB32; probe tidak perlu meminta konversi format.
    // Mengaktifkan MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING dapat memasukkan
    // video processor MFT dan memunculkan MF_E_HW_MFT_FAILED_START_STREAMING.
    ComPtr<IMFSourceReader> reader;
    hr = MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader);
    if (FAILED(hr))
    {
        std::wprintf(L"  probe: MFCreateSourceReaderFromMediaSource gagal (0x%08lX)\n", static_cast<unsigned long>(hr));
        source->Shutdown();
        return false;
    }
    std::wprintf(L"  probe: Source Reader dibuat tanpa video-processing MFT\n");

    int received = 0;
    LONGLONG firstTime = 0, lastTime = 0;
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    while (received < wanted && GetTickCount64() < deadline)
    {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(hr))
        {
            std::wprintf(L"  probe: ReadSample gagal setelah %d sampel (0x%08lX)\n", received, static_cast<unsigned long>(hr));
            break;
        }
        if ((flags & MF_SOURCE_READERF_ERROR) != 0 || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) break;
        if (sample == nullptr) continue;
        if (received == 0) firstTime = timestamp;
        lastTime = timestamp;
        received++;
    }
    reader.Reset();   // lepaskan source reader sebelum menutup sumber media
    source->Shutdown();

    std::wprintf(L"  probe: %d sampel diterima lewat Frame Server (rentang cap waktu %.1f ms)\n", received, (lastTime - firstTime) / 10000.0);
    return received >= wanted;
}

int CmdStatus()
{
    std::wprintf(L"IDCam Media Foundation Virtual Camera - status\n");
    PfnCreateVirtualCamera fn = nullptr;
    const bool supported = CheckSupport(&fn);
    std::wprintf(L"  Administrator        : %ls\n", IsElevated() ? L"ya" : L"tidak");

    const std::wstring registered = RegisteredDllPath();
    std::wprintf(L"  COM (HKLM) %ls: %ls\n", idcam::mf::kClsidString, registered.empty() ? L"TIDAK terdaftar" : registered.c_str());
    const bool dllOk = !registered.empty() && FileExists(registered);
    if (!registered.empty()) std::wprintf(L"  Berkas DLL           : %ls\n", dllOk ? L"ada" : L"HILANG");

    bool visible = false;
    if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)))
    {
        const std::vector<std::wstring> names = EnumerateCameraNames();
        visible = FindIdCam(names) >= 0;
        std::wprintf(L"  Terlihat di MF       : %ls (%zu kamera video)\n", visible ? L"ya" : L"tidak", names.size());
        for (const auto& name : names) std::wprintf(L"    - %ls\n", name.c_str());
        MFShutdown();
    }
    return (supported && dllOk && visible) ? 0 : (supported ? 1 : 3);
}

bool IsUnderUserProfile(const std::wstring& path)
{
    wchar_t users[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"SystemDrive", users, MAX_PATH);
    std::wstring prefix = (n > 0 ? std::wstring(users) : std::wstring(L"C:")) + L"\\Users\\";
    return path.size() >= prefix.size() && _wcsnicmp(path.c_str(), prefix.c_str(), prefix.size()) == 0;
}

HRESULT CreateCamera(PfnCreateVirtualCamera fn, ComPtr<IMFVirtualCamera>* camera)
{
    // Biarkan platform mendaftarkan semua kategori standar (VIDEO_CAMERA, VIDEO, CAPTURE).
    // Membatasi hanya VIDEO_CAMERA + CAPTURE membuat sebagian klien yang mencari KSCATEGORY_VIDEO tidak menemukan perangkat.
    return fn(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System, MFVirtualCameraAccess_AllUsers, idcam::mf::kFriendlyName, idcam::mf::kClsidString,
              nullptr, 0, camera->GetAddressOf());
}

int CmdInstall(int argc, wchar_t** argv)
{
    std::wprintf(L"IDCam Media Foundation Virtual Camera - install\n");
    PfnCreateVirtualCamera fn = nullptr;
    if (!CheckSupport(&fn)) return 3;
    if (!IsElevated())
    {
        std::wprintf(L"  GAGAL: butuh administrator (registrasi HKLM dan kamera AllUsers).\n");
        return 2;
    }

    std::wstring dll = ArgValue(argc, argv, L"--dll");
    if (dll.empty()) dll = ExeDirectory() + L"\\idcam_mfcam.dll";
    wchar_t full[MAX_PATH] = {};
    if (GetFullPathNameW(dll.c_str(), MAX_PATH, full, nullptr) == 0 || !FileExists(full))
    {
        std::wprintf(L"  GAGAL: DLL tidak ditemukan: %ls\n", dll.c_str());
        return 2;
    }
    if (IsUnderUserProfile(full))
    {
        std::wprintf(L"  GAGAL: DLL berada di profil pengguna (%ls). Frame Server (LocalService) harus dapat membacanya; pasang ke Program Files.\n", full);
        return 2;
    }

    // 1) Registrasi COM lewat DllRegisterServer milik DLL itu sendiri (menulis, membaca ulang, dan membatalkan bila gagal).
    const HMODULE module = LoadLibraryW(full);
    if (module == nullptr)
    {
        std::wprintf(L"  GAGAL: LoadLibrary (%lu)\n", GetLastError());
        return 1;
    }
    const auto registerServer = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(module, "DllRegisterServer"));
    HRESULT hr = registerServer != nullptr ? registerServer() : E_NOTIMPL;
    FreeLibrary(module);
    if (FAILED(hr))
    {
        std::wprintf(L"  GAGAL: DllRegisterServer (0x%08lX)\n", static_cast<unsigned long>(hr));
        return 1;
    }
    std::wprintf(L"  COM terdaftar        : %ls\n", full);

    // 2) Kamera virtual persisten (System) untuk semua pengguna.
    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr))
    {
        std::wprintf(L"  GAGAL: MFStartup (0x%08lX); membatalkan registrasi COM.\n", static_cast<unsigned long>(hr));
        const HMODULE rollback = LoadLibraryW(full);
        if (rollback != nullptr)
        {
            const auto unregisterServer = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(rollback, "DllUnregisterServer"));
            if (unregisterServer != nullptr) unregisterServer();
            FreeLibrary(rollback);
        }
        return 1;
    }
    ComPtr<IMFVirtualCamera> camera;
    hr = CreateCamera(fn, &camera);
    if (SUCCEEDED(hr)) hr = camera->Start(nullptr);
    if (FAILED(hr))
    {
        std::wprintf(L"  GAGAL: pembuatan/Start kamera virtual (0x%08lX). Registrasi COM dibatalkan.\n", static_cast<unsigned long>(hr));
        bool safeToUnregister = true;
        if (camera != nullptr)
        {
            const HRESULT removed = camera->Remove();
            camera->Shutdown();
            safeToUnregister = SUCCEEDED(removed);
            if (FAILED(removed)) std::wprintf(L"  Rollback Remove gagal (0x%08lX); COM dipertahankan.\n", static_cast<unsigned long>(removed));
        }
        if (safeToUnregister)
        {
            const HMODULE again = LoadLibraryW(full);
            if (again != nullptr)
            {
                const auto unregisterServer = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(again, "DllUnregisterServer"));
                if (unregisterServer != nullptr) unregisterServer();
                FreeLibrary(again);
            }
        }
        MFShutdown();
        return 1;
    }
    camera->Shutdown();   // melepas objek; kamera System tetap terdaftar
    camera.Reset();
    std::wprintf(L"  Kamera virtual dibuat: %ls\n", idcam::mf::kFriendlyName);

    // 3) Kamera harus terlihat. Probe sampel bisa ditunda untuk deployment awal,
    // karena pada tahap instalasi aplikasi IDCam dan kamera ponsel belum tentu sedang streaming.
    bool visible = false;
    for (int i = 0; i < 25 && !visible; i++)
    {
        visible = FindIdCam(EnumerateCameraNames()) >= 0;
        if (!visible) Sleep(200);
    }
    std::wprintf(L"  Terlihat di MF       : %ls\n", visible ? L"ya" : L"TIDAK");
    const bool deferProbe = HasFlag(argc, argv, L"--defer-probe");
    if (visible && deferProbe)
    {
        MFShutdown();
        std::wprintf(L"  PROBE DITUNDA: nyalakan streaming IDCam, lalu jalankan idcam_mfcam_ctl.exe probe.\n");
        std::wprintf(L"  HASIL: kamera terdaftar dan terlihat; aliran frame belum diverifikasi.\n");
        return 0;
    }
    const bool streaming = visible && ProbeThroughFrameServer(10, 10000);
    MFShutdown();

    if (!visible || !streaming)
    {
        std::wprintf(L"  HASIL: GAGAL. Kamera tidak lolos verifikasi; melakukan rollback registrasi kamera dan COM.\n"
                     L"         Periksa Event Viewer > Applications and Services > Microsoft > Windows > Frame Server sebelum mencoba lagi.\n");
        bool safeToUnregister = false;
        if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)))
        {
            ComPtr<IMFVirtualCamera> rollbackCamera;
            const HRESULT createHr = CreateCamera(fn, &rollbackCamera);
            if (SUCCEEDED(createHr))
            {
                const HRESULT removeHr = rollbackCamera->Remove();
                safeToUnregister = SUCCEEDED(removeHr);
                if (FAILED(removeHr)) std::wprintf(L"  Rollback Remove gagal (0x%08lX); COM dipertahankan.\n", static_cast<unsigned long>(removeHr));
                rollbackCamera->Shutdown();
            }
            MFShutdown();
        }
        if (safeToUnregister)
        {
            const HMODULE rollbackModule = LoadLibraryW(full);
            if (rollbackModule != nullptr)
            {
                const auto unregisterServer = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(rollbackModule, "DllUnregisterServer"));
                if (unregisterServer != nullptr) unregisterServer();
                FreeLibrary(rollbackModule);
            }
        }
        else std::wprintf(L"  Registrasi COM dipertahankan untuk mencegah perangkat yatim.\n");
        return 1;
    }
    std::wprintf(L"  HASIL: OK (kamera terlihat dan mengirim sampel lewat Frame Server).\n");
    return 0;
}

int CmdUninstall()
{
    std::wprintf(L"IDCam Media Foundation Virtual Camera - uninstall\n");
    PfnCreateVirtualCamera fn = nullptr;
    const bool supported = CheckSupport(&fn);
    if (!IsElevated())
    {
        std::wprintf(L"  GAGAL: butuh administrator.\n");
        return 2;
    }

    int exitCode = 0;
    bool safeToUnregister = !supported; // pada OS tanpa API MF, kamera MF tidak dapat aktif
    if (supported)
    {
        const HRESULT startup = MFStartup(MF_VERSION, MFSTARTUP_LITE);
        if (FAILED(startup))
        {
            std::wprintf(L"  MFStartup gagal (0x%08lX); registrasi COM dipertahankan agar perangkat tidak menjadi yatim.\n", static_cast<unsigned long>(startup));
            return 1;
        }
        // Remove membutuhkan objek kamera; membuat ulang dengan parameter yang sama menunjuk ke kamera System yang ada.
        ComPtr<IMFVirtualCamera> camera;
        const HRESULT hr = CreateCamera(fn, &camera);
        if (SUCCEEDED(hr))
        {
            const HRESULT removed = camera->Remove();
            camera->Shutdown();
            std::wprintf(L"  Remove kamera virtual: 0x%08lX\n", static_cast<unsigned long>(removed));
            safeToUnregister = SUCCEEDED(removed);
            if (FAILED(removed)) exitCode = 1;
        }
        else
        {
            std::wprintf(L"  Pembuatan objek kamera untuk Remove gagal (0x%08lX); registrasi COM dipertahankan.\n", static_cast<unsigned long>(hr));
            exitCode = 1;
        }
        MFShutdown();
    }

    const std::wstring registered = RegisteredDllPath();
    if (!safeToUnregister)
    {
        std::wprintf(L"  Registrasi COM tidak dilepas karena kamera gagal dihapus.\n");
    }
    else if (!registered.empty())
    {
        const HMODULE module = LoadLibraryW(registered.c_str());
        HRESULT hr = E_FAIL;
        if (module != nullptr)
        {
            const auto unregisterServer = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(module, "DllUnregisterServer"));
            if (unregisterServer != nullptr) hr = unregisterServer();
            FreeLibrary(module);
        }
        if (FAILED(hr))
        {
            // DLL hilang atau tidak bisa dimuat: hapus kunci milik IDCam langsung (dinamai CLSID IDCam, tidak menyentuh yang lain).
            const std::wstring key = std::wstring(L"Software\\Classes\\CLSID\\") + idcam::mf::kClsidString;
            const LONG r = RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
            hr = (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND) ? S_OK : HRESULT_FROM_WIN32(r);
        }
        std::wprintf(L"  Registrasi COM dilepas: 0x%08lX\n", static_cast<unsigned long>(hr));
        if (FAILED(hr)) exitCode = 1;
    }
    std::wprintf(exitCode == 0 ? L"  HASIL: OK\n" : L"  HASIL: sebagian gagal\n");
    return exitCode;
}

int CmdProbe()
{
    std::wprintf(L"IDCam Media Foundation Virtual Camera - probe (lewat Frame Server)\n");
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return 1;
    const bool ok = ProbeThroughFrameServer(10, 10000);
    MFShutdown();
    std::wprintf(ok ? L"  HASIL: OK\n" : L"  HASIL: GAGAL\n");
    return ok ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int code = 2;
    if (argc < 2)
    {
        std::wprintf(L"Pemakaian: idcam_mfcam_ctl status | install [--dll path] [--defer-probe] | uninstall | probe | selftest [--dll path]\n");
    }
    else if (_wcsicmp(argv[1], L"status") == 0) code = CmdStatus();
    else if (_wcsicmp(argv[1], L"install") == 0) code = CmdInstall(argc, argv);
    else if (_wcsicmp(argv[1], L"uninstall") == 0) code = CmdUninstall();
    else if (_wcsicmp(argv[1], L"probe") == 0) code = CmdProbe();
    else if (_wcsicmp(argv[1], L"selftest") == 0)
    {
        std::wstring dll = ArgValue(argc, argv, L"--dll");
        if (dll.empty()) dll = ExeDirectory() + L"\\idcam_mfcam.dll";
        code = RunMfSelfTest(dll.c_str()) == 0 ? 0 : 1;
    }
    else std::wprintf(L"Perintah tidak dikenal: %ls\n", argv[1]);
    if (SUCCEEDED(com)) CoUninitialize();
    return code;
}
