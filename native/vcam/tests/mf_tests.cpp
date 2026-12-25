// Tes portabel (tanpa Windows) untuk lapisan murni backend Media Foundation: tabel mode, jam frame, konversi, dan penghasil frame.
// Bagian COM (IMFMediaSource dst.) diuji di Windows oleh `idcam_mfcam_ctl.exe selftest`.
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../src/frame_ops.h"
#include "../src/frame_reader.h"
#include "../src/mf_convert.h"
#include "../src/mf_format.h"
#include "../src/mf_renderer.h"
#include "../src/mf_timing.h"
#include "../src/mf_token_queue.h"
#include <memory>
#include "../src/protocol.h"
#if defined(_WIN32) && defined(IDCAM_RUST_PIXELS)
#include <windows.h>
#include "../src/rust_token_queue.h"
#endif

using namespace idcam;
using namespace idcam::mf;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            std::printf("GAGAL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

// ---- Penulis uji (protokol sama dengan SharedFrameWriter C#) ----
struct TestMemory
{
    std::vector<uint8_t> mem;
    uint32_t next = 0;
    TestMemory() : mem(static_cast<size_t>(kTotalSize), 0)
    {
        Store(kOffMagic, kMagic);
        Store(kOffVersion, kVersion);
        Store(kOffSlotCount, kSlotCount);
        Store(kOffSlotCapacity, kSlotCapacity);
        Store(kOffHeaderSize, kHeaderSize);
        Store(kOffActive, 1);
    }
    void Store(uint32_t off, uint32_t v) { std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(mem.data() + off)).store(v, std::memory_order_release); }
    uint32_t Load(uint32_t off) { return std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(mem.data() + off)).load(std::memory_order_acquire); }
    void Write(const std::vector<uint8_t>& bgra, uint32_t w, uint32_t h, uint32_t nowMs)
    {
        const uint32_t slot = next % kSlotCount;
        next++;
        const uint32_t desc = kOffDescriptors + slot * kDescriptorSize;
        uint32_t seq = Load(desc + kDescSeq);
        if ((seq & 1u) == 0) ++seq; // bila ganjil, pulihkan dengan tetap menandai slot sedang ditulis
        Store(desc + kDescSeq, seq);
        Store(desc + kDescWidth, w);
        Store(desc + kDescHeight, h);
        Store(desc + kDescStride, w * 4);
        Store(desc + kDescTimestamp, nowMs);
        std::memcpy(mem.data() + kHeaderSize + static_cast<size_t>(slot) * kSlotCapacity, bgra.data(), bgra.size());
        Store(desc + kDescSeq, seq + 1); // genap hanya setelah seluruh payload selesai
        Store(kOffLatestSlot, slot);
        Store(kOffFrameCounter, Load(kOffFrameCounter) + 1);
        Store(kOffHeartbeat, nowMs);
    }
};

// Umpan uji: memori biasa yang bisa "dibuka" dan "ditutup", menghitung percobaan buka.
class TestFeed : public IFrameFeed
{
public:
    explicit TestFeed(TestMemory* memory) : memory_(memory) {}
    bool IsOpen() const override { return open_; }
    bool TryOpen() override
    {
        opens++;
        if (open_) return true;
        if (memory_ == nullptr) return false;
        open_ = reader_.Attach(memory_->mem.data(), memory_->mem.size());
        return open_;
    }
    void Close() override { reader_.Detach(); open_ = false; closes++; }
    FrameReader& Reader() override { return reader_; }
    TestMemory* memory_;
    FrameReader reader_;
    bool open_ = false;
    int opens = 0, closes = 0;
};

static std::vector<uint8_t> Solid(int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    std::vector<uint8_t> v(static_cast<size_t>(w) * h * 4);
    FillBgra(v.data(), static_cast<size_t>(w) * h, r, g, b);
    return v;
}

static void SlateBuilderFn(int w, int h, std::vector<uint8_t>& out)
{
    out.resize(static_cast<size_t>(w) * h * 4);
    FillBgra(out.data(), static_cast<size_t>(w) * h, 0x10, 0x20, 0x30);
}

