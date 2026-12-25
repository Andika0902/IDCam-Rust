# Kamera virtual (IDCam Virtual Camera)

Saat tombol **Nyalakan kamera** ditekan, IDCam menyalakan kamera ponsel dan sekaligus menyalakan webcam virtual **"IDCam Virtual Camera"**
yang terlihat di OBS (Video Capture Device), Discord, peramban berbasis Chromium/Firefox, dan aplikasi lain yang memakai kamera DirectShow.
Kode ini ditulis sendiri; tidak ada kode, aset, atau binary Plugcam, Softcam, maupun Macaron Cam di dalamnya.

## Alur frame

```
ponsel -> scrcpy -> ffmpeg -> FramePipeline (zoom digital + filter) -+-> PreviewSurface (WPF)
                                                                      +-> VirtualCameraService.Submit
VirtualCameraService (thread sendiri): rotasi + cermin + letterbox -> kanvas dengan dimensi Streaming Quality aktif (hingga 3840x2160 BGRA)
   -> SharedFrameWriter: memori bersama bernama "Global\IDCam.VirtualCamera.Frames.v2" (3 slot, seqlock)
idcam_vcam.dll (filter DirectShow di proses OBS/Discord/...): membaca slot terbaru tiap 1/fps detik,
   skala bila perlu, konversi ke YUY2 atau RGB24, lalu IMemInputPin::Receive. Tanpa frame: layar "Menunggu kamera dari IDCam".
```

Broker Windows Service wajib aktif agar mapping Global tersedia. Frame berasal dari `FramePipeline`, bukan tangkapan layar preview. Rotasi dan cermin yang sama dengan preview diterapkan pada kamera virtual.
Streaming Quality merupakan satu-satunya sumber resolusi/FPS. `CameraViewModel` memakai `DefaultResolution` dan `DefaultFrameRate` yang sama untuk `CameraStreamRequest` dan `VirtualCameraOptions`; decoder diminta menghasilkan lebar sesuai resolusi streaming aktif. UI tidak lagi memiliki kontrol kualitas Virtual Camera terpisah. Properti kualitas lama pada JSON diabaikan.

## Berkas

| Berkas | Isi |
|---|---|
| `native/vcam/src/protocol.h` + `src/IDCam.VirtualCamera/VirtualCameraProtocol.cs` | tata letak memori bersama (harus sama; dites) |
| `native/vcam/src/frame_ops.*` | letterbox, skala bilinear, BGRA ke YUY2/RGB24 (murni, dites dengan g++) |
| `native/vcam/src/frame_reader.h` | pembaca seqlock (murni, dites) |
| `native/vcam/src/vcam_filter.cpp` | filter sumber DirectShow, pin capture, IAMStreamConfig, IKsPropertySet, thread pengirim |
| `native/vcam/src/dll_main.cpp` | class factory, DllRegisterServer (per pengguna), DllInstall `machine`; menulis, memverifikasi, dan membatalkan registrasi per hive |
| `native/vcam/tools/vcam_diag.cpp`, `device_select.h` | alat diagnosis mandiri (`idcam_vcam_diag.exe`); `device_select.h` memilih entri IDCam berdasarkan CLSID dan dites di `native_tests` |
| `scripts/diagnose-vcam.ps1`, `scripts/clean-stale-vcam.ps1` | menjalankan diagnosis; melaporkan/membersihkan sisa pendaftaran IDCam lama |
| `src/IDCam.VirtualCamera` | penulis memori bersama, komposer frame, pemasang driver, `IVirtualCameraService` |
| `scripts/build-vcam.ps1` | membangun `idcam_vcam.dll` x64 (wajib) dan x86 (opsional) ke `native/vcam/dist` |

## Build

```powershell
scripts\build-vcam.ps1                 # butuh Visual Studio dengan beban kerja C++ desktop
dotnet build IDCam.slnx -c Debug       # IDCam.App menyalin native\vcam\dist\*\idcam_vcam.dll ke vcam\x64 dan vcam\x86
dotnet test  IDCam.slnx
```

Tes native murni (tanpa Windows): `g++ -std=c++20 -pthread -Inative/vcam/src native/vcam/tests/native_tests.cpp native/vcam/src/frame_ops.cpp -o t && ./t`

## Pemasangan

Ada dua mode, dipilih otomatis berdasarkan lokasi aplikasi:

