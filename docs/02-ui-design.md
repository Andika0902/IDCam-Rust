# Phase 2 — UI/UX (identitas visual dan layout)

Tanggal: 8 November 2026. Layar utama dan Pengaturan mengikuti gambaran tata letak yang diberikan pengguna; seluruh kode, teks, dan aset ditulis ulang. Ikon aplikasi berasal dari `Icon.png` milik pengguna.

## Token desain
| Token | Nilai | Fungsi |
|---|---|---|
| Bg | `#101820` | latar jendela |
| Surface | `#172530` | panel |
| Raised | `#1F3441` | kontrol tidak terpilih |
| Line | `#2A4052` | garis pemisah dekoratif |
| ControlLine | `#6B879B` | batas kontrol interaktif |
| Text / Muted | `#E6EEF3` / `#8EA3B1` | teks utama / sekunder |
| Accent | `#38B6FF` | tombol utama, pilihan aktif (dari ikon) |
| Signal | `#5CE1E6` | status OK (dari ikon) |
| Warn / Danger | `#F2B84B` / `#F0716B` | status peringatan / galat |

Tipografi memakai font sistem (Segoe UI Variable Text/Display, fallback Segoe UI; ikon Segoe Fluent Icons, fallback Segoe MDL2 Assets). Tidak ada font yang dibundel, jadi tidak ada urusan lisensi font. Skala: judul halaman 28, bagian 16, isi 14, keterangan 12-13.

## Kontras (dihitung, rumus WCAG 2.x)
| Pasangan | Rasio | Syarat | Hasil |
|---|---|---|---|
| Text / Bg | 15,24 | 4,5 | lulus |
| Text / Surface | 13,31 | 4,5 | lulus |
| Muted / Bg | 6,84 | 4,5 | lulus |
| Muted / Surface | 5,97 | 4,5 | lulus |
| Muted / Raised | 4,94 | 4,5 | lulus |
| OnAccent / Accent | 7,33 | 4,5 | lulus |
| Danger / Bg | 6,20 | 4,5 | lulus |
| Warn / Surface | 8,73 | 4,5 | lulus |
| Signal / Surface | 9,95 | 4,5 | lulus |
| ControlLine / Surface | 4,14 | 3,0 (komponen UI) | lulus |
| ControlLine / Raised | 3,42 | 3,0 (komponen UI) | lulus |
| Line / Surface | 1,45 | - | hanya dekoratif, tidak dipakai untuk batas kontrol |

Nilai awal ControlLine (`#5E7A8F`) hanya 2,86 pada Raised, sehingga dinaikkan ke `#6B879B`.

## Komponen
Panel, PrimaryButton, GhostButton, IconButton, SegmentedList, ChoiceList, SwitchToggle, DarkSlider, DarkTextBox, status dot. Semua memiliki keadaan hover, fokus keyboard, dan nonaktif. Kontrol penting memakai `AutomationProperties.Name` untuk pembaca layar.

## Status kartu perangkat
| Kondisi | Teks | Warna titik |
|---|---|---|
| Memeriksa adb | Memeriksa adb… | netral |
| adb tidak ada | adb tidak ditemukan | merah |
| adb tidak merespons | adb tidak merespons | kuning |
| Tanpa ponsel | Hubungkan ponsel Anda | netral |
| Memeriksa props | Memeriksa ponsel… | netral |
| Unauthorized | Menunggu izin di ponsel | kuning |
| Offline | Ponsel offline | kuning |
| Android < 12 | Versi Android terlalu lama | merah |
| Siap | Ponsel terhubung | aqua |
| Recovery/izin USB | Ponsel tidak dapat dipakai | merah |

Status warna tidak berdiri sendiri: selalu ada teks yang menyertainya.

## Belum dilakukan
- Tampilan belum diuji di Windows 10 22H2 dan pada skala DPI 125-200 % (hanya satu screenshot Windows 11 dari pengguna).
- Pengujian pembaca layar dan navigasi keyboard penuh.
- Preview 16:9 dengan letterbox akan dibuat bersama streaming (Phase 4/5).
- Ikon sistem tray belum ada.

## Redesign berdasarkan desain Gemini AI (26 November 2026)
Referensi: `docs/design-reference/` (home, settings-quality, settings-display, settings-connection, settings-about).

| Desain | Komponen WPF | File |
|---|---|---|
| Beranda | `CameraView` di `MainWindow` | `Views/CameraView.xaml`, `MainWindow.xaml` |
| Jendela Pengaturan pop-out | `SettingsWindow` (modal, satu instance) | `Views/SettingsWindow.xaml`, `Services/SettingsWindowService.cs` |
| Kualitas Streaming | `QualityPage` | `Views/Settings/QualityPage.xaml` |
| Tampilan | `DisplayPage` | `Views/Settings/DisplayPage.xaml` |
| Koneksi | `ConnectionPage` | `Views/Settings/ConnectionPage.xaml` |
| Tentang | `AboutPage` | `Views/Settings/AboutPage.xaml` |
| Komponen bersama | ComboBox, nav samping, tombol kamera, hamparan | `Themes/Controls.xaml` |

### Perbedaan yang disengaja dari gambar (tidak ada kontrol palsu)
| Di gambar | Keputusan | Alasan |
|---|---|---|
| Tema Gelap/Terang/Sistem, bahasa, skala UI, animasi UI, warna hamparan, aspek rasio pratinjau | tidak dibuat | belum ada implementasinya di aplikasi |
| Resolusi "4K 4096x2160" dan 4K UHD | hanya satu 4K (3840x2160) | hanya `StreamResolution.P2160` yang didukung |
| 45 FPS | tidak ada | `AppSettings.AllowedFrameRates` hanya 30 dan 60 |
| Zoom aktif, Senter aktif | dipindah ke panel Kamera; aktif setelah kamera menyala dan kemampuan kamera diperiksa | lihat `06-senter-zoom-filter.md` |
| Versi di Tentang (ADB 1.0.41, scrcpy 2.4, FFmpeg 6.1) | dibaca dari alat yang terpasang; scrcpy dari konstanta (5.0.1) | angka di gambar hanya contoh |
| Judul jendela kustom dengan tombol X di dalam kartu | title bar bawaan Windows (gelap) | menghindari WindowChrome kustom yang rawan masalah resize |
| Latar belakang diburamkan di belakang Pengaturan | tidak | jendela modal biasa; jendela utama tetap di belakang |
| Preview dengan sudut membulat | sudut persegi di dalam bingkai membulat | WPF tidak memotong gambar ke sudut membulat tanpa trik tambahan |

### Pengaturan baru yang nyata
`AppSettings.ShowStreamInfo` (hamparan "Live Camera (1080p, 60 FPS)", default aktif) dan `AppSettings.ShowCompositionGrid` (grid 3x3, default mati). Keduanya hanya tampilan preview, tidak ikut ke video.

### Perilaku
- Pengaturan memakai draf: nilai baru berlaku setelah "Simpan perubahan"; menutup jendela tanpa menyimpan membuangnya. "Kembalikan default" langsung menyimpan semua pengaturan default (perilaku lama).
- Resolusi dan FPS tetap berlaku setelah kamera dinyalakan ulang; beranda menampilkan catatan bila nilainya berubah saat kamera menyala.
- Membuka dan menutup Pengaturan tidak menyentuh `CameraStreamer` (tidak ada sesi scrcpy baru).
