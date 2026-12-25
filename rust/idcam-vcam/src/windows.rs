use crate::protocol::{ProtocolView, ACTIVE, HEARTBEAT, PID, TOTAL_SIZE};
use std::io;
use std::ptr::{null, null_mut};
use windows_sys::Win32::Foundation::{
    CloseHandle, GetLastError, LocalFree, HANDLE, WAIT_ABANDONED, WAIT_OBJECT_0,
};
use windows_sys::Win32::Security::Authorization::ConvertStringSecurityDescriptorToSecurityDescriptorW;
use windows_sys::Win32::Security::Authorization::SetSecurityInfo;
use windows_sys::Win32::Security::{GetSecurityDescriptorDacl, SECURITY_ATTRIBUTES};
use windows_sys::Win32::System::Memory::{
    CreateFileMappingW, MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, FILE_MAP_READ,
    FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, PAGE_READWRITE,
};
use windows_sys::Win32::System::SystemInformation::GetTickCount64;
use windows_sys::Win32::System::Threading::{
    CreateMutexW, GetExitCodeProcess, OpenProcess, ReleaseMutex, WaitForSingleObject,
    PROCESS_QUERY_LIMITED_INFORMATION,
};

const SHARED_MAPPING_SDDL: &str =
    "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)(A;;GR;;;LS)S:(ML;;NW;;;LW)";
const DACL_SECURITY_INFORMATION: u32 = 0x0000_0004;
const SE_KERNEL_OBJECT: i32 = 6;

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(Some(0)).collect()
}
fn tick() -> u32 {
    unsafe { GetTickCount64() as u32 }
}
fn win32_error(context: &str) -> io::Error {
    let error = io::Error::last_os_error();
    io::Error::new(error.kind(), format!("{context}: {error}"))
}

struct Handle(HANDLE);
impl Drop for Handle {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe {
                CloseHandle(self.0);
            }
        }
    }
}

struct ClaimLock(Handle);
impl ClaimLock {
    fn acquire() -> io::Result<Self> {
        let name = wide(r"Global\IDCam.VirtualCamera.Writer.v2");
        let handle = Handle(unsafe { CreateMutexW(null(), 0, name.as_ptr()) });
        if handle.0.is_null() {
            return Err(win32_error("create virtual-camera writer mutex"));
        }
        let result = unsafe { WaitForSingleObject(handle.0, 2000) };
        if result != WAIT_OBJECT_0 && result != WAIT_ABANDONED {
            return Err(io::Error::new(
                io::ErrorKind::TimedOut,
                "virtual camera writer is busy",
            ));
        }
        Ok(Self(handle))
    }
}
impl Drop for ClaimLock {
    fn drop(&mut self) {
        unsafe {
            ReleaseMutex(self.0 .0);
        }
    }
}

/// Holds the global mapping open as the LocalSystem broker without claiming
/// writer ownership. The v2 ABI and ACL are identical to the legacy service.
pub struct BrokerMapping {
    _mapping: Handle,
    address: MEMORY_MAPPED_VIEW_ADDRESS,
}

impl BrokerMapping {
    pub fn open() -> io::Result<Self> {
        let _claim = ClaimLock::acquire()?;
        let name = wide(r"Global\IDCam.VirtualCamera.Frames.v2");
        let descriptor_text = wide(SHARED_MAPPING_SDDL);
        let mut descriptor = null_mut();
        if unsafe {
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                descriptor_text.as_ptr(),
                1,
                &mut descriptor,
                null_mut(),
            )
        } == 0
        {
            return Err(win32_error("parse broker security descriptor"));
        }
        let attributes = SECURITY_ATTRIBUTES {
            nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32,
            lpSecurityDescriptor: descriptor,
            bInheritHandle: 0,
        };
        let size = TOTAL_SIZE as u64;
        let handle = unsafe {
            CreateFileMappingW(
                (-1isize) as HANDLE,
                &attributes,
                PAGE_READWRITE,
                (size >> 32) as u32,
                size as u32,
                name.as_ptr(),
            )
        };
        let created = !handle.is_null() && unsafe { GetLastError() } != 183;
        if handle.is_null() {
            unsafe { LocalFree(descriptor) };
            return Err(win32_error("create global shared-memory mapping"));
        }
        let mapping = Handle(handle);
        let mut dacl_present = 0;
        let mut dacl = null_mut();
        let mut dacl_defaulted = 0;
        let dacl_ok = unsafe {
            GetSecurityDescriptorDacl(
                descriptor,
                &mut dacl_present,
                &mut dacl,
                &mut dacl_defaulted,
            )
        } != 0;
        let security_error = if !dacl_ok || dacl_present == 0 || dacl.is_null() {
            Some(io::Error::other("broker DACL is not available"))
        } else {
            let result = unsafe {
                SetSecurityInfo(
                    mapping.0,
                    SE_KERNEL_OBJECT,
                    DACL_SECURITY_INFORMATION,
                    null_mut(),
                    null_mut(),
                    dacl,
                    null_mut(),
                )
            };
            (result != 0).then(|| io::Error::from_raw_os_error(result as i32))
        };
        unsafe { LocalFree(descriptor) };
        if let Some(error) = security_error {
            return Err(io::Error::new(
                error.kind(),
                format!("apply broker DACL: {error}"),
            ));
        }
        let address =
            unsafe { MapViewOfFile(mapping.0, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, TOTAL_SIZE) };
        if address.Value.is_null() {
            return Err(win32_error("map broker shared-memory view"));
        }
        let view = unsafe { ProtocolView::new(address.Value.cast()) };
        if created {
            view.initialize_header();
        } else if !view.compatible() {
            unsafe { UnmapViewOfFile(address) };
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "existing global mapping has an incompatible IDCam v2 header",
            ));
        }
        Ok(Self {
            _mapping: mapping,
            address,
        })
    }
}

