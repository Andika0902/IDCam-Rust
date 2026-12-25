// Identitas filter kamera virtual. CLSID ini tidak boleh dipakai kamera lain; jangan diubah setelah dirilis (aplikasi menyimpan perangkat berdasarkan nama dan CLSID).
#pragma once

#include <windows.h>

namespace idcam {

// {9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}
constexpr GUID kClsidVirtualCamera = {0x9d2c1f4a, 0x6b7e, 0x4e83, {0xa1, 0x5c, 0x3b, 0x8f, 0x5d, 0x0a, 0x7e, 0x21}};
constexpr const wchar_t* kClsidString = L"{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}";
constexpr const wchar_t* kFriendlyName = L"IDCam Virtual Camera";

// Kategori "Video Capture Sources" tempat OBS, Discord, dan peramban mencari kamera DirectShow.
// {860BB310-5D01-11D0-BD3B-00A0C911CE86}
constexpr const wchar_t* kVideoInputCategoryString = L"{860BB310-5D01-11D0-BD3B-00A0C911CE86}";

// Hitungan objek hidup, untuk DllCanUnloadNow.
long ObjectCount();
void AddObject();
void ReleaseObject();

}  // namespace idcam
