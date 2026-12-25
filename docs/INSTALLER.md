# IDCam-Setup.exe: installer dan uninstaller

Installer memakai **Inno Setup 6.5+** (x64, Windows 10 1809+ / Windows 11). Semua komponen dipasang ke folder pilihan pengguna; tidak ada path absolut yang di-hardcode.

## Isi dan struktur folder instalasi
Struktur mengikuti yang dicari kode (`AppContext.BaseDirectory\tools\...`), bukan contoh generik di permintaan awal:

```text
<folder pilihan>\                (default: C:\Program Files\IDCam)
├── IDCam.exe, *.dll             aplikasi WPF self-contained (.NET 10)
├── broker\IDCam.SharedMemoryBroker.exe   Windows Service (LocalSystem, Automatic)
├── tools\platform-tools\        adb.exe, AdbWinApi.dll, AdbWinUsbApi.dll
├── tools\scrcpy\                scrcpy-server-v5.0.1 (+ LICENSE); diverifikasi SHA-256 saat runtime
├── tools\ffmpeg\                ffmpeg.exe, ffprobe.exe (LGPL)
├── vcam\x64\                    idcam_vcam.dll, idcam_mfcam.dll, idcam_mfcam_ctl.exe, idcam_vcam_diag.exe
├── vcam\x86\                    idcam_vcam.dll (DirectShow 32-bit), idcam_vcam_diag.exe
├── scripts\                     skrip registrasi/diagnosis (dipakai installer & pengguna lanjut)
├── installer\                   Install-/Uninstall-IDCamComponents.ps1
├── licenses\                    lisensi + dependency-manifest.json
└── logs\                        log instalasi (admin-only)
```

**scrcpy.exe sengaja tidak dibundel.** Keputusan arsitektur proyek (`docs/scrcpy-integration.md`, opsi B): IDCam mengirim `scrcpy-server` lewat adb miliknya sendiri dan men-decode sendiri, tanpa jendela scrcpy. `adb` diambil dari rilis resmi `scrcpy-win64-v5.0.1.zip` (hash dipin). Versi adb-nya tidak dapat ditentukan dari Linux; jalankan `tools\platform-tools\adb.exe version` pada hasil instalasi.

## Fitur wizard
Bahasa Indonesia/Inggris; pilih drive/folder (default `{autopf}\IDCam`, folder profil pengguna, UNC, dan akar drive ditolak); pintasan Start Menu (+ "Uninstall IDCam"); pintasan Desktop (opsional); "Jalankan IDCam" (sebagai pengguna asli, bukan elevated); UAC admin; prasyarat (x64, Windows 10 1809+, PowerShell 5.1); upgrade di atas instalasi lama (AppId sama, folder lama dipakai ulang, broker dihentikan sebelum file diganti, `IDCam.exe` ditutup otomatis); entri di Apps & features bernama **IDCam**.

## Yang dilakukan saat instalasi (`Install-IDCamComponents.ps1`)
1. Verifikasi seluruh file wajib ada.
2. Reset dan kunci ACL seluruh pohon instalasi (SYSTEM/Admin penuh; LocalService, Users, ALL APPLICATION PACKAGES hanya baca+eksekusi). Ini juga melindungi skrip PowerShell installer/uninstaller yang dijalankan elevated dari modifikasi pengguna biasa. Data dan log runtime aplikasi disimpan di `%LOCALAPPDATA%\IDCam`, bukan di folder instalasi.
3. Broker: `install-shared-memory-broker.ps1 -Install` (mode in-place), lalu verifikasi path service = `<folder>\broker\IDCam.SharedMemoryBroker.exe`, Auto, LocalSystem, Running, dan header mapping `Global\IDCam.VirtualCamera.Frames.v2` valid.
4. DirectShow x64 + x86: `regsvr32 /i:machine` (HKLM) via `register-vcam-machine.ps1`, diverifikasi dari registry.
5. Media Foundation (Windows 11, build ≥ 22000): `idcam_mfcam_ctl install --defer-probe`. Kegagalan MF **tidak membatalkan** instalasi (DirectShow + broker tetap aktif; pengguna diberi peringatan). Kegagalan broker/DirectShow membatalkan: komponen dilepas dan setup berhenti dengan pesan + lokasi log.
6. Installer menulis `HKLM\SOFTWARE\IDCam\InstallDir` (hanya admin yang bisa menulis).

## Perubahan source agar lokasi bebas
- `VirtualCameraDriver`: instalasi dikenali sebagai "machine-wide" bila di bawah Program Files **atau** di dalam `HKLM\SOFTWARE\IDCam\InstallDir` (`InstallerLocation`). Tanpa ini, instalasi di `D:\IDCam` dianggap portable dan app akan menulis override **HKCU** yang menutupi registrasi HKLM installer.
- `register-vcam-machine.ps1`, `apply-release.ps1`: batasan "harus di Program Files" diganti "tidak boleh di profil pengguna" (sama dengan `mfcam_ctl.exe`); ditambah mode in-place pada ketiga skrip registrasi (tanpa menyalin file ke dirinya sendiri).
- Tes unit baru: `Installer_managed_location_is_recognised_on_any_drive`.

