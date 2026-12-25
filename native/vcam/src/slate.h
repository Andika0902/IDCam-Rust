// Gambar "menunggu kamera" yang tampil di aplikasi tujuan selama IDCam belum mengirim frame.
#pragma once

#include <cstdint>
#include <vector>

namespace idcam {

/// Mengisi <paramref name="bgra"/> (w*h*4 byte) dengan layar tunggu bertema IDCam. Bila GDI gagal, hasilnya warna polos (tetap valid).
void BuildNoSignalSlate(int width, int height, std::vector<uint8_t>& bgra);

}  // namespace idcam
