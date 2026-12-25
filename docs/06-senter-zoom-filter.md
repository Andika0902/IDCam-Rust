# Senter, Zoom, dan Filter

Panel utama sekarang: **Perangkat | Kamera | Gambar | Filter | Pengaturan** (Pengaturan tetap paling kanan, tidak diubah). Senter dan Zoom ada di Kamera; Rotasi dan Cermin tetap di Gambar; panel "Ponsel" diganti **Filter**.

## Akar masalah (hasil audit)
Senter dan Zoom tidak berfungsi karena **tidak pernah tersambung ke apa pun**: kontrolnya hanya placeholder nonaktif di XAML, dan server scrcpy dijalankan dengan `control=false` sehingga tidak ada saluran untuk mengirim perintah ke kamera. scrcpy v5.0.1 sendiri mendukungnya lewat control channel (`TYPE_CAMERA_SET_TORCH=18`, `ZOOM_IN=19`, `ZOOM_OUT=20`; diverifikasi dari `ControlMessage.java`/`ControlMessageReader.java`/`CameraCapture.java` tag v5.0.1).

## Rencana yang dijalankan
**Jalur kontrol Android.** Sesi yang sama sekarang membuka dua soket pada satu server: video, lalu kontrol. Urutannya mengikuti server: soket video disambung, 1 byte konfirmasi (`send_dummy_byte=true`, diletakkan setelah `raw_stream=true` agar menimpanya) membuktikan server sudah menerimanya, baru soket kontrol disambung; video baru mengalir setelah keduanya diterima. Tidak ada sesi streaming atau proses kamera kedua. Soket kontrol hanya dipakai mengirim 1-2 byte perintah kamera, tidak ada input layar.

**Konfirmasi.** Protokol tidak punya balasan untuk perintah kamera. Konfirmasi dibaca dari log server: `Turn camera torch on/off` (senter; kegagalan Camera2 dicatat server sesudahnya sebagai `Camera error`, jadi ada jeda 300 ms sebelum dianggap berhasil) dan `Set camera zoom: x` (nilai aktual setelah dijepit). Status di UI hanya berubah setelah konfirmasi.

**Deteksi kemampuan** (di latar, setelah sesi berjalan; hasil di-cache per perangkat):
- Zoom: `list_cameras=true` (server dijalankan sekali, hanya membaca daftar kamera, tidak membuka kamera) → `zoom-range` kamera yang dipakai.
- Senter: flash per kamera dari `dumpsys media.camera`; bila tidak terbaca, cadangan `pm list features` (`android.hardware.camera.flash`) hanya untuk kamera belakang. Tanpa info apa pun = tidak didukung.

**Zoom.** Prioritas 1: zoom bawaan kamera (langkah ×1,0625 per perintah; slider dipetakan ke tingkat terdekat; maksimum = tingkat tertinggi yang tidak melewati batas kamera; permintaan beruntun digabung, target terbaru menang). Prioritas 2 bila kamera tidak punya zoom bawaan: zoom digital (crop tengah + skala bilinear di PC, maksimum 4,0x). Kedua jenis diberi label berbeda di UI. Zoom tidak disimpan dan kembali 1,0x di setiap sesi baru/ganti kamera.

**Pipeline frame.** Android → scrcpy → decoder FFmpeg → `FramePipeline` → `PreviewSurface`. Tanpa filter/zoom digital, frame diteruskan langsung (tanpa salinan, tanpa pindah thread). Bila aktif, frame terbaru disalin ke satu slot dan diproses thread khusus; frame yang belum sempat diproses digantikan yang lebih baru (tidak ada antrean, jadi beban berat menurunkan fps, bukan menambah latency). Pengiriman diserialkan agar frame lama tidak tampil setelah yang baru. Frame sumber decoder tidak pernah diubah. Pemrosesan di CPU (LUT per kanal, saturasi, unsharp 3x3, paralel per baris) karena shader GPU WPF memerlukan HLSL terkompilasi yang tidak tersedia di lingkungan ini.

Urutan per kanal: temperatur → brightness → kontras → gamma (`x^(1/gamma)`), lalu saturasi (luma BT.601), lalu sharpness.

**Saklar utama Filter (ON/OFF).** Di header panel Filter ada saklar `Filters.IsEnabled`. Default **OFF** setiap aplikasi dijalankan (status ON/OFF tidak disimpan; hanya nilai slider). Saat OFF, `FramePipeline.FiltersEnabled = false`: pipeline memakai `EffectiveFilters` (netral), sehingga brightness, kontras, saturasi, suhu, ketajaman, dan gamma benar-benar dilewati dan frame diteruskan apa adanya. Slider tetap bisa digeser dan nilainya tersimpan seperti biasa; mematikan atau menyalakan saklar tidak menghapus nilai itu, dan **Reset Filter** hanya mengembalikan nilai ke netral tanpa mengubah ON/OFF. Saklar hanya mengubah pengaturan pipeline (atomik), tidak menyentuh stream atau sesi scrcpy. Frame terproses yang sudah tidak berlaku (filter dimatikan saat frame diproses) dibuang, dan frame langsung yang lebih baru selalu mengalahkan yang lama.

**Tata letak panel bawah.** Preview dan panel bawah dipisah `GridSplitter` (baris sendiri, `ResizeDirection="Rows"`). Panel bawah mulai di 216 px (skala UI 100%) dengan `MinHeight` 160; preview mengambil sisa ruang dengan `MinHeight` 180. Isi panel Kamera dan Filter berada di `ScrollViewer` vertikal (judul dan saklar Filter di luar area gulir); scrollbar memakai gaya tipis implisit di `Controls.xaml`.

**Persistensi.** Nilai filter disimpan di `AppSettings.Filters` (berkas JSON lama tetap terbaca; nilai di luar rentang diganti default per parameter). Penulisan ditunda 400 ms setelah slider berhenti. Status senter dan zoom tidak pernah disimpan.

**Risiko Android 15.** Format `dumpsys media.camera` berubah antar versi dan belum diverifikasi pada Xiaomi 12T (parser tolerant + cadangan). `list_cameras` hanya mendaftar kamera yang backward-compatible; pemilihan kamera scrcpy memakai urutan `getCameraIdList()` sehingga kasus langka kamera non-BC lebih awal bisa menggeser pemilihan. Zoom bawaan memerlukan Android 11+ (API 30) — terpenuhi di Android 15.

## File
Lihat laporan akhir pada percakapan; kode baru ada di `src/IDCam.Streaming/Control/`, `src/IDCam.Streaming/Processing/`, `src/IDCam.Core/Imaging/ZoomMath.cs`, `src/IDCam.Core/Settings/FilterSettings.cs`, `src/IDCam.App/ViewModels/FilterViewModel.cs`, `CameraControlsViewModel.cs`.
