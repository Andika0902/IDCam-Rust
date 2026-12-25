> **Status superseding (3 Desember 2026):** Dokumen ini merekam remediasi historis 1080p60 dan bukan spesifikasi kualitas terbaru. Virtual Camera kini diarahkan memakai `DefaultResolution` / `DefaultFrameRate` Streaming Quality, dan pengaturan duplikat `VirtualCameraResolution` / `VirtualCameraFrameRate` dihapus. Shared-memory protocol dinaikkan ke v2 dengan kapasitas maksimum 3840×2160 BGRA. Media Foundation dan DirectShow masih memiliki enumerasi media type statis; karena itu perubahan kualitas pada graph yang sudah tersambung belum boleh dianggap sudah renegosiasi otomatis.

# Remediasi 1080p60 / low-latency (4 Desember 2026)

Status verifikasi di bagian bawah. **Belum ada pengujian di Windows, OBS, atau kamera Android.**

## Akar masalah yang ditemukan (analisis statis)
1. **MF terlihat 30 FPS**: `MfStream::Run` menunggu jatuh tempo frame dengan `condition_variable::wait_for`. Di Windows wait_for dibulatkan ke granularitas timer sistem (~15,6 ms), sehingga periode 16,67 ms menjadi ~31 ms. Tabel mode sebenarnya sudah memuat 1080p60, tetapi default/tipe pertama adalah 720p30.
2. **Default 720p30**: `kModes[0]`, `AppSettings`, `CameraViewModel`.
3. **DirectShow hanya placeholder (kemungkinan penyebab)**: SDDL penulis (`SharedFrameWriter`) tidak memberi hak baca kepada Interactive Users/AppContainer walau komentarnya menyatakan "semua orang hanya-baca". Pembaca non-elevated (mis. OBS) mendapat ACCESS_DENIED pada `Global\` lalu jatuh ke `Local\` yang tidak ada. Ini kesimpulan dari kode, belum dikonfirmasi di runtime; log baru membedakan penyebabnya.
4. **Frame basi tetap tampil**: pembaca hanya memeriksa detak penulis, yang ikut diperbarui `Heartbeat()`.
5. **Antrean token MF** (`std::deque`) tanpa batas.
6. **Biaya CPU**: konversi NV12 per piksel dengan initializer_list; `FrameComposer.Transform` memakai switch per piksel; dua salinan 8 MB per frame di `VirtualCameraService` pada kasus tanpa transform.

## Perubahan
| Area | Berkas | Perubahan |
|---|---|---|
| MF mode | `mf_format.h` | Urutan mode: tertinggi dulu; default = NV12 1920x1080@60 |
| MF timing | `mf_source.cpp` | High-resolution waitable timer per thread (tanpa mengubah timer global), fallback timer biasa + spin berbatas, event bangun untuk Stop/Pause/Shutdown, MMCSS "Capture" hanya untuk thread pengirim, log statistik tiap 5 dtk |
| MF antrean | `mf_token_queue.h`, `mf_source.cpp` | Antrean FIFO berbatas 32; token diterima tidak pernah dibuang; kelebihan ditolak `MF_E_INVALIDREQUEST` + dilog; Clear saat Stop/Shutdown |
| Kesegaran | `protocol.h`, `frame_reader.h`, `mf_renderer.h`, `vcam_filter.cpp` | `LatestFrameAgeMs` dari timestamp slot (bukan detak). Batas basi = 12 periode frame nominal, dijepit 250..1000 ms. Frame basi -> layar tunggu; frame baru langsung dipakai. **Tanpa perubahan protokol kabel.** |
| DirectShow | `vcam_filter.cpp`, `frame_source.h` | Tabel format 1080p60 dulu; interval tak ditentukan -> 60 fps; log sebab kegagalan (tidak ditemukan / akses ditolak / MapView gagal / header invalid / berhasil) dan statistik pengiriman |
| ACL | `SharedFrameWriter.cs`, broker `Program.cs` | Menambah `GR` untuk IU dan AC (writer) dan AC (broker), sesuai maksud yang sudah terdokumentasi |
| Konversi | `mf_convert.cpp` | NV12: satu lintasan + SSE2; **bit-identik** dengan referensi (56 bentuk/pola diuji), ~2,1x lebih cepat |
| C# | `AppSettings.cs`, `CameraViewModel.cs` | Default 1080p60 (stream dan vcam). Berkas lama yang menyimpan nilai eksplisit tidak ditimpa; hanya properti yang hilang dari JSON memakai default baru |
| C# | `VirtualCameraService.cs`, `FrameComposer.cs` | Jalur langsung tanpa salinan kanvas bila ukuran sama dan tanpa rotasi/cermin; rotasi/cermin tanpa switch per piksel (identik, diuji) |
| Alat | `CMakeLists.txt`, `mfcam_selftest.cpp` | Link `avrt`; selftest memakai `FindMode` dan memeriksa pacing 60 fps |

## Yang sengaja tidak diubah
Protokol shared memory (magic, versi, ukuran, offset, seqlock), CLSID/registrasi COM, namespace mapping, broker, `FramePipeline` (sudah latest-wins), argumen FFmpeg. Pooling `IMFMediaBuffer` tidak dilakukan: tanpa pengujian Frame Server nyata risiko buffer dipakai ulang sebelum selesai dikonsumsi lebih besar daripada manfaatnya.

## Diverifikasi di sandbox Linux
- `native_tests` 192 pemeriksaan, `mf_tests` 1174 pemeriksaan, 0 gagal (Release, serta Debug dengan ASan+UBSan -Wall -Wextra tanpa peringatan).
- Cek sintaks mingw-w64 x64: `mf_source.cpp` (dengan shim untuk antarmuka yang tidak ada di SDK mingw), `mf_dll.cpp`, `mfcam_selftest.cpp`, `vcam_filter.cpp`; x86: `vcam_filter.cpp`, `dll_main.cpp`. Ini hanya sintaks/tipe, bukan MSVC dan bukan runtime.
- C# `IDCam.Core` + `IDCam.VirtualCamera` + `AppPaths` dikompilasi (net10.0, warnings-as-errors) di proyek sementara; `FrameComposer` baru identik dengan implementasi lama pada 40 kombinasi.

## BELUM diverifikasi
`dotnet build IDCam.slnx` dan `dotnet test` (NuGet tidak dapat dijangkau; WPF), build MSVC x64/x86, `idcam_mfcam_ctl selftest/probe`, `idcam_vcam_diag`, OBS/Kamera Windows/Chrome, 60 FPS aktual, latency end-to-end, CPU/memori Windows, hasil ACL baru lintas sesi. Tes C# yang diubah (`SettingsValidatorTests`, `VirtualCameraSettingsTests`, `JsonSettingsServiceTests`) belum dijalankan.
Benchmark konversi (Linux, 1 core, 1920x1080): referensi 7,03 ms -> baru 3,38 ms per frame.