// ---- Tabel mode ----
static void TestModeTable()
{
    CHECK(kModeCount == 72);
    CHECK(FindMode(Pixel::Nv12, 2400, 1080, 60, 1) >= 0);
    CHECK(FindMode(Pixel::Rgb32, 2340, 1080, 60, 1) >= 0);
    CHECK(FindMode(Pixel::Nv12, 1080, 1080, 60, 1) >= 0);
    CHECK(FindMode(Pixel::Rgb32, 720, 720, 30, 1) >= 0);
    CHECK(FindMode(Pixel::Nv12, 1440, 1080, 60, 1) >= 0);
    CHECK(FindMode(Pixel::Nv12, 960, 720, 30, 1) >= 0);
    CHECK(FindMode(Pixel::Yuy2, 1440, 1080, 30, 1) >= 0);
    CHECK(FindMode(Pixel::Rgb32, 960, 720, 60, 1) >= 0);
    CHECK(kModes[kDefaultMode].pixel == Pixel::Nv12 && kModes[kDefaultMode].width == 1920 && kModes[kDefaultMode].height == 1080 && kModes[kDefaultMode].fps == 60);   // default: 1080p60
    CHECK(kDefaultMode == FindMode(Pixel::Nv12, 1920, 1080, 60, 1));

    for (int i = 0; i < kModeCount; i++)
    {
        const Mode& m = kModes[i];
        CHECK(m.width % 2 == 0 && m.height % 2 == 0);
        CHECK(m.width <= static_cast<int>(kMaxWidth) && m.height <= static_cast<int>(kMaxHeight));
        CHECK(m.fps == 30 || m.fps == 60);
        // Tidak ada duplikat.
        for (int j = i + 1; j < kModeCount; j++)
            CHECK(!(kModes[j].pixel == m.pixel && kModes[j].width == m.width && kModes[j].height == m.height && kModes[j].fps == m.fps));
        // FindMode menemukan dirinya sendiri.
        CHECK(FindMode(m.pixel, m.width, m.height, static_cast<uint32_t>(m.fps), 1) == i);
        CHECK(FindMode(m.pixel, m.width, m.height, static_cast<uint32_t>(m.fps) * 1000u, 1000u) == i);   // rasio setara
    }

    CHECK(FindMode(Pixel::Nv12, 1280, 720, 30000, 1001) == -1);   // 29,97 fps tidak ditawarkan
    CHECK(FindMode(Pixel::Nv12, 1280, 720, 30, 0) == -1);
    CHECK(FindMode(Pixel::Nv12, 1281, 720, 30, 1) == -1);
    CHECK(FindMode(Pixel::Nv12, 1280, 720, 24, 1) == -1);

    CHECK(FrameBytes(Pixel::Nv12, 1280, 720) == 1280u * 720u * 3u / 2u);
    CHECK(FrameBytes(Pixel::Yuy2, 640, 480) == 640u * 480u * 2u);
    CHECK(FrameBytes(Pixel::Rgb32, 1920, 1080) == 1920u * 1080u * 4u);
    CHECK(Stride(Pixel::Nv12, 1280) == 1280 && Stride(Pixel::Yuy2, 1280) == 2560 && Stride(Pixel::Rgb32, 1280) == 5120);
    CHECK(FrameDurationHns(30) == 333333 && FrameDurationHns(60) == 166666);
}