impl Drop for BrokerMapping {
    fn drop(&mut self) {
        unsafe { UnmapViewOfFile(self.address) };
    }
}

fn process_alive(pid: u32) -> bool {
    let process = Handle(unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) });
    if process.0.is_null() {
        // ERROR_INVALID_PARAMETER indicates that the process no longer exists.
        return unsafe { GetLastError() } != 87;
    }
    let mut code = 0;
    unsafe { GetExitCodeProcess(process.0, &mut code) == 0 || code == 259 }
}

/// Opens or creates the existing v2 mapping with the broker-compatible ACL.
/// Use this object from one writer thread. Native readers keep the same ABI/name.
pub struct SharedFrameWriter {
    view: ProtocolView,
    mapping: Handle,
    address: MEMORY_MAPPED_VIEW_ADDRESS,
    pid: u32,
}

impl SharedFrameWriter {
    pub fn open(fps: u32) -> io::Result<Self> {
        if !(1..=240).contains(&fps) {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid frame rate",
            ));
        }
        let _claim = ClaimLock::acquire()?;
        let name = wide(r"Global\IDCam.VirtualCamera.Frames.v2");
        let existing =
            unsafe { OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, 0, name.as_ptr()) };
        let (mapping, created) = if !existing.is_null() {
            (Handle(existing), false)
        } else {
            let open_error = unsafe { GetLastError() };
            if open_error != 2 {
                return Err(win32_error("open shared-memory mapping"));
            }
            // Keep the new mapping ACL byte-for-byte aligned with the legacy broker.
            let descriptor = wide(SHARED_MAPPING_SDDL);
            let mut security_descriptor = null_mut();
            if unsafe {
                ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    descriptor.as_ptr(),
                    1,
                    &mut security_descriptor,
                    null_mut(),
                )
            } == 0
            {
                return Err(win32_error("parse shared-memory security descriptor"));
            }
            let attributes = SECURITY_ATTRIBUTES {
                nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32,
                lpSecurityDescriptor: security_descriptor,
                bInheritHandle: 0,
            };
            let size = TOTAL_SIZE as u64;
            let handle = unsafe {
                CreateFileMappingW(
                    (-1isize) as HANDLE,
                    &attributes,
                    PAGE_READWRITE,
                    (size >> 32) as u32,
                    size as u32,
                    name.as_ptr(),
                )
            };
            let created = !handle.is_null() && unsafe { GetLastError() } != 183;
            let error = if handle.is_null() {
                Some(io::Error::last_os_error())
            } else {
                None
            };
            unsafe {
                LocalFree(security_descriptor);
            }
            if let Some(error) = error {
                return Err(io::Error::new(
                    error.kind(),
                    format!("create shared-memory mapping: {error}"),
                ));
            }
            (Handle(handle), created)
        };
        let address =
            unsafe { MapViewOfFile(mapping.0, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, TOTAL_SIZE) };
        if address.Value.is_null() {
            return Err(win32_error("map shared-memory view for read/write"));
        }
        let mut view = unsafe { ProtocolView::new(address.Value.cast()) };
        if created {
            view.initialize_header();
        }
        let pid = std::process::id();
        let owner = view.load(PID);
        if !view.compatible() || (view.load(ACTIVE) == 1 && owner != 0 && process_alive(owner)) {
            unsafe {
                UnmapViewOfFile(address);
            }
            return Err(io::Error::new(
                io::ErrorKind::AlreadyExists,
                "incompatible mapping or active writer",
            ));
        }
        view.activate(pid, fps, tick());
        Ok(Self {
            view,
            mapping,
            address,
            pid,
        })
    }

    pub fn write(&mut self, pixels: &[u8], width: usize, height: usize) -> io::Result<()> {
        self.check_owner()?;
        if !self.view.write(pixels, width, height, tick()) {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid BGRA frame",
            ));
        }
        Ok(())
    }

    fn check_owner(&self) -> io::Result<()> {
        if self.view.load(ACTIVE) != 1 || self.view.load(PID) != self.pid {
            return Err(io::Error::other(
                "virtual camera writer is no longer active",
            ));
        }
        Ok(())
    }

    pub fn heartbeat(&self) -> io::Result<()> {
        self.check_owner()?;
        self.view.heartbeat(tick());
        Ok(())
    }

    pub fn last_heartbeat(&self) -> u32 {
        self.view.load(HEARTBEAT)
    }
}

impl Drop for SharedFrameWriter {
    fn drop(&mut self) {
        if self.view.load(PID) == self.pid {
            self.view.deactivate();
        }
        unsafe {
            UnmapViewOfFile(self.address);
        }
        let _ = &self.mapping; // Handle closes after the view is unmapped.
    }
}

#[cfg(test)]
mod tests {
    use super::{SharedFrameWriter, SHARED_MAPPING_SDDL};

    #[test]
    fn mapping_acl_matches_legacy_broker_and_is_closed() {
        assert!(SHARED_MAPPING_SDDL.starts_with("D:"));
        assert!(SHARED_MAPPING_SDDL.ends_with(')'));
        assert_eq!(
            SHARED_MAPPING_SDDL.matches('(').count(),
            SHARED_MAPPING_SDDL.matches(')').count()
        );
        assert!(SHARED_MAPPING_SDDL.contains("(A;;GRGW;;;IU)"));
        assert!(SHARED_MAPPING_SDDL.contains("(A;;GR;;;LS)"));
    }

    #[test]
    #[ignore = "requires the Windows shared-memory broker mapping"]
    fn opens_live_broker_mapping() {
        let _writer = SharedFrameWriter::open(30).expect("open broker mapping");
    }
}
