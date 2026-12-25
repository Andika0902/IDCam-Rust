// Pembaca frame dari blok memori bersama (lihat protocol.h). Murni: hanya bekerja pada pointer, tanpa Windows API, sehingga bisa diuji di mana saja.
#pragma once

#ifdef IDCAM_RUST_PIXELS
#include "rust_frame_reader.h"
#else

#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

#include "protocol.h"

namespace idcam {

class FrameReader
{
public:
    enum class Result
    {
        NoFrame,     // penulis belum pernah menulis frame (atau data tidak valid)
        Unchanged,   // tidak ada frame baru sejak pembacaan terakhir; <dst> masih berisi frame terakhir
        Updated,     // frame baru berhasil disalin ke <dst>
        Torn         // penulis menimpa slot saat disalin berulang kali; pakai frame sebelumnya
    };

    /// Memeriksa kepala blok (magic, versi, kapasitas). Blok harus tetap valid selama pembaca dipakai.
    bool Attach(const uint8_t* base, size_t size)
    {
        Detach();
        if (base == nullptr || size < kTotalSize) return false;
        if (Load32(base, kOffMagic) != kMagic || Load32(base, kOffVersion) != kVersion) return false;
        if (Load32(base, kOffSlotCount) != kSlotCount || Load32(base, kOffSlotCapacity) != kSlotCapacity || Load32(base, kOffHeaderSize) != kHeaderSize) return false;
        base_ = base;
        return true;
    }

    void Detach()
    {
        base_ = nullptr;
        haveCounter_ = false;
        lastCounter_ = 0;
    }

    bool IsAttached() const { return base_ != nullptr; }

    /// Penulis hidup bila menandai active dan detaknya belum lewat batas waktu. nowMs = 32 bit rendah GetTickCount64().
    bool WriterAlive(uint32_t nowMs) const
    {
        if (base_ == nullptr) return false;
        if (Load32(base_, kOffActive) != 1) return false;
        const uint32_t beat = Load32(base_, kOffHeartbeat);
        return static_cast<uint32_t>(nowMs - beat) <= kWriterTimeoutMs;
    }

    uint32_t NominalFps() const { return base_ == nullptr ? 0 : Load32(base_, kOffFps); }
    uint32_t LatestFrameCounter() const { return base_ == nullptr ? 0 : Load32(base_, kOffFrameCounter); }

    /// Batas umur (ms) sebelum frame dianggap basi untuk frame rate nominal <paramref name="fps"/> (0 = tidak diketahui -> 30).
    static constexpr uint32_t StaleThresholdMs(uint32_t fps)
    {
        const uint32_t f = (fps == 0 || fps > 240) ? 30u : fps;
        const uint32_t ms = kStaleFrames * 1000u / f;
        return ms < kStaleMinMs ? kStaleMinMs : (ms > kStaleMaxMs ? kStaleMaxMs : ms);
    }

    /// Umur frame terbaru yang utuh, dari timestamp slotnya (bukan detak penulis; detak tidak memperpanjang umur frame lama).
    /// False bila belum pernah ada frame. nowMs = 32 bit rendah GetTickCount64(); selisih modulo 2^32, nilai negatif kecil (selisih jam) dianggap 0.
    bool LatestFrameAgeMs(uint32_t nowMs, uint32_t& ageMs) const
    {
        ageMs = 0;
        if (base_ == nullptr || Load32(base_, kOffFrameCounter) == 0) return false;
        const uint32_t slot = Load32(base_, kOffLatestSlot) % kSlotCount;
        const uint32_t stamp = Load32(base_, kOffDescriptors + slot * kDescriptorSize + kDescTimestamp);
        const int32_t delta = static_cast<int32_t>(nowMs - stamp);
        ageMs = delta < 0 ? 0u : static_cast<uint32_t>(delta);
        return true;
    }

    /// True bila frame terbaru lebih tua dari batas basi untuk frame rate nominal penulis.
    bool LatestFrameStale(uint32_t nowMs) const
    {
        uint32_t age = 0;
        return LatestFrameAgeMs(nowMs, age) && age > StaleThresholdMs(NominalFps());
    }

    /// Kesehatan mapping: writer harus hidup; bila frame pernah ada, frame terbaru juga harus segar.
    /// Mapping yang baru dibuat boleh belum memiliki frame selama heartbeat writer masih valid.
    bool Healthy(uint32_t nowMs) const
    {
        if (!WriterAlive(nowMs)) return false;
        uint32_t age = 0;
        return !LatestFrameAgeMs(nowMs, age) || age <= StaleThresholdMs(NominalFps());
    }

    /// Menyalin frame terbaru yang utuh ke <dst> (BGRA, w*h*4 byte, di-resize bila perlu).
    Result Read(std::vector<uint8_t>& dst, int& width, int& height)
    {
        if (base_ == nullptr) return Result::NoFrame;

        const uint32_t counter = Load32(base_, kOffFrameCounter);
        if (counter == 0) return Result::NoFrame;
        if (haveCounter_ && counter == lastCounter_) return Result::Unchanged;

        for (int attempt = 0; attempt < 4; attempt++)
        {
            const uint32_t slot = Load32(base_, kOffLatestSlot) % kSlotCount;
            const uint32_t desc = kOffDescriptors + slot * kDescriptorSize;

            const uint32_t before = Load32(base_, desc + kDescSeq);
            if ((before & 1u) != 0) continue;   // sedang ditulis

            const uint32_t w = Load32(base_, desc + kDescWidth);
            const uint32_t h = Load32(base_, desc + kDescHeight);
            const uint32_t stride = Load32(base_, desc + kDescStride);
            if (w < 2 || h < 2 || w > kMaxWidth || h > kMaxHeight || stride != w * 4 || static_cast<uint64_t>(w) * h * 4 > kSlotCapacity)
            {
                if (Load32(base_, desc + kDescSeq) == before) return Result::NoFrame;   // isi benar-benar tidak valid
                continue;
            }

            const size_t bytes = static_cast<size_t>(w) * h * 4;
            if (dst.size() != bytes) dst.resize(bytes);
            std::memcpy(dst.data(), base_ + kHeaderSize + static_cast<size_t>(slot) * kSlotCapacity, bytes);

            std::atomic_thread_fence(std::memory_order_acquire);
            if (Load32(base_, desc + kDescSeq) == before)
            {
                width = static_cast<int>(w);
                height = static_cast<int>(h);
                lastCounter_ = counter;
                haveCounter_ = true;
                return Result::Updated;
            }
        }
        return Result::Torn;
    }

private:
    static uint32_t Load32(const uint8_t* base, uint32_t offset)
    {
        // Pembacaan atomik 32 bit; pada x86/x64 ini mov biasa sehingga aman pada halaman hanya-baca.
        auto* p = const_cast<uint32_t*>(reinterpret_cast<const uint32_t*>(base + offset));
        return std::atomic_ref<uint32_t>(*p).load(std::memory_order_acquire);
    }

    const uint8_t* base_ = nullptr;
    bool haveCounter_ = false;
    uint32_t lastCounter_ = 0;
};

}  // namespace idcam
#endif
