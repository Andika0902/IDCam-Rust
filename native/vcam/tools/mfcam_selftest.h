// Selftest in-proc untuk idcam_mfcam.dll: memuat DLL, membuat sumber media langsung (tanpa Frame Server), dan memeriksa kontrak Media Foundation.
#pragma once

/// Mengembalikan 0 bila semua pemeriksaan lulus, selain itu jumlah pemeriksaan yang gagal. <paramref name="dllPath"/> = jalur idcam_mfcam.dll.
int RunMfSelfTest(const wchar_t* dllPath);
