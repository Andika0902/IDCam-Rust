//! DirectShow pin and media-type enumerators. The pin keeps its filter alive.
use std::{
    ffi::c_void,
    ptr,
    sync::{
        atomic::{AtomicU32, Ordering},
        Mutex,
    },
};
use windows::core::{IUnknown, Interface, GUID};
use windows::Win32::Media::DirectShow::{IEnumMediaTypes, IEnumPins};

const POINTER: i32 = 0x80004003u32 as i32;
const INVALID: i32 = 0x80070057u32 as i32;
const NO_INTERFACE: i32 = 0x80004002u32 as i32;
const OUT_OF_MEMORY: i32 = 0x8007000eu32 as i32;
type MakeType = unsafe extern "system" fn(i32) -> *mut c_void;
type FreeType = unsafe extern "system" fn(*mut c_void);

#[repr(C)]
struct Vtable {
    query: unsafe extern "system" fn(*mut Enumerator, *const GUID, *mut *mut c_void) -> i32,
    add_ref: unsafe extern "system" fn(*mut Enumerator) -> u32,
    release: unsafe extern "system" fn(*mut Enumerator) -> u32,
    next: unsafe extern "system" fn(*mut Enumerator, u32, *mut *mut c_void, *mut u32) -> i32,
    skip: unsafe extern "system" fn(*mut Enumerator, u32) -> i32,
    reset: unsafe extern "system" fn(*mut Enumerator) -> i32,
    clone: unsafe extern "system" fn(*mut Enumerator, *mut *mut c_void) -> i32,
}
#[repr(C)]
struct Enumerator {
    vtable: &'static Vtable,
    refs: AtomicU32,
    pin: IUnknown,
    order: Vec<i32>,
    position: Mutex<usize>,
    make: Option<MakeType>,
    free: Option<FreeType>,
}
static VTABLE: Vtable = Vtable {
    query,
    add_ref,
    release,
    next,
    skip,
    reset,
    clone: clone_enum,
};

fn create(
    pin: IUnknown,
    order: Vec<i32>,
    position: usize,
    make: Option<MakeType>,
    free: Option<FreeType>,
) -> *mut c_void {
    crate::factory::idcam_object_add();
    Box::into_raw(Box::new(Enumerator {
        vtable: &VTABLE,
        refs: AtomicU32::new(1),
        pin,
        order,
        position: Mutex::new(position),
        make,
        free,
    }))
    .cast()
}

unsafe extern "system" fn query(
    this: *mut Enumerator,
    iid: *const GUID,
    out: *mut *mut c_void,
) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    *out = ptr::null_mut();
    let Some(iid) = iid.as_ref() else {
        return POINTER;
    };
    let wanted = if (*this).make.is_some() {
        IEnumMediaTypes::IID
    } else {
        IEnumPins::IID
    };
    if *iid != IUnknown::IID && *iid != wanted {
        return NO_INTERFACE;
    }
    *out = this.cast();
    add_ref(this);
    0
}
unsafe extern "system" fn add_ref(this: *mut Enumerator) -> u32 {
    (*this).refs.fetch_add(1, Ordering::Relaxed) + 1
}
unsafe extern "system" fn release(this: *mut Enumerator) -> u32 {
    let n = (*this).refs.fetch_sub(1, Ordering::AcqRel) - 1;
    if n == 0 {
        drop(Box::from_raw(this));
        crate::factory::idcam_object_release();
    }
    n
}
unsafe extern "system" fn next(
    this: *mut Enumerator,
    count: u32,
    out: *mut *mut c_void,
    fetched: *mut u32,
) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    if count > 1 && fetched.is_null() {
        return INVALID;
    }
    if !fetched.is_null() {
        *fetched = 0;
    }
    let e = &*this;
    let mut position = e.position.lock().unwrap_or_else(|p| p.into_inner());
    let start = *position;
    let n = (count as usize).min(e.order.len().saturating_sub(start));
    for i in 0..n {
        let value = match e.make {
            Some(make) => make(e.order[start + i]),
            None => e.pin.clone().into_raw(),
        };
        if value.is_null() {
            for j in 0..i {
                if let Some(free) = e.free {
                    free(*out.add(j));
                }
            }
            return OUT_OF_MEMORY;
        }
        *out.add(i) = value;
    }
    *position += n;
    if !fetched.is_null() {
        *fetched = n as u32;
    }
    if n == count as usize {
        0
    } else {
        1
    }
}
unsafe extern "system" fn skip(this: *mut Enumerator, count: u32) -> i32 {
    let e = &*this;
    let mut position = e.position.lock().unwrap_or_else(|p| p.into_inner());
    *position = position.saturating_add(count as usize);
    if *position <= e.order.len() {
        0
    } else {
        1
    }
}
unsafe extern "system" fn reset(this: *mut Enumerator) -> i32 {
    *(*this).position.lock().unwrap_or_else(|p| p.into_inner()) = 0;
    0
}
unsafe extern "system" fn clone_enum(this: *mut Enumerator, out: *mut *mut c_void) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    let e = &*this;
    let position = *e.position.lock().unwrap_or_else(|p| p.into_inner());
    *out = create(e.pin.clone(), e.order.clone(), position, e.make, e.free);
    0
}

