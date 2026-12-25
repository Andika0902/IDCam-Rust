//! Media Foundation COM registration. The frame server requires machine-wide registration.
use std::ffi::c_void;
use windows_sys::Win32::System::LibraryLoader::GetModuleFileNameW;
use windows_sys::Win32::System::Registry::{
    RegCloseKey, RegCreateKeyExW, RegDeleteTreeW, RegOpenKeyExW, RegQueryValueExW, RegSetValueExW,
    HKEY, HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE, KEY_READ, KEY_WRITE, REG_SZ,
};

const CLASS: &str = r"Software\Classes\CLSID\{5B7E3C21-8A4D-4F6E-9B1A-2D6C0E4F7A53}";
const NAME: &str = "IDCam Camera (Media Foundation)";
const E_FAIL: i32 = 0x8000_4005u32 as i32;

fn wide(value: &str) -> Vec<u16> {
    value.encode_utf16().chain(Some(0)).collect()
}

fn hr(code: u32) -> i32 {
    if code == 0 {
        0
    } else {
        (0x8007_0000 | (code & 0xffff)) as i32
    }
}

struct Key(HKEY);
impl Drop for Key {
    fn drop(&mut self) {
        unsafe {
            RegCloseKey(self.0);
        }
    }
}

fn write(root: HKEY, path: &str, name: Option<&str>, value: &[u16]) -> Result<(), i32> {
    let path = wide(path);
    let name = name.map(wide);
    let mut key = std::ptr::null_mut();
    let result = unsafe {
        RegCreateKeyExW(
            root,
            path.as_ptr(),
            0,
            std::ptr::null(),
            0,
            KEY_WRITE,
            std::ptr::null(),
            &mut key,
            std::ptr::null_mut(),
        )
    };
    if result != 0 {
        return Err(hr(result));
    }
    let key = Key(key);
    let result = unsafe {
        RegSetValueExW(
            key.0,
            name.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            0,
            REG_SZ,
            value.as_ptr().cast(),
            (value.len() * 2) as u32,
        )
    };
    if result == 0 {
        Ok(())
    } else {
        Err(hr(result))
    }
}

fn verify(root: HKEY, path: &str, name: Option<&str>, expected: &[u16]) -> Result<(), i32> {
    let path = wide(path);
    let name = name.map(wide);
    let mut key = std::ptr::null_mut();
    let result = unsafe { RegOpenKeyExW(root, path.as_ptr(), 0, KEY_READ, &mut key) };
    if result != 0 {
        return Err(hr(result));
    }
    let key = Key(key);
    let mut data = vec![0u16; expected.len() + 1];
    let mut bytes = (data.len() * 2) as u32;
    let mut kind = 0;
    let result = unsafe {
        RegQueryValueExW(
            key.0,
            name.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
            std::ptr::null(),
            &mut kind,
            data.as_mut_ptr().cast(),
            &mut bytes,
        )
    };
    if result != 0 {
        return Err(hr(result));
    }
    // Windows paths are case insensitive.
    if kind != REG_SZ
        || String::from_utf16_lossy(&data)
            .trim_end_matches('\0')
            .to_lowercase()
            != String::from_utf16_lossy(expected)
                .trim_end_matches('\0')
                .to_lowercase()
    {
        return Err(E_FAIL);
    }
    Ok(())
}

fn remove() -> i32 {
    let path = wide(CLASS);
    let result = unsafe { RegDeleteTreeW(HKEY_LOCAL_MACHINE, path.as_ptr()) };
    if result == 2 || result == 3 {
        0
    } else {
        hr(result)
    }
}

/// # Safety
/// `module` must be the loaded Media Foundation DLL module handle.
#[no_mangle]
pub unsafe extern "system" fn idcam_mf_registration(module: *mut c_void, install: i32) -> i32 {
    if install == 0 {
        return remove();
    }
    if module.is_null() {
        return E_FAIL;
    }
    let mut path = [0u16; 260];
    let len = GetModuleFileNameW(module, path.as_mut_ptr(), path.len() as u32) as usize;
    if len == 0 || len >= path.len() {
        return E_FAIL;
    }
    let inproc = format!(r"{CLASS}\InprocServer32");
    let result = (|| {
        write(HKEY_LOCAL_MACHINE, CLASS, None, &wide(NAME))?;
        write(HKEY_LOCAL_MACHINE, &inproc, None, &path[..=len])?;
        write(
            HKEY_LOCAL_MACHINE,
            &inproc,
            Some("ThreadingModel"),
            &wide("Both"),
        )?;
        verify(HKEY_LOCAL_MACHINE, &inproc, None, &path[..=len])?;
        verify(
            HKEY_LOCAL_MACHINE,
            &inproc,
            Some("ThreadingModel"),
            &wide("Both"),
        )
    })();
    match result {
        Ok(()) => 0,
        Err(error) => {
            remove();
            error
        }
    }
}

const DS_CLASS_ID: &str = "{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}";
const DS_CLASS: &str = r"Software\Classes\CLSID\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}";
const DS_INSTANCE: &str = r"Software\Classes\CLSID\{860BB310-5D01-11D0-BD3B-00A0C911CE86}\Instance\{9D2C1F4A-6B7E-4E83-A15C-3B8F5D0A7E21}";
const DS_NAME: &str = "IDCam Virtual Camera";

