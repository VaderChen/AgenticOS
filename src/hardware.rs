//! 按需列出核心已探測到的硬體，並以 procfs 和 ethtool 補充 sysfs 的裝置資料。
mod cpu;
mod pages;
use anyhow::{Context, Result};
pub(crate) use pages::Pages;
use serde::Serialize;
use std::{
    collections::{BTreeMap, HashSet},
    ffi::{OsStr, OsString},
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
};

#[derive(Clone, Debug, Serialize)]
pub struct Device {
    pub bus: String,
    #[serde(skip)]
    pub graphics_adapter: bool,
    pub id: String,
    pub name: String,
    pub hardware_version: String,
    pub firmware_version: String,
    pub driver: String,
    pub driver_version: String,
}

impl Device {
    /// 比對已去除首尾空白並轉為小寫的搜尋詞。
    pub fn matches_filter(&self, filter: &str) -> bool {
        filter.is_empty() || [
            &self.bus, &self.id, &self.name, &self.hardware_version, &self.firmware_version,
            &self.driver, &self.driver_version,
        ].into_iter().any(|field| field.to_lowercase().contains(filter))
    }
}

fn text(path: &Path) -> Option<String> {
    if !fs::metadata(path).ok()?.is_file() {
        return None;
    }
    let mut bytes = Vec::new();
    File::open(path)
        .ok()?
        .take(4096)
        .read_to_end(&mut bytes)
        .ok()?;
    clean_string(&bytes)
}

fn clean_string(bytes: &[u8]) -> Option<String> {
    // 裝置樹的 model、compatible 是一個或多個 NUL 結尾的字串。
    let head = bytes.split(|b| *b == 0).next()?;
    let s = std::str::from_utf8(head).ok()?.trim();
    if s.is_empty() || s.chars().any(|c| c.is_control() && !c.is_whitespace()) {
        return None;
    }
    Some(s.split_whitespace().collect::<Vec<_>>().join(" "))
}

struct Attributes<'a> {
    path: &'a Path,
    names: Option<HashSet<OsString>>,
}

impl<'a> Attributes<'a> {
    fn direct(path: &'a Path) -> Self {
        Self { path, names: None }
    }

    fn indexed(path: &'a Path) -> Self {
        // 一個裝置有數十個可能欄位。一次列目錄，避開逐項查詢不存在的 sysfs 節點。
        // 只有整個目錄讀取成功才採用索引，無法列目錄時仍可直接讀取已知屬性。
        let names = fs::read_dir(path)
            .and_then(|entries| entries.map(|entry| entry.map(|e| e.file_name())).collect())
            .ok();
        Self { path, names }
    }

    fn contains(&self, name: &str) -> bool {
        let top = name.split('/').next().unwrap_or(name);
        self.names
            .as_ref()
            .is_none_or(|names| names.contains(OsStr::new(top)))
    }

    fn read(&self, name: &str) -> Option<String> {
        if !self.contains(name) {
            return None;
        }
        text(&self.path.join(name))
    }

    fn first(&self, attrs: &[&str]) -> String {
        attrs
            .iter()
            .find_map(|name| self.read(name))
            .unwrap_or_default()
    }

    fn version(&self, attrs: &[&str]) -> String {
        attrs
            .iter()
            .filter_map(|name| self.read(name))
            .find(|s| known_version(s))
            .unwrap_or_default()
    }
}

fn known_version(s: &str) -> bool {
    !matches!(
        s.to_ascii_lowercase().as_str(),
        "unknown"
            | "none"
            | "n/a"
            | "not specified"
            | "not applicable"
            | "default string"
            | "to be filled by o.e.m."
    )
}

