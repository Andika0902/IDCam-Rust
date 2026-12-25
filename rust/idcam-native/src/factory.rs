//! Static COM class factory shared by the two camera DLLs.
use std::{
    ffi::c_void,
    ptr,
    sync::{
        atomic::{AtomicIsize, Ordering},
        OnceLock,
    },
};
use windows_sys::core::GUID;

type Create = unsafe extern "system" fn(*mut c_void, *const GUID, *mut *mut c_void) -> i32;
const OK: i32 = 0;
const NO_INTERFACE: i32 = 0x80004002u32 as i32;
const POINTER: i32 = 0x80004003u32 as i32;
const NO_AGGREGATION: i32 = 0x80040110u32 as i32;
static CREATE: OnceLock<Create> = OnceLock::new();
static LOCKS: AtomicIsize = AtomicIsize::new(0);
static OBJECTS: AtomicIsize = AtomicIsize::new(0);

const DIRECTSHOW: GUID = GUID {
    data1: 0x9d2c1f4a,
    data2: 0x6b7e,
    data3: 0x4e83,
    data4: [0xa1, 0x5c, 0x3b, 0x8f, 0x5d, 0x0a, 0x7e, 0x21],
};
const MEDIA_FOUNDATION: GUID = GUID {
    data1: 0x5b7e3c21,
    data2: 0x8a4d,
    data3: 0x4f6e,
    data4: [0x9b, 0x1a, 0x2d, 0x6c, 0x0e, 0x4f, 0x7a, 0x53],
};

/// Dispatch a camera DLL's class request to its factory.
///
/// # Safety
/// COM pointers and the callback must be valid for the duration of the call.
#[no_mangle]
pub unsafe extern "system" fn idcam_com_get(
    clsid: *const GUID,
    iid: *const GUID,
    out: *mut *mut c_void,
    media_foundation: i32,
    callback: Create,
) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    *out = ptr::null_mut();
    let Some(clsid) = clsid.as_ref() else {
        return POINTER;
    };
    let expected = if media_foundation != 0 {
        &MEDIA_FOUNDATION
    } else {
        &DIRECTSHOW
    };
    if clsid.data1 != expected.data1
        || clsid.data2 != expected.data2
        || clsid.data3 != expected.data3
        || clsid.data4 != expected.data4
    {
        return 0x8004_0111u32 as i32; // CLASS_E_CLASSNOTAVAILABLE
    }
    idcam_factory_get(iid, out, callback)
}

#[no_mangle]
pub extern "system" fn idcam_object_count() -> isize {
    OBJECTS.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "system" fn idcam_object_add() {
    OBJECTS.fetch_add(1, Ordering::SeqCst);
}

#[no_mangle]
pub extern "system" fn idcam_object_release() {
    OBJECTS.fetch_sub(1, Ordering::SeqCst);
}

#[no_mangle]
pub extern "system" fn idcam_com_can_unload() -> i32 {
    if idcam_object_count() == 0 && idcam_factory_unlocked() != 0 {
        0
    } else {
        1
    }
}

#[repr(C)]
struct Vtable {
    query: unsafe extern "system" fn(*mut c_void, *const GUID, *mut *mut c_void) -> i32,
    add_ref: unsafe extern "system" fn(*mut c_void) -> u32,
    release: unsafe extern "system" fn(*mut c_void) -> u32,
    create:
        unsafe extern "system" fn(*mut c_void, *mut c_void, *const GUID, *mut *mut c_void) -> i32,
    lock: unsafe extern "system" fn(*mut c_void, i32) -> i32,
}
#[repr(C)]
struct Factory {
    vtable: &'static Vtable,
}
static FACTORY: Factory = Factory { vtable: &VTABLE };
static VTABLE: Vtable = Vtable {
    query,
    add_ref,
    release,
    create,
    lock,
};

unsafe extern "system" fn query(this: *mut c_void, iid: *const GUID, out: *mut *mut c_void) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    *out = ptr::null_mut();
    if iid.is_null() {
        return POINTER;
    }
    let id = &*iid;
    // IUnknown and IClassFactory differ only in the first DWORD.
    if id.data1 <= 1 && id.data2 == 0 && id.data3 == 0 && id.data4 == [0xc0, 0, 0, 0, 0, 0, 0, 0x46]
    {
        *out = this;
        OK
    } else {
        NO_INTERFACE
    }
}
unsafe extern "system" fn add_ref(_: *mut c_void) -> u32 {
    2
}
unsafe extern "system" fn release(_: *mut c_void) -> u32 {
    1
}
unsafe extern "system" fn create(
    _: *mut c_void,
    outer: *mut c_void,
    iid: *const GUID,
    out: *mut *mut c_void,
) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    *out = ptr::null_mut();
    if !outer.is_null() {
        return NO_AGGREGATION;
    }
    if iid.is_null() {
        return POINTER;
    }
    match CREATE.get() {
        Some(f) => f(outer, iid, out),
        None => NO_INTERFACE,
    }
}
unsafe extern "system" fn lock(_: *mut c_void, value: i32) -> i32 {
    if value != 0 {
        LOCKS.fetch_add(1, Ordering::SeqCst);
    } else {
        LOCKS.fetch_sub(1, Ordering::SeqCst);
    }
    OK
}

