// Windows loader bridge for the remaining native camera objects.
#include <windows.h>
#include <cstdint>
#ifdef IDCAM_MF_BACKEND
#include <mfidl.h>
#include "mf_ids.h"
#else
#include "vcam_filter.h"
#include "vcam_ids.h"
#endif

using CreateCallback = HRESULT (WINAPI *)(IUnknown*, REFIID, void**);
extern "C" void WINAPI idcam_dll_initialize(HMODULE, unsigned, CreateCallback);
extern "C" intptr_t WINAPI idcam_object_count();
extern "C" void WINAPI idcam_object_add();
extern "C" void WINAPI idcam_object_release();

namespace {
HRESULT WINAPI CreateCamera(IUnknown*, REFIID iid, void** out)
{
#ifdef IDCAM_MF_BACKEND
    if (IsEqualIID(iid, IID_IMFActivate)) return idcam::mf::CreateActivate(iid, out);
    return idcam::mf::CreateMediaSource(iid, out);
#else
    return idcam::CreateVirtualCameraFilter(iid, out);
#endif
}
}

#ifdef IDCAM_MF_BACKEND
namespace idcam::mf {
#else
namespace idcam {
#endif
long ObjectCount() { return static_cast<long>(idcam_object_count()); }
void AddObject() { idcam_object_add(); }
void ReleaseObject() { idcam_object_release(); }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
#ifdef IDCAM_MF_BACKEND
        idcam_dll_initialize(module, 1, CreateCamera);
#else
        idcam_dll_initialize(module, 0, CreateCamera);
#endif
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