#[cfg(target_os = "linux")]
fn network_driver(interface: &str) -> Option<(String, String, String)> {
    use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};

    // Linux UAPI 的 struct ethtool_drvinfo，ETHTOOL_GDRVINFO 是唯讀查詢。
    #[repr(C)]
    #[derive(Default)]
    struct DriverInfo {
        command: u32,
        driver: [u8; 32],
        version: [u8; 32],
        firmware: [u8; 32],
        bus: [u8; 32],
        expansion_rom: [u8; 32],
        reserved: [u8; 12],
        counts: [u32; 5],
    }
    const _: () = assert!(std::mem::size_of::<DriverInfo>() == 196);
    if interface.is_empty()
        || interface.len() >= libc::IFNAMSIZ
        || interface.as_bytes().contains(&0)
    {
        return None;
    }
    let fd = unsafe { libc::socket(libc::AF_INET, libc::SOCK_DGRAM | libc::SOCK_CLOEXEC, 0) };
    if fd < 0 {
        return None;
    }
    let socket = unsafe { OwnedFd::from_raw_fd(fd) };
    const ETHTOOL_GDRVINFO: u32 = 3;
    let mut response = DriverInfo {
        command: ETHTOOL_GDRVINFO,
        ..DriverInfo::default()
    };
    // ifreq 的名稱要以 NUL 結尾，核心透過 ifru_data 填入上面的固定長度結構。
    let mut request: libc::ifreq = unsafe { std::mem::zeroed() };
    for (dst, src) in request.ifr_name.iter_mut().zip(interface.bytes()) {
        *dst = src as libc::c_char;
    }
    request.ifr_ifru.ifru_data = std::ptr::from_mut(&mut response).cast();
    if unsafe { libc::ioctl(socket.as_raw_fd(), libc::SIOCETHTOOL as _, &mut request) } != 0 {
        return None;
    }
    let driver = clean_string(&response.driver)?;
    // 新核心可能自行填入 kernel release；只有獨立版本才列在驅動版本欄。
    let kernel_release = text(Path::new("/proc/sys/kernel/osrelease"));
    let version = clean_string(&response.version)
        .filter(|v| known_version(v) && kernel_release.as_ref() != Some(v))
        .unwrap_or_default();
    let firmware = clean_string(&response.firmware)
        .filter(|v| known_version(v))
        .unwrap_or_default();
    Some((driver, version, firmware))
}

fn basename(path: &Path) -> String {
    path.file_name()
        .and_then(|s| s.to_str())
        .unwrap_or_default()
        .chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect()
}

fn entries(path: &Path) -> Vec<PathBuf> {
    let mut files: Vec<_> = fs::read_dir(path)
        .into_iter()
        .flatten()
        .filter_map(|e| e.ok().map(|e| e.path()))
        .collect();
    files.sort();
    files
}

fn combined(a: String, b: String) -> String {
    match (a.is_empty(), b.is_empty()) {
        (true, _) => b,
        (_, true) => a,
        _ if b.to_lowercase().starts_with(&a.to_lowercase()) => b,
        _ => format!("{a} {b}"),
    }
}

fn describe(bus: &str, id: String, path: &Path) -> Device {
    let attrs = Attributes::indexed(path);
    let graphics_adapter = match bus {
        "pci" => attrs
            .read("class")
            .is_some_and(|class| class.starts_with("0x03")),
        "drm" => entries(&path.join("device/drm"))
            .iter()
            .any(|node| numbered(&basename(node), "renderD")),
        "kgsl" => numbered(&id, "kgsl-3d") || numbered(&id, "kgsl-2d"),
        _ => {
            attrs.contains("drm")
                && entries(&path.join("drm"))
                    .iter()
                    .any(|node| numbered(&basename(node), "renderD"))
        }
    };
    let vendor = attrs.first(&["manufacturer", "vendor_name"]);
    let mut model = attrs.first(&[
        "product",
        "model",
        "model_name",
        "gpu_model",
        "name",
        "label",
        "machine",
        "family",
        "of_node/model",
        "of_node/compatible",
    ]);
    if model.is_empty()
        && bus == "cpu"
        && let Some(alias) = attrs.read("modalias")
    {
        model = alias
            .split(":feature")
            .next()
            .unwrap_or_default()
            .to_owned();
    }
    let mut name = combined(vendor, model);
    if name.is_empty() {
        let vendor = attrs.first(&["idVendor", "vendor"]);
        let product = attrs.first(&["idProduct", "device"]);
        if !vendor.is_empty() && !product.is_empty() {
            name = format!("{vendor}:{product}");
        } else {
            name = id.clone();
        }
    }
    let mut hw = attrs.version(&[
        "hardware_version",
        "hw_revision",
        "hw_version",
        "hwrev",
        "revision",
    ]);
    if hw.is_empty()
        && bus == "cpu"
        && let Some(midr) = attrs.read("regs/identification/midr_el1")
    {
        hw = format!("MIDR {midr}");
    }
    if hw.is_empty()
        && bus == "usb"
        && let Some(version) = attrs.read("bcdDevice")
    {
        hw = format!("bcdDevice {version}");
    }
    let mut fw = attrs.version(&[
        "firmware_version",
        "firmware_rev",
        "firmware_revision",
        "fw_version",
        "fw_revision",
        "fwrev",
    ]);
    if fw.is_empty() && bus == "scsi" {
        fw = attrs.version(&["rev"]);
    }
    if fw.is_empty() && bus == "cpu" {
        fw = attrs.version(&["microcode/version"]);
    }
    let binding = path.join("driver");
    let (driver, driver_version) = if attrs.contains("driver") {
        let driver = fs::read_link(&binding)
            .map(|p| basename(&p))
            .unwrap_or_default();
        (
            driver,
            Attributes::direct(&binding).version(&["module/version", "version"]),
        )
    } else {
        (String::new(), String::new())
    };
    Device {
        bus: bus.to_owned(),
        graphics_adapter,
        id,
        name,
        hardware_version: hw,
        firmware_version: fw,
        driver,
        driver_version,
    }
}

