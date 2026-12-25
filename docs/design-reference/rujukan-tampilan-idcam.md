# Rujukan Halaman Tampilan IDCam

Berkas ini menerjemahkan gambar `docs/design-reference/settings-display.jpg` (1200 × 896 px) menjadi rujukan implementasi. Isinya sudah dicocokkan dengan kode di `IDCam/src` (hasil audit folder) dan dengan spesifikasi "Implementasi Ulang Menu Tampilan".

Aturan pemakaian: **gambar adalah rujukan tata letak, bukan rujukan warna.** Warna mengikuti palet pada spesifikasi (Coal Teal Classic dan Blueprint Navy). Warna biru-petrol pada gambar berasal dari tema lama.

---

## 1. Hasil audit folder

| Aspek | Kondisi saat ini | Lokasi |
|---|---|---|
| Framework | .NET 10, WPF, MVVM buatan sendiri (`ObservableObject`, `RelayCommand`, `AsyncRelayCommand`) | `src/IDCam.App` |
| Proyek | Adb, App, Core, Infrastructure, Streaming; 4 proyek tes (Adb, Core, Infrastructure, Streaming). Belum ada tes untuk App | `src/`, `tests/` |
| Halaman Tampilan | Baru ada 2 toggle: Informasi FPS dan Grid Komposisi (`CheckBox` bergaya `SwitchToggle`) | `Views/Settings/DisplayPage.xaml` |
| Model pengaturan | `AppSettings` (record, `SchemaVersion = 1`) hanya punya `ShowStreamInfo` dan `ShowCompositionGrid` untuk tampilan | `IDCam.Core/Settings/AppSettings.cs` |
| Validasi | `SettingsValidator` menyalin ulang tiap properti; properti baru wajib ditambahkan di sini | `IDCam.Core/Settings/SettingsValidator.cs` |
| Alur simpan | Draf di `SettingsViewModel`, disimpan lewat tombol "Simpan perubahan"; `OnOpened()` membuang draf yang belum disimpan | `ViewModels/SettingsViewModel.cs` |
| Konsumen preview | `CameraViewModel.LoadFrom` membaca `ShowStreamInfo` dan `ShowCompositionGrid`, lalu `CameraView.xaml` menampilkan pill FPS dan `UniformGrid` 3×3 | `ViewModels/CameraViewModel.cs`, `Views/CameraView.xaml` |
| Tema | Satu `Theme.xaml` dengan palet petrol tunggal. Semua rujukan memakai `StaticResource` (±270 pemakaian di 10 berkas), sehingga **belum bisa ganti tema saat berjalan** | `Themes/Theme.xaml`, `Themes/Controls.xaml` |
| Warna tertanam | `#0B1218` (area preview), `#B3101820` (pill hamparan), `#66FFFFFF`, `#33F0716B` | `CameraView.xaml`, `Controls.xaml` |
| Komponen yang sudah ada | `SwitchToggle`, `DarkSlider`, `DarkComboBox`, `SegmentedList`, `Divider`, `Card`, `OverlayPill`, `GridCell` | `Themes/` |
| Scrollbar | Tidak ada style `ScrollBar`; `SettingsWindow` memakai `ScrollViewer` bawaan, sehingga muncul scrollbar Windows | `SettingsWindow.xaml` |
| Title bar | `DarkTitleBar` selalu memaksa mode gelap | `Views/DarkTitleBar.cs` |
| Lokalisasi | Tidak ada. Semua teks tertanam di XAML dan C# | seluruh App |
| Toolchain di lingkungan ini | `dotnet` tidak terpasang, jadi build dan tes Windows belum dapat dijalankan di sini | n/a |

---

## 2. Anatomi gambar

Koordinat dalam piksel pada gambar 1200 × 896.

### 2.1 Kerangka

