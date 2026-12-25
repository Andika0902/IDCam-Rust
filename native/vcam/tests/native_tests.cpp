// Tes portabel (tanpa Windows API) untuk logika murni kamera virtual: protokol memori bersama, letterbox, skala, dan konversi piksel.
// Build: g++ -std=c++20 -Wall -Wextra -I../src native_tests.cpp ../src/frame_ops.cpp -o native_tests   (atau lewat CMake: -DIDCAM_VCAM_TESTS=ON)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "../src/frame_ops.h"
#include "../src/frame_reader.h"
#include "../src/protocol.h"
#include "../tools/device_select.h"

using namespace idcam;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        g_checks++;                                                                    \
        if (!(cond)) {                                                                 \
            g_failures++;                                                              \
            std::printf("GAGAL %s:%d  %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                              \
    } while (0)

// ---- Penulis uji: mengikuti protokol yang sama dengan SharedFrameWriter (C#) ----
struct TestWriter
{
    std::vector<uint8_t> mem;
    uint32_t next = 0;

    TestWriter() : mem(static_cast<size_t>(kTotalSize), 0)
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
        if ((seq & 1u) == 0) ++seq;
        Store(desc + kDescSeq, seq); // tetap ganjil selama pemulihan/penulisan
        Store(desc + kDescWidth, w);
        Store(desc + kDescHeight, h);
        Store(desc + kDescStride, w * 4);
        Store(desc + kDescTimestamp, nowMs);
        std::memcpy(mem.data() + kHeaderSize + static_cast<size_t>(slot) * kSlotCapacity, bgra.data(), bgra.size());
        Store(desc + kDescSeq, seq + 1); // genap setelah payload selesai
        Store(kOffLatestSlot, slot);
        Store(kOffFrameCounter, Load(kOffFrameCounter) + 1);
        Store(kOffHeartbeat, nowMs);
    }
};

static std::vector<uint8_t> Solid(int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    std::vector<uint8_t> v(static_cast<size_t>(w) * h * 4);
    FillBgra(v.data(), static_cast<size_t>(w) * h, r, g, b);
    return v;
}

static void TestProtocolConstants()
{
    CHECK(kMagic == 0x56434449u);
    CHECK(kSlotCapacity == 33177600u);
    CHECK(kTotalSize == 4096u + 3u * 33177600u);
    CHECK(kOffDescriptors + kSlotCount * kDescriptorSize <= kHeaderSize);
    CHECK(kOffFps + 4 <= kOffDescriptors);
    // Magic dalam memori harus terbaca "IDCV".
    uint32_t m = kMagic;
    CHECK(std::memcmp(&m, "IDCV", 4) == 0);
}

static void TestFitRect()
{
    // 16:9 ke 16:9: penuh.
    Rect r = FitRect(1280, 720, 1280, 720);
    CHECK(r.x == 0 && r.y == 0 && r.w == 1280 && r.h == 720);
    // Potret 9:16 ke 16:9: bilah di kiri-kanan.
    r = FitRect(720, 1280, 1280, 720);
    CHECK(r.h == 720 && r.w == 404 && r.y == 0);   // 720*720/1280 = 405 -> genap 404
    CHECK(r.x == ((1280 - 404) / 2 & ~1));
    // 4:3 ke 16:9.
    r = FitRect(640, 480, 1280, 720);
    CHECK(r.h == 720 && r.w == 960 && r.x == 160);
    // Semua genap.
    for (int sw : {321, 640, 719, 1279, 1920})
        for (int sh : {241, 480, 719, 1080})
        {
            r = FitRect(sw, sh, 1280, 720);
            CHECK((r.x & 1) == 0 && (r.y & 1) == 0 && (r.w & 1) == 0 && (r.h & 1) == 0);
            CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= 1280 && r.y + r.h <= 720);
        }
}

static void TestSizes()
{
    CHECK(RowStride(PixelFormat::Yuy2, 1280) == 2560);
    CHECK(ImageSize(PixelFormat::Yuy2, 1280, 720) == 2560u * 720u);
    CHECK(RowStride(PixelFormat::Rgb24, 641) == 1924);   // 641*3 = 1923 -> 1924
    CHECK(ImageSize(PixelFormat::Rgb24, 640, 480) == 1920u * 480u);
}

