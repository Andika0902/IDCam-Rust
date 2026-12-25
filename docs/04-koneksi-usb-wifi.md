# Koneksi USB dan Android Wireless Debugging (dipulihkan, 9 November 2026)

IDCam hanya memiliki dua metode koneksi: **USB** dan **Wi-Fi Debugging (Android Wireless Debugging)**. Sistem "Wi-Fi IP only" dengan aktivasi `adb tcpip 5555` sudah dihapus seluruhnya. ADB TCP/IP klasik (port 5555) tidak dipakai sebagai metode koneksi.

## 1. Audit dan pemulihan
Basis pemulihan adalah versi Phase 4A (Wireless Debugging yang berfungsi), tanpa Metode 2 (aktivasi TCP/IP lewat USB) yang waktu itu ada di sampingnya.

| Komponen | Status |
|---|---|
| `IAdbClient.PairAsync` (kode lewat stdin), `DiscoverConnectEndpointsAsync` (`adb mdns services`), `ConnectAsync`, `DisconnectAsync` | dipulihkan |
| `AdbWifiParsers.ParseMdnsConnectEndpoints` | dipulihkan |
| `IWifiConnectionService.PairAndConnectAsync`, `ConnectAsync`, `DisconnectAsync` | dipulihkan |
| `WifiStage` (Pairing, DiscoveringPort, Connecting, Verifying), `WifiProgress`, `WifiResult` (+ `NeedsManualPort`) | dipulihkan |
| `WifiStatusPresenter` (mode koneksi, IP, port, status ADB) | dipulihkan |
| `DeviceKind.Wireless`, `AdbDevice.IsWireless` (termasuk layanan mDNS `_adb-tls-connect`) | dipulihkan |
| Parameter `stdin` pada `IProcessRunner` (kode pairing tidak muncul di argumen proses) | dipulihkan |
| `AndroidRequirements.MinApiWirelessDebugging` (Android 11) | dipulihkan |
| UI Pengaturan "Koneksi Wi-Fi (Wireless Debugging)": alamat pairing, kode, tombol Hubungkan melalui Wi-Fi, Sambungkan, Putuskan koneksi, status pairing/koneksi | dipulihkan |
| `ConnectionPreference.Wireless` di Core | tidak pernah diubah (nilainya tersimpan di `settings.json`) |
| `AdbTcpIp.cs`, `ConnectionPanelPresenter.cs`, `AdbTcpIpTests.cs` (IP only) | dihapus |
| `adb tcpip`, pembacaan IP Wi-Fi HP (`EnableTcpIpAsync`, `GetWifiAddressAsync`, `ParseInetAddress`, `ParseRouteSource`), `EnableFromUsbAsync`, tahap `ReadingAddress`/`EnablingTcpIp` | dihapus |
| Port bawaan 5555 pada `AdbEndpoint` (port kini wajib) | dihapus |
| UI panel USB/Wi-Fi satu-input-IP, pesan "ADB TCP/IP belum aktif" | dihapus |
| Fitur yang dipertahankan | USB, monitor perangkat, penyaringan emulator, pemilihan perangkat otomatis, prioritas USB untuk HP yang sama (`ro.serialno`), Wi-Fi tidak diputus saat USB terhubung, fallback ke Wi-Fi saat USB dicabut |

## 2. Alur USB
`adb devices -l` dipoll oleh `DeviceMonitor` (emulator disaring); perangkat `device` dibaca propertinya; satu perangkat aktif dipilih otomatis oleh `DeviceSelector` (siap dahulu, USB sebelum Wi-Fi, lalu serial). HP yang sama lewat USB dan Wi-Fi dikenali dari `ro.serialno`; USB diprioritaskan, Wi-Fi tidak diputus otomatis, dan Wi-Fi dipakai bila USB dicabut.

## 3. Alur Wi-Fi (Wireless Debugging, Android 11+)
1. **Pairing:** `adb pair <IP>:<port pairing>`; kode 6 digit dikirim lewat stdin, tidak tampil di argumen proses atau log, dan dikosongkan dari UI setelah dipakai.
2. **Penemuan port koneksi:** `adb mdns services`, endpoint `_adb-tls-connect` pada IP yang sama. Port pairing tidak pernah dianggap port koneksi.
3. **Koneksi:** `adb connect <IP>:<port koneksi>`.
4. **Verifikasi:** sukses hanya jika perangkat ip:port muncul berstatus `device` di `adb devices` (maksimal 8 detik).
5. **Cadangan manual:** bila mDNS tidak menemukan port, kolom alamat sambungan diisi IP dan pengguna menambahkan port dari layar utama Debugging nirkabel, lalu klik Sambungkan (port wajib; tidak ada port bawaan).
6. **Putuskan koneksi:** `adb disconnect` ke transport ip:port; USB tidak disentuh. Koneksi hasil penemuan otomatis (layanan mDNS) hanya bisa dimatikan dari HP.

Setiap tahap melapor terpisah (status pairing dan status koneksi). Tidak ada status tersambung tanpa verifikasi `adb devices`.

## 4. Kompatibilitas `settings.json`
Core tidak diubah. Nama `Usb` dan `Wireless` pada `ConnectionPreference` dijaga oleh tes karena tersimpan di berkas pengguna; ada tes yang memuat berkas dengan `"ConnectionPreference": "Wireless"`.

## 5. Cara menguji pada Xiaomi 12T (22071212AG), Android 15 (belum dilakukan)
1. Di HP: aktifkan Opsi pengembang (ketuk Versi OS/MIUI berulang kali), lalu aktifkan **Debugging nirkabel** dan izinkan jaringan Wi-Fi saat diminta. HP dan PC harus satu jaringan tanpa isolasi klien.
2. Di HP buka Debugging nirkabel, **Pasangkan perangkat dengan kode**. Biarkan dialog terbuka: tampil "Alamat IP & port" dan kode 6 digit.
3. Di IDCam: Pengaturan, Koneksi Wi-Fi. Isi alamat pairing `IP:port` dari dialog dan kodenya, lalu klik **Hubungkan melalui Wi-Fi**.
4. Harapan: status pairing "Pairing berhasil.", lalu "Tersambung lewat Wi-Fi.", dan `adb devices` menampilkan perangkat `device`.
5. Jika "port koneksi tidak ditemukan otomatis": kolom Sambungkan sudah berisi `IP:`; tambahkan port dari layar utama Debugging nirkabel, lalu klik **Sambungkan**.
6. Uji prioritas: colok USB (aktif berpindah ke USB, Wi-Fi tetap tersambung), cabut USB (aktif kembali ke Wi-Fi), lalu **Putuskan koneksi**.
Pemecahan masalah: kode pairing kedaluwarsa bila dialog ditutup; port pairing berbeda dari port koneksi; periksa `adb mdns check` dan versi platform-tools; firewall Windows dapat memblokir mDNS.

## 6. Yang belum diverifikasi
Semua hasil di sandbox Linux; build/test asli dan uji pada HP belum dilakukan. Khususnya: format keluaran `adb pair`, `adb mdns services`, dan `adb connect`; pembacaan kode pairing dari stdin oleh adb di Windows; ketersediaan penemuan mDNS pada adb Windows (bergantung backend mDNS); perilaku HyperOS.
