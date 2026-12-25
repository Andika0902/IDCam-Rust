// Operasi gambar murni (tanpa Windows API) untuk filter kamera virtual: letterbox, skala bilinear, dan konversi BGRA ke format keluaran DirectShow.
// Semua gambar masukan adalah BGRA 8 bit, baris berurutan tanpa padding, dari atas ke bawah.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace idcam {

enum class PixelFormat
{
    Yuy2,    // 4:2:2 terkemas Y0 U Y1 V, atas ke bawah. BT.601 rentang terbatas.
    Rgb24    // B G R, bawah ke atas (biHeight positif), baris dibulatkan ke kelipatan 4 byte.
};

struct Rect
{
    int x, y, w, h;
};

/// Persegi panjang tempat gambar sw x sh dimuat utuh (tanpa peregangan) di dalam kanvas dw x dh, di tengah. x, y, w, h genap dan w, h >= 2.
Rect FitRect(int srcW, int srcH, int dstW, int dstH);

size_t RowStride(PixelFormat format, int width);
size_t ImageSize(PixelFormat format, int width, int height);

/// Menggambar src (sw x sh) ke kanvas BGRA dw x dh: ukuran sama = salin langsung; berbeda = letterbox hitam + skala bilinear.
/// <paramref name="scratch"/> dipakai ulang antar panggilan agar tidak mengalokasikan memori setiap frame.
void ScaleToCanvas(const uint8_t* src, int sw, int sh, uint8_t* canvas, int dw, int dh, std::vector<int>& scratch);

/// Mengonversi kanvas BGRA w x h (w genap) ke <paramref name="format"/>. <paramref name="out"/> sepanjang ImageSize(format, w, h).
void ConvertBgra(PixelFormat format, const uint8_t* bgra, int w, int h, uint8_t* out);

/// Mengisi seluruh piksel dengan satu warna (alfa 255).
void FillBgra(uint8_t* bgra, size_t pixels, uint8_t r, uint8_t g, uint8_t b);

}  // namespace idcam
