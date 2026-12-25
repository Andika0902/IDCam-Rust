# Pemberitahuan pihak ketiga

- **scrcpy-server v5.0.1** (Genymobile/scrcpy), Apache-2.0. Berkas `tools/scrcpy/scrcpy-server-v5.0.1` tidak dimodifikasi;
  SHA-256 `764eb6f79811d5211fe9df341120882ba9994c7a61b897d7bf3fb662e53bc536` (cocok dengan `SHA256SUMS.txt` rilis resmi).
  Teks lisensi: `tools/scrcpy/LICENSE`.
- **ffmpeg / ffprobe** (LGPL-3.0, build FFmpeg-Builds win64-lgpl n8.1): dipanggil sebagai proses terpisah. Dibundel hanya oleh `IDCam-Setup.exe`
  (diunduh dan diverifikasi SHA-256 oleh `scripts/fetch-dependencies.ps1`, tidak disimpan di repositori). Lihat `installer/licenses/THIRD-PARTY-NOTICES.txt`.
- **adb** (`adb.exe`, `AdbWinApi.dll`, `AdbWinUsbApi.dll`; AOSP, Apache-2.0): diambil tanpa perubahan dari rilis resmi `scrcpy-win64-v5.0.1.zip`; dibundel oleh `IDCam-Setup.exe`.
- Rancangan alur (scrcpy-server lewat adb -> decode -> preview) mengikuti arsitektur yang didokumentasikan proyek
  [Plugcam](https://github.com/Qwinty/plugcam) (Apache-2.0). Tidak ada kode, aset, atau binary Plugcam di repositori ini.
- Kamera virtual (`native/vcam`, `src/IDCam.VirtualCamera`): filter DirectShow, protokol memori bersama, dan pemasang ditulis sendiri berdasarkan dokumentasi publik DirectShow. Tidak memakai kode Softcam, BaseClasses, maupun Plugcam.
