# Integrasi scrcpy: audit dan keputusan arsitektur

Tanggal audit: 9 November 2026. Seluruh angka di bawah diambil dari sumber resmi pada tanggal itu; yang tidak dapat diverifikasi ditandai.

## 1. Versi, lisensi, dan keaslian (Verified)
| Item | Nilai | Sumber / cara verifikasi |
|---|---|---|
| Rilis stabil terbaru | **v5.0.1** | `github.com/Genymobile/scrcpy/releases/latest` mengarah ke tag `v5.0.1` |
| Lisensi scrcpy | Apache-2.0 | berkas `LICENSE` pada tag v5.0.1 |
| `scrcpy-server-v5.0.1` | 733.930 bayt, SHA-256 `764eb6f79811d5211fe9df341120882ba9994c7a61b897d7bf3fb662e53bc536` | `SHA256SUMS.txt` rilis resmi; berkas diunduh dan di-hash ulang, **cocok** |
| `scrcpy-win64-v5.0.1.zip` | 11.264.634 bayt, SHA-256 `b12a2c4ee8be317422451fc7dcf8ee20a71b5ea7ef9ad73ddd825a25316227a5` | idem, **cocok** |
| Tanda tangan `SHA256SUMS.txt.asc` | tersedia | **belum diverifikasi** (kunci GPG penerbit tidak diperiksa) |
| FFmpeg dalam zip Windows | `avcodec-63`, `avformat-63`, `avutil-61`, `swresample-7`; tertulis "LGPL version 2.1 or later" | string pada `avcodec-63.dll` |
| adb dalam zip Windows | `adb.exe` 8.273.560 bayt + `AdbWinApi.dll`, `AdbWinUsbApi.dll` | isi zip; **versi adb tidak dapat ditentukan dari sandbox Linux**, jalankan `adb version` pada berkasnya |

Seluruh unduhan berasal dari `github.com/Genymobile/scrcpy` (situs resmi). Hash resmi dipin di bawah dan harus diperiksa ulang saat memperbarui.

## 2. Fakta kamera (Verified terhadap dokumen dan kode v5.0.1)
- `doc/camera.md`: pencerminan kamera didukung untuk Android 12 ke atas. `Server.java` menolak sumber kamera bila `SDK_INT < 31`.
- Opsi server yang ada di `Options.java` v5.0.1: `video_source`, `camera_id`, `camera_facing` (`front`/`back`/`external`), `camera_size`, `camera_ar`, `camera_fps`, `camera_high_speed`, `camera_torch`, `camera_zoom`, `capture_orientation`, `max_size`, `video_codec`, `video_bit_rate`, `max_fps`, `audio`, `control`, `tunnel_forward`, `cleanup`, `send_device_meta`, `send_frame_meta`, `send_dummy_byte`, `send_stream_meta`, `raw_stream`, `list_cameras`, `list_camera_sizes`.
- `camera_id` dan `camera_facing` tidak boleh dipakai bersamaan; `camera_size` melarang `max_size` dan `camera_ar` (dokumen).
- Ukuran dan fps kamera yang dilaporkan bersifat deklaratif: ada yang dideklarasikan tetapi tidak didukung, ada yang tidak dideklarasikan tetapi didukung (dokumen). Karena itu 1440p, 4K, dan 60 fps tidak boleh dijanjikan; enumerasi lewat `list_camera_sizes` hanya petunjuk, ditambah fallback.
- Zoom: `camera_zoom` ada saat start. Zoom dinamis memakai control socket yang protokolnya hanya terdokumentasi lewat unit test scrcpy. Rencana: zoom diterapkan lewat restart sesi sampai protokol control diverifikasi.

## 3. Protokol bukan API stabil
`doc/develop.md` menyatakan protokol klien-server bersifat internal, dapat berubah kapan saja, dan klien harus selalu dijalankan dengan server yang cocok. Dokumen pada tag v5.0.1 masih menyebut "protocol in scrcpy 4.0", sehingga **dokumen tidak dapat dijadikan satu-satunya acuan**; setiap detail harus dibuktikan dengan tes integrasi terhadap `scrcpy-server-v5.0.1`.

Mode "standalone server" yang didokumentasikan: opsi `raw_stream=true` mematikan metadata perangkat, header frame, dan metadata stream sehingga server mengirim **H.264 mentah** lewat satu soket TCP (`tunnel_forward=true audio=false control=false cleanup=false`). Ini permukaan protokol terkecil.

