use std::ffi::OsStr;
use std::process::Command;

/// Create a subprocess without allocating a console window on Windows.
/// Standard streams remain controlled by the caller.
pub(crate) fn background_command(executable: impl AsRef<OsStr>) -> Command {
    #[allow(unused_mut)]
    let mut command = Command::new(executable);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    command
}