## Uninstall (`Uninstall IDCam`)
Sebelum file dihapus, `Uninstall-IDCamComponents.ps1`: hentikan + hapus service `IDCamSharedMemoryBroker`; `idcam_mfcam_ctl uninstall` (hapus kamera MF + COM); `regsvr32 /u /n /i:machine` x64/x86; cadangan hapus langsung **hanya** 4 subkey CLSID DirectShow IDCam `{9D2C1F4A-…}` pada HKLM, Registry64 untuk x64 dan Registry32 untuk x86; verifikasi ulang. Sebelum unregister/fallback, path `InprocServer32` harus cocok dengan DLL instalasi saat ini; path instalasi lain dilindungi. HKCU tidak disentuh. OBS/Macaron/driver lain tidak dibaca-ubah. Jika salah satu komponen gagal dilepas, uninstall dibatalkan dan file program dipertahankan. MF juga memeriksa path `InprocServer32` sebelum memanggil `idcam_mfcam_ctl.exe`, sehingga instalasi MF IDCam dari lokasi lain tidak dilepas. Jika `IDCam.exe` berjalan, pengguna diminta menutupnya (silent: ditutup otomatis). Data pengguna `%LOCALAPPDATA%\IDCam` (pengaturan, log, staging) **dipertahankan** kecuali pengguna memilih Ya atau memakai `/PURGEUSERDATA=1`. Log uninstall: `%TEMP%\IDCam-uninstall-*.log`. Silent: `unins000.exe /VERYSILENT`.

## Membangun installer (Windows x64)
Prasyarat: .NET 10 SDK, CMake + Visual Studio C++ (hanya bila native dibangun ulang; binary native bawaan ada di `native\vcam\dist`), Inno Setup 6.5+.
```powershell
powershell -ExecutionPolicy Bypass -File scripts\tests\Test-UninstallPolicy.ps1 # pure policy tests, tanpa Registry
powershell -ExecutionPolicy Bypass -File scripts\tests\Test-Installer.ps1       # uji statis
powershell -ExecutionPolicy Bypass -File scripts\build-installer.ps1        # restore, build, test, publish, unduh+verifikasi dependensi, staging, ISCC
# hasil: artifacts\installer\output\IDCam-Setup.exe (+ .sha256, dependency-manifest.json)
```
`-UseExistingRelease` memakai publish yang sudah ada; `-IsccPath` menunjuk ISCC.exe.

## Verifikasi lokal setelah pasang (VM Windows 10 dan 11)
1. Pasang ke `D:\IDCam`; `sc qc IDCamSharedMemoryBroker` → `BINARY_PATH_NAME` = `D:\IDCam\broker\...`, START_TYPE AUTO_START, LocalSystem; `sc query` RUNNING.
2. `D:\IDCam\vcam\x64\idcam_mfcam_ctl.exe status` (Win11); `D:\IDCam\scripts\register-vcam-machine.ps1` (tanpa -Apply) menampilkan `[OK] HKLM x64/x86`.
3. Buka IDCam; kamera "IDCam Virtual Camera" muncul di OBS/Zoom; adb mendeteksi ponsel; status driver di aplikasi "Terdaftar" tanpa override HKCU (`reg query HKCU\Software\Classes\CLSID\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}` harus gagal).
4. Upgrade: jalankan installer lagi (saat IDCam berjalan); folder lama terpilih otomatis.
5. Uninstall via Apps & features: service hilang (`sc query` → 1060), key CLSID IDCam hilang, folder aplikasi terhapus, OBS Virtual Camera/Macaron tetap ada dan berfungsi. Jika komponen IDCam tidak dapat dilepas, uninstall harus berhenti dan folder aplikasi tetap dipertahankan.


## Catatan keselamatan uninstall (remediasi)

Uninstaller menjalankan `installer\Uninstall-IDCamComponents.ps1` pada tahap `InitializeUninstall`, sebelum Inno Setup menghapus file program. Jika service, kamera Media Foundation, atau registrasi DirectShow gagal dilepas dan diverifikasi, `InitializeUninstall` mengembalikan `False`: proses uninstall dibatalkan dan file program dipertahankan. Jalankan kembali setelah penyebab kegagalan diselesaikan.

DirectShow installer machine-wide hanya dikelola pada `HKLM` dengan Registry64 untuk DLL x64 dan Registry32 untuk DLL x86. Sebelum unregister/fallback, uninstaller membandingkan `InprocServer32` dengan DLL dari instalasi yang sedang dihapus. Jika key menunjuk ke lokasi IDCam lain, cleanup dibatalkan agar instalasi tersebut tidak disentuh. Fallback hanya menghapus empat subkey yang dibuat DLL IDCam dan tidak menghapus key kategori induk atau HKCU.

`installer\scripts\UninstallPolicy.ps1` berisi pure functions tanpa akses Registry. Ujinya ada di `scripts\tests\Test-UninstallPolicy.ps1`; build installer menjalankan tes ini, tes statis installer, dan tes skrip Virtual Camera sebelum menyusun staging.

Perubahan ini belum membuktikan perilaku di Windows. Validasi `regsvr32`, Media Foundation, Service Control Manager, Inno Setup, dan siklus install/uninstall tetap harus dijalankan pada Windows 10/11.
