// Protokol memori bersama antara IDCam (penulis, C#) dan filter DirectShow IDCam Virtual Camera (pembaca, C++).
// Berkas ini dan src/IDCam.VirtualCamera/VirtualCameraProtocol.cs HARUS selalu sama. Tes di kedua sisi memeriksa angka-angka ini.
//
// Hanya nilai 32 bit yang dibaca/ditulis secara atomik: pembaca memetakan memori ini hanya-baca, dan pada x86 (32 bit) akses atomik
// 64 bit membutuhkan instruksi yang menulis, sehingga akan gagal pada halaman hanya-baca.
//
// Tata letak (little-endian):
//   0   u32 magic            'IDCV'
//   4   u32 version          2
//   8   u32 slotCount        3
//   12  u32 slotCapacity     byte per slot (3840*2160*4)
//   16  u32 headerSize       4096
//   24  u32 writerPid
//   28  u32 active           1 selama IDCam menulis frame, 0 saat berhenti
//   32  u32 heartbeatMs      32 bit rendah GetTickCount64() terakhir dari penulis (dibandingkan dengan selisih modulo 2^32)
//   36  u32 frameCounter     naik 1 setiap frame selesai ditulis (melingkar; hanya dibandingkan sama/beda)
//   40  u32 latestSlot       indeks slot frame terbaru yang utuh
//   44  u32 fps              frame rate nominal
//   64  slot descriptor x3, masing-masing 32 byte:
//         +0  u32 seq        seqlock: ganjil = sedang ditulis, genap = utuh
//         +4  u32 width
//         +8  u32 height
//         +12 u32 stride     selalu width*4
//         +16 u32 timestampMs
//   4096 data piksel: slot i mulai di 4096 + i*slotCapacity, format BGRA 8 bit, baris berurutan dari atas ke bawah.
#pragma once

#include <cstddef>
#include <cstdint>

namespace idcam {

constexpr uint32_t kMagic = 0x56434449u;   // bytes 49 44 43 56 = "IDCV"
constexpr uint32_t kVersion = 2;
constexpr uint32_t kSlotCount = 3;
constexpr uint32_t kHeaderSize = 4096;
constexpr uint32_t kMaxWidth = 3840;
constexpr uint32_t kMaxHeight = 2160;
constexpr uint32_t kSlotCapacity = kMaxWidth * kMaxHeight * 4;
constexpr uint64_t kTotalSize = static_cast<uint64_t>(kHeaderSize) + static_cast<uint64_t>(kSlotCount) * kSlotCapacity;

constexpr uint32_t kOffMagic = 0;
constexpr uint32_t kOffVersion = 4;
constexpr uint32_t kOffSlotCount = 8;
constexpr uint32_t kOffSlotCapacity = 12;
constexpr uint32_t kOffHeaderSize = 16;
constexpr uint32_t kOffWriterPid = 24;
constexpr uint32_t kOffActive = 28;
constexpr uint32_t kOffHeartbeat = 32;
constexpr uint32_t kOffFrameCounter = 36;
constexpr uint32_t kOffLatestSlot = 40;
constexpr uint32_t kOffFps = 44;
constexpr uint32_t kOffDescriptors = 64;
constexpr uint32_t kDescriptorSize = 32;
constexpr uint32_t kDescSeq = 0;
constexpr uint32_t kDescWidth = 4;
constexpr uint32_t kDescHeight = 8;
constexpr uint32_t kDescStride = 12;
constexpr uint32_t kDescTimestamp = 16;

// Penulis dianggap hidup bila active == 1 dan detak terakhirnya tidak lebih lama dari ini.
constexpr uint32_t kWriterTimeoutMs = 2000;

// Kesegaran frame (BUKAN bagian protokol di kabel; hanya kebijakan pembaca). Detak penulis hanya membuktikan penulis hidup; umur frame dihitung dari
// timestampMs slot terbaru. Batas basi = kStaleFrames periode frame nominal, dijepit ke [kStaleMinMs, kStaleMaxMs]. Contoh: 60 fps -> 250 ms,
// 30 fps -> 400 ms, 15 fps -> 800 ms. Sumber 30 fps pada target 60 fps (frame tiap ~33 ms) tidak pernah dianggap basi.
constexpr uint32_t kStaleFrames = 12;
constexpr uint32_t kStaleMinMs = 250;
constexpr uint32_t kStaleMaxMs = 1000;

// Nama global memungkinkan Frame Server (layanan di sesi berbeda) membaca frame.
// Mapping Local sengaja tidak didukung: tidak dapat dibaca lintas sesi.
constexpr const wchar_t* kSharedMemoryName = L"Global\\IDCam.VirtualCamera.Frames.v2";

}  // namespace idcam