static void TestYuy2Colors()
{
    struct Case { uint8_t r, g, b; int y, u, v; };
    // Nilai acuan BT.601 rentang terbatas.
    const Case cases[] = {
        {0, 0, 0, 16, 128, 128},
        {255, 255, 255, 235, 128, 128},
        {255, 0, 0, 82, 90, 240},
        {0, 255, 0, 145, 54, 34},
        {0, 0, 255, 41, 240, 110},
    };
    for (const Case& c : cases)
    {
        auto src = Solid(4, 2, c.r, c.g, c.b);
        std::vector<uint8_t> out(ImageSize(PixelFormat::Yuy2, 4, 2));
        ConvertBgra(PixelFormat::Yuy2, src.data(), 4, 2, out.data());
        for (size_t i = 0; i < out.size(); i += 4)
        {
            CHECK(std::abs(out[i] - c.y) <= 1);
            CHECK(std::abs(out[i + 1] - c.u) <= 1);
            CHECK(std::abs(out[i + 2] - c.y) <= 1);
            CHECK(std::abs(out[i + 3] - c.v) <= 1);
        }
    }
}

static void TestYuy2MatchesScalarReference()
{
    constexpr int w = 10, h = 6;
    std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < src.size(); i++)
        src[i] = static_cast<uint8_t>((i * 73u + 19u) & 0xFFu);

    std::vector<uint8_t> actual(ImageSize(PixelFormat::Yuy2, w, h));
    ConvertBgra(PixelFormat::Yuy2, src.data(), w, h, actual.data());

    auto clamp = [](int value) { return static_cast<uint8_t>(std::clamp(value, 0, 255)); };
    auto y = [](int r, int g, int b) { return ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16; };
    auto cb = [](int r, int g, int b) { return ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128; };
    auto cr = [](int r, int g, int b) { return ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128; };
    std::vector<uint8_t> expected(actual.size());
    for (int row = 0; row < h; row++)
    {
        const uint8_t* in = src.data() + static_cast<size_t>(row) * w * 4;
        uint8_t* out = expected.data() + static_cast<size_t>(row) * w * 2;
        for (int x = 0; x < w; x += 2)
        {
            const int b0 = in[x * 4], g0 = in[x * 4 + 1], r0 = in[x * 4 + 2];
            const int b1 = in[(x + 1) * 4], g1 = in[(x + 1) * 4 + 1], r1 = in[(x + 1) * 4 + 2];
            out[x * 2] = clamp(y(r0, g0, b0));
            out[x * 2 + 1] = clamp((cb(r0, g0, b0) + cb(r1, g1, b1) + 1) >> 1);
            out[x * 2 + 2] = clamp(y(r1, g1, b1));
            out[x * 2 + 3] = clamp((cr(r0, g0, b0) + cr(r1, g1, b1) + 1) >> 1);
        }
    }
    CHECK(actual == expected);
}

static void TestRgb24FlipAndPadding()
{
    // Gambar 2x2 (lebar kecil agar ada padding): baris atas merah, baris bawah biru.
    std::vector<uint8_t> src(2 * 2 * 4);
    for (int x = 0; x < 2; x++)
    {
        uint8_t* top = src.data() + x * 4;            // baris 0
        uint8_t* bottom = src.data() + (2 + x) * 4;   // baris 1
        top[0] = 0; top[1] = 0; top[2] = 255; top[3] = 255;           // merah
        bottom[0] = 255; bottom[1] = 0; bottom[2] = 0; bottom[3] = 255;   // biru
    }
    const size_t stride = RowStride(PixelFormat::Rgb24, 2);   // 6 -> 8
    CHECK(stride == 8);
    std::vector<uint8_t> out(ImageSize(PixelFormat::Rgb24, 2, 2), 0xAB);
    ConvertBgra(PixelFormat::Rgb24, src.data(), 2, 2, out.data());
    // Baris pertama di memori = baris bawah gambar (biru: B=255).
    CHECK(out[0] == 255 && out[1] == 0 && out[2] == 0);
    // Baris kedua di memori = baris atas gambar (merah: R=255).
    CHECK(out[stride + 0] == 0 && out[stride + 1] == 0 && out[stride + 2] == 255);
    // Padding bersih.
    CHECK(out[6] == 0 && out[7] == 0 && out[stride + 6] == 0 && out[stride + 7] == 0);
}

