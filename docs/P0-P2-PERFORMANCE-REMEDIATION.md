# Remediasi prioritas P0–P2: output, timing, dan performa

Tanggal: 3 Desember 2026

## P0 — konfigurasi output dan media type

- `AppSettings.DefaultResolution` sudah `P1080` dan `DefaultFrameRate` sudah `60`; tes Core kini mengunci kontrak 1920×1080@60.
- Media Foundation memakai `kDefaultMode=0`, yaitu NV12 1920×1080@60. DirectShow menempatkan YUY2 1920×1080@60 pada urutan pertama. Kedua backend selaras dengan default aplikasi.
- Ini adalah **default yang dinegosiasikan**, bukan bukti bahwa kualitas streaming aktif otomatis mengubah media type consumer yang sudah tersambung. MF/DirectShow masih menawarkan daftar mode statis; renegosiasi saat kualitas berubah tetap memerlukan kontrak consumer dan pengujian Windows tersendiri.

## P1 — backpressure, freshness, diagnosis, timing

- `MfStream::RequestSample` menggunakan `TokenQueue` dengan batas 8 token. Request yang datang ketika penuh ditolak menggunakan `MF_E_NOTACCEPTING`; token yang sudah diterima tetap FIFO. Pada 60 FPS, 8 token setara sekitar 133 ms antrean.
- `FrameReader` menilai freshness dari timestamp frame slot, bukan heartbeat saja. Heartbeat hanya menyatakan proses writer masih hidup. DirectShow dan MF melepas frame yang melewati ambang stale.
- DirectShow mencatat mapping Global/Local, frame counter, umur frame, dan jumlah hasil `FrameReader::Read()` (`Updated`, `Unchanged`, `Torn`, `NoFrame`) per jendela diagnosis.
- MF mencatat jitter aktual terhadap deadline `FrameClock` (rata-rata dan maksimum), FPS sampel, FPS frame unik, stale events, token high-water/overflow, dan frame clock yang dilewati. High-resolution waitable timer sudah dipakai bila tersedia; fallback timer biasa + spin berbatas dipertahankan.
- `VirtualCameraService` mencatat FPS frame yang masuk ke `Submit` dan FPS yang berhasil ditulis ke shared memory. Perbedaan keduanya menunjukkan frame yang tergantikan pada slot latest-frame atau gagal diproses; ini bukan pengukuran latency perangkat.

## P2 — alokasi, konversi, scaling, decoder

- **MF buffer pool dievaluasi tetapi belum diaktifkan.** `MEMediaSample` dipublikasikan ke consumer dan dapat tetap direferensikan setelah `Deliver` kembali. Menggunakan ulang `IMFMediaBuffer` tanpa allocator resmi/callback pelepasan dapat menimpa sampel yang masih in-flight. Implementasi saat ini tetap membuat buffer per sampel; optimasi aman berikutnya adalah memakai sample allocator MF resmi dan mengukur jumlah sampel tertahan.
- BGRA→NV12 sudah memiliki jalur SSE2 untuk x86/x64 dengan jalur skalar sebagai tail/fallback. Tes `TestNv12AgainstScalar` memeriksa hasil SIMD agar identik dengan referensi skalar.
- `FrameComposer` sudah menggunakan buffer transform dan tabel kolom yang dipakai ulang. Perubahan ini menambahkan cache peta horizontal/vertikal; pembagian integer untuk peta scaling tidak lagi diulang pada setiap frame selama ukuran sumber/tujuan tidak berubah. Jalur ukuran sama tanpa transform tetap menghindari scaling/copy tambahan di `VirtualCameraService`.
- Decoder FFmpeg tetap software secara default. `IDCAM_FFMPEG_HWACCEL=auto` mengaktifkan `-hwaccel auto` secara opt-in. Hasil hardware belum diasumsikan lebih cepat karena output BGRA tetap harus tersedia di CPU.
- `tools/benchmark-ffmpeg.ps1` membandingkan software dan hardware-auto pada file H.264 yang sama. Benchmark harus dijalankan pada mesin Windows target dengan build FFmpeg dan GPU yang benar-benar digunakan.

## Validasi yang dijalankan di lingkungan ini

- CMake Release + CTest: `native_tests` dan `mf_tests` lulus.
- CMake Debug dengan `-Wall -Wextra -Wpedantic -fsanitize=address,undefined`: kedua suite lulus.
- Build Windows MSVC untuk `mf_source.cpp`, `vcam_filter.cpp`, Frame Server, DirectShow COM, dan .NET solution belum dapat dijalankan di lingkungan Linux ini.
- Pengujian runtime Windows Camera/OBS, MF allocator pool, jitter perangkat nyata, FFmpeg software-vs-hardware, dan perubahan format pada graph yang sedang tersambung belum dilakukan.