fn board(root: &Path) -> Option<Device> {
    let dmi = root.join("class/dmi/id");
    let dt = root.join("firmware/devicetree/base");
    let dmi = Attributes::direct(&dmi);
    let mut name = combined(
        dmi.first(&["board_vendor", "sys_vendor"]),
        dmi.first(&["board_name", "product_name"]),
    );
    if name.is_empty() {
        name = Attributes::direct(&dt).first(&["model", "compatible"]);
    }
    let firmware_version = dmi.version(&["bios_version"]);
    if name.is_empty() && firmware_version.is_empty() {
        return None;
    }
    Some(Device {
        bus: "system".into(),
        graphics_adapter: false,
        id: "board".into(),
        name,
        hardware_version: dmi.version(&["board_version", "product_version"]),
        firmware_version,
        driver: String::new(),
        driver_version: String::new(),
    })
}

const CLASSES: &[&str] = &[
    "backlight",
    "block",
    "bluetooth",
    "devfreq",
    "drm",
    "extcon",
    "graphics",
    "hwmon",
    "iio",
    "input",
    "kgsl",
    "leds",
    "net",
    "nvme",
    "power_supply",
    "regulator",
    "rfkill",
    "sensors",
    "soc",
    "sound",
    "video4linux",
    "watchdog",
];

fn numbered(name: &str, prefix: &str) -> bool {
    name.strip_prefix(prefix)
        .is_some_and(|s| !s.is_empty() && s.bytes().all(|c| c.is_ascii_digit()))
}

fn identifier(kind: &str, name: String, index: usize) -> String {
    // 部分核心的實體位址或匯流排出廠序號會直接出現在節點名稱。
    let mac = name
        .split(':')
        .filter(|s| s.len() == 2 && s.bytes().all(|c| c.is_ascii_hexdigit()))
        .count()
        >= 6;
    let address_name = ["enx", "wlx"].iter().any(|prefix| {
        name.strip_prefix(prefix)
            .is_some_and(|s| s.len() == 12 && s.bytes().all(|c| c.is_ascii_hexdigit()))
    });
    if mac || address_name || kind == "w1" {
        format!("{kind}-{index}")
    } else {
        name
    }
}

