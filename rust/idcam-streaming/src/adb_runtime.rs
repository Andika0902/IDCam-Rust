use crate::adb::{parse_devices, AdbDevice};
use crate::process::background_command;
use std::io::{self, Read};
use std::path::{Path, PathBuf};
use std::process::{Child, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread;
use std::time::{Duration, Instant};

const COMMAND_TIMEOUT: Duration = Duration::from_secs(8);

#[derive(Debug, Clone)]
pub struct AdbRuntime {
    executable: PathBuf,
}

impl AdbRuntime {
    pub fn locate() -> io::Result<Self> {
        let exe = if cfg!(windows) { "adb.exe" } else { "adb" };
        let mut candidates = Vec::new();
        if let Ok(current) = std::env::current_exe() {
            for root in current.ancestors() {
                candidates.push(root.join("tools").join("platform-tools").join(exe));
                candidates.push(
                    root.join("artifacts")
                        .join("deps")
                        .join("files")
                        .join("tools")
                        .join("platform-tools")
                        .join(exe),
                );
                candidates.push(
                    root.join("artifacts")
                        .join("installer")
                        .join("staging")
                        .join("tools")
                        .join("platform-tools")
                        .join(exe),
                );
            }
        }
        if let Some(path) = std::env::var_os("PATH") {
            candidates.extend(std::env::split_paths(&path).map(|dir| dir.join(exe)));
        }
        for variable in ["ANDROID_HOME", "ANDROID_SDK_ROOT"] {
            if let Some(root) = std::env::var_os(variable) {
                candidates.push(PathBuf::from(root).join("platform-tools").join(exe));
            }
        }
        if let Some(local) = std::env::var_os("LOCALAPPDATA") {
            candidates.push(
                PathBuf::from(local)
                    .join("Android")
                    .join("Sdk")
                    .join("platform-tools")
                    .join(exe),
            );
        }
        candidates
            .into_iter()
            .find(|path| path.is_file())
            .map(|executable| Self { executable })
            .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "adb executable was not found"))
    }

    pub fn from_path(path: impl Into<PathBuf>) -> Self {
        Self {
            executable: path.into(),
        }
    }

    pub fn executable(&self) -> &Path {
        &self.executable
    }

    pub fn locate_scrcpy_server() -> io::Result<PathBuf> {
        let name = "scrcpy-server-v5.0.1";
        let current = std::env::current_exe()?;
        for root in current.ancestors() {
            for candidate in [
                root.join("tools").join("scrcpy").join(name),
                root.join("artifacts")
                    .join("installer")
                    .join("staging")
                    .join("tools")
                    .join("scrcpy")
                    .join(name),
            ] {
                if candidate.is_file() {
                    return Ok(candidate);
                }
            }
        }
        Err(io::Error::new(
            io::ErrorKind::NotFound,
            "scrcpy server asset was not found next to the application",
        ))
    }

    pub fn list_devices(&self) -> io::Result<Vec<AdbDevice>> {
        let output = self.run(&["devices", "-l"])?;
        if !output.status.success() {
            return Err(io::Error::other("adb devices failed"));
        }
        Ok(parse_devices(&output.stdout))
    }

    pub fn discover_wifi_services(&self) -> io::Result<String> {
        let output = self.run(&["mdns", "services"])?;
        if !output.status.success() {
            return Err(io::Error::other("adb mdns services failed"));
        }
        Ok(output.stdout)
    }

    pub fn pair_wifi(&self, host: &str, port: u16, code: &str) -> io::Result<()> {
        self.pair_wifi_inner(host, port, code, None)
    }

    pub fn pair_wifi_with_cancel(
        &self,
        host: &str,
        port: u16,
        code: &str,
        cancel: &AtomicBool,
    ) -> io::Result<()> {
        self.pair_wifi_inner(host, port, code, Some(cancel))
    }

    fn pair_wifi_inner(
        &self,
        host: &str,
        port: u16,
        code: &str,
        cancel: Option<&AtomicBool>,
    ) -> io::Result<()> {
        if !valid_host(host)
            || port == 0
            || !(4..=16).contains(&code.len())
            || !code.bytes().all(|b| b.is_ascii_digit())
        {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "invalid wireless pairing details",
            ));
        }
        let endpoint = format!("{host}:{port}");
        let args = ["pair", &endpoint, code];
        let output = self.run_timeout_cancel(&args, Duration::from_secs(20), cancel)?;
        let text = format!("{}\n{}", output.stdout, output.stderr);
        if output.status.success() && text.to_ascii_lowercase().contains("successfully paired") {
            Ok(())
        } else {
            Err(io::Error::other(
                "Android wireless pairing failed; check the pairing port and code.",
            ))
        }
    }

    pub fn connect_wifi(&self, host: &str, port: u16) -> io::Result<()> {
        self.connect_wifi_inner(host, port, None)
    }

    pub fn connect_wifi_with_cancel(
        &self,
        host: &str,
        port: u16,
        cancel: &AtomicBool,
    ) -> io::Result<()> {
        self.connect_wifi_inner(host, port, Some(cancel))
    }

    fn connect_wifi_inner(
        &self,
        host: &str,
        port: u16,
        cancel: Option<&AtomicBool>,
    ) -> io::Result<()> {
        let endpoint = wifi_endpoint(host, port)?;
        let output = self.run_timeout_cancel(&["connect", &endpoint], COMMAND_TIMEOUT, cancel)?;
        let text = format!("{}\n{}", output.stdout, output.stderr).to_ascii_lowercase();
        if text.contains("connected to") || text.contains("already connected to") {
            Ok(())
        } else {
            Err(io::Error::other(
                "Android wireless connection failed; check the debugging port and network.",
            ))
        }
    }

    pub fn disconnect_wifi(&self, host: &str, port: u16) -> io::Result<()> {
        self.disconnect_wifi_inner(host, port, None)
    }

    pub fn disconnect_wifi_with_cancel(
        &self,
        host: &str,
        port: u16,
        cancel: &AtomicBool,
    ) -> io::Result<()> {
        self.disconnect_wifi_inner(host, port, Some(cancel))
    }

    fn disconnect_wifi_inner(
        &self,
        host: &str,
        port: u16,
        cancel: Option<&AtomicBool>,
    ) -> io::Result<()> {
        let endpoint = wifi_endpoint(host, port)?;
        let _ = self.run_timeout_cancel(&["disconnect", &endpoint], COMMAND_TIMEOUT, cancel)?;
        Ok(())
    }

    pub fn command_text(&self, args: &[&str]) -> io::Result<(bool, String, String)> {
        let output = self.run(args)?;
        Ok((output.status.success(), output.stdout, output.stderr))
    }

    pub fn command_text_with_cancel(
        &self,
        args: &[&str],
        cancel: &AtomicBool,
    ) -> io::Result<(bool, String, String)> {
        let output = self.run_timeout_cancel(args, COMMAND_TIMEOUT, Some(cancel))?;
        Ok((output.status.success(), output.stdout, output.stderr))
    }

    pub fn start_server(&self, args: &[&str]) -> io::Result<Child> {
        background_command(&self.executable)
            .args(args)
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
    }

    pub fn list_cameras(&self, serial: &str, server_path: &str) -> io::Result<String> {
        self.list_cameras_inner(serial, server_path, None)
    }

    pub fn list_cameras_with_cancel(
        &self,
        serial: &str,
        server_path: &str,
        cancel: &AtomicBool,
    ) -> io::Result<String> {
        self.list_cameras_inner(serial, server_path, Some(cancel))
    }

    fn list_cameras_inner(
        &self,
        serial: &str,
        server_path: &str,
        cancel: Option<&AtomicBool>,
    ) -> io::Result<String> {
        let classpath = format!("CLASSPATH={server_path}");
        let args = [
            "-s",
            serial,
            "shell",
            &classpath,
            "app_process",
            "/",
            "com.genymobile.scrcpy.Server",
            "5.0.1",
            "list_cameras=true",
            "cleanup=false",
            "log_level=info",
        ];
        let (ok, stdout, stderr) = match cancel {
            Some(cancel) => self.command_text_with_cancel(&args, cancel)?,
            None => self.command_text(&args)?,
        };
        if !ok {
            return Err(io::Error::other(format!(
                "scrcpy camera probe failed: {stderr}"
            )));
        }
        Ok(format!("{stdout}\n{stderr}"))
    }

    pub fn push_server(
        &self,
        serial: &str,
        local_path: &Path,
        server_path: &str,
    ) -> io::Result<()> {
        self.push_server_inner(serial, local_path, server_path, None)
    }

    pub fn push_server_with_cancel(
        &self,
        serial: &str,
        local_path: &Path,
        server_path: &str,
        cancel: &AtomicBool,
    ) -> io::Result<()> {
        self.push_server_inner(serial, local_path, server_path, Some(cancel))
    }

    fn push_server_inner(
        &self,
        serial: &str,
        local_path: &Path,
        server_path: &str,
        cancel: Option<&AtomicBool>,
    ) -> io::Result<()> {
        let local = local_path.to_string_lossy().into_owned();
        let args = ["-s", serial, "push", &local, server_path];
        let (ok, _, stderr) = match cancel {
            Some(cancel) => self.command_text_with_cancel(&args, cancel)?,
            None => self.command_text(&args)?,
        };
        if ok {
            Ok(())
        } else {
            Err(io::Error::other(format!("adb push failed: {stderr}")))
        }
    }

    fn run(&self, args: &[&str]) -> io::Result<CommandOutput> {
        self.run_timeout(args, COMMAND_TIMEOUT)
    }

    fn run_timeout(&self, args: &[&str], timeout: Duration) -> io::Result<CommandOutput> {
        self.run_timeout_cancel(args, timeout, None)
    }

    fn run_timeout_cancel(
        &self,
        args: &[&str],
        timeout: Duration,
        cancel: Option<&AtomicBool>,
    ) -> io::Result<CommandOutput> {
        if cancel.is_some_and(|flag| flag.load(Ordering::Acquire)) {
            return Err(io::Error::new(
                io::ErrorKind::Interrupted,
                "adb command canceled",
            ));
        }
        let mut child = background_command(&self.executable)
            .args(args)
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()?;
        let mut stdout = child.stdout.take().expect("piped stdout");
        let mut stderr = child.stderr.take().expect("piped stderr");
        let out_reader = thread::spawn(move || {
            let mut text = String::new();
            let _ = stdout.read_to_string(&mut text);
            text
        });
        let err_reader = thread::spawn(move || {
            let mut text = String::new();
            let _ = stderr.read_to_string(&mut text);
            text
        });
        let deadline = Instant::now() + timeout;
        let status = loop {
            if cancel.is_some_and(|flag| flag.load(Ordering::Acquire)) {
                let _ = child.kill();
                let _ = child.wait();
                let _ = out_reader.join();
                let _ = err_reader.join();
                return Err(io::Error::new(
                    io::ErrorKind::Interrupted,
                    "adb command canceled",
                ));
            }
            match child.try_wait() {
                Ok(Some(status)) => break status,
                Ok(None) => {}
                Err(error) => {
                    let _ = child.kill();
                    let _ = child.wait();
                    let _ = out_reader.join();
                    let _ = err_reader.join();
                    return Err(error);
                }
            }
            if Instant::now() >= deadline {
                let _ = child.kill();
                let _ = child.wait();
                let _ = out_reader.join();
                let _ = err_reader.join();
                return Err(io::Error::new(
                    io::ErrorKind::TimedOut,
                    "adb command timed out",
                ));
            }
            thread::sleep(Duration::from_millis(20));
        };
        let stdout = out_reader
            .join()
            .map_err(|_| io::Error::other("adb stdout reader failed"))?;
        let stderr = err_reader
            .join()
            .map_err(|_| io::Error::other("adb stderr reader failed"))?;
        Ok(CommandOutput {
            status,
            stdout,
            stderr,
        })
    }
}

