# Build dan apply IDCam di Windows

## Prasyarat

- Windows 11 x64 (Windows 10 x64 tetap dapat memakai backend DirectShow).
- .NET 10 SDK.
- Visual Studio 2022 Build Tools dengan workload Desktop development with C++.
- Windows SDK 10.0.22000 atau lebih baru untuk backend Media Foundation.
- CMake tersedia di PATH atau melalui instalasi Visual Studio.

## Build paket

Dari root repository pada PowerShell 5.1:

```powershell
.\scripts\build-release.ps1
```

Pipeline membangun native x64/x86, restore/build solution, menjalankan seluruh tests, publish aplikasi dan broker self-contained, lalu membuat `artifacts\release\IDCam-Release-win-x64.zip`. Pipeline berhenti jika salah satu tahap wajib gagal.

## Apply / install

Ekstrak ZIP rilis ke folder tetap, tutup IDCam, lalu jalankan PowerShell sebagai Administrator dari folder hasil ekstrak:

```powershell
.\scripts\apply-release.ps1
```

Script menyalin aplikasi ke `C:\Program Files\IDCam`, memasang broker Windows Service sebagai LocalSystem, memverifikasi bahwa `Global\IDCam.VirtualCamera.Frames.v2` dapat dibuka dari sesi interaktif dan header-nya cocok, mendaftarkan DirectShow, serta mendaftarkan Media Foundation pada Windows 11 build 22000+. Probe sampel MF sengaja ditunda karena IDCam belum tentu sedang streaming saat instalasi; setelah menyalakan streaming ponsel, jalankan `C:\Program Files\IDCam\vcam\x64\idcam_mfcam_ctl.exe probe`. Jika service berstatus RUNNING tetapi mapping tidak tersedia/invalid, script berhenti dan tidak melanjutkan registrasi MF.

Opsional untuk langsung menjalankan aplikasi setelah pemasangan:

```powershell
.\scripts\apply-release.ps1 -Launch
```

## Verifikasi setelah apply

1. `Get-Service IDCamSharedMemoryBroker` harus menunjukkan `Running`.
2. Jalankan `scripts\register-mfcam.ps1` tanpa `-Apply` untuk memeriksa status MF.
3. Jalankan `scripts\diagnose-mfcam.ps1` jika probe gagal.
4. Nyalakan streaming dari ponsel; uji Windows Camera, OBS, Discord, dan browser. Pastikan yang terlihat adalah frame ponsel aktual, bukan slate/placeholder.

Paket sumber tidak dapat memasang service atau mengubah registry pada PC pengguna dari lingkungan build. Tahap apply harus dijalankan di Windows pengguna sebagai Administrator.
