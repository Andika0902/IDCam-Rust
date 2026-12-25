// Filter sumber DirectShow "IDCam Virtual Camera": satu pin keluaran (capture) yang mengirim frame dari memori bersama IDCam.
#pragma once

#include <windows.h>
#include <unknwn.h>

namespace idcam {

/// Membuat satu instans filter dan mengembalikan antarmuka <paramref name="riid"/>-nya (refcount awal sudah dilepas oleh pemanggil bila perlu).
HRESULT CreateVirtualCameraFilter(REFIID riid, void** ppv);

}  // namespace idcam
