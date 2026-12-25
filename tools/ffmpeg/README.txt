IDCam memakai ffmpeg.exe hanya sebagai decoder H.264 (stdin -> gambar BGRA di stdout).

Untuk pengembangan: letakkan ffmpeg.exe di folder ini (tools\ffmpeg\ffmpeg.exe) atau pastikan ffmpeg ada di PATH.

Untuk installer (IDCam-Setup.exe): scripts\fetch-dependencies.ps1 mengunduh build FFmpeg LGPL (bukan GPL) yang dipin
SHA-256-nya di installer\dependencies.json, lalu build-installer.ps1 menyertakannya beserta teks lisensi LGPL-3.0 dan tautan
sumbernya (installer\licenses\THIRD-PARTY-NOTICES.txt). Binary FFmpeg tidak disimpan di repositori ini.