fn valid_host(host: &str) -> bool {
    !host.is_empty()
        && host.len() <= 253
        && !host.chars().any(char::is_whitespace)
        && host
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | ':' | '-' | '[' | ']'))
}

fn wifi_endpoint(host: &str, port: u16) -> io::Result<String> {
    if !valid_host(host) || port == 0 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "invalid wireless endpoint",
        ));
    }
    let host = host.trim_matches(['[', ']']);
    Ok(if host.contains(':') {
        format!("[{host}]:{port}")
    } else {
        format!("{host}:{port}")
    })
}

struct CommandOutput {
    status: std::process::ExitStatus,
    stdout: String,
    #[allow(dead_code)]
    stderr: String,
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn missing_executable_reports_not_found() {
        let runtime = AdbRuntime::from_path("this-adb-file-does-not-exist.exe");
        assert_eq!(
            runtime.list_devices().unwrap_err().kind(),
            io::ErrorKind::NotFound
        );
    }

    #[test]
    fn validates_wireless_pairing_and_ipv6_endpoints() {
        assert!(wifi_endpoint("192.168.1.4", 37123).is_ok());
        assert_eq!(wifi_endpoint("fe80::1", 37123).unwrap(), "[fe80::1]:37123");
        assert!(wifi_endpoint("bad host", 37123).is_err());
        assert!(wifi_endpoint("192.168.1.4", 0).is_err());
        assert!(!valid_host("x;whoami"));
    }

