// Umpan frame sisi Windows untuk backend Media Foundation: membuka bagian memori bersama IDCam (hanya-baca) dan membungkusnya dengan FrameReader.
// Pembaca, protokol, dan nama bagian sama dengan filter DirectShow (FrameSource di frame_source.h); tidak ada jalur data kedua.
#pragma once

#include <windows.h>
#include <cstdio>

#include "frame_reader.h"
#include "mf_renderer.h"
#include "protocol.h"

namespace idcam::mf {

class MappingFeed final : public IFrameFeed
{
public:
    MappingFeed() = default;
    MappingFeed(const MappingFeed&) = delete;
    MappingFeed& operator=(const MappingFeed&) = delete;
    ~MappingFeed() override { Close(); }

    bool IsOpen() const override { return view_ != nullptr; }
    FrameReader& Reader() override { return reader_; }

    /// Hanya namespace Global broker yang dipakai pada produksi. Override environment tersedia khusus pengujian.
    bool TryOpen() override
    {
        const uint32_t now = static_cast<uint32_t>(GetTickCount64());
        if (IsOpen() && reader_.Healthy(now)) return true;
        if (IsOpen()) Close();

        wchar_t overrideName[256] = {};
        const DWORD n = GetEnvironmentVariableW(L"IDCAM_VCAM_SHM_NAME", overrideName, 256);
        if (n > 0 && n < 256 && TryOpenNamed(overrideName, false)) return true;
        return TryOpenNamed(kSharedMemoryName, true);
    }

    void Close() override
    {
        reader_.Detach();
        if (view_ != nullptr) UnmapViewOfFile(view_);
        if (map_ != nullptr) CloseHandle(map_);
        view_ = nullptr;
        map_ = nullptr;
        isGlobal_ = false;
    }

private:
    void Log(const wchar_t* name, const wchar_t* reason, DWORD error)
    {
        const uint64_t key = (static_cast<uint64_t>(error) << 16) ^ static_cast<uint64_t>(reason[0]) ^ (static_cast<uint64_t>(name[0]) << 8);
        const uint32_t now = static_cast<uint32_t>(GetTickCount64());
        if (key == lastLogKey_ && static_cast<uint32_t>(now - lastLogTick_) < 5000) return;
        lastLogKey_ = key;
        lastLogTick_ = now;
        wchar_t message[384] = {};
        swprintf_s(message, L"[IDCam MF] %ls: %ls (Win32=%lu)\n", name, reason, error);
        OutputDebugStringW(message);
    }

    bool TryOpenNamed(const wchar_t* name, bool global)
    {
        HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (map == nullptr)
        {
            const DWORD error = GetLastError();
            Log(name, L"OpenFileMapping gagal", error);
            return false;
        }
        void* view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr)
        {
            const DWORD error = GetLastError();
            Log(name, L"MapViewOfFile gagal", error);
            CloseHandle(map);
            return false;
        }
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(view, &info, sizeof(info)) == 0 || !reader_.Attach(static_cast<const uint8_t*>(view), info.RegionSize))
        {
            Log(name, L"header/protokol tidak valid atau ukuran mapping terlalu kecil", 0);
            UnmapViewOfFile(view);
            CloseHandle(map);
            return false;
        }
        if (!reader_.Healthy(static_cast<uint32_t>(GetTickCount64())))
        {
            Log(name, L"writer tidak aktif atau frame stale", 0);
            reader_.Detach();
            UnmapViewOfFile(view);
            CloseHandle(map);
            return false;
        }
        Log(name, L"mapping aktif dan frame feed sehat", 0);
        map_ = map;
        view_ = view;
        isGlobal_ = global;
        return true;
    }

    HANDLE map_ = nullptr;
    void* view_ = nullptr;
    bool isGlobal_ = false;
    uint64_t lastLogKey_ = 0;
    uint32_t lastLogTick_ = 0;
    FrameReader reader_;
};

}  // namespace idcam::mf