| Elemen | Perkiraan area | Catatan |
|---|---|---|
| Jendela utama (di belakang) | seluruh gambar | Dibuat redup oleh dialog modal |
| Dialog "IDCam — Pengaturan" | x 107–1094, y 64–826 | Sudut membulat besar, tombol tutup (✕) di kanan atas |
| Pemisah di bawah judul dialog | y ≈ 125 | Garis tipis selebar isi dialog |
| Sidebar kategori | x 123–405 | Lebar ≈ 282; item tinggi ≈ 52; jarak antar item ≈ 8 |
| Kartu konten | x 420–1075, y 145–808 | Sudut membulat, lebih terang sedikit dari dialog |
| Tombol bawah | y ≈ 744–784, rata kanan di dalam kartu | "Kembalikan default" (ghost) dan "Simpan perubahan" (primer) |

Sidebar: Kualitas Streaming, **Tampilan (terpilih)**, Koneksi, Tentang. Ikon di kiri, label di kanan. Sidebar **tidak diubah**.

### 2.2 Isi halaman, dari atas ke bawah

| # | Baris | Kontrol di kanan | Binding yang dituju |
|---|---|---|---|
| 0 | Judul **Tampilan** + subjudul "Atur preferensi visual dan tata letak antarmuka IDCam." | – | teks statis (lokalisasi) |
| A | Grup **Tema** (judul grup) | – | – |
| A1 | Mode Tema | ComboBox lebar ≈ 307 px, daftar terbuka: Gelap (Default), Terang, Sistem Windows | `ThemeMode` |
| A2 | Lingkaran swatch di bawah baris Mode Tema (bercincin aksen) | pratinjau tema | lihat 3.2 |
| – | Pemisah | – | – |
| B | Grup **Pratinjau Kamera** | – | – |
| B1 | Aspek Rasio Pratinjau | Segmented tiga bagian: 16:9 (terpilih), 4:3, Asli | `PreviewAspect` |
| C | Label **Tampilkan Hamparan** (kiri), tiga toggle di kanan | – | – |
| C1 | Informasi FPS & Resolusi | Toggle (aktif) | `ShowStreamInfo` (sudah ada) |
| C2 | Indikator Koneksi | Toggle (aktif) | `ShowConnectionIndicator` (baru) |
| C3 | Grid Komposisi (3x3) | Toggle (mati) | `ShowCompositionGrid` (sudah ada) |
| C4 | Warna Hamparan | Kotak warna (aqua) | `OverlayColor` (baru) |
| – | Pemisah | – | – |
| D | Grup **Antarmuka Umum** | – | – |
| D1 | Animasi UI | Toggle (aktif) | **tidak ada di spesifikasi**, lihat 3.1 |
| D2 | Skala UI | Slider + nilai "100%" di kanan | `UiScalePercent` (baru) |
| D3 | Bahasa | ComboBox: Indonesia | `Language` (baru) |

### 2.3 Pola tata letak yang berulang

- Dua kolom: label di kiri (mulai x ≈ 432), kontrol di kanan dan rata ke tepi kanan kartu (x ≈ 1063).
- Kolom kontrol ComboBox dan Segmented berukuran sama: lebar ≈ 307 px, tinggi ≈ 32 px, sudut membulat kecil.
- Toggle berukuran kecil dan rata ke tepi kanan, sejajar vertikal dengan labelnya.
- Slider mulai x ≈ 695, nilai persentase rata kanan dengan lebar tetap agar slider tidak bergeser saat angka berubah ("9%" ke "100%").
- Pemisah horizontal hanya di antara grup, bukan di antara baris.
- Judul grup berukuran sedikit lebih kecil dari judul halaman, lebih besar dari label baris.

---

## 3. Selisih gambar dan spesifikasi

### 3.1 Keputusan yang perlu dikonfirmasi

