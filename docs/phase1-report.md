# Laporan Phase 1 — Project Foundation

Tanggal: 8 November 2026

## Fitur yang dibuat
- Solution (`IDCam.slnx`), `global.json` (.NET 10), `Directory.Build.props`.
- Layar utama satu halaman: area preview besar di atas; panel bawah berisi kartu perangkat, Kamera (belakang/depan), Gambar (rotasi, cerminkan), Ponsel (senter, zoom), dan Kualitas (720p/1080p/1440p/4K, 30/60 fps). Ikon gear membuka halaman Pengaturan (cara menyambung, log, tentang).
- Ikon aplikasi dari `Icon.png` milik pengguna: dipakai sebagai ikon exe/jendela (`Assets/IDCam.ico`, 16-256 px) dan logo di layar utama.
- MVVM tanpa library (ObservableObject, AsyncRelayCommand), Dependency Injection.
- Logging Serilog: berkas harian, simpan 7 hari, maks 5 MB/berkas, level dapat diubah tanpa restart.
- Pengaturan JSON: validasi, tulis atomik, batas ukuran berkas, fallback ke default jika rusak.
- Penanganan exception global (UI thread, AppDomain, Task) dan shutdown yang menyiram log.
- Tema gelap dengan aksen biru/aqua dari ikon. Title bar gelap via DWM.

## Fungsional vs belum
| Bagian | Status |
|---|---|
| Pilihan kamera, rotasi, cerminkan, resolusi, fps | Tersimpan otomatis sebagai default (diuji lewat harness) |
| Halaman Pengaturan (simpan/reset), Tentang | Berfungsi menurut desain; belum dijalankan di Windows |
| Preview, status perangkat, tombol Nyalakan kamera, senter, zoom | Belum berfungsi; tombol/slider dinonaktifkan dan diberi keterangan |
| ADB, streaming, decoder, virtual camera, installer | Belum dibuat |

## Hasil verifikasi (jujur)
| Pemeriksaan | Hasil |
|---|---|
| Build `IDCam.Core` (.NET 10.0.114, Linux) | Lulus, 0 warning, 0 error |
| Validasi, `JsonSettingsService`, `CameraViewModel`, `SettingsViewModel`, `MainViewModel` lewat harness sementara (tipe Serilog diganti stub) | Semua lulus (rotasi, simpan ke disk, reset, buka/tutup Pengaturan) |
| Semua `.xaml` dan `.csproj` well-formed (parser XML) | Lulus |
| Build `IDCam.Infrastructure` (Serilog) | **Belum**: NuGet tidak terjangkau dari sandbox |
| Build `IDCam.App` (WPF) | **Belum**: butuh Windows/NuGet |
| Proyek xUnit | **Belum dijalankan**; berisi skenario yang sama dengan harness |
| Tampilan UI di Windows 10/11 | **Belum diuji** |

## Yang perlu Anda lakukan di Windows
1. `dotnet restore` lalu `dotnet build IDCam.slnx`. Perbaiki bila ada error kompilasi (paling mungkin di `IDCam.App`).
2. `dotnet test IDCam.slnx`.
3. Jalankan aplikasi; periksa: sidebar berpindah halaman, simpan pengaturan lalu buka ulang, `settings.json` dan `logs\` muncul di `%LOCALAPPDATA%\IDCam`.
4. Setelah build bersih, ubah `TreatWarningsAsErrors` di `IDCam.App.csproj` menjadi `true`.
5. Versi paket di `.csproj` ditulis dari pengetahuan saya dan belum diverifikasi ke NuGet; sesuaikan bila restore menolak.

## Risiko teknis
- Style XAML kustom (ListBox sebagai "pill") belum pernah dirender; kemungkinan perlu penyesuaian visual.
- Font Segoe Fluent Icons hanya ada di Windows 11; Windows 10 memakai Segoe MDL2 Assets (glyph yang dipakai ada di keduanya).
- Layout memakai lebar minimum 1000 px; panel kontrol bisa terasa sempit di jendela kecil dan perlu dicek visual.
- Layout mengikuti gambaran tata letak yang Anda berikan; seluruh kode, teks, dan aset ditulis ulang dan tidak ada yang disalin dari Macaron Cam.

## Rekomendasi fase berikutnya
Phase 2 (penyempurnaan UI setelah dilihat langsung) dan Phase 3 (ADB: penemuan perangkat, status unauthorized/offline). Keduanya paling baik dikerjakan di mesin Windows dengan ponsel Android sungguhan.