fn remove_directshow(root: HKEY) -> i32 {
    let keys = [
        DS_INSTANCE.to_owned(),
        format!(
            r"Software\Classes\CLSID\{{083863F1-70DE-11D0-BD40-00A0C911CE86}}\Instance\{DS_CLASS_ID}"
        ),
        format!(r"Software\Classes\Filter\{DS_CLASS_ID}"),
        DS_CLASS.to_owned(),
    ];
    let mut first = 0;
    for key in keys {
        let result = unsafe { RegDeleteTreeW(root, wide(&key).as_ptr()) };
        if result != 0 && result != 2 && result != 3 && first == 0 {
            first = hr(result);
        }
    }
    first
}

// Filter Mapper metadata is optional. Device registration remains usable if
// the mapper is unavailable, matching the existing DirectShow behavior.
fn register_filter_data() -> i32 {
    use windows::core::{GUID, PCWSTR, PWSTR};
    use windows::Win32::Foundation::BOOL;
    use windows::Win32::Media::DirectShow::{
        IFilterMapper2, REGFILTER2, REGFILTER2_0, REGFILTER2_0_0, REGFILTERPINS, REGPINTYPES,
    };
    use windows::Win32::System::Com::{
        CoCreateInstance, CoInitializeEx, CoUninitialize, CLSCTX_INPROC_SERVER,
        COINIT_APARTMENTTHREADED,
    };
    const MAPPER: GUID = GUID::from_u128(0x9fc372b6_9bf9_11d1_bedc_00a0c911ce86);
    const CATEGORY: GUID = GUID::from_u128(0x860bb310_5d01_11d0_bd3b_00a0c911ce86);
    const CLASS_ID: GUID = GUID::from_u128(0x9d2c1f4a_6b7e_4e83_a15c_3b8f5d0a7e21);
    const VIDEO: GUID = GUID::from_u128(0x73646976_0000_0010_8000_00aa00389b71);
    let null = GUID::zeroed();
    unsafe {
        let initialized = CoInitializeEx(None, COINIT_APARTMENTTHREADED).is_ok();
        let result = (|| -> windows::core::Result<()> {
            let mapper: IFilterMapper2 = CoCreateInstance(&MAPPER, None, CLSCTX_INPROC_SERVER)?;
            let mut capture = wide("Capture");
            let types = REGPINTYPES {
                clsMajorType: &VIDEO,
                clsMinorType: &null,
            };
            let pin = REGFILTERPINS {
                strName: PWSTR(capture.as_mut_ptr()),
                bRendered: BOOL(0),
                bOutput: BOOL(1),
                bZero: BOOL(0),
                bMany: BOOL(0),
                clsConnectsToFilter: std::ptr::null(),
                strConnectsToPin: PCWSTR::null(),
                nMediaTypes: 1,
                lpMediaType: &types,
            };
            let filter = REGFILTER2 {
                dwVersion: 1,
                dwMerit: 0x200000,
                Anonymous: REGFILTER2_0 {
                    Anonymous1: REGFILTER2_0_0 {
                        cPins: 1,
                        rgPins: &pin,
                    },
                },
            };
            let name = wide(DS_NAME);
            mapper.RegisterFilter(
                &CLASS_ID,
                PCWSTR(name.as_ptr()),
                None,
                &CATEGORY,
                PCWSTR::null(),
                &filter,
            )
        })();
        if initialized {
            CoUninitialize();
        }
        result.map_or_else(|e| e.code().0, |_| 0)
    }
}

/// Register the DirectShow class and capture-device instance in the selected hive.
/// The caller may additionally register optional filter metadata for machine installs.
///
/// # Safety
/// `module` must be the loaded DirectShow DLL module. `machine` selects HKLM.
#[no_mangle]
pub unsafe extern "system" fn idcam_ds_registration(
    module: *mut c_void,
    install: i32,
    machine: i32,
) -> i32 {
    let root = if machine != 0 {
        HKEY_LOCAL_MACHINE
    } else {
        HKEY_CURRENT_USER
    };
    if install == 0 {
        return remove_directshow(root);
    }
    if module.is_null() {
        return E_FAIL;
    }
    let mut path = [0u16; 260];
    let len = GetModuleFileNameW(module, path.as_mut_ptr(), path.len() as u32) as usize;
    if len == 0 || len >= path.len() {
        return E_FAIL;
    }
    let inproc = format!(r"{DS_CLASS}\InprocServer32");
    let result = (|| {
        write(root, DS_CLASS, None, &wide(DS_NAME))?;
        write(root, &inproc, None, &path[..=len])?;
        write(root, &inproc, Some("ThreadingModel"), &wide("Both"))?;
        write(root, DS_INSTANCE, Some("CLSID"), &wide(DS_CLASS_ID))?;
        write(root, DS_INSTANCE, Some("FriendlyName"), &wide(DS_NAME))?;
        verify(root, &inproc, None, &path[..=len])?;
        verify(root, DS_INSTANCE, Some("CLSID"), &wide(DS_CLASS_ID))?;
        verify(root, DS_INSTANCE, Some("FriendlyName"), &wide(DS_NAME))
    })();
    match result {
        Ok(()) => {
            if machine != 0 {
                let _ = register_filter_data();
            }
            0
        }
        Err(error) => {
            remove_directshow(root);
            error
        }
    }
}