| Hal | Gambar | Spesifikasi | Rekomendasi |
|---|---|---|---|
| **Animasi UI** | Ada toggle "Animasi UI" | Tidak disebut | Spesifikasi melarang kontrol dekoratif. Jika dipertahankan, harus benar-benar mematikan transisi (mis. sentuhan hover dan perpindahan halaman). Tanpa itu, hapus barisnya. **Perlu keputusan pemilik proyek.** |
| Skala UI | Posisi slider di 100% (ujung kanan) | Rentang 0–100%, default aman | 0% membuat antarmuka tak terpakai. Tetapkan batas bawah efektif (mis. 50%) atau petakan 0–100% ke faktor skala yang aman (mis. 0.75×–1.25×). Dua pilihan ini mengubah arti angka "100%". **Perlu keputusan.** |
| Tombol Simpan dan Kembalikan | Ada | Tidak disebut | Pertahankan, sama seperti kode saat ini (draf, lalu simpan). Perubahan tema sebaiknya tetap tampil langsung sebagai pratinjau draf, lalu dikembalikan bila tidak disimpan. |
| Deskripsi singkat per grup | Tidak ada | "jika diperlukan" | Tidak wajib; gambar bersih tanpa deskripsi grup. |

### 3.2 Hal yang ambigu pada gambar

- **Lingkaran bercincin di bawah Mode Tema.** Kemungkinan baris swatch tema (satu lingkaran per mode) yang sebagian tertutup daftar yang terbuka. Karena spesifikasi tidak memintanya, perlakukan sebagai opsional: jika dibuat, tiga swatch (Gelap, Terang, Sistem) harus ikut berfungsi sebagai pemilih yang tersinkron dengan ComboBox. Jika tidak, hapus.
- **Jarak judul "Tema" ke subjudul terlalu rapat** pada gambar. Terapkan jarak yang lebih longgar (≥ 20 px) di antara subjudul halaman dan judul grup pertama.
- **Label "Tampilkan Hamparan"** pada gambar berdiri sebagai label baris dengan tiga toggle bertumpuk di sebelah kanan. Boleh dipertahankan, atau dijadikan judul sub-grup dengan tiga baris toggle berlabel di kiri. Pilih satu dan gunakan secara konsisten.
- **Warna di gambar tidak boleh disalin.** Sampel piksel menunjukkan petrol-biru (`#172333` dialog, `#33444E` kartu, `#397C96` tombol primer). Itu bukan palet baru.

---

## 4. Token warna yang berlaku

Dasar (dari spesifikasi). Nilai turunan di bawah adalah usulan dan harus diverifikasi kontrasnya di build.

| Token | Gelap (Coal Teal Classic) | Terang (Blueprint Navy) |
|---|---|---|
| Bg | `#222831` | `#F9F7F7` |
| Surface | `#393E46` | `#DBE2EF` |
| Accent | `#00ADB5` | `#3F72AF` |
| Text | `#EEEEEE` | `#112D4E` |
| Border | mendekati Surface (usulan: Surface digelapkan ±10%) | mendekati Surface (usulan: Surface digelapkan ±8%) |
| Muted text | usulan: Text pada ±65% opasitas | usulan: Text pada ±65% opasitas |

Catatan kontras: `#00ADB5` di atas `#222831` kuat untuk aksen tetapi lemah sebagai latar tombol dengan teks `#EEEEEE`. Gunakan teks gelap di atas Accent pada Dark Mode dan teks `#F9F7F7` di atas Accent pada Light Mode. Hitung ulang rasio WCAG (target ≥ 4,5:1 untuk teks, ≥ 3:1 untuk komponen UI) dan catat di `docs/02-ui-design.md`.

---

## 5. Peta pengaturan ke kode

### 5.1 Properti `AppSettings` baru

| Properti | Tipe | Default | Efek |
|---|---|---|---|
| `ThemeMode` | enum `Dark`, `Light`, `System` | `Dark` | Mengganti kamus warna dan title bar |
| `PreviewAspect` | enum `Ratio16x9`, `Ratio4x3`, `Native` | `Ratio16x9` | Rasio area preview (bukan resolusi stream) |
| `ShowConnectionIndicator` | bool | `true` | Titik status koneksi di preview |
| `OverlayColor` | string `#RRGGBB` | aqua tema aktif atau `#5CE1E6` | Teks info, indikator, dan grid |
| `UiScalePercent` | int | 100 (pada skala aman) | `LayoutTransform` skala di akar jendela |
| `Language` | enum atau kode kultur (`id`, `en`) | `id` | Mengganti resource teks |
| *(opsional)* `AnimationsEnabled` | bool | `true` | Hanya bila "Animasi UI" disetujui |