// ---- Jam frame ----
static void TestFrameClock()
{
    for (int fps : {30, 60})
    {
        FrameClock c;
        const int64_t start = 123456789012LL;   // nilai absolut besar, seperti QPC
        c.Reset(start, fps);

        int64_t prev = -1;
        int64_t sum = 0;
        for (int i = 0; i < fps; i++)
        {
            const FrameClock::Tick t = c.Take(start + static_cast<int64_t>(i) * 10000000LL / fps);
            CHECK(t.time > prev);
            CHECK(t.dropped == 0);
            CHECK(t.duration == FrameDurationHns(fps) || t.duration == FrameDurationHns(fps) + 1);
            if (i == 0) CHECK(t.time == start);
            else CHECK(t.time == prev + FrameDurationHns(fps) || t.time == prev + FrameDurationHns(fps) + 1);
            prev = t.time;
            sum += t.duration;
        }
        CHECK(sum == 10000000LL);   // tanpa drift: tepat 1 detik setelah fps frame
        CHECK(c.Index() == static_cast<uint64_t>(fps));
    }

    // Jatuh tempo dan waktu tunggu.
    {
        FrameClock c;
        c.Reset(1000, 30);
        CHECK(c.DueTime() == 1000);
        CHECK(c.WaitHns(900) == 100);
        CHECK(c.WaitHns(1000) == 0);
        CHECK(c.WaitHns(5000) == 0);
        c.Take(1000);
        CHECK(c.DueTime() == 1000 + 333333);
    }

    // Keterlambatan besar: indeks dilompatkan, cap waktu tetap naik tegas, dan jumlah frame yang dilewati dilaporkan.
    {
        FrameClock c;
        c.Reset(0, 30);
        const FrameClock::Tick a = c.Take(0);
        const FrameClock::Tick b = c.Take(10000000LL);   // terlambat 1 detik penuh
        CHECK(b.dropped >= 28 && b.dropped <= 30);
        CHECK(b.time > a.time);
        CHECK(b.time <= 10000000LL);
        const FrameClock::Tick d = c.Take(10000000LL + 333333);
        CHECK(d.time > b.time && d.dropped == 0);
    }

    // Terlambat ringan (<= 2 frame) tidak melompat.
    {
        FrameClock c;
        c.Reset(0, 30);
        c.Take(0);
        const FrameClock::Tick t = c.Take(2 * 333333);
        CHECK(t.dropped == 0 && t.time == 333333);
    }

    // Jam mundur (now < start) tidak membuat cap waktu mundur.
    {
        FrameClock c;
        c.Reset(1000000, 30);
        const FrameClock::Tick a = c.Take(0);
        const FrameClock::Tick b = c.Take(0);
        CHECK(b.time > a.time && a.dropped == 0 && b.dropped == 0);
    }

    // Reset memulai ulang dari awal baru (Start setelah Stop).
    {
        FrameClock c;
        c.Reset(0, 30);
        c.Take(0);
        c.Take(333333);
        c.Reset(777, 60);
        const FrameClock::Tick t = c.Take(777);
        CHECK(t.time == 777 && c.Fps() == 60 && c.Index() == 1);
    }
}

// ---- Konversi ----
static void TestConvert()
{
    const int w = 8, h = 4;

    // NV12: merah murni, hijau murni, putih, hitam.
    struct Case { uint8_t r, g, b; int y, cb, cr; } cases[] = {
        {255, 0, 0, 82, 90, 240}, {0, 255, 0, 145, 54, 34}, {255, 255, 255, 235, 128, 128}, {0, 0, 0, 16, 128, 128}};
    for (const Case& c : cases)
    {
        const std::vector<uint8_t> src = Solid(w, h, c.r, c.g, c.b);
        std::vector<uint8_t> out(FrameBytes(Pixel::Nv12, w, h), 0xCD);
        ConvertCanvas(Pixel::Nv12, src.data(), w, h, out.data());
        for (int i = 0; i < w * h; i++) CHECK(std::abs(static_cast<int>(out[i]) - c.y) <= 1);
        for (int i = 0; i < w * h / 2; i += 2)
        {
            CHECK(std::abs(static_cast<int>(out[w * h + i]) - c.cb) <= 2);
            CHECK(std::abs(static_cast<int>(out[w * h + i + 1]) - c.cr) <= 2);
        }
    }

    // NV12 dan YUY2 menghasilkan Y yang sama dan warna sama untuk gambar yang seragam secara vertikal (kolom bergradien).
    {
        std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                uint8_t* p = &src[(static_cast<size_t>(y) * w + x) * 4];
                p[0] = static_cast<uint8_t>(x * 30);
                p[1] = static_cast<uint8_t>(255 - x * 30);
                p[2] = static_cast<uint8_t>(x * 15);
                p[3] = 255;
            }
        std::vector<uint8_t> nv(FrameBytes(Pixel::Nv12, w, h)), yu(FrameBytes(Pixel::Yuy2, w, h));
        ConvertCanvas(Pixel::Nv12, src.data(), w, h, nv.data());
        ConvertCanvas(Pixel::Yuy2, src.data(), w, h, yu.data());
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                CHECK(nv[static_cast<size_t>(y) * w + x] == yu[(static_cast<size_t>(y) * w + x) * 2]);
            }
        for (int x = 0; x < w; x += 2)
        {
            const int cbNv = nv[static_cast<size_t>(w) * h + x];
            const int crNv = nv[static_cast<size_t>(w) * h + x + 1];
            const int cbYu = yu[x * 2 + 1];
            const int crYu = yu[x * 2 + 3];
            CHECK(std::abs(cbNv - cbYu) <= 1 && std::abs(crNv - crYu) <= 1);
        }
    }

    // RGB32: salinan byte demi byte, atas ke bawah.
    {
        std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < src.size(); i++) src[i] = static_cast<uint8_t>(i * 7);
        std::vector<uint8_t> out(src.size(), 0);
        ConvertCanvas(Pixel::Rgb32, src.data(), w, h, out.data());
        CHECK(out == src);
    }

    // Masukan tidak valid tidak menulis apa pun (tidak crash).
    {
        std::vector<uint8_t> out(64, 0xAB);
        ConvertCanvas(Pixel::Nv12, nullptr, w, h, out.data());
        ConvertCanvas(Pixel::Nv12, out.data(), 7, 4, out.data() + 32);
        CHECK(out[0] == 0xAB && out[40] == 0xAB);
    }
}

