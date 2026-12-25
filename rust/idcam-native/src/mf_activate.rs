//! Media Foundation activation object. The source is created on demand.
use std::{ffi::c_void, sync::Mutex};
use windows::{
    core::{implement, IUnknown, Interface, GUID, PCWSTR, PROPVARIANT, PWSTR},
    Win32::{Foundation::BOOL, Media::MediaFoundation::*},
};

type CreateSource = unsafe extern "system" fn(*const GUID, *mut *mut c_void) -> i32;

#[implement(IMFActivate)]
struct Activate {
    attributes: IMFAttributes,
    source: Mutex<Option<IUnknown>>,
    create: CreateSource,
}

impl Drop for Activate {
    fn drop(&mut self) {
        crate::factory::idcam_object_release();
    }
}

// Forward the IMFAttributes contract to the independent MF attribute store.
// The raw vtable calls preserve optional output pointers supplied by COM clients.
macro_rules! forward {
    ($name:ident ($($arg:ident: $ty:ty),*) -> $ret:ty) => {
        fn $name(&self, $($arg: $ty),*) -> windows::core::Result<$ret> {
            unsafe {
                let mut out = std::mem::MaybeUninit::<$ret>::zeroed();
                (self.attributes.vtable().$name)(self.attributes.as_raw(), $($arg,)* out.as_mut_ptr().cast()).ok()?;
                Ok(out.assume_init())
            }
        }
    };
    ($name:ident ($($arg:ident: $ty:ty),*)) => {
        fn $name(&self, $($arg: $ty),*) -> windows::core::Result<()> {
            unsafe { (self.attributes.vtable().$name)(self.attributes.as_raw(), $($arg),*).ok() }
        }
    };
}

impl IMFAttributes_Impl for Activate_Impl {
    fn GetItem(&self, k: *const GUID, v: *mut PROPVARIANT) -> windows::core::Result<()> {
        unsafe { (self.attributes.vtable().GetItem)(self.attributes.as_raw(), k, v.cast()).ok() }
    }
    forward!(GetItemType(k: *const GUID) -> MF_ATTRIBUTE_TYPE);
    fn CompareItem(&self, k: *const GUID, v: *const PROPVARIANT) -> windows::core::Result<BOOL> {
        unsafe {
            let mut out = BOOL(0);
            (self.attributes.vtable().CompareItem)(self.attributes.as_raw(), k, v.cast(), &mut out)
                .ok()?;
            Ok(out)
        }
    }
    fn Compare(
        &self,
        other: Option<&IMFAttributes>,
        kind: MF_ATTRIBUTES_MATCH_TYPE,
    ) -> windows::core::Result<BOOL> {
        unsafe { self.attributes.Compare(other, kind) }
    }
    forward!(GetUINT32(k: *const GUID) -> u32);
    forward!(GetUINT64(k: *const GUID) -> u64);
    forward!(GetDouble(k: *const GUID) -> f64);
    forward!(GetGUID(k: *const GUID) -> GUID);
    forward!(GetStringLength(k: *const GUID) -> u32);
    forward!(GetString(k: *const GUID, s: PWSTR, n: u32, len: *mut u32));
    forward!(GetAllocatedString(k: *const GUID, s: *mut PWSTR, len: *mut u32));
    forward!(GetBlobSize(k: *const GUID) -> u32);
    forward!(GetBlob(k: *const GUID, b: *mut u8, n: u32, len: *mut u32));
    forward!(GetAllocatedBlob(k: *const GUID, b: *mut *mut u8, len: *mut u32));
    forward!(GetUnknown(k: *const GUID, iid: *const GUID, out: *mut *mut c_void));
    fn SetItem(&self, k: *const GUID, v: *const PROPVARIANT) -> windows::core::Result<()> {
        unsafe { (self.attributes.vtable().SetItem)(self.attributes.as_raw(), k, v.cast()).ok() }
    }
    forward!(DeleteItem(k: *const GUID));
    forward!(DeleteAllItems());
    forward!(SetUINT32(k: *const GUID, v: u32));
    forward!(SetUINT64(k: *const GUID, v: u64));
    forward!(SetDouble(k: *const GUID, v: f64));
    forward!(SetGUID(k: *const GUID, v: *const GUID));
    fn SetString(&self, k: *const GUID, v: &PCWSTR) -> windows::core::Result<()> {
        unsafe { self.attributes.SetString(k, *v) }
    }
    forward!(SetBlob(k: *const GUID, b: *const u8, n: u32));
    fn SetUnknown(&self, k: *const GUID, v: Option<&IUnknown>) -> windows::core::Result<()> {
        unsafe { self.attributes.SetUnknown(k, v) }
    }
    forward!(LockStore());
    forward!(UnlockStore());
    forward!(GetCount() -> u32);
    fn GetItemByIndex(
        &self,
        index: u32,
        k: *mut GUID,
        v: *mut PROPVARIANT,
    ) -> windows::core::Result<()> {
        unsafe {
            (self.attributes.vtable().GetItemByIndex)(self.attributes.as_raw(), index, k, v.cast())
                .ok()
        }
    }
    fn CopyAllItems(&self, dest: Option<&IMFAttributes>) -> windows::core::Result<()> {
        unsafe { self.attributes.CopyAllItems(dest) }
    }
}

impl IMFActivate_Impl for Activate_Impl {
    fn ActivateObject(&self, iid: *const GUID, out: *mut *mut c_void) -> windows::core::Result<()> {
        use windows::core::HRESULT;
        unsafe {
            if iid.is_null() || out.is_null() {
                return HRESULT(0x80004003u32 as i32).ok();
            }
            *out = std::ptr::null_mut();
            let mut source = self.source.lock().unwrap_or_else(|e| e.into_inner());
            if source.is_none() {
                let mut raw = std::ptr::null_mut();
                HRESULT((self.create)(&IUnknown::IID, &mut raw)).ok()?;
                let created = IUnknown::from_raw(raw);
                let media: IMFMediaSourceEx = created.cast()?;
                let attrs = media.GetSourceAttributes()?;
                self.attributes.CopyAllItems(&attrs)?;
                *source = Some(created);
            }
            let object = source.as_ref().unwrap();
            (object.vtable().QueryInterface)(object.as_raw(), iid, out).ok()
        }
    }
    fn ShutdownObject(&self) -> windows::core::Result<()> {
        // Preserve the behavior of the existing Frame Server implementation.
        windows::core::HRESULT(0x80004001u32 as i32).ok()
    }
    fn DetachObject(&self) -> windows::core::Result<()> {
        // Preserve the behavior of the existing Frame Server implementation.
        windows::core::HRESULT(0x80004001u32 as i32).ok()
    }
}

/// Create an owned IMFActivate, using the supplied source factory on activation.
/// # Safety
/// The callback and COM arguments must remain valid as required by COM.
#[no_mangle]
pub unsafe extern "system" fn idcam_mf_create_activate(
    create: CreateSource,
    iid: *const GUID,
    out: *mut *mut c_void,
) -> i32 {
    if iid.is_null() || out.is_null() {
        return 0x80004003u32 as i32;
    }
    *out = std::ptr::null_mut();
    let mut attrs = None;
    if let Err(e) = MFCreateAttributes(&mut attrs, 4) {
        return e.code().0;
    }
    let Some(attributes) = attrs else {
        return 0x80004005u32 as i32;
    };
    crate::factory::idcam_object_add();
    let obj: IMFActivate = Activate {
        attributes,
        source: Mutex::new(None),
        create,
    }
    .into();
    (obj.vtable().base__.base__.QueryInterface)(obj.as_raw(), iid, out).0
}
