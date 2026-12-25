> **Catatan audit 3 Desember 2026:** Shared-memory protocol sekarang v2 (3840×2160 BGRA), dan sumber resolusi/FPS di aplikasi adalah Streaming Quality. Daftar mode Media Foundation yang dinegosiasikan consumer tetap statis dalam source saat ini; renegosiasi otomatis pada sesi Frame Server yang sudah berjalan belum selesai/teruji. Keterangan tabel dan kontrak lama di bawah ini mendeskripsikan implementasi dasar, bukan bukti bahwa media type aktif mengikuti kualitas streaming.

# Backend Media Foundation (Windows 11)

Backend ini menambahkan kamera virtual **"IDCam Camera (Media Foundation)"** untuk aplikasi yang memakai Windows Camera Frame Server / Media Foundation
(Windows Camera, Teams, Zoom/Meet/Discord versi yang memakai jalur MF). Backend DirectShow (`idcam_vcam.dll`, "IDCam Virtual Camera") tidak diubah
dan tetap menjadi jalur untuk OBS dan TikTok Live Studio. Keduanya adalah dua entri perangkat terpisah dengan CLSID berbeda; tidak saling mengganggu.

> **Status verifikasi (jujur):** lapisan murni dan pengujian portabel dapat dijalankan di Linux; kode Windows COM/Frame Server serta C# tetap memerlukan
> build dan pengujian di Windows 11 dengan MSVC + Windows SDK. Perubahan terbaru memperbaiki model pull Media Foundation, enumerasi nama kamera, kategori perangkat,
> buffer, dan namespace memori bersama. Ini belum membuktikan bahwa Windows Camera/Teams/Zoom/Discord berhasil di mesin target.

## Ketersediaan OS
`MFCreateVirtualCamera` (mfsensorgroup.dll, `mfvirtualcamera.h`) hanya ada di **Windows 11 (build 22000+)**. Di Windows 10 backend ini tidak tersedia:
`idcam_mfcam_ctl status/install` mendeteksinya, mencetak alasan, dan keluar dengan kode 3 tanpa mengubah apa pun. Windows 10 tetap memakai DirectShow.

## Arsitektur

```
ponsel -> scrcpy -> ffmpeg -> FramePipeline -> VirtualCameraService -> SharedFrameWriter (satu-satunya penulis)
                                                                         |  memori bersama "Global\IDCam.VirtualCamera.Frames.v2" (protokol v2, seqlock 3 slot)
              +----------------------------------------------------------+----------------------------------------+
              | idcam_vcam.dll (DirectShow)                                idcam_mfcam.dll (Media Foundation)       |
              | FrameSource+FrameReader -> ConvertBgra(YUY2/RGB24)         MappingFeed+FrameReader -> FrameRenderer |
              | thread pengirim -> IMemInputPin::Receive                   RequestSample -> MEMediaSample         |
              +--> OBS, TikTok Live Studio, peramban (DirectShow)          +--> Windows Frame Server -> aplikasi MF   |
```
Tidak ada pipeline kamera kedua: ADB, scrcpy, decoding, zoom/filter, rotasi, dan letterbox tetap hanya terjadi di aplikasi IDCam. Kedua DLL hanya **membaca**
blok memori yang sama dengan `FrameReader` yang sama (`frame_reader.h`). Tes `TestSharedSource` membuktikan keluaran YUY2 kedua backend identik byte demi byte
untuk blok memori yang sama.

