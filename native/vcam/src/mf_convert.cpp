#include "mf_convert.h"

#include <cstddef>
#include <cstring>
#ifdef IDCAM_RUST_PIXELS
#include "rust_pixels.h"
#endif

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define IDCAM_NV12_SSE2 1
#endif

#include "frame_ops.h"

namespace idcam::mf {

namespace {

inline uint8_t Clamp8(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }
inline int LumaOf(int r, int g, int b) { return ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16; }
inline int CbOf(int r, int g, int b) { return ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128; }
inline int CrOf(int r, int g, int b) { return ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128; }

#ifdef IDCAM_NV12_SSE2
// Jumlah berbobot (b*cb + g*cg + r*cr) untuk empat piksel BGRA (16 byte) -> [p0, p1, p2, p3] int32. Koefisien dalam urutan 16 bit [cb cg cr 0 cb cg cr 0].
// Semua nilai antara muat di int32 dan pembulatan/geser aritmetika dilakukan per piksel persis seperti versi skalar, sehingga hasilnya bit-identik.
inline __m128i Dot4(__m128i px, __m128i coef)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i mlo = _mm_madd_epi16(_mm_unpacklo_epi8(px, zero), coef);   // [b0*cb+g0*cg, r0*cr, b1*cb+g1*cg, r1*cr]
    const __m128i mhi = _mm_madd_epi16(_mm_unpackhi_epi8(px, zero), coef);
    const __m128i sumLo = _mm_add_epi32(_mm_shuffle_epi32(mlo, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_epi32(mlo, _MM_SHUFFLE(3, 1, 3, 1)));
    const __m128i sumHi = _mm_add_epi32(_mm_shuffle_epi32(mhi, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_epi32(mhi, _MM_SHUFFLE(3, 1, 3, 1)));
    return _mm_unpacklo_epi64(sumLo, sumHi);
}

// Y untuk 8 piksel (dua register 4 piksel) -> 8 byte.
inline void Luma8(const uint8_t* src, uint8_t* dst, __m128i coefY, __m128i round128, __m128i add16)
{
    const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
    const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + 16));
    const __m128i y0 = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(Dot4(p0, coefY), round128), 8), add16);
    const __m128i y1 = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(Dot4(p1, coefY), round128), 8), add16);
    const __m128i packed = _mm_packus_epi16(_mm_packs_epi32(y0, y1), _mm_setzero_si128());
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dst), packed);
}

// Jumlah Cb (atau Cr) per pasangan horizontal untuk satu baris, 8 piksel -> [s0 s1 s2 s3] (masing-masing jumlah dua piksel bersebelahan).
inline __m128i ChromaPairs8(const uint8_t* src, __m128i coef, __m128i round128, __m128i add128)
{
    const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
    const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + 16));
    const __m128i c0 = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(Dot4(p0, coef), round128), 8), add128);
    const __m128i c1 = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(Dot4(p1, coef), round128), 8), add128);
    const __m128i h0 = _mm_add_epi32(_mm_shuffle_epi32(c0, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_epi32(c0, _MM_SHUFFLE(3, 1, 3, 1)));
    const __m128i h1 = _mm_add_epi32(_mm_shuffle_epi32(c1, _MM_SHUFFLE(2, 0, 2, 0)), _mm_shuffle_epi32(c1, _MM_SHUFFLE(3, 1, 3, 1)));
    return _mm_unpacklo_epi64(h0, h1);
}

// Memproses kolom [0, w & ~7) untuk sepasang baris; mengembalikan kolom pertama yang belum diproses.
inline int ConvertRowPairSse2(const uint8_t* s0, const uint8_t* s1, uint8_t* y0, uint8_t* y1, uint8_t* uv, int w)
{
    const __m128i coefY = _mm_setr_epi16(25, 129, 66, 0, 25, 129, 66, 0);
    const __m128i coefCb = _mm_setr_epi16(112, -74, -38, 0, 112, -74, -38, 0);
    const __m128i coefCr = _mm_setr_epi16(-18, -94, 112, 0, -18, -94, 112, 0);
    const __m128i round128 = _mm_set1_epi32(128);
    const __m128i add16 = _mm_set1_epi32(16);
    const __m128i add128 = _mm_set1_epi32(128);
    const __m128i round2 = _mm_set1_epi32(2);

    int x = 0;
    for (; x + 8 <= w; x += 8)
    {
        const uint8_t* a = s0 + static_cast<size_t>(x) * 4;
        const uint8_t* b = s1 + static_cast<size_t>(x) * 4;
        Luma8(a, y0 + x, coefY, round128, add16);
        Luma8(b, y1 + x, coefY, round128, add16);

        const __m128i cbSum = _mm_add_epi32(ChromaPairs8(a, coefCb, round128, add128), ChromaPairs8(b, coefCb, round128, add128));
        const __m128i crSum = _mm_add_epi32(ChromaPairs8(a, coefCr, round128, add128), ChromaPairs8(b, coefCr, round128, add128));
        const __m128i cb = _mm_srai_epi32(_mm_add_epi32(cbSum, round2), 2);
        const __m128i cr = _mm_srai_epi32(_mm_add_epi32(crSum, round2), 2);
        const __m128i cb16 = _mm_packs_epi32(cb, cb);
        const __m128i cr16 = _mm_packs_epi32(cr, cr);
        const __m128i bytes = _mm_packus_epi16(_mm_unpacklo_epi16(cb16, cr16), _mm_setzero_si128());   // cb0 cr0 cb1 cr1 cb2 cr2 cb3 cr3
        _mm_storel_epi64(reinterpret_cast<__m128i*>(uv + x), bytes);
    }
    return x;
}
#endif