// ---- Penghasil frame ----
static void TestRenderer()
{
    const Mode nv12_720 = kModes[FindMode(Pixel::Nv12, 1280, 720, 30, 1)];
    const Mode yuy2_480 = kModes[FindMode(Pixel::Yuy2, 640, 480, 30, 1)];
    CHECK(nv12_720.pixel == Pixel::Nv12 && yuy2_480.pixel == Pixel::Yuy2 && yuy2_480.width == 640);

    // Tanpa memori bersama: layar tunggu, dan percobaan buka dibatasi 500 ms.
    {
        TestFeed feed(nullptr);
        FrameRenderer r(feed, SlateBuilderFn);
        std::vector<uint8_t> out(FrameBytes(nv12_720.pixel, nv12_720.width, nv12_720.height));
        CHECK(r.Render(nv12_720, out.data(), 1000) == FrameRenderer::Content::Slate);
        CHECK(feed.opens == 1);
        r.Render(nv12_720, out.data(), 1100);
        r.Render(nv12_720, out.data(), 1400);
        CHECK(feed.opens == 1);
        r.Render(nv12_720, out.data(), 1500);
        CHECK(feed.opens == 2);
        CHECK(out[0] != 0xCD);   // terisi
    }

    // Penulis hidup: frame IDCam dipakai; warna sesuai.
    {
        TestMemory mem;
        TestFeed feed(&mem);
        FrameRenderer r(feed, SlateBuilderFn);
        mem.Write(Solid(1280, 720, 255, 0, 0), 1280, 720, 1000);
        std::vector<uint8_t> out(FrameBytes(nv12_720.pixel, nv12_720.width, nv12_720.height));
        CHECK(r.Render(nv12_720, out.data(), 1000) == FrameRenderer::Content::Live);
        CHECK(std::abs(static_cast<int>(out[0]) - 82) <= 1);
        CHECK(std::abs(static_cast<int>(out[1280 * 720]) - 90) <= 2);

        // Frame baru berwarna lain terlihat pada panggilan berikutnya.
        mem.Write(Solid(1280, 720, 0, 255, 0), 1280, 720, 1033);
        CHECK(r.Render(nv12_720, out.data(), 1033) == FrameRenderer::Content::Live);
        CHECK(std::abs(static_cast<int>(out[0]) - 145) <= 1);

        // Tanpa frame baru, isi sama dipakai ulang (konsumen tetap mendapat sampel tiap tick).
        std::vector<uint8_t> again(out.size());
        CHECK(r.Render(nv12_720, again.data(), 1066) == FrameRenderer::Content::Live);
        CHECK(again == out);

        // Penulis berhenti (active = 0): kembali ke layar tunggu dan pemetaan dilepas.
        mem.Store(kOffActive, 0);
        CHECK(r.Render(nv12_720, out.data(), 1100) == FrameRenderer::Content::Slate);
        CHECK(feed.closes == 1);
        CHECK(std::abs(static_cast<int>(out[0]) - ((66 * 0x10 + 129 * 0x20 + 25 * 0x30 + 128) / 256 + 16)) <= 3);
    }

    // Detak kedaluwarsa dianggap penulis mati.
    {
        TestMemory mem;
        TestFeed feed(&mem);
        FrameRenderer r(feed, SlateBuilderFn);
        mem.Write(Solid(640, 480, 255, 255, 255), 640, 480, 5000);
        std::vector<uint8_t> out(FrameBytes(yuy2_480.pixel, yuy2_480.width, yuy2_480.height));
        CHECK(r.Render(yuy2_480, out.data(), 5000) == FrameRenderer::Content::Live);
        CHECK(r.Render(yuy2_480, out.data(), 5000 + kWriterTimeoutMs + 1) == FrameRenderer::Content::Slate);
    }

    // Frame berukuran berbeda dari mode: letterbox + skala; perubahan mode saat berjalan; piksel keluar tetap valid.
    {
        TestMemory mem;
        TestFeed feed(&mem);
        FrameRenderer r(feed, SlateBuilderFn);
        mem.Write(Solid(640, 480, 255, 255, 255), 640, 480, 1000);   // 4:3
        std::vector<uint8_t> out(FrameBytes(Pixel::Nv12, 1920, 1080));
        const Mode m = kModes[FindMode(Pixel::Nv12, 1920, 1080, 30, 1)];   // NV12 1920x1080
        CHECK(m.width == 1920 && m.height == 1080);
        CHECK(r.Render(m, out.data(), 1000) == FrameRenderer::Content::Live);
        CHECK(out[0] <= 20);                                    // pilar hitam di kiri
        CHECK(out[static_cast<size_t>(540) * 1920 + 960] >= 230);   // tengah putih
        std::vector<uint8_t> smallFrame(FrameBytes(Pixel::Rgb32, 640, 480));
        CHECK(r.Render(kModes[FindMode(Pixel::Rgb32, 640, 480, 30, 1)], smallFrame.data(), 1010) == FrameRenderer::Content::Live);
        CHECK(smallFrame[(240 * 640 + 320) * 4] == 255);
    }

    // Ukuran frame tidak valid dari penulis tidak merusak keluaran.
    {
        TestMemory mem;
        TestFeed feed(&mem);
        FrameRenderer r(feed, SlateBuilderFn);
        mem.Write(Solid(1280, 720, 10, 20, 30), 1280, 720, 1000);
        mem.Store(kOffDescriptors + kDescWidth, 99999);
        std::vector<uint8_t> out(FrameBytes(nv12_720.pixel, nv12_720.width, nv12_720.height));
        const FrameRenderer::Content c = r.Render(nv12_720, out.data(), 1000);
        CHECK(c == FrameRenderer::Content::Slate);
    }
}

