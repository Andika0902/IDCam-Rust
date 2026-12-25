# IDCam — Remediasi bahasa installer dan latency frame

Tanggal: 2026-12-06

## Perubahan

### 1. Bahasa installer diterapkan ke aplikasi

- `installer/IDCam.iss` menyimpan bahasa wizard aktif (`english` atau `indonesian`) ke `%LOCALAPPDATA%\\IDCam\\installer-language.txt` setelah komponen instalasi berhasil dipasang.
- `AppPaths` mengekspos lokasi marker tersebut.
- `JsonSettingsService` membaca marker satu kali saat startup, menerapkannya ke `AppSettings.Language`, menyimpan hasilnya ke `settings.json`, lalu menghapus marker.
- Pilihan bahasa yang diubah kemudian melalui Pengaturan IDCam tetap menjadi sumber kebenaran; marker installer tidak terus menimpa preferensi pengguna.
- Ditambahkan tes untuk instalasi baru dan upgrade dengan file pengaturan lama.

### 2. Mengurangi overhead jalur virtual camera

- `SharedFrameWriter` tetap memakai named mutex untuk mengunci proses klaim/inisialisasi mapping.
- Named mutex tidak lagi diambil pada setiap frame. Producer hanya satu worker dan kepemilikan diperiksa melalui field `Active` dan `WriterPid` yang dibaca secara volatile.
- Klaim writer kedua ditolak ketika mapping masih aktif dan PID pemilik masih hidup.
- Penulisan payload tetap menggunakan protokol seqlock tiga slot; pembaca tetap mengambil frame terbaru dan tidak menahan producer.

### 3. Mengurangi penahanan output FFmpeg

- Output rawvideo menggunakan `-fps_mode passthrough` agar FFmpeg tidak melakukan sinkronisasi CFR yang dapat menahan, menggandakan, atau membuang frame untuk mengejar clock output.
- `-flush_packets 1` meminta muxer melepas paket output segera.
- Pengiriman ke stdin decoder tidak lagi memanggil `FlushAsync` untuk setiap potongan TCP; `WriteAsync` sudah mengirim byte ke anonymous pipe.
- Tes argumen decoder diperbarui.

### 4. DirectShow YUY2

- Konversi BGRA ke YUY2 kini menggunakan SSE2 untuk pasangan piksel ketika SSE2 tersedia.
- Koefisien warna dan aturan pembulatan dipertahankan sama dengan jalur scalar.
- Jalur scalar tetap tersedia sebagai fallback untuk target tanpa SSE2.

## Verifikasi yang berhasil

Build/test C++ portabel dijalankan dengan CMake Release pada Linux x86_64:

- `native_tests`: 194 pemeriksaan, 0 gagal.
- `mf_tests`: 1.178 pemeriksaan, 0 gagal.
- CTest: 2/2 test suite lulus.

Pengujian tersebut mencakup helper frame dan konversi format portabel. Ini bukan pengukuran latency kamera fisik dan bukan verifikasi Windows COM/Media Foundation/DirectShow live.

## Belum dapat diverifikasi di lingkungan audit

Lingkungan audit tidak memiliki .NET SDK, Inno Setup compiler, MSVC, Windows SDK, Windows Service Control Manager, atau kamera Android fisik. Karena itu belum dijalankan:

- `dotnet build IDCam.slnx` dan seluruh xUnit tests;
- kompilasi DLL Windows x64/x86 dan Inno Setup;
- instalasi/upgrade aktual pada Windows;
- pengujian live Android → preview → Media Foundation/DirectShow;
- pengukuran latency glass-to-glass dengan kamera fisik.

## Pengujian Windows yang wajib sebelum rilis

1. Jalankan installer dua kali: pilih English, lalu Indonesian. Setelah tiap instalasi, buka IDCam dan pastikan bahasa UI sesuai pilihan wizard.
2. Buka Pengaturan IDCam, ubah bahasa secara manual, tutup dan buka kembali aplikasi; bahasa manual harus tetap tersimpan.
3. Build Release dan jalankan seluruh tes .NET.
4. Build native x64/x86 dengan toolchain Windows dan jalankan self-test Media Foundation.
5. Uji preview, Windows Camera, OBS, serta satu aplikasi DirectShow. Periksa log metrik streaming dan umur frame (`FrameAgeMs`) agar bisa membedakan keterlambatan decoder dari keterlambatan consumer.
6. Ukur latency fisik dengan metode yang sama untuk preview, Media Foundation, dan DirectShow. Jangan menyimpulkan angka latency dari FPS atau metrik processing saja.