## 4. Pendekatan yang dievaluasi
| Pendekatan | Hasil |
|---|---|
| A. Menjalankan `scrcpy.exe` | Membuka jendela SDL terpisah. Menanamkannya dengan SetParent rapuh (fokus, resize, shutdown). **Ditolak sebagai implementasi akhir.** Opsi `--v4l2-sink` hanya untuk Linux. |
| **B. `scrcpy-server` standalone + klien IDCam (rekomendasi)** | IDCam mengirim server dengan adb miliknya sendiri, membuka `adb forward`, membaca H.264 mentah (`raw_stream`), men-decode, dan menampilkan di WPF. Tidak butuh `scrcpy.exe` maupun adb bawaan scrcpy, sehingga tidak ada konflik versi adb. Permukaan protokol kecil dan terpin ke satu versi server. |
| C. Merakit ulang komponen upstream | Biaya pemeliharaan tinggi; tidak ada keuntungan dibanding B. |

Keputusan: **B**, status **Proposed** sampai Milestone 1 dibuktikan pada Xiaomi 22071212AG (Android 15).

## 5. Decoder untuk WPF (belum diputuskan)
| Kandidat | Catatan |
|---|---|
| Media Foundation H.264 decoder (bawaan Windows) | Tanpa redistribusi, ada akselerasi perangkat keras; butuh interop COM; keluaran NV12 harus dikonversi ke BGRA. |
| Pustaka FFmpeg (LGPL, dinamis) | DLL `avcodec`/`avutil` sudah dibundel scrcpy, tetapi `swscale` tidak ada di zip (scrcpy memakai SDL untuk konversi). Perlu binding (mis. FFmpeg.AutoGen) dan kepatuhan LGPL (tautan dinamis, atribusi). |
| `ffmpeg.exe` sebagai proses anak | Sederhana tetapi menambah proses, latensi, dan beban distribusi. |

Keputusan ditunda ke spike Milestone 2 yang mengukur latensi, CPU, dan kompleksitas pada perangkat nyata. Tidak ada klaim performa sebelum itu.

## 6. Milestone
| M | Isi | Bukti selesai |
|---|---|---|
| 4A | Koneksi USB dan Android Wireless Debugging (lihat `04-koneksi-usb-wifi.md`) | **ditulis dan diuji di sandbox; belum diuji Windows/HP** |
| M1 | Kirim server, `adb forward`, terima byte H.264, hitung unit NAL dan IDR, hentikan bersih | tes integrasi pada HP nyata |
| M2 | Decode ke frame (spike dua decoder, pilih satu) | frame nyata terdecode; ukuran dan fps terukur |
| M3 | Tampil di panel preview WPF | gambar kamera aktual tampil; status "Streaming aktif" hanya setelah frame pertama |
| M4 | Kontrol kamera (depan/belakang, resolusi, fps, rotasi, mirror, zoom) dan restart sesi aman | uji di perangkat |
| M5 | Lifecycle: HP dicabut, USB ke Wi-Fi, crash, shutdown tanpa proses tertinggal | tes unit + uji manual |
| M6 | Distribusi: berkas server terpin, verifikasi SHA-256 saat build dan runtime, NOTICE lisensi | installer |

## 7. Distribusi dependency
- `scrcpy-server-v5.0.1`: disimpan di `tools\scrcpy\`, diverifikasi SHA-256 sebelum dikirim ke HP. Atribusi dan teks lisensi Apache-2.0 disertakan.
- adb: tetap satu lokasi (hasil `AdbLocator`); IDCam tidak memakai adb bawaan scrcpy. Pembundelan platform-tools dari sumber resmi Google (hash terpin) ditunda ke fase installer dan **belum diverifikasi**.
- Memperbarui: ganti versi di satu berkas konfigurasi, unduh dari rilis resmi, cocokkan `SHA256SUMS.txt`, jalankan tes integrasi protokol, baru rilis.

## 8. Keterbatasan dan risiko
- Android 12+ untuk kamera; HP lebih lama ditandai "terlalu lama" (sudah ada di UI).
- Pabrikan dapat memblokir akses kamera dari proses shell (mungkin termasuk Xiaomi/HyperOS). Status "Izin kamera ditolak" harus dibuktikan di perangkat. **Needs Testing.**
- Resolusi/fps nyata tergantung sensor dan HAL kamera; fallback dan pesan jelas wajib.
- Perubahan protokol antarversi: server dan klien dipin ke v5.0.1; tes integrasi wajib sebelum menaikkan versi.