// ---- Dua backend, satu sumber ----
static void TestSharedSource()
{
    // DirectShow (idcam::ConvertBgra via ScaleToCanvas) dan Media Foundation (FrameRenderer) membaca blok memori bersama yang sama
    // lewat FrameReader dan menghasilkan Y yang identik untuk YUY2.
    TestMemory mem;
    std::vector<uint8_t> frame(static_cast<size_t>(640) * 480 * 4);
    for (size_t i = 0; i < frame.size(); i += 4)
    {
        frame[i] = static_cast<uint8_t>((i / 4) % 251);
        frame[i + 1] = static_cast<uint8_t>((i / 4 / 640) % 241);
        frame[i + 2] = static_cast<uint8_t>((i / 4) % 239);
        frame[i + 3] = 255;
    }
    // Simulasikan penulis yang crash setelah menandai slot ganjil. Penulis berikutnya
    // harus membiarkan sequence tetap ganjil sampai payload baru selesai ditulis.
    mem.Store(kOffDescriptors + kDescSeq, 7);
    mem.Write(frame, 640, 480, 2000);
    CHECK(mem.Load(kOffDescriptors + kDescSeq) == 8);

    FrameReader dsReader;
    CHECK(dsReader.Attach(mem.mem.data(), mem.mem.size()));
    CHECK(dsReader.WriterAlive(2000));
    std::vector<uint8_t> dsRaw;
    int w = 0, h = 0;
    CHECK(dsReader.Read(dsRaw, w, h) == FrameReader::Result::Updated && w == 640 && h == 480);
    std::vector<uint8_t> dsOut(ImageSize(PixelFormat::Yuy2, 640, 480));
    ConvertBgra(PixelFormat::Yuy2, dsRaw.data(), 640, 480, dsOut.data());

    TestFeed feed(&mem);
    FrameRenderer r(feed, SlateBuilderFn);
    std::vector<uint8_t> mfOut(FrameBytes(Pixel::Yuy2, 640, 480));
    CHECK(r.Render(kModes[FindMode(Pixel::Yuy2, 640, 480, 30, 1)], mfOut.data(), 2000) == FrameRenderer::Content::Live);
    CHECK(mfOut == dsOut);   // keluaran piksel identik
}


