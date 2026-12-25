# Streaming kamera (Milestone M1 sampai M3)

Status: **kode ditulis dan diuji di Linux; belum dibangun dan belum dijalankan di Windows maupun pada HP nyata.**

## Alur
```
kamera HP -> scrcpy-server (H.264, di HP) -> adb forward (TCP lokal) -> CameraStreamer -> ffmpeg (decode) -> PreviewSurface -> <Image> WPF
```
`CameraStreamer.StartAsync` melakukan, berurutan:
1. `ScrcpyServerFile` memeriksa SHA-256 `tools\scrcpy\scrcpy-server-v5.0.1` (dihitung ulang setiap start).
2. `adb push` ke `/data/local/tmp/idcam-scrcpy-server.jar`, lalu `adb forward tcp:0 localabstract:scrcpy_<scid>` (port dipilih adb).
3. `adb shell CLASSPATH=... app_process / com.genymobile.scrcpy.Server 5.0.1 <opsi>` dengan `raw_stream=true`
   (H.264 Annex-B mentah, tanpa audio, tanpa control, tanpa metadata).
4. Klien tersambung ke port lokal. Pada raw_stream tidak ada dummy byte: EOF langsung setelah connect = server belum siap, koneksi diulang (maks 10 detik).
5. Byte awal dikumpulkan sampai SPS lengkap, ukuran gambar dibaca (`SpsParser`, termasuk cropping 1088 -> 1080).
6. ffmpeg dijalankan dengan ukuran keluaran yang sudah diketahui (preview dibatasi lebar 1280). Status **Streaming** baru setelah gambar pertama ter-decode.

Bila server berhenti atau tidak ada video, resolusi diturunkan bertahap (4K -> 1440p -> 1080p -> 720p) karena ukuran kamera yang dilaporkan HP bersifat deklaratif.
Saat berhenti: proses server dan decoder dimatikan, `adb forward --remove`, berkas jar dihapus dari HP. `App.OnExit` memanggil `StopAsync` lebih dulu.

## Yang sudah diverifikasi (Linux, 38 tes + pemeriksaan tipe ViewModel)
- Nama dan arti opsi server dicocokkan dengan `Options.java` dan `Server.java` v5.0.1 (raw_stream mematikan 4 jenis metadata; kamera butuh API 31).
- Hash `scrcpy-server-v5.0.1` diunduh ulang dari rilis resmi dan cocok.
- Parser SPS dengan SPS asli libx264 (baseline 480p/720p/1080p-crop, high 1080p). NalCounter tahan dipotong di mana saja.
- Decode ffmpeg 6.1 nyata: aliran 640x480 -> 45 gambar 320x240 BGRA; end-to-end `CameraStreamer` + soket TCP palsu + ffmpeg nyata.
- Siklus hidup (dengan ponsel palsu): retry koneksi, fallback resolusi, putus di tengah jalan, restart, pembatalan, pembersihan.
- Temuan: `-fflags nobuffer` pada ffmpeg 6.1 membuat frame hilang (0 sampai 30 dari 45); **tidak dipakai**.

## Belum diverifikasi
| Item | Status |
|---|---|
| `dotnet build` / `dotnet test` asli di Windows (WPF, xUnit asli) | Belum. Kode WPF (XAML, PreviewSurface, binding transform) tidak bisa dibangun di sandbox. |
| Streaming dari HP nyata (Xiaomi 22071212AG, Android 15) | Belum. Izin kamera lewat shell mungkin diblokir pabrikan; pesan galat di `ServerExited` adalah heuristik. |
| Latensi, CPU, 4K/60 fps | Belum diukur. Tidak ada klaim performa. |
| Wi-Fi (Wireless Debugging) | Memakai jalur yang sama (serial ip:port), belum diuji. |

## Diagnostik dan akselerasi decode
`VirtualCameraService` melaporkan setiap sekitar 5 detik FPS frame yang masuk melalui `Submit` (keluaran decoder) dan FPS yang benar-benar ditulis ke shared memory. Selisih keduanya menunjukkan frame yang tergantikan pada slot latest-frame atau gagal ditulis; ini bukan pengukuran latency kamera-ke-PC.

Decode hardware bersifat opt-in melalui variabel lingkungan `IDCAM_FFMPEG_HWACCEL=auto`. Default tetap software agar perilaku dan kompatibilitas tetap terukur; `-hwaccel auto` dapat fallback sesuai build FFmpeg/perangkat, dan jalur output tetap BGRA CPU. Bandingkan keduanya dengan `tools\benchmark-ffmpeg.ps1` memakai file H.264 lokal yang sama. Jangan menganggap akselerasi lebih cepat sebelum mengukur GPU→CPU transfer pada perangkat target.

## Keputusan: decoder = proses ffmpeg (sementara)
Plugcam memakai decoder H.264 bawaan Windows (Media Foundation). Di sini dipilih ffmpeg sebagai proses anak karena bisa diuji penuh tanpa Windows
dan tanpa interop COM. Konsekuensi: butuh `ffmpeg.exe` (tidak dibundel), ada satu proses tambahan, dan decode di CPU kecuali ffmpeg memilih akselerasi sendiri.
Decoder berada di balik `IVideoDecoder`; mengganti ke Media Foundation tidak mengubah `CameraStreamer`.

## Keterbatasan yang diketahui
- Tidak ada pembuangan frame saat decoder tertinggal: bila ffmpeg lebih lambat dari HP, latensi menumpuk (Plugcam melompat ke keyframe berikutnya). Perlu dikerjakan sebelum dipakai lewat Wi-Fi.
- Senter dan zoom kini lewat soket kontrol sesi yang sama (lihat `06-senter-zoom-filter.md`). Pilihan resolusi/fps berlaku setelah kamera dinyalakan ulang; rotasi dan cermin berlaku seketika (di preview saja). Kamera depan/belakang berganti seketika lewat `SwitchCameraAsync`: scrcpy hanya membaca `camera_facing` saat server dimulai, jadi ini restart sesi internal (status tetap `Switching`, resolusi/fps sesi aktif dipertahankan, permintaan beruntun: yang terbaru menang). Selama transisi preview menampilkan gambar terakhir sampai gambar kamera baru tiba; bila kamera tujuan gagal dibuka, sesi berakhir (Failed) dan pengguna menyalakan ulang manual. Belum diuji pada perangkat nyata.
- Belum ada virtual camera: preview tidak muncul sebagai webcam di Zoom/OBS (Milestone berikutnya).
- Satu sesi pada satu waktu.

## Menyiapkan
1. `tools\scrcpy\scrcpy-server-v5.0.1` sudah disertakan dan disalin otomatis ke folder output.
2. Letakkan `ffmpeg.exe` di `tools\ffmpeg\` (di samping IDCam.exe) atau di PATH.
3. adb: seperti sebelumnya (`tools\platform-tools` atau PATH).
4. Colok HP (USB debugging aktif, Android 12+), tunggu "Ponsel terhubung", tekan **Nyalakan kamera**.