fn visit_at(root: &Path, on_device: &mut dyn FnMut(&Device) -> Result<()>) -> Result<Vec<Device>> {
    #[cfg(target_os = "linux")]
    let fd_paths = Path::new("/proc/self/fd").is_dir();
    let resolve = |path: &Path| -> io::Result<PathBuf> {
        #[cfg(target_os = "linux")]
        if fd_paths {
            use std::os::{fd::AsRawFd, unix::fs::OpenOptionsExt};
            // O_PATH 讓核心一次跟隨匯流排與類別的多層連結，一般使用者也能查詢。
            match File::options()
                .read(true)
                .custom_flags(libc::O_PATH)
                .open(path)
            {
                Ok(file) => {
                    if let Ok(real) = fs::read_link(format!("/proc/self/fd/{}", file.as_raw_fd()))
                        && real.is_absolute()
                        && !real.as_os_str().as_encoded_bytes().ends_with(b" (deleted)")
                    {
                        return Ok(real);
                    }
                }
                Err(err) if err.kind() == io::ErrorKind::NotFound => return Err(err),
                _ => {}
            }
        }
        fs::canonicalize(path)
    };
    let root = resolve(root).context("無法存取 Linux sysfs")?;
    let bus_dir = root.join("bus");
    fs::read_dir(&bus_dir).context("無法讀取 Linux 硬體匯流排")?;
    let physical = root.join("devices");
    let virtual_root = physical.join("virtual");
    let mut nodes: BTreeMap<PathBuf, Device> = BTreeMap::new();
    let board_rows = board(&root);
    if let Some(row) = &board_rows {
        on_device(row)?;
    }
    for bus_path in entries(&bus_dir) {
        let bus = basename(&bus_path);
        for (i, path) in entries(&bus_path.join("devices")).into_iter().enumerate() {
            let Ok(real) = resolve(&path) else {
                continue;
            };
            if !real.starts_with(&physical) || real.starts_with(&virtual_root) {
                continue;
            }
            if let std::collections::btree_map::Entry::Vacant(entry) = nodes.entry(real) {
                on_device(entry.insert(describe(
                    &bus,
                    identifier(&bus, basename(&path), i),
                    &path,
                )))?;
            }
        }
    }
    // 某些核心只在 devices 發佈 SoC 或 CPU 節點，不會另外建立 bus/class 連結。
    for (directory, kind) in [("", "soc"), ("system/soc", "soc"), ("system/cpu", "cpu")] {
        for path in entries(&physical.join(directory)) {
            let id = basename(&path);
            if numbered(&id, kind)
                && let Ok(real) = resolve(&path)
                && real.starts_with(&physical)
                && !real.starts_with(&virtual_root)
            {
                if let std::collections::btree_map::Entry::Vacant(entry) = nodes.entry(real) {
                    on_device(entry.insert(describe(kind, id, &path)))?;
                }
            }
        }
    }
    for class in CLASSES {
        for (i, path) in entries(&root.join("class").join(class))
            .into_iter()
            .enumerate()
        {
            let id = basename(&path);
            if (*class == "input" && !numbered(&id, "input"))
                || (*class == "sound" && !numbered(&id, "card"))
                || (*class == "drm" && !numbered(&id, "card"))
                || (*class == "kgsl" && !numbered(&id, "kgsl-3d") && !numbered(&id, "kgsl-2d"))
                || (*class == "block" && path.join("partition").exists())
            {
                continue;
            }
            let Ok(real) = resolve(&path) else {
                continue;
            };
            if !real.starts_with(&physical) || nodes.contains_key(&real) {
                continue;
            }
            let mut backing = resolve(&path.join("device")).ok().filter(|p| {
                p.is_dir() && p.starts_with(&physical) && !p.starts_with(&virtual_root)
            });
            if *class == "net" && backing.is_none() {
                backing = resolve(&path.join("phy80211/device")).ok().filter(|p| {
                    p.is_dir() && p.starts_with(&physical) && !p.starts_with(&virtual_root)
                });
            }
            // Android 部分實體電源、SoC 與 GPU 只在 class 發佈。
            if real.starts_with(&virtual_root)
                && backing.is_none()
                && !matches!(*class, "power_supply" | "soc" | "kgsl")
            {
                continue;
            }
            let id = identifier(class, id, i);
            let mut info = describe(class, id.clone(), &path);
            #[cfg(target_os = "linux")]
            if *class == "net"
                && root == Path::new("/sys")
                && let Some((driver, version, firmware)) = network_driver(&basename(&path))
            {
                if info.driver.is_empty() {
                    info.driver = driver.clone();
                }
                if info.driver == driver && info.driver_version.is_empty() {
                    info.driver_version = version;
                }
                if info.firmware_version.is_empty() {
                    info.firmware_version = firmware;
                }
            }
            if let Some(parent) = backing.as_ref().and_then(|p| nodes.get_mut(p))
                && (!info.graphics_adapter || parent.graphics_adapter)
                && (parent.driver.is_empty()
                    || info.driver.is_empty()
                    || info.driver == parent.driver)
                && (parent.driver_version.is_empty()
                    || info.driver_version.is_empty()
                    || info.driver_version == parent.driver_version)
                && (parent.hardware_version.is_empty()
                    || info.hardware_version.is_empty()
                    || info.hardware_version == parent.hardware_version)
                && (parent.firmware_version.is_empty()
                    || info.firmware_version.is_empty()
                    || info.firmware_version == parent.firmware_version)
            {
                if parent.driver.is_empty() {
                    parent.driver = info.driver;
                }
                if parent.driver_version.is_empty() {
                    parent.driver_version = info.driver_version;
                }
                if parent.hardware_version.is_empty() {
                    parent.hardware_version = info.hardware_version;
                }
                if parent.firmware_version.is_empty() {
                    parent.firmware_version = info.firmware_version;
                }
                if !info.name.is_empty() && info.name != id && !parent.name.contains(&info.name) {
                    parent
                        .name
                        .push_str(&format!(" [{class}/{id} {}]", info.name));
                } else {
                    parent.name.push_str(&format!(" [{class}/{id}]"));
                }
                on_device(parent)?;
                continue;
            }
            if info.driver.is_empty()
                && let Some(p) = backing
            {
                let binding = p.join("driver");
                info.driver = fs::read_link(&binding)
                    .map(|p| basename(&p))
                    .unwrap_or_default();
                info.driver_version =
                    Attributes::direct(&binding).version(&["module/version", "version"]);
            }
            on_device(&info)?;
            nodes.insert(real, info);
        }
    }
    let mut rows: Vec<_> = nodes.into_values().collect();
    rows.extend(board_rows);
    rows.sort_by(|a, b| {
        (a.bus != "system", &a.bus, &a.id).cmp(&(b.bus != "system", &b.bus, &b.id))
    });
    Ok(rows)
}