// ---- Kesegaran frame ----
static void TestFreshness()
{
    // Batas basi mengikuti frame rate nominal dan dijepit.
    CHECK(FrameReader::StaleThresholdMs(60) == 250);   // 12 frame = 200 ms -> dijepit ke minimum 250
    CHECK(FrameReader::StaleThresholdMs(30) == 400);
    CHECK(FrameReader::StaleThresholdMs(15) == 800);
    CHECK(FrameReader::StaleThresholdMs(1) == kStaleMaxMs);
    CHECK(FrameReader::StaleThresholdMs(0) == 400);     // tidak diketahui -> diperlakukan 30 fps
    // Sumber 30 fps (frame tiap ~33 ms) pada target 60 fps tidak pernah dianggap basi.
    CHECK(33 < FrameReader::StaleThresholdMs(60));

    const Mode mode = kModes[FindMode(Pixel::Nv12, 1280, 720, 30, 1)];
    std::vector<uint8_t> out(FrameBytes(mode.pixel, mode.width, mode.height));

    // Detak tidak memperpanjang umur frame lama; frame baru langsung dipakai lagi.
    {
        TestMemory mem;
        mem.Store(kOffFps, 60);
        TestFeed feed(&mem);
        FrameRenderer r(feed, SlateBuilderFn);
        mem.Write(Solid(1280, 720, 255, 0, 0), 1280, 720, 10000);
        CHECK(r.Render(mode, out.data(), 10000) == FrameRenderer::Content::Live);
        CHECK(r.Render(mode, out.data(), 10100) == FrameRenderer::Content::Live);   // 100 ms < 250 ms

        // Penulis hanya mengirim detak (tanpa frame) selama jeda sementara.
        // Frame terakhir tetap terlihat selama grace period; placeholder tidak berkedip.
        mem.Store(kOffHeartbeat, 10400);
        CHECK(r.Render(mode, out.data(), 10400) == FrameRenderer::Content::Live);
        CHECK(r.GetStats().staleEvents == 1);
        CHECK(std::abs(static_cast<int>(out[0]) - 82) <= 1);   // frame merah terakhir tetap dipertahankan
        mem.Store(kOffHeartbeat, 10800);
        CHECK(r.Render(mode, out.data(), 10800) == FrameRenderer::Content::Live);
        CHECK(r.GetStats().staleEvents == 1);                  // satu per episode stale

        // Setelah grace period 2 detik tanpa frame baru, slate akhirnya ditampilkan.
        mem.Store(kOffHeartbeat, 12400);
        CHECK(r.Render(mode, out.data(), 12400) == FrameRenderer::Content::Slate);

        // Frame baru -> langsung tampil kembali.
        mem.Store(kOffHeartbeat, 12410);
        mem.Write(Solid(1280, 720, 0, 255, 0), 1280, 720, 12410);
        CHECK(r.Render(mode, out.data(), 12410) == FrameRenderer::Content::Live);
        CHECK(std::abs(static_cast<int>(out[0]) - 145) <= 1);
        CHECK(r.GetStats().uniqueFrames == 2);
    }

    // Pembungkusan penghitung 32 bit: timestamp sebelum wrap, sekarang sesudah wrap.
    {
        TestMemory mem;
        mem.Store(kOffFps, 30);
        FrameReader reader;
        CHECK(reader.Attach(mem.mem.data(), mem.mem.size()));
        mem.Write(Solid(640, 480, 1, 2, 3), 640, 480, 0xFFFFFFF0u);
        uint32_t age = 0;
        CHECK(reader.LatestFrameAgeMs(0x10u, age) && age == 0x20u);
        CHECK(!reader.LatestFrameStale(0x10u));
        // Jam penulis sedikit di depan pembaca: umur tidak boleh menjadi nilai raksasa.
        CHECK(reader.LatestFrameAgeMs(0xFFFFFFE0u, age) && age == 0);
    }

    // Belum ada frame: tidak ada umur.
    {
        TestMemory mem;
        FrameReader reader;
        CHECK(reader.Attach(mem.mem.data(), mem.mem.size()));
        uint32_t age = 123;
        CHECK(!reader.LatestFrameAgeMs(1000, age) && age == 0);
        CHECK(!reader.LatestFrameStale(1000));
    }

    // Statistik: frame unik vs pengulangan.
    {
        TestMemory mem;
        mem.Store(kOffFps, 60);
        TestFeed feed(&mem);
        FrameRenderer r(feed, SlateBuilderFn);
        mem.Write(Solid(1280, 720, 9, 9, 9), 1280, 720, 5000);
        for (uint32_t t = 5000; t < 5100; t += 16) r.Render(mode, out.data(), t);
        CHECK(r.GetStats().uniqueFrames == 1);
        CHECK(r.GetStats().repeatedFrames >= 5);
        CHECK(r.GetStats().renders == 7);
    }
}