- **Instalasi standar di `Program Files`:** tombol **Pasang / perbaiki driver** meminta UAC lalu mendaftarkan DLL x64 dan x86 langsung dari folder `vcam` instalasi ke HKLM. DLL yang dimuat oleh OBS Administrator berasal dari folder terlindungi Windows, bukan dari `%LOCALAPPDATA%`.
- **Mode portable di luar `Program Files`:** DLL disalin ke `%LOCALAPPDATA%\IDCam\vcam\<hash>\` dan didaftarkan ke HKCU tanpa UAC. Mode portable tidak pernah mencoba registrasi HKLM.

Saat instalasi machine-wide berhasil, override HKCU milik IDCam dibersihkan agar tidak menutupi registrasi HKLM. Aplikasi tidak otomatis meminta UAC saat startup; gunakan tombol **Pasang Driver** untuk pemasangan/perbaikan machine-wide. Aplikasi tujuan yang sudah terbuka sebelum pemasangan harus ditutup dan dibuka lagi.

Aturan yang dijaga kode:

- `DllRegisterServer` mendaftarkan HKCU; `DllInstall` dengan argumen `machine` mendaftarkan HKLM. Setiap operasi hanya menyentuh hive yang diminta, memverifikasi hasil, dan membatalkan kunci parsial bila gagal.
- HKLM hanya digunakan saat DLL berada di bawah `Program Files`. Tidak ada proses elevated yang memuat DLL dari staging LocalAppData.
- Status machine-wide dinilai dari HKLM pada tampilan 64/32 bit dan harus menunjuk tepat ke DLL bundel x64/x86. Mode portable dinilai dari registrasi pengguna.
- Pelepasan membaca lokasi yang benar-benar terdaftar untuk CLSID IDCam (bukan menebak dari hash DLL yang kebetulan ada), sehingga DLL lama dan pendaftaran ke berkas yang sudah hilang ikut terlepas. Hanya CLSID dan entri perangkat IDCam yang dihapus.
- Sisa pendaftaran IDCam versi lama dengan CLSID lain tidak pernah dihapus otomatis; lihat `scripts\clean-stale-vcam.ps1` (dry-run bawaan).

Untuk diagnosis atau registrasi ulang tanpa bergantung pada tombol aplikasi:

```powershell
# Periksa status HKLM tanpa mengubah registri
powershell -ExecutionPolicy Bypass -File scripts\register-vcam-machine.ps1