/// Create an enumerator. `pin` is a borrowed IPin; callbacks allocate/free
/// AM_MEDIA_TYPEs using the caller's COM task allocator. A null make callback
/// selects the single-pin enumerator.
/// # Safety
/// All pointers and callbacks must remain valid as specified by the COM ABI.
#[no_mangle]
pub unsafe extern "system" fn idcam_ds_enum_create(
    pin: *mut c_void,
    order: *const i32,
    count: usize,
    make: Option<MakeType>,
    free: Option<FreeType>,
    out: *mut *mut c_void,
) -> i32 {
    if out.is_null() {
        return POINTER;
    }
    *out = ptr::null_mut();
    let Some(pin) = IUnknown::from_raw_borrowed(&pin) else {
        return POINTER;
    };
    if count > 1024 || (make.is_some() && (order.is_null() || free.is_none())) {
        return INVALID;
    }
    let order = if make.is_some() {
        std::slice::from_raw_parts(order, count).to_vec()
    } else {
        vec![0]
    };
    *out = create(pin.clone(), order, 0, make, free);
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows::Win32::Media::MediaFoundation::MFCreateAttributes;

    unsafe extern "system" fn make(index: i32) -> *mut c_void {
        Box::into_raw(Box::new(index)).cast()
    }
    unsafe extern "system" fn free(value: *mut c_void) {
        drop(Box::from_raw(value.cast::<i32>()));
    }

    #[test]
    fn enumerators_preserve_order_and_clone_position() {
        unsafe {
            let mut attrs = None;
            MFCreateAttributes(&mut attrs, 1).unwrap();
            let anchor = attrs.unwrap();
            let order = [7, 3, 9];
            let mut raw = ptr::null_mut();
            assert_eq!(
                idcam_ds_enum_create(
                    anchor.as_raw(),
                    order.as_ptr(),
                    3,
                    Some(make),
                    Some(free),
                    &mut raw
                ),
                0
            );
            let e = raw.cast::<Enumerator>();
            let mut values = [ptr::null_mut(); 2];
            let mut fetched = 0;
            assert_eq!(next(e, 2, values.as_mut_ptr(), &mut fetched), 0);
            assert_eq!(fetched, 2);
            assert_eq!(*values[0].cast::<i32>(), 7);
            assert_eq!(*values[1].cast::<i32>(), 3);
            free(values[0]);
            free(values[1]);
            let mut copy = ptr::null_mut();
            assert_eq!(clone_enum(e, &mut copy), 0);
            assert_eq!(next(copy.cast(), 2, values.as_mut_ptr(), &mut fetched), 1);
            assert_eq!(fetched, 1);
            assert_eq!(*values[0].cast::<i32>(), 9);
            free(values[0]);
            assert_eq!(reset(e), 0);
            assert_eq!(skip(e, 4), 1);
            release(copy.cast());
            release(e);
        }
    }
}