static void TestScaleIdentityAndLetterbox()
{
    std::vector<int> scratch;

    // Ukuran sama: salinan persis.
    std::vector<uint8_t> src(8 * 6 * 4);
    for (size_t i = 0; i < src.size(); i++) src[i] = static_cast<uint8_t>(i * 7);
    std::vector<uint8_t> canvas(8 * 6 * 4);
    ScaleToCanvas(src.data(), 8, 6, canvas.data(), 8, 6, scratch);
    CHECK(canvas == src);

    // Potret 4x8 putih ke kanvas 16x8: isi di tengah (w=4), bilah hitam di sisi.
    auto white = Solid(4, 8, 255, 255, 255);
    std::vector<uint8_t> wide(16 * 8 * 4, 0x55);
    ScaleToCanvas(white.data(), 4, 8, wide.data(), 16, 8, scratch);
    const Rect r = FitRect(4, 8, 16, 8);
    CHECK(r.w == 4 && r.h == 8 && r.x == 6);
    auto px = [&](int x, int y) { return wide.data() + (static_cast<size_t>(y) * 16 + x) * 4; };
    CHECK(px(0, 0)[0] == 0 && px(0, 0)[1] == 0 && px(0, 0)[2] == 0 && px(0, 0)[3] == 255);     // bilah kiri hitam
    CHECK(px(15, 7)[0] == 0 && px(15, 7)[3] == 255);                                           // bilah kanan hitam
    CHECK(px(7, 4)[0] == 255 && px(7, 4)[1] == 255 && px(7, 4)[2] == 255);                     // isi putih

    // Skala warna rata tetap warna yang sama (bilinear tidak boleh menggeser nilai).
    auto green = Solid(320, 180, 10, 200, 30);
    std::vector<uint8_t> big(640 * 360 * 4);
    ScaleToCanvas(green.data(), 320, 180, big.data(), 640, 360, scratch);
    bool same = true;
    for (size_t i = 0; i < big.size(); i += 4)
        if (big[i] != 30 || big[i + 1] != 200 || big[i + 2] != 10 || big[i + 3] != 255) { same = false; break; }
    CHECK(same);

    // Gradien horizontal: hasil harus monoton naik.
    std::vector<uint8_t> grad(64 * 4 * 4);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 64; x++)
        {
            uint8_t* p = grad.data() + (static_cast<size_t>(y) * 64 + x) * 4;
            p[0] = p[1] = p[2] = static_cast<uint8_t>(x * 4);
            p[3] = 255;
        }
    std::vector<uint8_t> up(128 * 8 * 4);
    ScaleToCanvas(grad.data(), 64, 4, up.data(), 128, 8, scratch);
    bool mono = true;
    for (int x = 1; x < 128; x++)
        if (up[(static_cast<size_t>(4) * 128 + x) * 4] < up[(static_cast<size_t>(4) * 128 + x - 1) * 4]) mono = false;
    CHECK(mono);
}

static void TestReaderBasics()
{
    TestWriter w;
    FrameReader reader;
    CHECK(reader.Attach(w.mem.data(), w.mem.size()));

    std::vector<uint8_t> dst;
    int fw = 0, fh = 0;
    CHECK(reader.Read(dst, fw, fh) == FrameReader::Result::NoFrame);   // belum ada frame

    auto a = Solid(640, 480, 1, 2, 3);
    w.Write(a, 640, 480, 1000);
    CHECK(reader.Read(dst, fw, fh) == FrameReader::Result::Updated);
    CHECK(fw == 640 && fh == 480 && dst == a);
    CHECK(reader.Read(dst, fw, fh) == FrameReader::Result::Unchanged);

    auto b = Solid(1280, 720, 9, 8, 7);
    w.Write(b, 1280, 720, 1033);
    CHECK(reader.Read(dst, fw, fh) == FrameReader::Result::Updated);
    CHECK(fw == 1280 && fh == 720 && dst == b);

    // Penulis hidup / mati.
    CHECK(reader.WriterAlive(1300));
    CHECK(reader.Healthy(1300));
    CHECK(!reader.WriterAlive(1033 + kWriterTimeoutMs + 1));
    CHECK(!reader.Healthy(1033 + kWriterTimeoutMs + 1));
    w.Store(kOffActive, 0);
    CHECK(!reader.WriterAlive(1040));

    // Tick 32 bit yang melingkar.
    w.Store(kOffActive, 1);
    w.Store(kOffHeartbeat, 0xFFFFFF00u);
    CHECK(reader.WriterAlive(0x00000100u));         // selisih 0x200 = 512 ms
    CHECK(!reader.WriterAlive(0x00001000u));        // selisih jauh lebih dari 2 detik
}