    #[test]
    fn canceled_adb_command_does_not_spawn_a_process() {
        let runtime = AdbRuntime::from_path("this-adb-file-does-not-exist.exe");
        let cancel = AtomicBool::new(true);
        let error = runtime
            .command_text_with_cancel(&["devices"], &cancel)
            .expect_err("canceled command must return before process creation");
        assert_eq!(error.kind(), io::ErrorKind::Interrupted);
        assert_eq!(error.to_string(), "adb command canceled");
    }

    #[test]
    fn cancel_stops_a_running_adb_command_promptly() {
        let (executable, args): (PathBuf, Vec<String>) = if cfg!(windows) {
            (
                PathBuf::from("powershell.exe"),
                vec![
                    "-NoProfile".into(),
                    "-Command".into(),
                    "Start-Sleep -Seconds 10".into(),
                ],
            )
        } else {
            (
                PathBuf::from("sh"),
                vec!["-c".into(), "exec sleep 10".into()],
            )
        };
        let runtime = AdbRuntime::from_path(executable);
        let cancel = std::sync::Arc::new(AtomicBool::new(false));
        let signal = cancel.clone();
        let cancel_thread = thread::spawn(move || {
            thread::sleep(Duration::from_millis(100));
            signal.store(true, Ordering::Release);
        });
        let started = Instant::now();
        let refs: Vec<&str> = args.iter().map(String::as_str).collect();
        let result = runtime.command_text_with_cancel(&refs, &cancel);
        cancel_thread.join().expect("cancel signal thread");
        let error = match result {
            Err(error) => error,
            Ok(_) => panic!("running command should be canceled"),
        };
        assert_eq!(error.kind(), io::ErrorKind::Interrupted);
        assert!(started.elapsed() < Duration::from_secs(2));
    }