| Berkas | Isi |
|---|---|
| `src/mf_format.h` | tabel 18 mode (NV12/YUY2/RGB32 x 640x480/1280x720/1920x1080 x 30/60), ukuran frame, `FindMode` (murni) |
| `src/mf_timing.h` | `FrameClock`: cap waktu = awal + n*1e7/fps (tanpa drift), naik tegas, lompat bila terlambat >2 frame (murni) |
| `src/mf_convert.*` | BGRA -> NV12 (BT.601 terbatas, sama dengan YUY2 DirectShow), YUY2 via `ConvertBgra`, RGB32 (murni) |
| `src/mf_renderer.h` | frame IDCam bila penulis hidup, layar tunggu bila tidak; cache; skala/letterbox (murni, sumber disuntikkan) |
| `src/mf_feed_win.h` | membuka memori bersama (hanya-baca); urutan nama: env uji, `Global\...`, `Local\...` |
| `src/mf_source.cpp` | `MfSource` (IMFMediaSourceEx termasuk SetD3DManager, IMFGetService, IKsControl, IMFSampleAllocatorControl), `MfStream` (IMFMediaStream2), `MfActivate` (IMFActivate; atribut aktivasi disalin ke source; ShutdownObject/DetachObject E_NOTIMPL) |
| `src/mf_dll.cpp`, `idcam_mfcam.def` | class factory (IMFActivate atau langsung sumber), DllRegisterServer ke **HKLM** dengan baca-ulang dan pembatalan |
| `tools/mfcam_ctl.cpp` | `status`, `install`, `uninstall`, `probe`, `selftest` |
| `tools/mfcam_selftest.cpp` | tes kontrak MF in-proc (Windows 11) |

## Kontrak Media Foundation yang diimplementasikan
- Stream descriptor tunggal (id 0) dengan 18 tipe media dan tipe saat ini = NV12 1920x1080@60. Ini selaras dengan `AppSettings.DefaultResolution=P1080` dan `DefaultFrameRate=60`; aplikasi kamera tetap boleh memilih tipe lain yang ditawarkan. Atribut stream: `MF_DEVICESTREAM_STREAM_CATEGORY=PINNAME_VIDEO_CAPTURE`, `MF_DEVICESTREAM_STREAM_ID`, `MF_DEVICESTREAM_FRAMESERVER_SHARED=1`, `MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES=Color`.
- Tipe media: major/subtype, ukuran, frame rate (+range), PAR 1:1, progresif, sampel independen, ukuran sampel, stride positif (atas ke bawah), bitrate, rentang nominal, matriks BT.601.
- Tipe di luar daftar ditolak pada `SetCurrentMediaType`; `Start` membaca tipe dari deskriptor milik PD yang diberikan klien (klien boleh mengklon PD) dan menolak yang tidak dikenal (`MF_E_INVALIDMEDIATYPE`).
- Peristiwa sesuai kontrak Frame Server: sumber `MESourceStarted` lalu `MENewStream` (pertama) / `MEUpdatedStream` (berikutnya); setelah itu stream `MEStreamStarted`, `MEMediaSample`, `MEStreamStopped`; sumber `MESourceStopped`. Setelah `Shutdown`, semua metode mengembalikan `MF_E_SHUTDOWN`.
- Sumber live: `MFMEDIASOURCE_IS_LIVE`; `Pause` -> `MF_E_INVALID_STATE_TRANSITION`.
- Sampel: **pull model**. Satu `MEMediaSample` hanya diterbitkan untuk setiap `RequestSample`; token disimpan FIFO dan dipasang pada `MFSampleExtension_Token`. Request saat PAUSED tetap menunggu hingga RUNNING. Tidak ada sampel spontan tanpa permintaan.
- Sampel memakai satu `IMFMediaBuffer` baru per frame; ukuran kapasitas, hasil `Unlock`, dan `SetCurrentLength` diperiksa sebelum sampel diterbitkan. Pool buffer custom sengaja belum dipakai: `MEMediaSample` dapat ditahan consumer setelah event diterbitkan, sehingga buffer yang digunakan ulang tanpa allocator MF/callback pelepasan akan merusak frame in-flight. Kesalahan asinkron dikirim sebagai `MEError`.
- Thread: satu thread per stream menunggu permintaan dan deadline `FrameClock`; condition variable membangunkannya saat request/pause/stop. Start/Stop/Shutdown diserialkan; Stop dan Shutdown selalu `join`. Tidak ada ketergantungan pada pembuatan waitable timer di proses Frame Server.
- Tanpa frame: layar "Menunggu kamera dari IDCam" (sama dengan DirectShow). Penulis berhenti/mati (`active=0` atau detak >2 detik): kembali ke layar tunggu dan pemetaan dilepas.
- Antrean `RequestSample` dibatasi 8 token (sekitar 133 ms pada 60 FPS). Ketika penuh, request baru ditolak dengan `MF_E_NOTACCEPTING`; token yang sudah diterima tetap FIFO dan tidak dibuang diam-diam.
- Diagnostik tiap 5 detik mencatat FPS sampel, FPS frame unik dari writer, umur frame, stale events, high-water token, overflow, frame clock skipped, serta jitter rata-rata/maksimum terhadap deadline. Waitable timer high-resolution digunakan bila OS mendukung, dengan fallback timer biasa + spin berbatas.