pub fn collect() -> Result<Vec<Device>> {
    visit(|_| Ok(()))
}

/// 匯出目前的硬體清單。擷取時間由呼叫端提供，便於比較兩份報告。
pub fn write_report(
    mut out: impl Write,
    devices: &[Device],
    language: &str,
    captured: chrono::DateTime<chrono::Utc>,
) -> Result<()> {
    let locale = crate::LANGUAGES
        .iter()
        .position(|&tag| tag == language)
        .context("硬體報告語言不符")?;
    let (title, time, count, columns) = [
        (
            "Hardware report", "Captured (UTC)", "Devices",
            "Device | Device ID | Hardware revision | Firmware | Driver | Driver version",
        ),
        (
            "硬體報告", "擷取時間（UTC）", "裝置數量",
            "裝置 | 裝置識別碼 | 硬體版本 | 韌體版本 | 驅動程式 | 驅動版本",
        ),
        (
            "ハードウェアレポート", "取得日時（UTC）", "デバイス数",
            "デバイス | デバイス ID | ハードウェアリビジョン | ファームウェア | ドライバー | ドライバーバージョン",
        ),
        (
            "하드웨어 보고서", "수집 시각(UTC)", "장치 수",
            "장치 | 장치 ID | 하드웨어 버전 | 펌웨어 | 드라이버 | 드라이버 버전",
        ),
    ][locale];
    let captured = captured.to_rfc3339_opts(chrono::SecondsFormat::Secs, true);
    writeln!(out, "# {title}\n\n{time} · {captured}\n\n{count} · {}", devices.len())?;
    let mut groups = BTreeMap::<_, Vec<&Device>>::new();
    for device in devices {
        groups
            .entry((device.bus != "system", device.bus.as_str()))
            .or_default()
            .push(device);
    }
    for ((_, bus), mut rows) in groups {
        rows.sort_by(|a, b| a.id.cmp(&b.id));
        writeln!(
            out, "\n## {}\n\n| {columns} |\n| --- | --- | --- | --- | --- | --- |",
            markdown_field(bus)
        )?;
        for row in rows {
            write!(out, "|")?;
            for value in [
                &row.name,
                &row.id,
                &row.hardware_version,
                &row.firmware_version,
                &row.driver,
                &row.driver_version,
            ] {
                write!(out, " {} |", markdown_field(value))?;
            }
            writeln!(out)?;
        }
    }
    Ok(())
}

fn markdown_field(value: &str) -> String {
    if value.is_empty() {
        return "—".into();
    }
    let mut text = String::with_capacity(value.len());
    for ch in value.chars() {
        match ch {
            '<' => text.push_str("&lt;"),
            '>' => text.push_str("&gt;"),
            '&' => text.push_str("&amp;"),
            '\\' | '|' | '`' | '[' | ']' | '*' | '_' | '~' | '!' | '#' => {
                text.push('\\');
                text.push(ch);
            }
            _ if ch.is_control() => text.push(' '),
            _ => text.push(ch),
        }
    }
    text
}