// Hasil bit-identik dengan versi referensi (luma per piksel; Cb/Cr dihitung per piksel lalu dirata-rata 2x2 dengan pembulatan (jumlah+2)>>2).
// Satu lintasan per pasangan baris: tiap piksel dibaca sekali dan menghasilkan Y serta kontribusi Cb/Cr, tanpa initializer_list/pointer ganda
// pada loop dalam, sehingga kompiler dapat membuka loop dan memvektorisasi bagian Y.
void ToNv12(const uint8_t* bgra, int w, int h, uint8_t* out)
{
    uint8_t* yPlane = out;
    uint8_t* uvPlane = out + static_cast<size_t>(w) * h;
    const size_t srcStride = static_cast<size_t>(w) * 4;

    for (int y = 0; y + 1 < h; y += 2)
    {
        const uint8_t* s0 = bgra + static_cast<size_t>(y) * srcStride;
        const uint8_t* s1 = s0 + srcStride;
        uint8_t* y0 = yPlane + static_cast<size_t>(y) * w;
        uint8_t* y1 = y0 + w;
        uint8_t* uv = uvPlane + static_cast<size_t>(y / 2) * w;

        int x = 0;
#ifdef IDCAM_NV12_SSE2
        x = ConvertRowPairSse2(s0, s1, y0, y1, uv, w);
        s0 += static_cast<size_t>(x) * 4;
        s1 += static_cast<size_t>(x) * 4;
#endif
        for (; x < w; x += 2)
        {
            const int b00 = s0[0], g00 = s0[1], r00 = s0[2];
            const int b01 = s0[4], g01 = s0[5], r01 = s0[6];
            const int b10 = s1[0], g10 = s1[1], r10 = s1[2];
            const int b11 = s1[4], g11 = s1[5], r11 = s1[6];

            y0[x] = Clamp8(LumaOf(r00, g00, b00));
            y0[x + 1] = Clamp8(LumaOf(r01, g01, b01));
            y1[x] = Clamp8(LumaOf(r10, g10, b10));
            y1[x + 1] = Clamp8(LumaOf(r11, g11, b11));

            const int cb = CbOf(r00, g00, b00) + CbOf(r01, g01, b01) + CbOf(r10, g10, b10) + CbOf(r11, g11, b11);
            const int cr = CrOf(r00, g00, b00) + CrOf(r01, g01, b01) + CrOf(r10, g10, b10) + CrOf(r11, g11, b11);
            uv[x] = Clamp8((cb + 2) >> 2);
            uv[x + 1] = Clamp8((cr + 2) >> 2);
            s0 += 8;
            s1 += 8;
        }
    }
}

}  // namespace

void ConvertCanvas(Pixel pixel, const uint8_t* bgra, int w, int h, uint8_t* out)
{
    if (bgra == nullptr || out == nullptr || w <= 0 || h <= 0 || (w & 1) != 0 || (h & 1) != 0) return;
#ifdef IDCAM_RUST_PIXELS
    const uint32_t format = pixel == Pixel::Nv12 ? 0u : (pixel == Pixel::Yuy2 ? 1u : 2u);
    if (idcam_convert_bgra(format, bgra, static_cast<size_t>(w) * h * 4,
        w, h, out, FrameBytes(pixel, w, h))) return;
#endif

    switch (pixel)
    {
    case Pixel::Nv12:
        ToNv12(bgra, w, h, out);
        break;
    case Pixel::Yuy2:
        // Sama persis dengan jalur DirectShow.
        idcam::ConvertBgra(idcam::PixelFormat::Yuy2, bgra, w, h, out);
        break;
    case Pixel::Rgb32:
        std::memcpy(out, bgra, static_cast<size_t>(w) * h * 4);
        break;
    }
}

}  // namespace idcam::mf