Naikkan `SchemaVersion` bila format berubah, dan pastikan `JsonSettingsService` tetap membaca berkas versi 1 (nilai default untuk properti yang tidak ada).

### 5.2 Berkas yang kemungkinan disentuh

| Berkas | Perubahan |
|---|---|
| `IDCam.Core/Settings/Enums.cs`, `AppSettings.cs`, `SettingsValidator.cs` | enum dan properti baru, validasi (warna heksa, rentang skala, bahasa yang didukung) |
| `IDCam.Infrastructure/Settings/JsonSettingsService.cs` | kompatibilitas berkas lama |
| `Themes/Theme.xaml` | dipecah menjadi kamus bersama + `Theme.Dark.xaml` + `Theme.Light.xaml`; brush memakai `DynamicResource` |
| `Themes/Controls.xaml` | style `ScrollBar` tipis, ganti warna tertanam ke brush tema |
| `Services/` (baru) | `ThemeService` (ganti `MergedDictionaries`, ikuti `SystemEvents.UserPreferenceChanged` untuk mode Sistem), `LocalizationService` |
| `Views/DarkTitleBar.cs` | menerima nilai gelap/terang |
| `ViewModels/SettingsViewModel.cs` | properti draf, daftar pilihan, muat/simpan |
| `ViewModels/CameraViewModel.cs`, `Views/CameraView.xaml` | aspek rasio, indikator koneksi, warna hamparan; `#0B1218` diganti brush |
| `Views/Settings/DisplayPage.xaml` | tulis ulang sesuai bagian 2.2 |
| `Views/SettingsWindow.xaml`, `MainWindow.xaml` | skala UI, `ScrollViewer` |
| `Resources/Strings.id.xaml`, `Strings.en.xaml` (baru) | seluruh teks antarmuka |
| `tests/` | tes baru: validator, migrasi berkas lama, `ThemeService`, pemetaan aspek |

### 5.3 Titik rawan

- **Ganti tema saat berjalan** membutuhkan semua `StaticResource` ke warna/brush tema diganti `DynamicResource`. Satu `StaticResource` yang terlewat akan tetap berwarna lama. Brush yang dibekukan (frozen) tidak bisa diubah, jadi ganti kamus, jangan ubah warna in-place.
- **Aspek rasio** harus berupa wadah (mis. `Viewbox` atau pengukuran kustom) yang membatasi area, dengan `Image Stretch="Uniform"`. Jangan mengubah `CameraStreamRequest` atau resolusi decoder. Mode "Asli" memakai rasio frame yang diterima dari decoder.
- **Grid dan hamparan** harus tetap `IsHitTestVisible="False"` (sudah begitu pada `UniformGrid`).
- **Warna hamparan** perlu kontur atau latar semitransparan agar terbaca pada gambar terang dan gelap.
- **Bahasa** harus mengubah juga string di ViewModel (mis. `Notice`, `PreviewStatusText`, `DeviceStatusPresenter`, status Wi-Fi). Itu ada di C#, bukan hanya XAML, dan sebagian ada di `IDCam.Adb`.
- **Skala UI** dengan `LayoutTransform` pada konten akar harus diuji agar tidak memotong panel kontrol di `MainWindow` (9 kolom dengan `MinWidth`).
- **Pipeline ADB, scrcpy, FFmpeg dan pergantian kamera** tidak boleh tersentuh.

---

## 6. Spesifikasi scrollbar