// ---- Antrean token ----
static void TestTokenQueue()
{
    CHECK(kMaxPendingTokens == 8);   // backpressure dibatasi sekitar 133 ms pada 60 FPS
    TokenQueue<int> q(4);
    CHECK(q.Empty() && q.Capacity() == 4);
    for (int i = 0; i < 4; i++) CHECK(q.Push(i));
    CHECK(!q.Push(99));   // penuh: ditolak, bukan dibuang diam-diam
    CHECK(q.Overflow() == 1 && q.Size() == 4 && q.HighWater() == 4);
    int v = -1;
    for (int i = 0; i < 4; i++) { CHECK(q.Pop(v) && v == i); }   // FIFO, token yang diterima tetap utuh
    CHECK(!q.Pop(v) && q.Empty());
    CHECK(q.Push(7));
    q.Clear();
    CHECK(q.Empty());

    // Token yang dilepas saat Clear (Shutdown) dibebaskan: shared_ptr sebagai pengganti ComPtr.
    auto probe = std::make_shared<int>(5);
    {
        TokenQueue<std::shared_ptr<int>> p;
        CHECK(p.Push(probe));
        CHECK(probe.use_count() == 2);
        p.Clear();
        CHECK(probe.use_count() == 1);
    }
    // Klien yang meminta jauh lebih cepat daripada kecepatan frame: antrean tidak pernah melebihi batas.
    {
        TokenQueue<int> fast;
        int accepted = 0, rejected = 0;
        for (int i = 0; i < 10000; i++) (fast.Push(i) ? accepted : rejected)++;
        CHECK(accepted == static_cast<int>(kMaxPendingTokens) && rejected == 10000 - accepted);
        CHECK(fast.Size() <= kMaxPendingTokens);
    }
}

