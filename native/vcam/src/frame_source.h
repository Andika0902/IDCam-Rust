// Sumber frame sisi filter: membuka memori bersama IDCam (hanya-baca) dan membungkusnya dengan FrameReader.
#pragma once

#include <windows.h>
#include <cstdio>

#include "frame_reader.h"
#include "protocol.h"

namespace idcam {

class FrameSource
{
public:
    FrameSource() = default;
    FrameSource(const FrameSource&) = delete;
    FrameSource& operator=(const FrameSource&) = delete;
    ~FrameSource() { Close(); }

    bool IsOpen() const { return view_ != nullptr; }
    bool IsGlobal() const { return IsOpen() && isGlobal_; }
    const wchar_t* MappingScope() const { return !IsOpen() ? L"none" : (isGlobal_ ? L"Global" : L"Local"); }
    FrameReader& Reader() { return reader_; }
    const FrameReader& Reader() const { return reader_; }

    /// Mencoba membuka memori bersama. False bila IDCam belum membuatnya (normal saat kamera IDCam belum menyala).
    bool TryOpen()
    {
        const uint32_t now = static_cast<uint32_t>(GetTickCount64());
        if (IsOpen() && isGlobal_ && reader_.Healthy(now)) return true;

        // Mapping Local dari versi lama tidak valid untuk consumer lintas sesi.
        // Tutup mapping apa pun yang bukan Global dan tunggu broker menyediakan section v2.
        if (IsOpen()) Close();
        return TryOpenNamed(kSharedMemoryName, true);
    }

    void Close()
    {
        reader_.Detach();
        if (view_ != nullptr) UnmapViewOfFile(view_);
        if (map_ != nullptr) CloseHandle(map_);
        view_ = nullptr;
        map_ = nullptr;
        isGlobal_ = false;
    }

private:
    // Setiap kegagalan dicatat ke OutputDebugString (DebugView) dengan sebab yang dapat dibedakan; pesan yang sama tidak diulang pada percobaan
    // berikutnya (pembuka dicoba tiap 500 ms) agar log tidak banjir.
    void Log(const wchar_t* name, const wchar_t* what, DWORD error)
    {
        const uint64_t key = (static_cast<uint64_t>(error) << 8) ^ static_cast<uint64_t>(what[0]) ^ (static_cast<uint64_t>(name[0]) << 4);
        if (key == lastLogKey_) return;
        lastLogKey_ = key;
        wchar_t message[384] = {};
        swprintf_s(message, L"[IDCam DS] %ls: %ls (Win32=%lu)\n", name, what, error);
        OutputDebugStringW(message);
    }

    bool TryOpenNamed(const wchar_t* name, bool global)
    {
        HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (map == nullptr)
        {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND) Log(name, L"mapping tidak ditemukan (IDCam belum menulis)", error);
            else if (error == ERROR_ACCESS_DENIED) Log(name, L"akses ditolak (ACL mapping tidak mengizinkan baca bagi proses ini)", error);
            else Log(name, L"mapping tidak dapat dibuka", error);
            return false;
        }
        void* view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr)
        {
            Log(name, L"MapViewOfFile gagal", GetLastError());
            CloseHandle(map);
            return false;
        }
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(view, &info, sizeof(info)) == 0 || !reader_.Attach(static_cast<const uint8_t*>(view), info.RegionSize))
        {
            Log(name, L"header tidak valid, versi tidak cocok, atau ukuran mapping terlalu kecil", 0);
            UnmapViewOfFile(view);
            CloseHandle(map);
            return false;
        }
        if (!reader_.Healthy(static_cast<uint32_t>(GetTickCount64())))
        {
            Log(name, L"mapping terbuka tetapi writer tidak aktif atau frame stale", 0);
            reader_.Detach();
            UnmapViewOfFile(view);
            CloseHandle(map);
            return false;
        }
        Log(name, L"mapping aktif dan frame feed sehat", 0);
        map_ = map;
        view_ = view;
        isGlobal_ = global;
        lastLogKey_ = 0;
        return true;
    }

    uint64_t lastLogKey_ = 0;
    HANDLE map_ = nullptr;
    void* view_ = nullptr;
    bool isGlobal_ = false;
    FrameReader reader_;
};

}  // namespace idcam