- Lebar 6–8 px (membesar ±2 px saat hover), tanpa tombol panah, track transparan.
- Thumb sudut membulat penuh; warna netral dari tema (mis. Text pada ±25% opasitas, ±45% saat hover/drag), cukup terlihat pada Light Mode.
- Terapkan sebagai style implisit `ScrollBar` di `Controls.xaml` agar mencakup `SettingsWindow`, daftar ComboBox, dan `ListBox`.
- Jangan matikan scroll roda mouse dan touchpad. Overlay yang hanya muncul saat dibutuhkan bersifat opsional; jika menyulitkan, gunakan scrollbar tipis biasa.

---

## 7. Daftar uji terhadap gambar

| Uji | Hasil yang diharapkan |
|---|---|
| Bandingkan Dark Mode dengan gambar | Struktur dan jarak sama; warna mengikuti palet Coal Teal |
| Ganti ke Terang | Seluruh jendela utama, Pengaturan, dialog, ComboBox, TextBox, tooltip dan scrollbar ikut berubah tanpa restart |
| Sistem Windows | Mengikuti tema Windows dan ikut berubah saat tema Windows diganti |
| Tutup dan buka ulang aplikasi | Tema, rasio, toggle, warna, skala, dan bahasa tetap |
| 16:9, 4:3, Asli | Gambar tidak gepeng; resolusi stream tidak berubah |
| Toggle FPS, Indikator, Grid | Tampil/hilang di preview; grid tidak menghalangi klik |
| Warna hamparan | Terbaca pada gambar terang dan gelap |
| Slider Skala UI | Angka persen mengikuti geseran; layout tidak terpotong |
| Bahasa Indonesia dan English | Seluruh antarmuka berganti, bukan hanya halaman Tampilan |
| Scroll mouse, touchpad, scrollbar | Berfungsi di Dark dan Light |
| Ubah ukuran jendela (min 780 × 560) | Tombol bawah tetap terlihat, tidak ada kontrol terpotong |

---

## 8. Yang belum diverifikasi

- Belum ada build atau tes yang dijalankan: `dotnet` tidak tersedia di lingkungan analisis ini dan aplikasi hanya berjalan di Windows.
- Warna turunan (hover, pressed, disabled, border, muted) masih usulan; kontrasnya belum dihitung.
- Posisi piksel pada bagian 2 adalah perkiraan dari gambar, bukan ukuran dari berkas desain.

---

## 9. Keputusan final dan status implementasi

Keputusan yang menggantikan bagian 3.1: toggle Animasi UI dan swatch tema **dihapus**; Skala UI 0-100 % dipetakan ke 0,80x-1,20x (default 50 % = 1,00x); tombol Simpan dan Kembalikan Default dipertahankan; scrollbar 8 px (thumb 6 px) membulat tanpa panah; bahasa hanya Indonesia dan English.

Catatan teknis implementasi:

- Palet ada di `Themes/Palette.Dark.xaml` dan `Palette.Light.xaml` (kunci identik, dijaga `ThemePaletteTests`). `AppearanceService` mengganti kamus indeks 0 di `App.xaml`; semua rujukan brush memakai `DynamicResource`.
- Pratinjau tema hanya mengubah tampilan (tidak menulis pengaturan) dan dikembalikan oleh `SettingsViewModel.OnClosed()` bila jendela ditutup tanpa Simpan. Bahasa dan Skala UI baru berlaku setelah Simpan.
- Teks App memakai `Localization/Strings.Id.cs` dan `Strings.En.cs` (`{loc:Loc Kunci}` di XAML, `Loc.Get` di C#). Pesan dari library Adb/Streaming (tidak diubah) diterjemahkan di batas App oleh `Loc.Translate`; pesan yang tidak dikenal tampil apa adanya (Indonesia).
- Skema pengaturan naik ke versi 2; berkas versi 1 dimuat dengan nilai default untuk properti baru.
- Dialog sistem Windows (MessageBox) dan menu konteks TextBox tidak ikut tema.
- `Views/SettingsView.xaml` adalah halaman lama yang tidak dipakai; hanya direferensikan ulang ke brush dinamis, tidak dilokalisasi.
