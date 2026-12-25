use std::net::IpAddr;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeviceState {
    Unknown,
    Device,
    Offline,
    Unauthorized,
    Authorizing,
    NoPermissions,
    Connecting,
    Recovery,
    Bootloader,
    Sideload,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeviceKind {
    Usb,
    Wireless,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AdbDevice {
    pub serial: String,
    pub state: DeviceState,
    pub model: Option<String>,
    pub product: Option<String>,
    pub transport_id: Option<String>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct CameraInfo {
    pub id: String,
    pub facing: String,
    pub zoom_max: Option<f64>,
}

pub fn parse_cameras(output: &str) -> Vec<CameraInfo> {
    let mut cameras = Vec::new();
    for line in output.lines() {
        let Some((_, entry)) = line.split_once("--camera-id=") else {
            continue;
        };
        let Some((id, details)) = entry.split_once('(') else {
            continue;
        };
        let Some((facing, _)) = details.split_once(',') else {
            continue;
        };
        let zoom_max = details
            .split_once("zoom-range=[")
            .and_then(|(_, rest)| rest.split_once(']'))
            .and_then(|(range, _)| range.rsplit_once(", ").or_else(|| range.rsplit_once(',')))
            .and_then(|(_, max)| max.trim().replace(',', ".").parse::<f64>().ok())
            .filter(|value| value.is_finite() && *value >= 1.0);
        if !id.trim().is_empty() {
            cameras.push(CameraInfo {
                id: id.trim().to_owned(),
                facing: facing.trim().to_owned(),
                zoom_max,
            });
        }
    }
    cameras
}

impl AdbDevice {
    pub fn kind(&self) -> DeviceKind {
        if self.serial.contains(':') || self.serial.contains("_adb-tls-connect") {
            DeviceKind::Wireless
        } else {
            DeviceKind::Usb
        }
    }

    pub fn display_name(&self) -> &str {
        self.model
            .as_deref()
            .filter(|value| !value.trim().is_empty())
            .unwrap_or("Ponsel Android")
    }
}

/// Parse `adb devices -l`, ignoring daemon messages and emulator transports.
pub fn parse_devices(output: &str) -> Vec<AdbDevice> {
    let mut devices: Vec<AdbDevice> = Vec::new();
    for raw in output.lines() {
        let line = raw.trim();
        if line.starts_with("* ")
            || line.to_ascii_lowercase().starts_with("list of devices")
            || line.to_ascii_lowercase().starts_with("adb server")
            || line.to_ascii_lowercase().starts_with("error")
        {
            continue;
        }
        let Some(split) = line.find(char::is_whitespace) else {
            continue;
        };
        let serial = &line[..split];
        if serial.is_empty() || is_emulator_serial(serial) {
            continue;
        }
        let rest = line[split..].trim_start();
        if rest.is_empty() {
            continue;
        }
        let (state, attributes) = if rest.to_ascii_lowercase().starts_with("no permissions") {
            (DeviceState::NoPermissions, "")
        } else {
            let end = rest.find(char::is_whitespace).unwrap_or(rest.len());
            (map_state(&rest[..end]), rest[end..].trim())
        };
        let mut device = AdbDevice {
            serial: serial.to_owned(),
            state,
            model: None,
            product: None,
            transport_id: None,
        };
        for part in attributes.split_whitespace() {
            let Some((key, value)) = part.split_once(':') else {
                continue;
            };
            if value.is_empty() {
                continue;
            }
            match key {
                "model" => device.model = Some(value.replace('_', " ")),
                "product" => device.product = Some(value.to_owned()),
                "transport_id" => device.transport_id = Some(value.to_owned()),
                _ => {}
            }
        }
        if let Some(existing) = devices.iter_mut().find(|d| d.serial == device.serial) {
            if device.state == DeviceState::Device && existing.state != DeviceState::Device {
                *existing = device;
            }
        } else {
            devices.push(device);
        }
    }
    devices
}

pub fn is_emulator_serial(serial: &str) -> bool {
    if serial.to_ascii_lowercase().starts_with("emulator-") {
        return true;
    }
    let host = if serial.starts_with('[') {
        serial
            .find(']')
            .map(|end| &serial[1..end])
            .unwrap_or(serial)
    } else if serial.matches(':').count() == 1 {
        serial
            .split_once(':')
            .map(|(host, _)| host)
            .unwrap_or(serial)
    } else {
        serial
    };
    host.eq_ignore_ascii_case("localhost")
        || host
            .parse::<IpAddr>()
            .is_ok_and(|address| address.is_loopback())
}

fn map_state(state: &str) -> DeviceState {
    match state.to_ascii_lowercase().as_str() {
        "device" => DeviceState::Device,
        "offline" => DeviceState::Offline,
        "unauthorized" => DeviceState::Unauthorized,
        "authorizing" => DeviceState::Authorizing,
        "connecting" => DeviceState::Connecting,
        "recovery" => DeviceState::Recovery,
        "bootloader" => DeviceState::Bootloader,
        "sideload" => DeviceState::Sideload,
        _ => DeviceState::Unknown,
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AdbEndpoint {
    pub host: String,
    pub port: u16,
}

impl AdbEndpoint {
    pub fn parse(value: &str) -> Option<Self> {
        let value = value.trim();
        if let Ok(address) = value.parse::<std::net::SocketAddr>() {
            return Some(Self {
                host: address.ip().to_string(),
                port: address.port(),
            });
        }
        let (host, port) = value.rsplit_once(':')?;
        let port = port.parse::<u16>().ok()?;
        if host.is_empty() || port == 0 || host.chars().any(char::is_whitespace) {
            return None;
        }
        Some(Self {
            host: host.trim_matches(['[', ']']).to_owned(),
            port,
        })
    }
}

/// Parse connect services reported by `adb mdns services`.
pub fn parse_mdns_connect_endpoints(output: &str) -> Vec<AdbEndpoint> {
    let mut result = Vec::new();
    for line in output.lines() {
        let tokens: Vec<_> = line.split_whitespace().collect();
        if tokens.len() < 2
            || !tokens
                .iter()
                .any(|token| token.contains("_adb-tls-connect"))
        {
            continue;
        }
        let Some(endpoint) = AdbEndpoint::parse(tokens[tokens.len() - 1]) else {
            continue;
        };
        if !result.contains(&endpoint) {
            result.push(endpoint);
        }
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_physical_devices_and_prefers_ready_duplicate() {
        let devices = parse_devices(
            "List of devices attached\n\nemulator-5554 device model:Emulator\n127.0.0.1:5555 device\nphone-1 unauthorized usb:1-2 product:acme model:Pixel_8 transport_id:7\nphone-1 device model:Pixel_8\n",
        );
        assert_eq!(devices.len(), 1);
        assert_eq!(devices[0].state, DeviceState::Device);
        assert_eq!(devices[0].model.as_deref(), Some("Pixel 8"));
        assert_eq!(devices[0].kind(), DeviceKind::Usb);
    }

    #[test]
    fn parses_wifi_services_without_duplicates() {
        let endpoints = parse_mdns_connect_endpoints(
            "List of discovered mdns services\nphone _adb-tls-connect._tcp 192.168.1.8:37123\nphone _adb-tls-pairing._tcp 192.168.1.8:43122\nphone _adb-tls-connect._tcp 192.168.1.8:37123\n",
        );
        assert_eq!(
            endpoints,
            vec![AdbEndpoint {
                host: "192.168.1.8".into(),
                port: 37123
            }]
        );
    }

    #[test]
    fn filters_loopback_and_parses_ipv6_endpoint() {
        assert!(is_emulator_serial("[::1]:5555"));
        assert!(!is_emulator_serial("192.168.1.20:5555"));
        assert_eq!(
            AdbEndpoint::parse("[fe80::1]:5555"),
            Some(AdbEndpoint {
                host: "fe80::1".into(),
                port: 5555
            })
        );
    }

    #[test]
    fn parses_scrcpy_camera_listing() {
        let cameras = parse_cameras("--camera-id=0    (back, 4000x3000, fps={15, 30}, zoom-range=[0.6, 10])\n--camera-id=1 (front, 1920x1080, fps={30})");
        assert_eq!(cameras.len(), 2);
        assert_eq!(cameras[0].facing, "back");
        assert_eq!(cameras[0].zoom_max, Some(10.0));
        assert_eq!(cameras[1].facing, "front");
    }
}
