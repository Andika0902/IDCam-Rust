use semver::Version;
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::fs::{self, File};
use std::io::Read;
use std::path::PathBuf;
use std::process::{Command, Output};

const REPOSITORY: &str = "Andika0902/IDCam-Rust";
const RELEASES_API: &str = "https://api.github.com/repos/Andika0902/IDCam-Rust/releases/latest";
const MAX_INSTALLER_BYTES: u64 = 512 * 1024 * 1024;

#[derive(Clone, Debug)]
pub(crate) struct ReleaseInfo {
    pub(crate) tag_name: String,
    pub(crate) release_url: Option<String>,
    pub(crate) installer_url: Option<String>,
    pub(crate) installer_sha256: Option<String>,
}

pub(crate) fn check_latest(current_version: &str) -> Result<Option<ReleaseInfo>, String> {
    let current = Version::parse(current_version)
        .map_err(|error| format!("Invalid installed version: {error}"))?;
    let output = curl_output(&[
        "--fail",
        "--silent",
        "--show-error",
        "--location",
        "--max-time",
        "30",
        "--proto",
        "=https",
        "--tlsv1.2",
        "--user-agent",
        concat!("IDCam-Rust/", env!("CARGO_PKG_VERSION")),
        RELEASES_API,
    ])?;
    let body: Value = serde_json::from_slice(&output.stdout)
        .map_err(|error| format!("GitHub returned invalid release metadata: {error}"))?;
    let tag_name = body["tag_name"]
        .as_str()
        .ok_or_else(|| "GitHub release metadata is missing tag_name.".to_owned())?
        .to_owned();
    let version_text = tag_name.trim_start_matches(['v', 'V']);
    let latest = Version::parse(version_text).map_err(|error| {
        format!("GitHub release tag {tag_name} is not a valid version: {error}")
    })?;
    if latest <= current {
        return Ok(None);
    }

    let release_url = body["html_url"]
        .as_str()
        .filter(|url| url.starts_with(&format!("https://github.com/{REPOSITORY}/releases/")))
        .map(str::to_owned);
    let (installer_url, installer_sha256) = body["assets"]
        .as_array()
        .and_then(|assets| {
            assets.iter().find_map(|asset| {
                if !asset["name"]
                    .as_str()?
                    .eq_ignore_ascii_case("IDCam-Setup.exe")
                {
                    return None;
                }
                let url = asset["browser_download_url"].as_str()?;
                if !url.starts_with(&format!(
                    "https://github.com/{REPOSITORY}/releases/download/"
                )) {
                    return None;
                }
                let digest = asset["digest"].as_str()?.strip_prefix("sha256:")?;
                if digest.len() != 64 || !digest.bytes().all(|byte| byte.is_ascii_hexdigit()) {
                    return None;
                }
                Some((Some(url.to_owned()), Some(digest.to_ascii_lowercase())))
            })
        })
        .unwrap_or((None, None));

    Ok(Some(ReleaseInfo {
        tag_name,
        release_url,
        installer_url,
        installer_sha256,
    }))
}

pub(crate) fn download_and_verify(release: &ReleaseInfo) -> Result<PathBuf, String> {
    let url = release
        .installer_url
        .as_deref()
        .ok_or_else(|| "The GitHub release does not contain IDCam-Setup.exe.".to_owned())?;
    let expected_hash = release
        .installer_sha256
        .as_deref()
        .ok_or_else(|| "GitHub did not publish a SHA-256 digest for the installer.".to_owned())?;

    let update_dir = update_directory()?;
    fs::create_dir_all(&update_dir)
        .map_err(|error| format!("Could not create update folder: {error}"))?;
    let safe_tag: String = release
        .tag_name
        .chars()
        .map(|ch| {
            if ch.is_ascii_alphanumeric() || matches!(ch, '.' | '-' | '_') {
                ch
            } else {
                '_'
            }
        })
        .collect();
    let installer = update_dir.join(format!("IDCam-Setup-{safe_tag}.exe"));
    let temporary = update_dir.join(format!("IDCam-Setup-{safe_tag}.download"));

    let result = (|| {
        let temporary_arg = temporary.to_string_lossy().into_owned();
        curl_output(&[
            "--fail",
            "--silent",
            "--show-error",
            "--location",
            "--max-time",
            "600",
            "--max-filesize",
            &MAX_INSTALLER_BYTES.to_string(),
            "--proto",
            "=https",
            "--proto-redir",
            "=https",
            "--tlsv1.2",
            "--user-agent",
            concat!("IDCam-Rust/", env!("CARGO_PKG_VERSION")),
            "--output",
            &temporary_arg,
            url,
        ])?;

        let metadata = fs::metadata(&temporary)
            .map_err(|error| format!("Downloaded installer is missing: {error}"))?;
        if metadata.len() == 0 || metadata.len() > MAX_INSTALLER_BYTES {
            return Err("Downloaded installer size is invalid.".to_owned());
        }
        let actual_hash = sha256_file(&temporary)?;
        if !actual_hash.eq_ignore_ascii_case(expected_hash) {
            return Err("Installer SHA-256 does not match the GitHub release digest.".to_owned());
        }
        if installer.exists() {
            fs::remove_file(&installer)
                .map_err(|error| format!("Could not replace the cached installer: {error}"))?;
        }
        fs::rename(&temporary, &installer)
            .map_err(|error| format!("Could not finalize downloaded installer: {error}"))?;
        Ok(installer.clone())
    })();

    if result.is_err() {
        let _ = fs::remove_file(&temporary);
    }
    result
}

fn update_directory() -> Result<PathBuf, String> {
    if let Some(local) = std::env::var_os("LOCALAPPDATA") {
        return Ok(PathBuf::from(local).join("IDCam-Rust").join("updates"));
    }
    Ok(std::env::temp_dir().join("IDCam-Rust").join("updates"))
}

fn sha256_file(path: &PathBuf) -> Result<String, String> {
    let mut file = File::open(path)
        .map_err(|error| format!("Could not read downloaded installer: {error}"))?;
    let mut hash = Sha256::new();
    let mut buffer = [0_u8; 128 * 1024];
    loop {
        let read = file
            .read(&mut buffer)
            .map_err(|error| format!("Could not hash downloaded installer: {error}"))?;
        if read == 0 {
            break;
        }
        hash.update(&buffer[..read]);
    }
    Ok(format!("{:x}", hash.finalize()))
}

fn curl_output(args: &[&str]) -> Result<Output, String> {
    let mut command = Command::new("curl.exe");
    command.args(args);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(0x0800_0000);
    }
    #[cfg(not(windows))]
    {
        command = Command::new("curl");
        command.args(args);
    }
    let output = command
        .output()
        .map_err(|error| format!("Could not start Windows curl.exe: {error}"))?;
    if !output.status.success() {
        let detail = String::from_utf8_lossy(&output.stderr).trim().to_owned();
        return Err(if detail.is_empty() {
            format!("curl.exe exited with {}.", output.status)
        } else {
            detail
        });
    }
    Ok(output)
}
