# Phase 3 — Android Connectivity (IDCam.Adb)

> Wi-Fi memakai **Android Wireless Debugging** (pairing, mDNS, connect, verifikasi). Penjelasan lengkap dan pemulihan: `04-koneksi-usb-wifi.md`.

Tanggal: 8 November 2026.

## Cakupan
| Kebutuhan | Status |
|---|---|
| Manajemen executable adb | Pencarian saja (folder `tools\platform-tools` di samping IDCam.exe, PATH, ANDROID_HOME/ANDROID_SDK_ROOT, `%LOCALAPPDATA%\Android\Sdk\platform-tools`). IDCam **tidak mengunduh** adb; bundling dengan versi dan SHA-256 terpin ditunda ke fase installer. |
| Deteksi perangkat (USB dan Wi-Fi) | `adb devices -l` dipoll tiap 2 detik; backoff saat gagal; berhenti bersih saat aplikasi ditutup |
| Status unauthorized, offline, no permissions, recovery, dll. | Diurai dan ditampilkan |
| Kesiapan streaming | Dievaluasi: perangkat harus berstatus `device` **dan** API level terbaca dan >= 31. "Terhubung" bukan bukti streaming berhasil |
| Wireless Debugging | `adb pair` (kode lewat stdin) dan `adb connect` dari halaman Pengaturan |
| Disconnect | Tombol Putuskan untuk koneksi ip:port |
| Reconnect | Otomatis lewat polling bila perangkat kembali; tidak ada tombol khusus |
| QR pairing | **Belum**: butuh mDNS (`adb mdns services`) dan alur QR yang belum diverifikasi |
| Pengaturan jalur adb manual | **Belum** |

## Keputusan keamanan
- Proses dijalankan tanpa shell (`ArgumentList`); ada tes yang membuktikan argumen berisi `; touch ...` tidak dieksekusi.
- Input alamat hanya menerima IP literal dengan port 1-65535; kode pairing tepat 6 digit; serial tidak boleh diawali `-` atau memuat spasi/`;`.
- Kode pairing dikirim lewat stdin, tidak muncul di argumen proses, tidak ditulis ke log, dan dikosongkan dari UI segera setelah dipakai.
- Log hanya memuat jenis galat, status, dan jumlah perangkat; serial dan IP tidak dicatat.
- Setiap pemanggilan punya timeout (6-20 dtk) dan mendukung pembatalan; proses yang melewati batas dibunuh beserta turunannya; keluaran dibatasi 1 juta karakter.
- Pairing/connect tidak menyimpan alamat atau kunci apa pun ke disk oleh IDCam (kunci pairing dikelola adb sendiri).

## Angka yang harus diverifikasi
| Item | Nilai di kode | Status |
|---|---|---|
| Wireless Debugging dan pairing code | Android 11 (API 30) | Partially Verified (pengetahuan umum; belum dicek ke dokumentasi resmi tanggal ini) |
| Sumber kamera scrcpy | Android 12 (API 31) | Needs Verification terhadap versi scrcpy yang akan dipin di Phase 4 |
| Format keluaran `adb pair`/`connect` | "Successfully paired", "connected to" | Needs Testing dengan adb asli; teks bisa berubah antarversi |

## Verifikasi yang sudah dilakukan (sandbox Linux, .NET 10.0.114)
- 116 tes (Core, Infrastructure, Adb) dijalankan dengan runner pengganti xUnit memakai file tes asli: semua lulus.
- `ProcessRunner` diuji dengan proses nyata: stdout/stderr/exit code, stdin, timeout membunuh proses, pembatalan, file hilang, argumen tidak diinterpretasi shell, batas keluaran.
- `AdbClient` + `ProcessRunner` diuji dengan skrip "adb" palsu: daftar perangkat, pairing lewat stdin (benar dan salah), adb hilang.
- ViewModel diuji dengan klien palsu: seluruh status kartu perangkat, putus koneksi, dua perangkat, pairing/connect, simpan/reset.

## Belum diuji (butuh Windows + ponsel Android nyata)
- adb.exe asli: pencarian di PATH Windows, keluaran `devices -l`, `pair`, `connect`.
- USB: colok/cabut, unauthorized lalu menyetujui di ponsel, offline.
- Wireless: pairing dengan kode, connect, putus jaringan, Putuskan.
- Beberapa ponsel sekaligus; Android 10 dan 11 (harus ditandai terlalu lama / hanya cukup untuk wireless).
- Jendela proses adb tidak berkedip (CreateNoWindow) di Windows.

## Hanya perangkat fisik, tanpa pemilih perangkat (perubahan 9 November 2026)
Menggantikan perbaikan label emulator sebelumnya (label "Emulator 5562" dan daftar pemilih sudah dihapus).

**Akar masalah.**
1. Emulator (`emulator-5562`, offline) masuk ke model dan daftar UI karena penyaringan tidak ada di lapisan discovery.
2. Pemilih perangkat tampil jika jumlah perangkat > 1 (`HasMultipleDevices`). Emulator offline sering muncul dan hilang di keluaran `adb devices`, sehingga jumlah perangkat berganti 1 dan 2 setiap polling, dan pemilih ikut muncul dan hilang beserta perubahan tinggi kartu. Mekanisme ini direproduksi dengan kode lama di sandbox: 10 polling dengan emulator yang berkedip menghasilkan 10 kali perubahan visibilitas. Bahwa emulator di komputer pengguna memang berkedip di keluaran adb adalah dugaan yang cocok dengan gejalanya, belum diamati langsung.

**Perbaikan.**
- Emulator disaring di dua lapis discovery: `AdbDevicesParser` (serial `emulator-*` dan alamat loopback 127.x, ::1, localhost) dan `DeviceMonitor` (untuk `IAdbClient` lain). `DeviceKind` hanya `Usb` dan `Wireless`; tidak ada konsep emulator di model, label, maupun UI.
- Pemilihan perangkat dilakukan service (`DeviceSelector` di `DeviceMonitor`), bukan UI: pilihan siap dipertahankan; bila hilang atau tidak siap, perangkat siap dipilih dengan USB lebih dulu lalu serial (ordinal); bila tidak ada yang siap, perangkat yang sama tetap ditampilkan untuk status. Perangkat tidak siap tidak pernah menjadi `StreamTarget`.
- Daftar perangkat di snapshot terurut deterministik (jenis, lalu serial), jadi urutan keluaran adb tidak memicu pembaruan.
- Kegagalan adb sesaat (kurang dari 3 polling beruntun) tidak mengosongkan tampilan.
- Polling tidak pernah tumpang tindih (semaphore); perubahan snapshot dikirim ke UI thread lewat satu jalur antrean.
- UI: pemilih dihapus; kartu hanya menampilkan satu perangkat ("22071212AG" dan "USB · Terhubung" atau "Wi-Fi · Terhubung"). `CameraViewModel` hanya memetakan satu `DeviceStatusView`, dan tidak menyentuh satu properti pun bila tampilan tidak berubah. Tombol Putuskan berada di baris judul dan tinggi kartu tetap, jadi tidak ada lompatan layout.
- Tidak berubah: `AdbClient`, pairing, connect, disconnect, pengaturan kamera.

**Batasan yang diketahui.** Perangkat yang sama lewat USB dan Wi-Fi memiliki dua serial dan dianggap dua perangkat (USB diprioritaskan). Emulator yang memakai alamat bukan loopback tidak dikenali sebagai emulator.

## Koneksi Wi-Fi
Rincian alur, komponen yang dipulihkan, dan cara pengujian ada di `04-koneksi-usb-wifi.md`.