// ---- Konversi NV12 (jalur SIMD harus identik dengan referensi skalar) ----
static void TestNv12AgainstScalar()
{
    auto clamp8 = [](int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); };
    auto refConvert = [&](const std::vector<uint8_t>& bgra, int w, int h) {
        std::vector<uint8_t> out(static_cast<size_t>(w) * h * 3 / 2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const uint8_t* p = &bgra[(static_cast<size_t>(y) * w + x) * 4];
                out[static_cast<size_t>(y) * w + x] = clamp8(((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) >> 8) + 16);
            }
        uint8_t* uv = out.data() + static_cast<size_t>(w) * h;
        for (int y = 0; y + 1 < h; y += 2)
            for (int x = 0; x + 1 < w; x += 2)
            {
                int cb = 0, cr = 0;
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++)
                    {
                        const uint8_t* p = &bgra[(static_cast<size_t>(y + dy) * w + x + dx) * 4];
                        cb += ((-38 * p[2] - 74 * p[1] + 112 * p[0] + 128) >> 8) + 128;
                        cr += ((112 * p[2] - 94 * p[1] - 18 * p[0] + 128) >> 8) + 128;
                    }
                uv[static_cast<size_t>(y / 2) * w + x] = clamp8((cb + 2) >> 2);
                uv[static_cast<size_t>(y / 2) * w + x + 1] = clamp8((cr + 2) >> 2);
            }
        return out;
    };

    const int sizes[][2] = {{2, 2}, {4, 2}, {6, 4}, {8, 2}, {10, 2}, {14, 6}, {16, 16}, {18, 4}, {22, 8}, {640, 480}, {642, 482}, {1280, 720}, {1920, 1080}, {1918, 1078}};
    uint32_t seed = 12345;
    auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return static_cast<uint8_t>(seed >> 24); };
    for (const auto& sz : sizes)
    {
        for (int pattern = 0; pattern < 4; pattern++)
        {
            std::vector<uint8_t> bgra(static_cast<size_t>(sz[0]) * sz[1] * 4);
            for (auto& v : bgra) v = pattern == 0 ? rnd() : (pattern == 1 ? 0 : (pattern == 2 ? 255 : ((rnd() & 1) ? 255 : 0)));
            std::vector<uint8_t> got(static_cast<size_t>(sz[0]) * sz[1] * 3 / 2, 0xCD);
            ConvertCanvas(Pixel::Nv12, bgra.data(), sz[0], sz[1], got.data());
            CHECK(got == refConvert(bgra, sz[0], sz[1]));
        }
    }
}

// ---- Jam frame pada 60 FPS ----
static void TestClock60()
{
    FrameClock c;
    c.Reset(1000000, 60);
    int64_t prev = -1, total = 0;
    for (int i = 0; i < 60; i++)
    {
        const FrameClock::Tick t = c.Take(c.DueTime());
        CHECK(t.time > prev);
        CHECK(t.duration == 166666 || t.duration == 166667);
        CHECK(t.dropped == 0);
        prev = t.time;
        total += t.duration;
    }
    CHECK(total == 10000000);   // tepat 1 detik, tanpa drift
    // Terlambat 1 detik penuh: lompat ke waktu nyata, tidak ada ledakan frame susulan.
    const FrameClock::Tick late = c.Take(1000000 + 3 * 10000000LL);
    CHECK(late.dropped > 100);
    CHECK(late.time > prev);
}

#if defined(_WIN32) && defined(IDCAM_RUST_PIXELS)
struct TestToken final : IUnknown
{
    ULONG refs = 1;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override
    {
        if (out) *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
};

static void TestRustTokenQueue()
{
    TestToken first, second;
    RustTokenQueue queue(2);
    CHECK(queue.Push(Microsoft::WRL::ComPtr<IUnknown>(&first)));
    CHECK(queue.Push(Microsoft::WRL::ComPtr<IUnknown>(&second)));
    CHECK(first.refs == 2 && second.refs == 2);
    CHECK(!queue.Push(Microsoft::WRL::ComPtr<IUnknown>(&first)));
    CHECK(first.refs == 2 && queue.Overflow() == 1 && queue.HighWater() == 2);
    Microsoft::WRL::ComPtr<IUnknown> token;
    CHECK(queue.Pop(token));
    CHECK(token.Get() == &first);
    token.Reset();
    CHECK(first.refs == 1);
    queue.Clear();
    CHECK(second.refs == 1 && queue.Empty());
    CHECK(queue.Push(nullptr)); // A null sample token is valid.
    CHECK(queue.Pop(token) && token.Get() == nullptr);
}
#endif

int main()
{
    TestModeTable();
    TestFrameClock();
    TestConvert();
    TestRenderer();
    TestSharedSource();
    TestFreshness();
    TestTokenQueue();
    TestNv12AgainstScalar();
    TestClock60();
#if defined(_WIN32) && defined(IDCAM_RUST_PIXELS)
    TestRustTokenQueue();
#endif
    std::printf("%d pemeriksaan, %d gagal\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
