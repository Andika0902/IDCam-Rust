# Audit streaming, Filter OFF, scrollbar, Connect/Disconnect

Ringkasan teknis perubahan. Status verifikasi ada di laporan akhir; bagian "Belum terverifikasi" di bawah wajib dibaca.

## Jalur frame (audit)
scrcpy server -> adb forward -> soket video (`PumpAsync`) -> stdin ffmpeg -> stdout BGRA (`FfmpegProcessDecoder.ReadFramesAsync`) -> `CameraStreamer.FrameReady`
-> `FramePipeline` (langsung bila Filter OFF dan zoom 1,0x; selain itu slot tunggal + 1 worker) -> `PreviewSurface` -> `WriteableBitmap` (UI thread).

Temuan dan perbaikan: lihat laporan; metrik diagnostik: `StreamMetrics` (agregat, tanpa log per frame; laporan Debug tiap ~5 dtk dan ringkasan saat sesi ditutup).

## Batas yang tidak bisa diatasi dengan kode ini
H.264 tidak bisa dibuang per-frame tanpa decode. Bila decoder tidak mengejar data yang masuk, data menumpuk di pipe/soket (bukan di antrean aplikasi).
Indikatornya `DecoderWriteAvgMs` dan `BacklogSuspected`. Latency kamera-ke-preview TIDAK diukur oleh metrik ini (hanya waktu pemrosesan di PC).

## Connect/Disconnect
- Wi-Fi: `adb disconnect ip:port` untuk endpoint itu saja. Tidak pernah `kill-server`, tidak pernah disconnect tanpa argumen, pairing tidak disentuh.
- USB: adb tidak punya perintah memutus kabel secara logis. Perangkat "dilepas" dari IDCam (`IDeviceMonitor.Detach`) tanpa perintah adb; dilepas sampai Connect ditekan atau kabel dicabut lalu dicolok lagi.
- Tombol menampilkan Disconnect hanya bila adb melaporkan transport berstatus `device`.
