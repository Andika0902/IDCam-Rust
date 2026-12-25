<div align="center">
  <img src="assets/IDCam-preview-icon.png" alt="Logo IDCam" width="112">
  <h1>IDCam</h1>
  <p><b>Gunakan kamera ponsel Android sebagai webcam di Windows.</b></p>
  <p>
    <img src="https://img.shields.io/badge/Windows-10%20%2F%2011-0078D4?logo=windows&logoColor=white" alt="Windows 10 dan 11">
    <img src="https://img.shields.io/badge/Rust-1.88%2B-orange?logo=rust&logoColor=white" alt="Rust 1.88 atau lebih baru">
    <a href="https://trakteer.id/Macaron09"><img src="https://img.shields.io/badge/Donasi-Trakteer-EA4AAA" alt="Donasi melalui Trakteer"></a>
    <a href="https://sociabuzz.com/macaron"><img src="https://img.shields.io/badge/Donasi-SociaBuzz-009688" alt="Donasi melalui SociaBuzz"></a>
  </p>
  <p><a href="https://github.com/Andika0902/IDCam-Rust"><img src="https://img.shields.io/badge/Sumber-Rust%20workspace-00A6AD?style=for-the-badge&logo=rust&logoColor=white" alt="Source IDCam Rust"></a></p>
  <p><a href="README.md">English</a> · Bahasa Indonesia</p>
  <p><a href="#fitur">Fitur</a> · <a href="#tangkapan-layar">Tangkapan layar</a> · <a href="#panduan-cepat">Panduan cepat</a> · <a href="#pemecahan-masalah">Pemecahan masalah</a> · <a href="#persyaratan-build-windows">Build</a></p>
</div>

---

## Fitur

| Fitur | Kegunaan |
|---|---|
| USB dan Wi-Fi | Hubungkan ponsel Android melalui USB atau Wireless Debugging Android. |
| Kamera virtual | Gunakan video ponsel di aplikasi seperti OBS dan Discord melalui kamera virtual IDCam. |
| Kontrol kamera | Beralih antara kamera depan dan belakang serta mengatur zoom atau senter jika didukung. |
| Kontrol gambar | Atur rotasi, pencerminan, dan filter warna dari aplikasi desktop. |
| Pilihan tampilan | Pilih 1:1, 4:3, 16:9, atau Full dan aktifkan grid komposisi. |
| Kualitas streaming | Atur resolusi dan frame rate. Mode yang tersedia bergantung pada kemampuan ponsel. |

## Tangkapan layar

<p align="center"><img src="docs/screenshots/main-window.png" alt="Jendela utama IDCam dengan ponsel terhubung" width="900"></p>

<table>
  <tr><td align="center"><b>Kualitas Streaming</b><br><img src="docs/screenshots/streaming-quality.png" alt="Pengaturan kualitas streaming" width="420"></td><td align="center"><b>Kamera Virtual</b><br><img src="docs/screenshots/virtual-camera.png" alt="Pengaturan kamera virtual" width="420"></td></tr>
  <tr><td align="center"><b>Tampilan</b><br><img src="docs/screenshots/display.png" alt="Pengaturan tampilan dan rasio aspek" width="420"></td><td align="center"><b>Koneksi</b><br><img src="docs/screenshots/connection.png" alt="Pengaturan koneksi USB dan Wi-Fi" width="420"></td></tr>
  <tr><td align="center"><b>Tentang</b><br><img src="docs/screenshots/about.png" alt="Informasi versi dan komponen IDCam" width="420"></td><td></td></tr>
</table>

## Panduan cepat