## Risiko dan hal yang BELUM terbukti (periksa dulu di Windows)
1. **Hak membuat Global section.** Penulis C# hanya membuka `Global\IDCam.VirtualCamera.Frames.v2` yang dibuat oleh broker LocalSystem. Aplikasi tidak lagi mencoba membuat mapping sendiri atau fallback ke `Local\...`. Jika broker/mapping tidak tersedia atau ACL menolak akses, virtual camera melaporkan `SharedMemoryFailed` dengan rincian Win32 di log; ini mencegah status aktif palsu ketika Frame Server di Session 0 tidak dapat menerima frame.
2. **Kompilasi dan eksekusi Windows belum dilakukan di lingkungan ini.** Kode COM Windows (`mf_source.cpp`, `mf_dll.cpp`, `mfcam_ctl.cpp`, `mfcam_selftest.cpp`) harus dibangun dengan Visual Studio 2022 + Windows SDK 10.0.22000 atau lebih baru. Nama API/ABI dan perilaku Frame Server harus dikonfirmasi oleh build serta `selftest`.
3. **Frame Server dan aplikasi nyata.** `idcam_mfcam_ctl probe` harus menerima sampel; jalankan IDCam bersamaan untuk memastikan sampel berisi frame ponsel, bukan slate. Uji berikutnya tetap perlu di Windows Camera, Chrome/Edge (Meet), Teams, Zoom, Discord. OBS dan TikTok Live Studio tetap memakai DirectShow.
4. **Probe memiliki batas timeout operasional.** `ReadSample` yang sinkron dapat menunggu lebih lama daripada deadline jika Frame Server tidak mengembalikan sampel; bila probe tampak macet, hentikan proses dan ambil log Frame Server/Event Viewer.
5. **Integrasi UI C# belum otomatis.** Pemasangan MF masih melalui `scripts\register-mfcam.ps1 -Apply` sebagai Administrator. Tombol pemasangan driver pada UI belum mengelola backend MF.
6. **Performa.** Satu alokasi buffer per frame; pool `IMFTrackedSample` belum dibuat. Ini optimasi, bukan prasyarat enumerasi kamera.

