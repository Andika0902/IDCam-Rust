// Identitas dan titik pembuatan objek untuk backend Media Foundation (idcam_mfcam.dll).
// CLSID ini BERBEDA dari CLSID filter DirectShow (vcam_ids.h) dan tidak boleh diubah setelah dirilis: registrasi kamera virtual menyimpannya.
#pragma once

#include <windows.h>

namespace idcam::mf {

// {5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}
constexpr GUID kClsidMediaSource = {0x5b7e3c21, 0x8a4d, 0x4f6e, {0x9b, 0x1a, 0x2d, 0x6c, 0x0e, 0x4f, 0x7a, 0x53}};
constexpr const wchar_t* kClsidString = L"{5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}";

// Hitungan objek hidup, untuk DllCanUnloadNow (dan untuk tes kebocoran di selftest).
long ObjectCount();
void AddObject();
void ReleaseObject();

/// Membuat sumber media (IMFMediaSourceEx dan antarmuka lain) dan mengembalikan <paramref name="riid"/>.
HRESULT CreateMediaSource(REFIID riid, void** ppv);

/// Membuat objek IMFActivate yang menghasilkan sumber media di atas. Frame Server dapat meminta salah satu dari keduanya.
HRESULT CreateActivate(REFIID riid, void** ppv);

}  // namespace idcam::mf