    #[test]
    #[ignore = "requires an attached, authorized Android device"]
    fn discovers_connected_android_device() {
        let adb = AdbRuntime::locate().expect("locate Android platform tools");
        let devices = adb.list_devices().expect("run adb devices");
        assert!(
            devices
                .iter()
                .any(|device| device.state == crate::adb::DeviceState::Device),
            "ADB did not report a ready physical device"
        );
    }

    #[test]
    #[ignore = "requires an attached, authorized Android device"]
    fn scrcpy_enumerates_phone_cameras() {
        let adb = AdbRuntime::locate().expect("locate Android platform tools");
        let device = adb
            .list_devices()
            .expect("run adb devices")
            .into_iter()
            .find(|device| device.state == crate::adb::DeviceState::Device)
            .expect("authorized Android device");
        let server = AdbRuntime::locate_scrcpy_server().expect("locate pinned scrcpy server");
        adb.push_server(&device.serial, &server, crate::scrcpy::DEVICE_SERVER_PATH)
            .expect("push scrcpy server");
        let output = adb
            .list_cameras(&device.serial, crate::scrcpy::DEVICE_SERVER_PATH)
            .expect("enumerate phone cameras");
        let cameras = crate::adb::parse_cameras(&output);
        assert!(
            !cameras.is_empty(),
            "scrcpy did not report any camera entries"
        );
        assert!(
            cameras.iter().any(|camera| camera.facing == "back"),
            "no back camera found"
        );
    }
}
