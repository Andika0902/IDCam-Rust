//! COM DLL exports. Each camera DLL has its own linked copy of this state.
use std::{
    ffi::c_void,
    ptr,
    sync::atomic::{AtomicPtr, AtomicU32, Ordering},
};
use windows_sys::core::GUID;

type Create = unsafe extern "system" fn(*mut c_void, *const GUID, *mut *mut c_void) -> i32;
static MODULE: AtomicPtr<c_void> = AtomicPtr::new(ptr::null_mut());
static CALLBACK: AtomicPtr<c_void> = AtomicPtr::new(ptr::null_mut());
static BACKEND: AtomicU32 = AtomicU32::new(0);
const INVALID: i32 = 0x80070057u32 as i32;
const FAIL: i32 = 0x80004005u32 as i32;

/// Called by the loader bridge during DLL_PROCESS_ATTACH. No allocation occurs.
/// # Safety
/// `module` and `create` must belong to this loaded DLL.
#[no_mangle]
pub unsafe extern "system" fn idcam_dll_initialize(
    module: *mut c_void,
    backend: u32,
    create: Create,
) {
    MODULE.store(module, Ordering::Release);
    BACKEND.store(backend, Ordering::Release);
    CALLBACK.store(create as *mut c_void, Ordering::Release);
}

/// # Safety
/// Arguments follow the COM DllGetClassObject contract.
#[no_mangle]
pub unsafe extern "system" fn DllGetClassObject(
    clsid: *const GUID,
    iid: *const GUID,
    out: *mut *mut c_void,
) -> i32 {
    let callback = CALLBACK.load(Ordering::Acquire);
    if callback.is_null() {
        if !out.is_null() {
            *out = ptr::null_mut();
        }
        return FAIL;
    }
    let create: Create = std::mem::transmute(callback);
    crate::factory::idcam_com_get(
        clsid,
        iid,
        out,
        BACKEND.load(Ordering::Acquire) as i32,
        create,
    )
}

#[no_mangle]
pub extern "system" fn DllCanUnloadNow() -> i32 {
    crate::factory::idcam_com_can_unload()
}

fn registration(install: bool, machine: bool) -> i32 {
    let module = MODULE.load(Ordering::Acquire);
    if BACKEND.load(Ordering::Acquire) == 1 {
        unsafe { crate::registration::idcam_mf_registration(module, i32::from(install)) }
    } else {
        unsafe {
            crate::registration::idcam_ds_registration(
                module,
                i32::from(install),
                i32::from(machine),
            )
        }
    }
}

#[no_mangle]
pub extern "system" fn DllRegisterServer() -> i32 {
    registration(true, false)
}
#[no_mangle]
pub extern "system" fn DllUnregisterServer() -> i32 {
    registration(false, false)
}

/// # Safety
/// `command` must be null or a null-terminated UTF-16 string.
#[no_mangle]
pub unsafe extern "system" fn DllInstall(install: i32, command: *const u16) -> i32 {
    if BACKEND.load(Ordering::Acquire) != 0 {
        return INVALID;
    }
    let mut value = String::new();
    if !command.is_null() {
        for i in 0..32 {
            let c = *command.add(i);
            if c == 0 {
                break;
            }
            if c > 127 || i == 31 {
                return INVALID;
            }
            value.push(char::from(c as u8).to_ascii_lowercase());
        }
    }
    let machine = match value.as_str() {
        "" | "user" => false,
        "machine" => true,
        _ => return INVALID,
    };
    registration(install != 0, machine)
}
