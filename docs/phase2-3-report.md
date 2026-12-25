# Laporan Phase 2 dan 3

Tanggal: 8 November 2026. Rincian: `02-ui-design.md` dan `03-android-connectivity.md`.

## File baru
`src/IDCam.Adb/*` (11 file), `tests/IDCam.Adb.Tests/*` (6 file), `src/IDCam.App/Mvvm/UiDispatcher.cs`, `docs/02-ui-design.md`, `docs/03-android-connectivity.md`.

## File diubah
`src/IDCam.App/`: `App.xaml.cs`, `IDCam.App.csproj`, `Themes/Theme.xaml`, `ViewModels/CameraViewModel.cs`, `ViewModels/SettingsViewModel.cs`, `Views/CameraView.xaml`, `Views/SettingsView.xaml`. Juga `IDCam.slnx` dan `README.md`. Tidak ada file yang dihapus.

## Status
| Pemeriksaan | Hasil |
|---|---|
| 116 tes xUnit (Core, Infrastructure, Adb) via runner pengganti | Lulus semua |
| Uji `ProcessRunner` dan `AdbClient` dengan proses nyata (Linux) | Lulus semua |
| 26 skenario ViewModel (status perangkat, putus, pairing, connect, simpan/reset) | Lulus semua |
| Semua XAML/csproj well-formed | Lulus |
| `dotnet build IDCam.slnx` di Windows | **Belum dijalankan oleh saya** |
| `dotnet test` asli (xUnit) di Windows | **Belum** |
| Tampilan UI baru dan perilaku dengan adb + ponsel nyata | **Belum** |

Phase 2 dan 3 belum boleh dinyatakan selesai sampai build, tes, dan uji ponsel di Windows terpenuhi.

## Perubahan: hanya perangkat fisik, tanpa pemilih (9 November 2026)
Rincian akar masalah dan desain di `03-android-connectivity.md`.

File diubah: `src/IDCam.Adb/AdbDevice.cs`, `AdbDevicesParser.cs`, `DeviceLabels.cs`, `DeviceMonitor.cs`, `src/IDCam.App/ViewModels/CameraViewModel.cs`, `src/IDCam.App/Views/CameraView.xaml`, `tests/IDCam.Adb.Tests/DeviceIdentityTests.cs`. File baru: `src/IDCam.Adb/DeviceSelector.cs`, `DeviceStatusPresenter.cs`, `tests/IDCam.Adb.Tests/DeviceSelectionTests.cs`, `FakeAdbClient.cs`. File dihapus: `src/IDCam.App/ViewModels/DeviceItem.cs`.

| Pemeriksaan | Hasil |
|---|---|
| 161 tes xUnit via runner pengganti di Linux | Lulus semua |
| 29 skenario ViewModel di Linux (0 PropertyChanged selama 60 polling, thread UI, regresi pengaturan dan wireless) | Lulus semua |
| `dotnet build` / `dotnet test` asli di Windows | **Belum** |
| Aplikasi dijalankan di Windows dengan HP Xiaomi + emulator offline | **Belum** |

## Pemulihan koneksi: USB dan Android Wireless Debugging (9 November 2026)
Menggantikan desain "Wi-Fi IP only". Rincian di `04-koneksi-usb-wifi.md`.

| Pemeriksaan | Hasil |
|---|---|
| 202 tes xUnit via runner pengganti di Linux | Lulus semua |
| 54 skenario ViewModel di Linux | Lulus semua (10 run berturut-turut tanpa kegagalan) |
| `dotnet clean/restore/build/test` asli di Windows | **Belum** |
| Wireless Debugging dengan Xiaomi 12T Android 15 | **Belum** |
| Streaming scrcpy (Phase B sampai F) | **Belum dikerjakan** |