Unduh installer Windows terbaru dari [IDCam Rust Releases](https://github.com/Andika0902/IDCam-Rust/releases/latest). IDCam juga memeriksa GitHub Releases saat aplikasi dibuka. Pemeriksaan manual dan pemasangan update tersedia di **Settings → About → Updates**.

Untuk membangun aplikasi desktop dari source, pasang Rust 1.88 atau lebih baru lalu jalankan:

```powershell
cargo build --release -p idcam-desktop
```

Komponen kamera virtual native memerlukan Windows SDK dan CMake tambahan seperti dijelaskan di bawah.

## Pemecahan masalah

| Masalah | Yang perlu diperiksa |
|---|---|
| Ponsel tidak terdaftar | Periksa kabel data USB atau status koneksi di Pengaturan. Lihat [panduan koneksi](docs/04-koneksi-usb-wifi.md). |
| Kamera virtual tidak muncul | Periksa status pemasangan di Pengaturan dan buka ulang aplikasi video. Lihat [Kamera Virtual](docs/08-kamera-virtual.md). |
| Resolusi atau FPS belum berubah | Matikan lalu nyalakan kamera setelah menyimpan Kualitas Streaming. Mode bergantung pada ponsel. |
| Installer gagal mengganti `adb.exe` | Tutup IDCam lalu ulangi instalasi. Lihat [dokumentasi Installer](docs/INSTALLER.md). |

## Status proyek

Aplikasi Windows dan jalur kamera DirectShow telah diuji dengan OBS. Registrasi untuk seluruh mesin masih perlu divalidasi pada instalasi Windows target. Lihat [Kamera Virtual](docs/08-kamera-virtual.md) untuk rincian pemasangan.

## Dokumentasi dan pengembangan

Bagian berikut membahas build, struktur proyek, dependensi, dan backend kamera Windows.

| Topik | Teknologi atau panduan |
|---|---|
| Desktop | Rust, egui/eframe |
| Streaming | scrcpy, ADB, FFmpeg |
| Kamera virtual | C++, DirectShow, Media Foundation |
| Instalasi | [Panduan installer](docs/INSTALLER.md) |

## Persyaratan build (Windows)

Rust 1.88+, CMake, Visual Studio C++ dan Windows SDK diperlukan untuk paket lengkap dengan kamera virtual.

## Build dan tes

```powershell
cargo test --workspace
cargo build --release -p idcam-desktop
.\scripts\build-release.ps1
```

## Struktur proyek

- `rust/idcam-desktop` — UI egui dan Preview
- `rust/idcam-core` — model dan pemrosesan frame
- `rust/idcam-streaming` — ADB, scrcpy dan FFmpeg
- `rust/idcam-vcam`, `rust/idcam-broker` — shared memory dan layanan
- `native/vcam` — server DirectShow dan Media Foundation, C++ dan Rust

## Perangkat streaming

IDCam memerlukan `tools\scrcpy\scrcpy-server-v5.0.1` (disertakan dan SHA-256-nya telah diverifikasi) serta `ffmpeg.exe` di `tools\ffmpeg` atau di `PATH`. Lihat [Streaming](docs/05-streaming.md).

## adb

IDCam mencari `adb.exe` di samping `IDCam.exe` pada `tools\platform-tools`, di `PATH`, `ANDROID_HOME`, lalu folder SDK Android Studio. Pasang Android platform-tools jika belum tersedia.

## Data pengguna

Pengaturan dan log disimpan di `%LOCALAPPDATA%\IDCam-Rust\settings.json` dan `%LOCALAPPDATA%\IDCam-Rust\logs\`. Penggunaan aplikasi normal tidak memerlukan hak administrator.

## Dependensi

Rust, egui/eframe, dan tracing. Lihat Cargo.lock untuk dependensi.

## Registrasi kamera virtual DirectShow untuk seluruh mesin (Windows)

Jalankan PowerShell **sebagai Administrator** dari direktori proyek yang sudah diekstrak:

```powershell
.\scripts\register-vcam-machine.ps1
.\scripts\register-vcam-machine.ps1 -Apply
```

`-Apply` terlebih dahulu menyalin binary x64/x86 dari `native\vcam\dist` ke `C:\Program Files\IDCam\vcam`, lalu mendaftarkan COM dan DirectShow di `HKLM`. Menjalankan skrip tanpa `-Apply` hanya memeriksa status; file tidak disalin dan registri tidak diubah. Jika binary belum tersedia, bangun dahulu dengan `scripts\build-vcam.ps1`.

## Kamera virtual Media Foundation (Windows 11)

Backend tambahan untuk aplikasi yang menggunakan Windows Frame Server dijelaskan di [Media Foundation](docs/09-media-foundation.md) dan dapat dipasang dengan `scripts\register-mfcam.ps1 -Apply` (Administrator). Backend DirectShow tetap tersedia untuk Windows 10, OBS, dan TikTok Live Studio. Lapisan yang tidak bergantung pada platform telah dites dengan g++; kode COM Windows belum dikompilasi di lingkungan dokumentasi.

## Installer Windows

Installer Inno Setup satu file (`IDCam-Setup.exe`) dan uninstaller dijelaskan di [dokumentasi Installer](docs/INSTALLER.md). Build dengan `scripts\build-installer.ps1`.

## Berkontribusi

Laporkan masalah yang dapat direproduksi melalui [GitHub Issues](https://github.com/Andika0902/IDCam-Rust/issues). Sertakan versi Windows, model ponsel, dan langkah untuk mengulang masalah. Untuk perubahan kode, jalankan build dan tes di atas serta jelaskan perilaku yang telah diverifikasi dalam pull request.

## Lisensi

IDCam tersedia dengan [Lisensi MIT](LICENSE). Komponen pihak ketiga tetap mengikuti lisensinya masing-masing. Lihat [NOTICE.md](NOTICE.md).
