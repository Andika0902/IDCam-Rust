// Penghasil isi frame untuk backend Media Foundation. Murni: sumber frame dan layar tunggu disuntikkan, sehingga logika ini diuji dengan g++.
//
// Perilaku sama dengan FrameRenderer di vcam_filter.cpp (DirectShow): frame IDCam bila penulis hidup, kalau tidak layar "menunggu kamera".
// Kedua backend membaca blok memori bersama yang sama lewat FrameReader (frame_reader.h); tidak ada pipeline kamera kedua.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

#include "frame_ops.h"
#include "frame_reader.h"
#include "mf_convert.h"
#include "mf_format.h"

namespace idcam::mf {

/// Akses ke blok memori bersama. Implementasi Windows membuka bagian bernama; tes memakai memori biasa.
class IFrameFeed
{
public:
    virtual ~IFrameFeed() = default;
    virtual bool IsOpen() const = 0;
    virtual bool TryOpen() = 0;
    virtual void Close() = 0;
    virtual FrameReader& Reader() = 0;
};

class FrameRenderer
{
public:
    using SlateBuilder = std::function<void(int width, int height, std::vector<uint8_t>& bgra)>;

    enum class Content { Live, Slate };

    /// Penghitung diagnostik (dibaca dari thread yang sama dengan Render; tanpa kunci).
    struct Stats
    {
        uint64_t renders = 0;          // total pemanggilan Render
        uint64_t uniqueFrames = 0;     // frame baru dari penulis yang benar-benar dibaca
        uint64_t repeatedFrames = 0;   // Render yang mengulang isi sebelumnya (tidak ada frame baru)
        uint64_t tornReads = 0;        // pembacaan tertimpa penulis (frame sebelumnya dipakai)
        uint64_t staleEvents = 0;      // berapa kali frame lama dilepas karena melewati batas kesegaran
        uint64_t convertUsTotal = 0;   // total mikrodetik konversi (diisi pemanggil lewat AddConvertTime bila ada jam)
        uint32_t lastAgeMs = 0;        // umur frame terakhir yang terlihat
    };
    const Stats& GetStats() const { return stats_; }

    FrameRenderer(IFrameFeed& feed, SlateBuilder slate) : feed_(feed), slate_builder_(std::move(slate)) {}

    /// Mengisi <paramref name="out"/> (FrameBytes(mode) byte) dengan frame terkini. nowMs = 32 bit rendah GetTickCount64().
    Content Render(const Mode& mode, uint8_t* out, uint32_t nowMs)
    {
        if (!tried_open_ || static_cast<uint32_t>(nowMs - last_open_try_) >= 500)
        {
            tried_open_ = true;
            last_open_try_ = nowMs;
            feed_.TryOpen();
        }

        stats_.renders++;
        bool changed = false;
        const bool alive = feed_.IsOpen() && feed_.Reader().WriterAlive(nowMs);
        if (feed_.IsOpen() && !alive)
        {
            // Penulis berhenti atau mati: lepaskan pemetaan agar penulis berikutnya dibaca dari awal.
            feed_.Close();
            last_open_try_ = nowMs;
        }

        if (alive)
        {
            const FrameReader::Result read = feed_.Reader().Read(raw_, raw_w_, raw_h_);
            if (read == FrameReader::Result::Updated)
            {
                have_frame_ = true;
                changed = true;
                stats_.uniqueFrames++;
            }
            else if (read == FrameReader::Result::Torn)
            {
                stats_.tornReads++;
            }

            // Frame yang melewati ambang stale tidak langsung diganti slate. Timestamp frame
            // tetap menjadi sumber kebenaran (heartbeat tidak menyegarkan frame), tetapi
            // frame terakhir yang utuh ditahan sebentar untuk menutupi jeda scheduling/decoder
            // yang singkat. Slate baru ditampilkan setelah grace period habis atau writer mati.
            if (read == FrameReader::Result::Updated)
            {
                stale_active_ = false;
            }

            if (have_frame_)
            {
                uint32_t age = 0;
                if (feed_.Reader().LatestFrameAgeMs(nowMs, age)) stats_.lastAgeMs = age;
                if (feed_.Reader().LatestFrameStale(nowMs))
                {
                    if (!stale_active_)
                    {
                        stale_active_ = true;
                        stale_since_ms_ = nowMs;
                        stats_.staleEvents++;
                    }
                    else if (static_cast<uint32_t>(nowMs - stale_since_ms_) >= kStaleGraceMs)
                    {
                        have_frame_ = false;
                        changed = true;
                    }
                }
                else
                {
                    stale_active_ = false;
                }

                if (read != FrameReader::Result::Updated)
                    stats_.repeatedFrames++;
            }
        }
        else if (have_frame_)
        {
            have_frame_ = false;
            stale_active_ = false;
            changed = true;
        }

        const bool mode_changed = !cache_valid_ || mode.width != cache_w_ || mode.height != cache_h_ || mode.pixel != cache_pixel_;
        if (changed || mode_changed)
        {
            canvas_.resize(static_cast<size_t>(mode.width) * mode.height * 4);
            if (have_frame_)
            {
                ScaleToCanvas(raw_.data(), raw_w_, raw_h_, canvas_.data(), mode.width, mode.height, scratch_);
            }
            else
            {
                if (slate_w_ != mode.width || slate_h_ != mode.height)
                {
                    slate_.clear();
                    if (slate_builder_) slate_builder_(mode.width, mode.height, slate_);
                    slate_w_ = mode.width;
                    slate_h_ = mode.height;
                }
                if (slate_.size() == canvas_.size()) std::memcpy(canvas_.data(), slate_.data(), canvas_.size());
                else FillBgra(canvas_.data(), static_cast<size_t>(mode.width) * mode.height, 0x22, 0x28, 0x31);
            }
            cache_.resize(FrameBytes(mode.pixel, mode.width, mode.height));
            ConvertCanvas(mode.pixel, canvas_.data(), mode.width, mode.height, cache_.data());
            cache_valid_ = true;
            cache_w_ = mode.width;
            cache_h_ = mode.height;
            cache_pixel_ = mode.pixel;
        }
        std::memcpy(out, cache_.data(), cache_.size());
        return have_frame_ ? Content::Live : Content::Slate;
    }

private:
    // Grace period untuk gap sementara. Ini bukan antrean: hanya mempertahankan
    // frame terakhir yang sudah lengkap; frame baru selalu menggantikannya.
    static constexpr uint32_t kStaleGraceMs = 2000;

    IFrameFeed& feed_;
    Stats stats_;
    SlateBuilder slate_builder_;
    std::vector<uint8_t> raw_, canvas_, slate_, cache_;
    std::vector<int> scratch_;
    int raw_w_ = 0, raw_h_ = 0;
    bool have_frame_ = false;
    bool stale_active_ = false;
    uint32_t stale_since_ms_ = 0;
    bool tried_open_ = false;
    uint32_t last_open_try_ = 0;
    bool cache_valid_ = false;
    int cache_w_ = 0, cache_h_ = 0;
    Pixel cache_pixel_ = Pixel::Nv12;
    int slate_w_ = 0, slate_h_ = 0;
};

}  // namespace idcam::mf