## Pemasangan
```powershell
scripts\build-vcam.ps1                                  # butuh VS 2022+ (C++ desktop) dan Windows SDK 10.0.22000+
scripts\register-mfcam.ps1                              # periksa status (tidak mengubah apa pun)
scripts\register-mfcam.ps1 -Apply                       # Administrator: salin ke Program Files, daftarkan COM, buat kamera, VERIFIKASI
scripts\register-mfcam.ps1 -Uninstall                   # Administrator: lepas kamera dan registrasi COM
scripts\diagnose-mfcam.ps1                            # kumpulkan status, probe, PnP, dan event log
```
`install` menulis HKLM lewat `DllRegisterServer` (dibaca ulang, dibatalkan bila gagal), membuat kamera `MFVirtualCameraLifetime_System` + `MFVirtualCameraAccess_AllUsers`
(persisten lintas reboot, tidak perlu mendaftar ulang tiap IDCam dibuka), lalu hanya melaporkan sukses bila kamera terlihat lewat `MFEnumDeviceSources` **dan** 10 sampel
dibaca lewat Frame Server. DLL di bawah `C:\Users\` ditolak. Upgrade: jalankan `-Apply` lagi (menimpa berkas, mendaftar ulang COM; kamera dengan nama dan CLSID yang sama dipakai ulang).
Registrasi ini tidak menyentuh kunci DirectShow.

## Tes
Portabel (g++, tanpa Windows) — dijalankan:
```
g++ -std=c++20 -O2 -pthread -Inative/vcam/src native/vcam/tests/mf_tests.cpp native/vcam/src/frame_ops.cpp native/vcam/src/mf_convert.cpp -o mf_tests && ./mf_tests
g++ -std=c++20 -O2 -pthread -Inative/vcam/src native/vcam/tests/native_tests.cpp native/vcam/src/frame_ops.cpp -o native_tests && ./native_tests   # tes DirectShow yang sudah ada
```
Cakupan `mf_tests`: tabel mode (tanpa duplikat, ukuran genap, `FindMode` tepat), `FrameClock` (naik tegas, jumlah durasi 1 detik tepat, lompat bila terlambat, jam mundur, reset), konversi NV12/YUY2/RGB32 (nilai warna, konsistensi Y antar format), `FrameRenderer` (layar tunggu, pembatasan percobaan buka 500 ms, frame hidup, penulis berhenti, detak kedaluwarsa, letterbox, ukuran tidak valid), dan kesamaan keluaran dua backend untuk memori bersama yang sama.

Windows 11 (belum dijalankan): `idcam_mfcam_ctl selftest` memeriksa aktivasi COM (factory, IMFActivate), antarmuka, deskriptor dan negosiasi tipe, aliran peristiwa, `RequestSample`/round-trip token, antrean request saat PAUSED, cap waktu/durasi/ukuran sampel, isi frame dari memori bersama (merah -> Y NV12 ~82, lalu kembali ke layar tunggu), 20x Start/Stop dengan pergantian mode, `Shutdown`, dan `DllCanUnloadNow == S_OK` (tidak ada objek bocor).
`idcam_mfcam_ctl probe` membaca sampel lewat Frame Server seperti aplikasi lain.
Pengujian manual yang tetap perlu: Kamera Windows, Chrome/Edge (Meet), Teams, Zoom, Discord; OBS dan TikTok Live Studio memakai entri DirectShow dan harus tetap berfungsi.

## Daftar berkas
Ditambahkan: `native/vcam/src/{mf_format.h,mf_timing.h,mf_convert.h,mf_convert.cpp,mf_renderer.h,mf_feed_win.h,mf_ids.h,mf_source.cpp,mf_dll.cpp}`, `native/vcam/idcam_mfcam.def`,
`native/vcam/tools/{mfcam_ctl.cpp,mfcam_selftest.cpp,mfcam_selftest.h}`, `native/vcam/tests/mf_tests.cpp`, `scripts/register-mfcam.ps1`, `docs/09-media-foundation.md`.
Diubah: `native/vcam/CMakeLists.txt` (target `idcam_mf_core`, `mf_tests`, `idcam_mfcam`, `idcam_mfcam_ctl`), `scripts/build-vcam.ps1` (menyalin hasil MF x64), `docs/08-kamera-virtual.md`, `README.md`.
Tidak diubah: implementasi filter DirectShow inti (`vcam_filter.cpp`, `dll_main.cpp`), installer/driver C#; `frame_source.h`, `mf_feed_win.h`, dan `protocol.h` hanya memakai namespace Global broker; fallback Local dihapus agar tidak ada producer/consumer yang terhubung ke mapping lintas-sesi yang salah.