/// Obtain the static class factory. Each DLL supplies its own creation callback.
///
/// # Safety
/// The pointers must be valid COM arguments and the callback must remain loaded.
#[no_mangle]
pub unsafe extern "system" fn idcam_factory_get(
    iid: *const GUID,
    out: *mut *mut c_void,
    callback: Create,
) -> i32 {
    let _ = CREATE.set(callback);
    query((&FACTORY as *const Factory).cast_mut().cast(), iid, out)
}

#[no_mangle]
pub extern "system" fn idcam_factory_unlocked() -> i32 {
    i32::from(LOCKS.load(Ordering::SeqCst) == 0)
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "system" fn callback(_: *mut c_void, _: *const GUID, _: *mut *mut c_void) -> i32 {
        42
    }

    #[test]
    fn class_dispatch_rejects_other_backend_and_tracks_objects() {
        let mut out = ptr::null_mut();
        unsafe {
            assert_eq!(
                idcam_com_get(&DIRECTSHOW, &DIRECTSHOW, &mut out, 1, callback),
                0x8004_0111u32 as i32
            );
            assert!(out.is_null());
            assert_eq!(
                idcam_com_get(ptr::null(), &DIRECTSHOW, &mut out, 0, callback),
                POINTER
            );
        }
        let initial = idcam_object_count();
        idcam_object_add();
        assert_eq!(idcam_object_count(), initial + 1);
        assert_eq!(idcam_com_can_unload(), 1);
        idcam_object_release();
        assert_eq!(idcam_object_count(), initial);
    }

    #[test]
    fn factory_interfaces_and_locks() {
        let iid = GUID {
            data1: 1,
            data2: 0,
            data3: 0,
            data4: [0xc0, 0, 0, 0, 0, 0, 0, 0x46],
        };
        let invalid = GUID { data1: 2, ..iid };
        let mut out = ptr::null_mut();
        unsafe {
            assert_eq!(idcam_factory_get(&iid, &mut out, callback), OK);
            assert!(!out.is_null());
            assert_eq!(create(out, ptr::null_mut(), &iid, &mut ptr::null_mut()), 42);
            assert_eq!(create(out, out, &iid, &mut ptr::null_mut()), NO_AGGREGATION);
            assert_eq!(lock(out, 1), OK);
            assert_eq!(idcam_factory_unlocked(), 0);
            assert_eq!(lock(out, 0), OK);
            assert_eq!(idcam_factory_unlocked(), 1);
            assert_eq!(query(out, &invalid, &mut out), NO_INTERFACE);
            assert!(out.is_null());
        }
    }
}