static void TestReaderRejectsBadData()
{
    TestWriter w;
    FrameReader reader;
    // Magic salah.
    w.Store(kOffMagic, 0x12345678u);
    CHECK(!reader.Attach(w.mem.data(), w.mem.size()));
    w.Store(kOffMagic, kMagic);
    // Versi salah.
    w.Store(kOffVersion, 99);
    CHECK(!reader.Attach(w.mem.data(), w.mem.size()));
    w.Store(kOffVersion, kVersion);
    // Terlalu kecil.
    CHECK(!reader.Attach(w.mem.data(), 100));
    CHECK(!reader.Attach(nullptr, 0));
    CHECK(reader.Attach(w.mem.data(), w.mem.size()));

    // Dimensi tidak valid pada slot terbaru.
    std::vector<uint8_t> dst;
    int fw = 0, fh = 0;
    auto a = Solid(640, 480, 1, 2, 3);
    w.Write(a, 640, 480, 10);
    const uint32_t desc = kOffDescriptors + 0 * kDescriptorSize;
    w.Store(desc + kDescWidth, 5000);
    CHECK(reader.Read(dst, fw, fh) == FrameReader::Result::NoFrame);
}

static void TestReaderNeverReturnsTornFrames()
{
    // Penulis menulis frame yang seluruh pikselnya sama (nilai = nomor frame mod 251) secepat mungkin; pembaca tidak boleh pernah
    // melihat frame dengan nilai campuran.
    TestWriter w;
    FrameReader reader;
    CHECK(reader.Attach(w.mem.data(), w.mem.size()));

    std::atomic<bool> stop{false};
    std::thread writer([&] {
        std::vector<uint8_t> frame(640 * 480 * 4);
        uint32_t n = 0;
        while (!stop.load())
        {
            std::memset(frame.data(), static_cast<int>(n % 251), frame.size());
            w.Write(frame, 640, 480, n);
            n++;
        }
    });

    int updated = 0, torn = 0, mixed = 0;
    std::vector<uint8_t> dst;
    int fw = 0, fh = 0;
    // Berjalan berdasarkan waktu (bukan jumlah putaran): thread penulis butuh beberapa saat untuk mulai.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (std::chrono::steady_clock::now() < deadline)
    {
        auto r = reader.Read(dst, fw, fh);
        if (r == FrameReader::Result::Updated)
        {
            updated++;
            const uint8_t first = dst[0];
            for (size_t k = 0; k < dst.size(); k += 4099)
                if (dst[k] != first) { mixed++; break; }
            if (dst.back() != first) mixed++;
        }
        else if (r == FrameReader::Result::Torn) torn++;
    }
    stop = true;
    writer.join();
    std::printf("  (pembaca: %d frame utuh, %d ditolak karena tertimpa, %d campuran)\n", updated, torn, mixed);
    CHECK(updated > 0);
    CHECK(mixed == 0);
}

// ---- Pemilihan perangkat pada diagnosis DirectShow (tools/device_select.h) ----
static const wchar_t* const kOurClsid = L"{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}";
static const wchar_t* const kOurName = L"IDCam Virtual Camera";
static const wchar_t* const kOldClsid = L"{A823F096-A222-480E-8BC7-E4A1C12659DC}";

static void TestDeviceSelectPrefersCurrentClsidOverSameNameLegacy()
{
    using namespace idcam::diag;
    // Entri lama bernama sama muncul PERTAMA: tidak boleh terpilih (inilah false failure yang dicegah).
    const std::vector<DeviceEntry> entries = {
        {L"Integrated Webcam", L"{11111111-2222-3333-4444-555555555555}"},
        {kOurName, kOldClsid},
        {kOurName, kOurClsid},
    };
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == 2);
    CHECK(sel.currentCount == 1);
    CHECK(sel.currentNameMatches);
    CHECK(sel.legacyDuplicates.size() == 1 && sel.legacyDuplicates[0] == 1);
    CHECK(sel.roles[0] == Role::Unrelated);
    CHECK(sel.roles[1] == Role::LegacyDuplicate);
    CHECK(sel.roles[2] == Role::Current);
}

