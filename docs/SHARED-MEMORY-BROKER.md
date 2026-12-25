# IDCam Shared Memory Broker

## Tujuan

`FrameServer` berjalan sebagai `NT AUTHORITY\\LocalService` pada Session 0, sedangkan aplikasi IDCam berjalan pada sesi pengguna interaktif. Broker Windows Service menyediakan satu section bernama `Global\\IDCam.VirtualCamera.Frames.v2` sehingga kedua sesi membaca blok frame yang sama.

Broker tidak membuat pipeline video kedua dan tidak mengubah format protokol. IDCam WPF tetap mengirim frame melalui:

`CameraStreamer.FrameReady -> FramePipeline.Submit -> OnPipelineFrame -> VirtualCameraService.Submit -> SharedFrameWriter.Write`

DirectShow dan Media Foundation tetap membaca protokol ring-buffer yang sama.

## Keamanan mapping

Broker dijalankan sebagai `LocalSystem` agar dapat membuat page-file-backed global mapping. ACL mapping:
- `SYSTEM` dan `Administrators`: full access.
- `Interactive Users`: read/write untuk proses IDCam di sesi desktop.
- `LocalService`: read untuk Windows Frame Server.
- `Everyone` dan AppContainer tidak diberi ACE eksplisit. `LocalService` tetap read-only untuk Frame Server.

**Catatan keamanan:** ACE `Interactive Users` read/write masih merupakan izin berbasis grup, bukan identitas proses IDCam tertentu. Mutex single-writer mencegah dua instance IDCam kooperatif menulis bersamaan, tetapi bukan batas keamanan terhadap proses interaktif lain yang sengaja membuka mapping. ACL per-logon-SID / broker IPC yang memediasi penulisan masih diperlukan sebelum menyebut izin writer least-privilege.

Mapping dibuka native DirectShow dan Media Foundation menggunakan `FILE_MAP_READ`. Aplikasi WPF membuka mapping global menggunakan `FILE_MAP_READ | FILE_MAP_WRITE`. Jika broker tidak terpasang/tersedia, `SharedFrameWriter` gagal dengan `SharedMemoryFailed`; aplikasi tidak membuat mapping Local atau mengiklankan kamera aktif palsu.

## Build dan pemasangan di Windows

Jalankan PowerShell **sebagai Administrator** dari root repository:

```powershell
.\\scripts\\install-shared-memory-broker.ps1 -Install
```

Skrip membangun crate Rust `idcam-broker` untuk `x86_64-pc-windows-msvc`, menghentikan service lama sebelum mengganti executable, memasang service `IDCamSharedMemoryBroker` sebagai `LocalSystem`, mengatur startup otomatis, lalu memulai service. File binary mempertahankan nama `IDCam.SharedMemoryBroker.exe` demi kompatibilitas installer. Service hanya siap setelah mapping Global dibuat dan header tervalidasi; installer kemudian menguji pembukaan mapping dari sesi interaktif.

Pemasangan kamera MF melalui `scripts\\register-mfcam.ps1 -Apply` kini memasang/memastikan broker lebih dahulu. Setelah service terpasang, installer membuka mapping dari sesi interaktif dan memvalidasi header v2. Tutup semua instance IDCam sebelum memperbarui broker, lalu buka kembali aplikasi setelah pemasangan selesai.

Hapus service (mapping akan hilang setelah seluruh handle dilepas):

```powershell
.\\scripts\\install-shared-memory-broker.ps1 -Uninstall
```

Uninstall kamera MF tidak otomatis menghapus broker karena mapping yang sama dapat dipakai backend DirectShow.

## Diagnostik

- Log aplikasi: harus mencatat `Shared memory kamera tersedia lintas sesi melalui namespace Global\\`.
- Log/debug output native: `[IDCam MF] Shared memory berhasil dibuka: Global\\IDCam.VirtualCamera.Frames.v2`.
- Bila `OpenFileMapping` gagal, Debug Output mencatat nama mapping dan Win32 error.
- `Local\\` bukan bukti keberhasilan MF lintas sesi.

## Batas validasi

Tes C++ portabel menguji core frame/protokol saja. Project service, C# writer, Windows API, service installation, native MF DLL, dan akses Frame Server wajib dibangun dan diuji pada Windows 11 x64 dengan .NET 10 SDK, Visual Studio C++ workload, serta Windows SDK. Jangan menganggap MF live berhasil sebelum aplikasi Kamera/Chrome menerima frame aktual.

## Protokol v2 dan kualitas streaming

Protokol v2 memakai slot BGRA berkapasitas `3840 × 2160 × 4` byte agar seluruh rentang resolusi Streaming Quality IDCam (hingga 4K) dapat ditampung tanpa overflow. Perubahan kapasitas ini tidak kompatibel dengan mapping v1; nama object ikut dinaikkan ke `Frames.v2`. Tutup IDCam, hentikan broker, dan pastikan semua consumer kamera ditutup sebelum mengganti paket. Mapping v1 tidak ditimpa atau dipakai sebagai v2.

Virtual Camera tidak lagi menyimpan pilihan resolusi/FPS sendiri. `CameraViewModel` membangun `VirtualCameraOptions` dari `DefaultResolution` dan `DefaultFrameRate` yang juga dipakai untuk memulai sesi streaming. Properti JSON lama `VirtualCameraResolution` dan `VirtualCameraFrameRate` diabaikan oleh serializer, sehingga tidak menggagalkan pembacaan pengaturan lama.

Batas penting: media type yang sudah dinegosiasikan aplikasi consumer (MF/DirectShow) tetap berada di bawah kendali consumer. Source saat ini masih menawarkan daftar mode statis; perubahan streaming quality mengubah ukuran frame sumber/kanvas dan descriptor shared memory, tetapi renegosiasi aktif pada graph DirectShow / MF consumer belum diverifikasi dan belum dapat dinyatakan otomatis end-to-end.


## Readiness dan perilaku gagal-tertutup

Broker membuat mapping pada `IHostedService.StartAsync`, bukan di loop `BackgroundService`. Karena itu Windows Service tidak dianggap berhasil mulai sebelum mapping dibuat, DACL diterapkan, view dipetakan, dan header v2 divalidasi. Jika salah satu langkah gagal, startup service gagal.

Skrip `install-shared-memory-broker.ps1` juga membuka mapping dari sesi interaktif setelah service berstatus `RUNNING` dan memeriksa magic, versi, jumlah slot, kapasitas slot, serta ukuran header. Status SCM saja tidak dianggap bukti readiness.

`SharedFrameWriter` hanya membuka mapping Global broker. Ia tidak membuat mapping baru dan tidak fallback ke `Local\`. Jika mapping tidak ada atau akses ditolak, virtual camera gagal dengan `SharedMemoryFailed`; ini sengaja dipilih agar aplikasi tidak mengiklankan kamera aktif yang hanya dapat dibaca oleh proses pada sesi pengguna.