pub fn visit(mut on_device: impl FnMut(&Device) -> Result<()>) -> Result<Vec<Device>> {
    let mut rows = visit_at(Path::new("/sys"), &mut on_device)?;
    if let Ok(file) = File::open("/proc/cpuinfo") {
        cpu::supplement(&mut rows, std::io::BufReader::new(file));
        for row in rows.iter().filter(|d| d.bus == "cpu") {
            on_device(row)?;
        }
    }
    Ok(rows)
}
#[cfg(test)]
fn collect_at(root: &Path) -> Result<Vec<Device>> {
    visit_at(root, &mut |_| Ok(()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn identifies_pci_and_kgsl_adapters_while_preserving_their_bus() -> Result<()> {
        let sys = tempfile::tempdir()?;
        let root = sys.path();
        let pci = root.join("bus/pci/devices");
        fs::create_dir_all(&pci)?;
        for (id, class) in [("0000:c5:00.0", "0x030000"), ("0000:c5:00.1", "0x040300")] {
            let device = root.join("devices").join(id);
            fs::create_dir_all(&device)?;
            fs::write(device.join("class"), class)?;
            std::os::unix::fs::symlink(device, pci.join(id))?;
        }
        let kgsl = root.join("class/kgsl");
        let adreno = root.join("devices/virtual/kgsl/kgsl-3d0");
        fs::create_dir_all(&kgsl)?;
        fs::create_dir_all(&adreno)?;
        fs::write(adreno.join("gpu_model"), "Adreno 506")?;
        std::os::unix::fs::symlink(adreno, kgsl.join("kgsl-3d0"))?;
        let drm = root.join("class/drm");
        fs::create_dir_all(&drm)?;
        let radeon = root.join("devices/0000:c5:00.0");
        let card = radeon.join("drm/card1");
        fs::create_dir_all(&card)?;
        fs::create_dir(radeon.join("drm/renderD128"))?;
        std::os::unix::fs::symlink(&radeon, card.join("device"))?;
        std::os::unix::fs::symlink(card, drm.join("card1"))?;
        let framebuffer = root.join("devices/platform/simple-framebuffer/drm/card0");
        fs::create_dir_all(&framebuffer)?;
        std::os::unix::fs::symlink(framebuffer, drm.join("card0"))?;
        let devices = collect_at(root)?;
        let adapters: Vec<_> = devices
            .iter()
            .filter(|device| device.graphics_adapter)
            .map(|device| (device.bus.as_str(), device.id.as_str()))
            .collect();
        assert_eq!(adapters, [("kgsl", "kgsl-3d0"), ("pci", "0000:c5:00.0")]);
        Ok(())
    }

    #[test]
    fn hardware_report_groups_and_escapes_device_text() -> Result<()> {
        let device = |bus: &str, id: &str, name: &str| Device {
            bus: bus.into(), graphics_adapter: false, id: id.into(), name: name.into(), hardware_version: "r2".into(),
            firmware_version: "".into(), driver: "drm_test".into(), driver_version: "1.2".into(),
        };
        let rows = [
            device("usb", "z", "USB <tag> | [連結]\n`code`"),
            device("system", "board", "主機板"),
            device("usb", "a", "USB & 音訊"),
        ];
        let captured = chrono::DateTime::from_timestamp(1_700_000_000, 0).unwrap();
        let mut bytes = Vec::new();
        write_report(&mut bytes, &rows, "zh-TW", captured)?;
        let md = String::from_utf8(bytes)?;
        assert!(md.starts_with("# 硬體報告\n") && md.contains("裝置數量 · 3"));
        assert!(md.find("## system").unwrap() < md.find("## usb").unwrap());
        assert_eq!(md.matches("\n## usb\n").count(), 1);
        let a = md.find("USB &amp; 音訊 | a").unwrap();
        let z = md.find("USB &lt;tag&gt; \\| \\[連結\\] \\`code\\` | z").unwrap();
        assert!(a < z && md.contains("| r2 | — | drm\\_test | 1.2 |"));
        for language in crate::LANGUAGES {
            write_report(io::sink(), &rows, language, captured)?;
        }
        Ok(())
    }
    use std::os::unix::fs::symlink;

    fn directory(p: &Path) {
        fs::create_dir_all(p).unwrap();
    }
    fn link(target: &Path, p: &Path) {
        directory(p.parent().unwrap());
        symlink(target, p).unwrap();
    }

    #[test]
    fn chained_aliases_resolve_once_and_stay_under_devices() {
        let tmp = tempfile::tempdir().unwrap();
        let root = tmp.path().join("sys");
        let devices = root.join("bus/test/devices");
        // 檔名本身可以含有 procfs 用來標記已刪除節點的後綴。
        let device = root.join("devices/card (deleted)");
        directory(&device);
        fs::write(device.join("model"), "測試卡").unwrap();
        link(
            Path::new("../devices/card (deleted)"),
            &root.join("aliases/card"),
        );
        link(Path::new("../../../aliases/card"), &devices.join("card0"));
        link(Path::new("card0"), &devices.join("card1"));
        directory(&tmp.path().join("outside"));
        link(&tmp.path().join("outside"), &devices.join("outside"));
        link(Path::new("unplugged"), &devices.join("missing"));

        let mut emitted = Vec::new();
        let rows = visit_at(&root, &mut |d| {
            emitted.push(d.id.clone());
            Ok(())
        })
        .unwrap();
        assert_eq!(emitted, ["card0"]);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].name, "測試卡");
    }

    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "需要 Linux 中支援 ETHTOOL_GDRVINFO 的網路介面"]
    fn read_network_driver_without_configuration_changes() {
        assert!(network_driver("").is_none());
        assert!(network_driver("an-interface-name-too-long").is_none());
        assert!(network_driver("absent-if-test").is_none());
        let (driver, version, firmware) = entries(Path::new("/sys/class/net"))
            .into_iter()
            .find_map(|path| network_driver(&basename(&path)))
            .expect("沒有介面公開驅動資訊");
        assert!(!driver.is_empty());
        eprintln!("網卡回報驅動 {driver}，驅動版本 {version:?}，韌體 {firmware:?}");
    }

    #[test]
    fn inventory_distinguishes_device_firmware_and_bound_driver() {
        let tmp = tempfile::tempdir().unwrap();
        let root = fs::canonicalize(tmp.path()).unwrap();
        let dev = root.join("devices/soc/usb1/1-2");
        let driver = root.join("bus/usb/drivers/test-driver");
        let module = root.join("module/test_module");
        for d in [&dev, &driver, &module] {
            directory(d);
        }
        fs::write(dev.join("product"), "USB\t控制器\n").unwrap();
        fs::write(dev.join("bcdDevice"), "0100\n").unwrap();
        fs::write(dev.join("firmware_version"), "R05\n").unwrap();
        fs::write(module.join("version"), "2.5\n").unwrap();
        fs::write(dev.join("serial"), "never-print-this").unwrap();
        fs::write(module.join("srcversion"), "not-a-version").unwrap();
        link(&module, &driver.join("module"));
        link(&driver, &dev.join("driver"));
        link(&dev, &root.join("bus/usb/devices/1-2"));

        let eth = dev.join("net/eth0");
        directory(&eth);
        link(&dev, &eth.join("device"));
        link(&eth, &root.join("class/net/eth0"));
        let virtual_net = root.join("devices/virtual/net/lo");
        directory(&virtual_net);
        link(&virtual_net, &root.join("class/net/lo"));
        let cell = root.join("devices/virtual/power_supply/battery");
        directory(&cell);
        link(&cell, &root.join("class/power_supply/battery"));
        let board = root.join("firmware/devicetree/base");
        directory(&board);
        fs::write(board.join("model"), b"Device Tree Board\0").unwrap();
        let rows = collect_at(&root).unwrap();
        assert_eq!(rows.len(), 3);
        assert_eq!(rows[0].id, "board");
        assert_eq!(rows[0].name, "Device Tree Board");
        let usb = rows.iter().find(|d| d.bus == "usb").unwrap();
        assert_eq!(usb.name, "USB 控制器 [net/eth0]");
        assert_eq!(usb.hardware_version, "bcdDevice 0100");
        assert_eq!(usb.firmware_version, "R05");
        assert_eq!(usb.driver, "test-driver");
        assert_eq!(usb.driver_version, "2.5");
        let battery = rows.iter().find(|d| d.bus == "power_supply").unwrap();
        assert!(battery.driver.is_empty() && battery.driver_version.is_empty());
        let json = serde_json::to_string(&rows).unwrap();
        assert!(!json.contains("never-print-this") && !json.contains("not-a-version"));

        fs::remove_file(module.join("version")).unwrap();
        let rows = collect_at(&root).unwrap();
        assert!(
            rows.iter()
                .find(|d| d.bus == "usb")
                .unwrap()
                .driver_version
                .is_empty()
        );
        assert_eq!(identifier("net", "enx001122334455".into(), 2), "net-2");
    }

    #[test]
    fn missing_versions_soc_emmc_battery_and_cpus() {
        let tmp = tempfile::tempdir().unwrap();
        let root = fs::canonicalize(tmp.path()).unwrap();
        let mmc = root.join("devices/storage/mmc0/mmc0:0001");
        directory(&mmc);
        for (file, value) in [
            ("hw_revision", "Unknown"),
            ("hwrev", "0x0"),
            ("fwrev", "0x14"),
            ("cid", "private-cid"),
        ] {
            fs::write(mmc.join(file), value).unwrap();
        }
        link(&mmc, &root.join("bus/mmc/devices/mmc0:0001"));
        let soc = root.join("devices/soc0");
        let legacy_soc = root.join("devices/system/soc/soc1");
        for path in [&soc, &legacy_soc] {
            directory(path);
            fs::write(path.join("machine"), "ARM SoC").unwrap();
            fs::write(path.join("revision"), "2.1").unwrap();
            fs::write(path.join("serial_number"), "private-soc").unwrap();
        }
        link(&soc, &root.join("bus/soc/devices/soc0"));
        let cpu = root.join("devices/system/cpu/cpu0");
        directory(&cpu.join("microcode"));
        fs::write(
            cpu.join("modalias"),
            "cpu:type:x86,ven0000fam0006mod00CF:feature:,0001",
        )
        .unwrap();
        fs::write(cpu.join("microcode/version"), "0x45").unwrap();
        directory(&root.join("devices/system/cpu/cpu1"));
        let charger = root.join("devices/charger");
        directory(&charger);
        link(&charger, &root.join("bus/platform/devices/charger"));
        let cell = charger.join("power_supply/BAT0");
        directory(&cell);
        fs::write(cell.join("model_name"), "Tablet Cell").unwrap();
        fs::write(cell.join("hardware_version"), "A3").unwrap();
        fs::write(cell.join("firmware_version"), "N/A").unwrap();
        link(&charger, &cell.join("device"));
        link(&cell, &root.join("class/power_supply/BAT0"));
        let rows = collect_at(&root).unwrap();
        let by_id = |id: &str| rows.iter().find(|d| d.id == id).unwrap();
        let card = by_id("mmc0:0001");
        assert_eq!(card.hardware_version, "0x0");
        assert_eq!(card.firmware_version, "0x14");
        assert_eq!(rows.iter().filter(|d| d.id == "soc0").count(), 1);
        assert_eq!(by_id("soc0").hardware_version, "2.1");
        assert_eq!(by_id("soc1").hardware_version, "2.1");
        assert_eq!(by_id("cpu0").name, "cpu:type:x86,ven0000fam0006mod00CF");
        assert_eq!(by_id("cpu0").firmware_version, "0x45");
        assert_eq!(by_id("cpu1").name, "cpu1");
        assert!(
            by_id("cpu1").hardware_version.is_empty() && by_id("cpu1").firmware_version.is_empty()
        );
        assert!(by_id("charger").name.contains("Tablet Cell"));
        assert_eq!(by_id("charger").hardware_version, "A3");
        assert!(by_id("charger").firmware_version.is_empty());
        let json = serde_json::to_string(&rows).unwrap();
        assert!(!json.contains("private-cid") && !json.contains("private-soc"));

        fs::write(charger.join("hardware_version"), "B8").unwrap();
        let rows = collect_at(&root).unwrap();
        assert_eq!(
            rows.iter()
                .find(|d| d.id == "charger")
                .unwrap()
                .hardware_version,
            "B8"
        );
        assert_eq!(
            rows.iter()
                .find(|d| d.id == "BAT0")
                .unwrap()
                .hardware_version,
            "A3"
        );
    }
}