static void TestDeviceSelectOnlyLegacyIsNotSelected()
{
    using namespace idcam::diag;
    // Hanya entri lama bernama sama: IDCam saat ini TIDAK terlihat. Tidak boleh lulus hanya karena nama cocok.
    const std::vector<DeviceEntry> entries = {{kOurName, kOldClsid}};
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == -1);
    CHECK(sel.currentCount == 0);
    CHECK(sel.legacyDuplicates.size() == 1);
}

static void TestDeviceSelectClsidMatchIgnoresCaseAndSpaces()
{
    using namespace idcam::diag;
    const std::vector<DeviceEntry> entries = {{kOurName, L"  {9d2c1f4a-6b7e-4e83-a15c-3b8f5d0a7e21} "}};
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == 0);
    CHECK(sel.currentNameMatches);
}

static void TestDeviceSelectWrongFriendlyNameWithOurClsid()
{
    using namespace idcam::diag;
    const std::vector<DeviceEntry> entries = {{L"Kamera Lain", kOurClsid}};
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == 0);          // perangkat dikenali dari CLSID
    CHECK(!sel.currentNameMatches);        // tetapi namanya salah dan harus dilaporkan
    CHECK(sel.legacyDuplicates.empty());
}

static void TestDeviceSelectDuplicateCurrentEntries()
{
    using namespace idcam::diag;
    const std::vector<DeviceEntry> entries = {{kOurName, kOurClsid}, {kOurName, kOurClsid}};
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == 0);
    CHECK(sel.currentCount == 2);
}

static void TestDeviceSelectNameWithoutClsid()
{
    using namespace idcam::diag;
    const std::vector<DeviceEntry> entries = {{kOurName, L""}};
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == -1);
    CHECK(sel.nameOnlyNoClsid.size() == 1);
    CHECK(sel.roles[0] == Role::NameOnlyNoClsid);
}

static void TestDeviceSelectNeverTouchesThirdPartyCameras()
{
    using namespace idcam::diag;
    const std::vector<DeviceEntry> entries = {
        {L"OBS Virtual Camera", L"{A3FCE0F5-3493-419F-958A-ABA1250EC20B}"},
        {L"Macaron Camera", L"{22222222-3333-4444-5555-666666666666}"},
        {L"IDCam Phone Cam", L"{33333333-4444-5555-6666-777777777777}"},   // nama memuat IDCam: hanya dilaporkan
    };
    const Selection sel = Select(entries, kOurClsid, kOurName);
    CHECK(sel.currentIndex == -1);
    CHECK(sel.roles[0] == Role::Unrelated);
    CHECK(sel.roles[1] == Role::Unrelated);
    CHECK(sel.roles[2] == Role::LegacyOther);
    CHECK(sel.legacyDuplicates.empty());
}

static void TestDeviceSelectEmpty()
{
    using namespace idcam::diag;
    const Selection sel = Select({}, kOurClsid, kOurName);
    CHECK(sel.currentIndex == -1 && sel.currentCount == 0 && sel.roles.empty());
}

int main()
{
    TestProtocolConstants();
    TestFitRect();
    TestSizes();
    TestYuy2Colors();
    TestYuy2MatchesScalarReference();
    TestRgb24FlipAndPadding();
    TestScaleIdentityAndLetterbox();
    TestReaderBasics();
    TestReaderRejectsBadData();
    TestReaderNeverReturnsTornFrames();
    TestDeviceSelectPrefersCurrentClsidOverSameNameLegacy();
    TestDeviceSelectOnlyLegacyIsNotSelected();
    TestDeviceSelectClsidMatchIgnoresCaseAndSpaces();
    TestDeviceSelectWrongFriendlyNameWithOurClsid();
    TestDeviceSelectDuplicateCurrentEntries();
    TestDeviceSelectNameWithoutClsid();
    TestDeviceSelectNeverTouchesThirdPartyCameras();
    TestDeviceSelectEmpty();

    std::printf("%d pemeriksaan, %d gagal\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