# Daftarkan ulang x64 dan x86; jalankan PowerShell sebagai Administrator
powershell -ExecutionPolicy Bypass -File scripts\register-vcam-machine.ps1 -Apply
```

Skrip menolak DLL di luar `Program Files`, memanggil `DllInstall(machine)` dengan `regsvr32` yang sesuai bitness, lalu memverifikasi `InprocServer32`, `ThreadingModel`, dan entri DirectShow pada HKLM Registry64/Registry32. Jangan menjalankan `regsvr32` manual pada DLL dari `%LOCALAPPDATA%` untuk registrasi machine-wide.

## Diagnosis

```powershell
powershell -ExecutionPolicy Bypass -File scripts\diagnose-vcam.ps1            # semua pemeriksaan, x64 dan x86
powershell -ExecutionPolicy Bypass -File scripts\diagnose-vcam.ps1 -NoStream  # tanpa uji streaming
powershell -ExecutionPolicy Bypass -File scripts\clean-stale-vcam.ps1         # lihat sisa pendaftaran IDCam lama (dry-run, tidak menghapus)
powershell -ExecutionPolicy Bypass -File scripts\tests\Test-VcamScripts.ps1   # tes logika kedua skrip di atas (tidak menyentuh registri)
```

`idcam_vcam_diag.exe` (dibangun `scripts\build-vcam.ps1` di `native\vcam\dist`) tidak ikut disalin ke keluaran aplikasi; alat ini hanya untuk diagnosis pengembang dan tidak bergantung pada aplikasi IDCam.
Alat ini hanya membaca registri. Setiap bitness menguji tampilan registri dan DLL miliknya. Pada Windows 64 bit alat **x64 wajib**: bila tidak ada, `diagnose-vcam.ps1`
menampilkan FAIL dan keluar dengan kode 2 (bukan 0); alat x86 opsional dan dilewati bila tidak ada.

Hasil diakhiri **rantai bukti berurutan**; tahap pertama yang tidak lulus adalah lokasi masalah yang paling mungkin:

1. COM activation: `CoCreateInstance(CLSID IDCam)` lewat registri.
2. DirectShow enumeration: CLSID IDCam terlihat lewat `ICreateDevEnum` (kategori Video Capture Sources).
3. Filter dibuat dari moniker: `BindToObject`, dan `GetClassID` instans harus sama dengan CLSID IDCam.
4. Streaming placeholder: filter dari moniker yang sama dijalankan ke sink buatan sendiri dan frame dihitung.

Perangkat diidentifikasi lewat **CLSID, bukan FriendlyName**. Entri lama yang kebetulan bernama sama dilaporkan sebagai `entri LAMA` (WARN), dibedakan dari yang baru, dan tidak pernah dipilih,
jadi tidak menimbulkan FAIL palsu; bila hanya entri lama yang ada, hasilnya FAIL karena CLSID IDCam saat ini tidak terlihat.

`clean-stale-vcam.ps1` hanya menandai CLSID yang (1) bukan CLSID IDCam saat ini, (2) berkasnya benar-benar hilang, dan (3) termasuk CLSID lama IDCam yang sudah diketahui, atau memakai nama DLL lama
IDCam (`IDCamVirtualCamera.dll`, `IDCamVCamMF.dll`), atau `idcam_vcam.dll` di folder staging IDCam. FriendlyName bukan dasar kepemilikan, dan jalur OBS/Macaron tidak pernah disentuh.
Tanpa `-Apply` tidak ada yang dihapus.

## Cakupan dan batas

- Terlihat di aplikasi yang memakai DirectShow: OBS, Discord, Chrome/Edge/Firefox (Google Meet, Zoom web, dll), dan banyak lainnya.
- OBS/Discord yang berjalan elevated membutuhkan registrasi machine-wide. Instalasi standar IDCam menggunakan HKLM; mode portable hanya mendaftarkan HKCU sehingga tidak menjamin kamera terlihat dari proses elevated.
- **Tidak** tercakup oleh backend DirectShow: aplikasi yang hanya memakai Media Foundation / Windows Frame Server (aplikasi Kamera Windows, Teams baru, aplikasi UWP).
  Untuk itu ada backend Media Foundation terpisah (Windows 11, build 22000+): lihat `docs/09-media-foundation.md`. Status: kode ditulis, belum dikompilasi/diuji di Windows.
- Satu IDCam sekaligus; beberapa aplikasi tujuan boleh membaca bersamaan.
- Perubahan Streaming Quality meminta restart sesi streaming melalui alur kualitas yang sudah ada. `VirtualCameraService` menerima ukuran/FPS kualitas yang dipilih dan composer membuat kanvas berukuran sama. Namun mode media yang telah dinegosiasikan aplikasi consumer masih statis; renegosiasi live pada graph DirectShow/MF belum terbukti dan tidak boleh diklaim otomatis.

## Status verifikasi

Sudah dijalankan: tes native murni (g++ -O2 dan ASan/UBSan: konversi warna, letterbox, skala, pembaca seqlock dengan penulis bersamaan).
Perubahan machine-wide terbaru belum dikompilasi atau diuji pada Windows di lingkungan penyuntingan ini. Sebelumnya, mode HKCU telah diuji pengguna di OBS non-elevated. Daftar periksa setelah build lokal:

1. `scripts\build-vcam.ps1` bersih; `dotnet build` dan `dotnet test` bersih.
2. Pasang aplikasi di `Program Files`, lalu jalankan `scripts\register-vcam-machine.ps1 -Apply` sebagai Administrator; pastikan kedua registry view terverifikasi.
3. "IDCam Virtual Camera" ada di OBS (Tambah sumber, Video Capture Device), baik OBS normal maupun Administrator.
3. Tanpa IDCam streaming: OBS menampilkan layar "Menunggu kamera dari IDCam".
4. Tekan Nyalakan kamera: gambar ponsel muncul di OBS, Discord (Pengaturan Suara & Video), dan https://webcamtests.com di peramban.
5. Ubah rotasi/cermin saat menyala; matikan kamera: OBS kembali ke layar tunggu tanpa membeku.
6. Ubah resolusi dan FPS kamera virtual saat streaming aktif; pastikan opsi baru diterapkan dan perpindahan ke/dari 1920x1080 memulai ulang sesi sumber dengan benar.
7. Ulangi dengan UAC ditolak dan dengan `vcam` dihapus dari folder keluaran (pesan di bawah tombol kamera).
