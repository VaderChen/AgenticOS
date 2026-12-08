use agenticos::monitor::smart_disk::{self, SmartDisk};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    fs::{self, OpenOptions},
    io::{self, Write},
    os::{
        fd::AsRawFd,
        unix::fs::{FileTypeExt, MetadataExt, OpenOptionsExt},
    },
    path::Path,
};

const PAGE: usize = 4;
const UI_DEVICES: usize = 256;
const SMART_BYTES: usize = 512;

#[repr(C)]
#[derive(Default)]
struct AdminCommand {
    opcode: u8,
    flags: u8,
    reserved: u16,
    nsid: u32,
    cdw2: u32,
    cdw3: u32,
    metadata: u64,
    address: u64,
    metadata_len: u32,
    data_len: u32,
    cdw10: u32,
    cdw11: u32,
    cdw12: u32,
    cdw13: u32,
    cdw14: u32,
    cdw15: u32,
    timeout_ms: u32,
    result: u32,
}
const SMART_IOCTL: libc::Ioctl = libc::_IOWR::<AdminCommand>(b'N' as _, 0x41);
const _: () = assert!(size_of::<AdminCommand>() == 72);

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(rename_all = "lowercase")]
enum Kind {
    Nvme,
    Emmc,
    Scsi,
}

impl Kind {
    const fn prefix(self) -> &'static str {
        match self {
            Self::Nvme => "nvme",
            Self::Emmc => "mmcblk",
            Self::Scsi => "sd",
        }
    }

    fn accepts_name(self, name: &str) -> bool {
        let Some(suffix) = name.strip_prefix(self.prefix()) else { return false };
        match self {
            Self::Scsi => (1..=8).contains(&suffix.len())
                && suffix.bytes().all(|byte| byte.is_ascii_lowercase()),
            _ => !(suffix.len() > 1 && suffix.starts_with('0'))
                && suffix.bytes().all(|byte| byte.is_ascii_digit())
                && suffix.parse::<u32>().is_ok(),
        }
    }

    fn matches_device(self, entry: &Path) -> bool {
        match self {
            Self::Nvme => entry.is_dir(),
            Self::Emmc => is_mmc(entry),
            Self::Scsi => fs::read_to_string(entry.join("device/type"))
                .is_ok_and(|value| matches!(value.trim(), "0" | "20")),
        }
    }
}

#[derive(Serialize)]
struct Smart {
    critical_warning: u8,
    temperature_kelvin: Option<u16>,
    available_spare_percent: u8,
    spare_threshold_percent: u8,
    percentage_used: u8,
    data_units_read: Option<String>,
    data_units_written: Option<String>,
    power_cycles: String,
    power_on_hours: String,
    unsafe_shutdowns: String,
    media_errors: String,
}

fn decode_smart(data: &[u8; SMART_BYTES]) -> Smart {
    let count = |offset| u128::from_le_bytes(data[offset..offset + 16].try_into().unwrap());
    let units = |offset| {
        let value = count(offset);
        (value != 0).then(|| value.to_string())
    };
    let temperature = u16::from_le_bytes([data[1], data[2]]);
    Smart {
        critical_warning: data[0],
        temperature_kelvin: (temperature != 0).then_some(temperature),
        available_spare_percent: data[3],
        spare_threshold_percent: data[4],
        percentage_used: data[5],
        data_units_read: units(32),
        data_units_written: units(48),
        power_cycles: count(112).to_string(),
        power_on_hours: count(128).to_string(),
        unsafe_shutdowns: count(144).to_string(),
        media_errors: count(160).to_string(),
    }
}

fn nvme_log(sys: &Path, dev: &Path) -> std::result::Result<Smart, ReadError> {
    let expected = fs::read_to_string(sys.join("dev"))?;
    let fd = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(dev)?;
    let meta = fd.metadata()?;
    let number = meta.rdev();
    let actual = format!("{}:{}", libc::major(number), libc::minor(number));
    if !meta.file_type().is_char_device() || expected.trim() != actual {
        return Err(ReadError::DeviceMismatch);
    }
    let mut data = [0; SMART_BYTES];
    let mut command = AdminCommand {
        opcode: 0x02, // Get Log Page，SMART / Health Information。
        nsid: u32::MAX,
        address: data.as_mut_ptr() as usize as u64,
        data_len: SMART_BYTES as u32,
        cdw10: ((SMART_BYTES as u32 / 4 - 1) << 16) | (1 << 15) | 0x02,
        timeout_ms: 2_000,
        ..AdminCommand::default()
    };
    // 保留非同步事件（RAE）。接收區和命令皆存活到同步 ioctl 回傳。
    match unsafe { libc::ioctl(fd.as_raw_fd(), SMART_IOCTL, &mut command) } {
        0 => Ok(decode_smart(&data)),
        n if n < 0 => Err(io::Error::last_os_error().into()),
        status => Err(ReadError::NvmeStatus { status }),
    }
}

#[derive(Serialize)]
struct Wear {
    code: u8,
    used_percent_range: Option<[u8; 2]>,
    exceeds_estimate: bool,
}

impl Wear {
    fn from_code(code: u8) -> Self {
        Self {
            code,
            used_percent_range: (1..=10)
                .contains(&code)
                .then(|| [(code - 1) * 10, code * 10]),
            exceeds_estimate: code == 11,
        }
    }
}

#[derive(Serialize)]
struct Emmc {
    life_time_a: Option<Wear>,
    life_time_b: Option<Wear>,
    pre_eol_code: Option<u8>,
    pre_eol_status: Option<&'static str>,
    life_time_error: Option<ReadError>,
    pre_eol_error: Option<ReadError>,
}

fn hex(token: &str) -> std::result::Result<u8, ReadError> {
    u8::from_str_radix(token.strip_prefix("0x").unwrap_or(token), 16)
        .map_err(|_| ReadError::InvalidValue)
}

fn emmc_health(card: &Path) -> Emmc {
    let life = fs::read_to_string(card.join("life_time"))
        .map_err(ReadError::from)
        .and_then(|text| {
            let mut codes = text.split_whitespace();
            match (codes.next(), codes.next(), codes.next()) {
                (Some(a), Some(b), None) => {
                    Ok([Wear::from_code(hex(a)?), Wear::from_code(hex(b)?)])
                }
                _ => Err(ReadError::InvalidValue),
            }
        });
    let (life_time_a, life_time_b, life_time_error) = match life {
        Ok([a, b]) => (Some(a), Some(b), None),
        Err(e) => (None, None, Some(e)),
    };
    let pre_eol = fs::read_to_string(card.join("pre_eol_info"))
        .map_err(ReadError::from)
        .and_then(|text| hex(text.trim()));
    let (pre_eol_code, pre_eol_error) = match pre_eol {
        Ok(code) => (Some(code), None),
        Err(e) => (None, Some(e)),
    };
    Emmc {
        life_time_a,
        life_time_b,
        life_time_error,
        pre_eol_code,
        pre_eol_error,
        pre_eol_status: match pre_eol_code {
            Some(1) => Some("normal"),
            Some(2) => Some("warning"),
            Some(3) => Some("urgent"),
            _ => None,
        },
    }
}

#[derive(Serialize)]
#[serde(tag = "reason", rename_all = "snake_case")]
enum ReadError {
    PermissionDenied,
    NotFound,
    DeviceMismatch,
    InvalidValue,
    SmartctlMissing,
    Standby,
    PowerUnknown,
    SmartUnsupported,
    NvmeStatus { status: i32 },
    Io { errno: Option<i32> },
}

impl From<smart_disk::Error> for ReadError {
    fn from(error: smart_disk::Error) -> Self {
        use smart_disk::Error;
        match error {
            Error::Io(error) => error.into(),
            Error::DeviceChanged => Self::DeviceMismatch,
            Error::ToolMissing => Self::SmartctlMissing,
            Error::Sleeping => Self::Standby,
            Error::PowerUnknown => Self::PowerUnknown,
            Error::Unsupported => Self::SmartUnsupported,
            Error::QueryFailed => Self::Io { errno: None },
        }
    }
}

impl From<io::Error> for ReadError {
    fn from(error: io::Error) -> Self {
        match error.kind() {
            io::ErrorKind::NotFound => Self::NotFound,
            io::ErrorKind::PermissionDenied => Self::PermissionDenied,
            _ => Self::Io {
                errno: error.raw_os_error(),
            },
        }
    }
}

#[derive(Serialize)]
struct Row {
    device: String,
    kind: Kind,
    #[serde(skip_serializing_if = "Option::is_none")]
    smart: Option<Smart>,
    #[serde(skip_serializing_if = "Option::is_none")]
    emmc: Option<Emmc>,
    #[serde(skip_serializing_if = "Option::is_none")]
    smartctl: Option<SmartDisk>,
    #[serde(skip_serializing_if = "Option::is_none")]
    error: Option<ReadError>,
}

#[derive(Serialize)]
struct Report {
    devices: Vec<Row>,
    next_cursor: Option<usize>,
}

fn wear_text(wear: Option<&Wear>) -> String {
    match wear {
        Some(wear) if wear.exceeds_estimate => "超過預估壽命".into(),
        Some(Wear {
            used_percent_range: Some([from, to]),
            ..
        }) => format!("{from}–{to}%"),
        _ => "未知".into(),
    }
}

fn is_mmc(path: &Path) -> bool {
    fs::read_to_string(path.join("device/type")).is_ok_and(|text| text.trim() == "MMC")
}

fn selected(sys: &Path, selector: &str) -> Result<Vec<(Kind, String)>> {
    let mut devices = Vec::new();
    for (kinds, class) in [
        (&[Kind::Nvme][..], "class/nvme"),
        (&[Kind::Emmc, Kind::Scsi][..], "class/block"),
    ] {
        let class = sys.join(class);
        if selector != "all" {
            if let Some(&kind) = kinds.iter().find(|kind| kind.accepts_name(selector)) {
                if kind.matches_device(&class.join(selector)) {
                    return Ok(vec![(kind, selector.into())]);
                }
                bail!("找不到相符的整顆磁碟或 NVMe 控制器");
            }
            continue;
        }
        let entries = match fs::read_dir(&class) {
            Ok(entries) => entries,
            Err(e) if e.kind() == io::ErrorKind::NotFound => continue,
            Err(e) => return Err(e.into()),
        };
        for entry in entries {
            let entry = entry?;
            if let Ok(name) = entry.file_name().into_string()
                && let Some(&kind) = kinds.iter().find(|kind| kind.accepts_name(&name))
                && kind.matches_device(&entry.path())
            {
                devices.push((kind, name));
            }
        }
    }
    ensure!(selector == "all", "請指定 all、nvmeN、mmcblkN 或 sda 等整顆磁碟");
    devices.sort_unstable_by(|(a_kind, a), (b_kind, b)| {
        (a_kind, a.len(), a).cmp(&(b_kind, b.len(), b))
    });
    Ok(devices)
}

fn read(sys: &Path, dev: &Path, selector: &str, cursor: usize) -> Result<Report> {
    ensure!(selector == "all" || cursor == 0, "只在查詢 all 時使用分頁");
    let devices = selected(sys, selector)?;
    let total = devices.len();
    let start = cursor.min(total);
    let end = (start + PAGE).min(total);
    let devices = devices[start..end]
        .iter()
        .map(|(kind, device)| inspect(sys, dev, *kind, device))
        .collect::<Vec<_>>();
    Ok(Report {
        devices,
        next_cursor: (total > end).then_some(end),
    })
}

fn inspect(sys: &Path, dev: &Path, kind: Kind, device: &str) -> Row {
    let mut row = Row {
        device: device.into(),
        kind,
        smart: None,
        emmc: None,
        smartctl: None,
        error: None,
    };
    match kind {
        Kind::Nvme => match nvme_log(
            &sys.join("class/nvme").join(&row.device),
            &dev.join(&row.device),
        ) {
            Ok(smart) => row.smart = Some(smart),
            Err(error) => row.error = Some(error),
        },
        Kind::Emmc => {
            row.emmc = Some(emmc_health(
                &sys.join("class/block").join(&row.device).join("device"),
            ));
        }
        Kind::Scsi => match smart_disk::read(
            &sys.join("class/block").join(device), &dev.join(device),
        ) {
            Ok(smart) => row.smartctl = Some(smart),
            Err(error) => row.error = Some(error.into()),
        },
    }
    row
}

fn ui_field(out: &mut impl Write, key: &str, value: impl std::fmt::Display) -> io::Result<()> {
    writeln!(out, "M\t{key}\t\t{value}\t")
}

fn ui_wear(wear: Option<&Wear>) -> String {
    match wear {
        Some(wear) if wear.exceeds_estimate => "exceeded".into(),
        Some(Wear {
            used_percent_range: Some([low, high]),
            ..
        }) => format!("{low}–{high}%"),
        _ => "unknown".into(),
    }
}

fn ui_error(error: &ReadError) -> &'static str {
    match error {
        ReadError::PermissionDenied => "permission",
        ReadError::NotFound => "missing",
        ReadError::SmartctlMissing => "smartctl_missing",
        ReadError::Standby => "standby",
        ReadError::PowerUnknown => "power_unknown",
        ReadError::SmartUnsupported => "smart_unsupported",
        _ => "unavailable",
    }
}

fn ui_reserve(card: &Emmc) -> &'static str {
    match (card.pre_eol_status, &card.pre_eol_error) {
        (Some("normal"), _) => "ok",
        (Some("warning"), _) => "warning",
        (Some("urgent"), _) => "critical",
        (_, Some(ReadError::PermissionDenied)) => "permission",
        _ => "unknown",
    }
}

fn ui_device(out: &mut impl Write, row: &Row) -> io::Result<()> {
    let kind = match row.kind {
        Kind::Nvme => "NVMe",
        Kind::Emmc => "eMMC",
        Kind::Scsi => row.smartctl.as_ref().map_or("SMART", |smart| smart.protocol),
    };
    let state = match (&row.smart, &row.emmc, &row.error) {
        (Some(smart), _, _) if smart.critical_warning != 0 => "warning",
        (Some(smart), _, _) if smart.percentage_used >= 100 => "worn",
        (Some(_), _, _) => "quiet",
        (_, Some(card), _) => {
            let reserve = ui_reserve(card);
            let worn = [card.life_time_a.as_ref(), card.life_time_b.as_ref()]
                .into_iter()
                .flatten()
                .any(|wear| wear.exceeds_estimate);
            if worn && !matches!(reserve, "critical" | "warning") {
                "worn"
            } else {
                reserve
            }
        }
        (_, _, Some(error)) => ui_error(error),
        _ => row.smartctl.as_ref().map_or("unknown", SmartDisk::state),
    };
    writeln!(
        out,
        "M\titem\t{}\t{kind}\t{}\t{state}",
        row.device, row.device
    )?;
    if let Some(smart) = &row.smart {
        ui_field(out, "wear", format_args!("{}%", smart.percentage_used))?;
        ui_field(
            out,
            "spare",
            format_args!("{}%", smart.available_spare_percent),
        )?;
        ui_field(
            out,
            "spare_limit",
            format_args!("{}%", smart.spare_threshold_percent),
        )?;
        let temperature = smart.temperature_kelvin.map_or_else(
            || "unknown".into(),
            |k| format!("{:.1} °C", f64::from(k) - 273.15),
        );
        ui_field(out, "temperature", temperature)?;
        ui_field(
            out,
            "smart_warning",
            format_args!("0x{:02X}", smart.critical_warning),
        )?;
        ui_field(out, "media_errors", &smart.media_errors)?;
        ui_field(out, "power_hours", &smart.power_on_hours)?;
        ui_field(out, "power_cycles", &smart.power_cycles)?;
        ui_field(out, "unsafe_shutdowns", &smart.unsafe_shutdowns)?;
    } else if let Some(card) = &row.emmc {
        ui_field(out, "wear_a", ui_wear(card.life_time_a.as_ref()))?;
        ui_field(out, "wear_b", ui_wear(card.life_time_b.as_ref()))?;
        ui_field(out, "reserve_state", ui_reserve(card))?;
    } else if let Some(smart) = &row.smartctl {
        if let Some(value) = smart.temperature_celsius {
            ui_field(out, "temperature", format_args!("{value} °C"))?;
        }
        if let Some(value) = smart.percentage_used {
            ui_field(out, "wear", format_args!("{value}%"))?;
        }
        for (field, value) in [
            ("power_hours", smart.power_on_hours),
            ("power_cycles", smart.power_cycles),
            ("reallocated_sectors", smart.reallocated_sectors),
            ("pending_sectors", smart.pending_sectors),
            ("uncorrectable_sectors", smart.uncorrectable_sectors),
            ("grown_defects", smart.grown_defects),
            ("media_errors", smart.media_errors),
        ] {
            if let Some(value) = value {
                ui_field(out, field, value)?;
            }
        }
        if smart.partial {
            ui_field(out, "health_query", "partial")?;
        }
    } else {
        ui_field(out, "health_query", state)?;
    }
    Ok(())
}

fn ui_events(sys: &Path, dev: &Path, out: &mut impl Write) -> Result<()> {
    writeln!(out, "BEGIN")?;
    out.flush()?;
    let devices = selected(sys, "all")?;
    for (kind, device) in devices.iter().take(UI_DEVICES) {
        ui_device(out, &inspect(sys, dev, *kind, device))?;
        out.flush()?;
    }
    if devices.len() > UI_DEVICES {
        writeln!(out, "LIMIT")?;
    }
    writeln!(out, "END")?;
    out.flush()?;
    Ok(())
}

pub(super) fn print(args: &[String]) -> Result<()> {
    if args == ["--ui-events"] {
        let mut out = io::BufWriter::new(io::stdout().lock());
        return ui_events(Path::new("/sys"), Path::new("/dev"), &mut out);
    }
    let json = args.last().is_some_and(|arg| arg == "--json");
    let args = &args[..args.len() - usize::from(json)];
    let (selector, cursor) = match args {
        [] => ("all", 0),
        [device] => (device.as_str(), 0),
        [device, cursor] => (device.as_str(), cursor.parse().context("分頁位置無效")?),
        _ => bail!("用法：agenticos-monitor storage-health [all|nvmeN|mmcblkN|sda [CURSOR]] [--json]"),
    };
    let report = read(Path::new("/sys"), Path::new("/dev"), selector, cursor)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        if report.devices.is_empty() {
            println!("目前環境沒有可列出的磁碟。");
        }
        for row in &report.devices {
            if let Some(smart) = &row.smart {
                let temperature = smart.temperature_kelvin.map_or_else(
                    || "未知".into(),
                    |k| format!("{:.2} °C", f64::from(k) - 273.15),
                );
                println!(
                    "{}\t磨耗 {}%\t備援 {}%（門檻 {}%）\t溫度 {temperature}\t警告 0x{:02x}\t媒體錯誤 {}\t通電 {} 小時",
                    row.device,
                    smart.percentage_used,
                    smart.available_spare_percent,
                    smart.spare_threshold_percent,
                    smart.critical_warning,
                    smart.media_errors,
                    smart.power_on_hours
                );
            } else if let Some(card) = &row.emmc {
                let reserve = match card.pre_eol_status {
                    Some("normal") => "正常",
                    Some("warning") => "警告",
                    Some("urgent") => "緊急",
                    _ => "未知",
                };
                println!(
                    "{}\t磨耗 A {}\t磨耗 B {}\t備援區 {reserve}",
                    row.device,
                    wear_text(card.life_time_a.as_ref()),
                    wear_text(card.life_time_b.as_ref())
                );
            } else if let Some(smart) = &row.smartctl {
                let state = match smart.state() {
                    "critical" => "SMART 回報異常",
                    "warning" => "警告",
                    "worn" => "預估壽命已用盡",
                    "partial" => "部分資料",
                    "quiet" => "無 SMART 警告",
                    _ => "未知",
                };
                println!("{}\t{}\t{state}", row.device, smart.protocol);
                if let Some(temperature) = smart.temperature_celsius {
                    println!("溫度\t{temperature} °C");
                }
                if let Some(wear) = smart.percentage_used {
                    println!("預估已耗壽命\t{wear}%");
                }
                for (label, value) in [
                    ("通電時數", smart.power_on_hours),
                    ("通電次數", smart.power_cycles),
                    ("重配置磁區", smart.reallocated_sectors),
                    ("待重配置磁區", smart.pending_sectors),
                    ("無法修正磁區", smart.uncorrectable_sectors),
                    ("新增缺陷", smart.grown_defects),
                    ("媒體錯誤", smart.media_errors),
                ] {
                    if let Some(value) = value {
                        println!("{label}\t{value}");
                    }
                }
            } else if let Some(ReadError::Standby) = &row.error {
                println!("{}\t磁碟休眠，已略過讀取", row.device);
            } else if let Some(error) = &row.error {
                println!("{}\t讀取失敗 {}", row.device, serde_json::to_string(error)?);
            }
        }
        if let Some(next) = report.next_cursor {
            println!("下一頁  agenticos-monitor storage-health all {next}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn storage_ui_stream_keeps_each_device_and_its_health_separate() -> Result<()> {
        let root = tempfile::tempdir()?;
        let sys = root.path();
        let nvme = sys.join("class/nvme/nvme0");
        let mmc = sys.join("class/block/mmcblk0/device");
        fs::create_dir_all(&nvme)?;
        fs::create_dir_all(&mmc)?;
        fs::write(nvme.join("dev"), "242:0\n")?;
        fs::write(mmc.join("type"), "MMC\n")?;
        fs::write(mmc.join("life_time"), "0x0b 0x02\n")?;
        fs::write(mmc.join("pre_eol_info"), "0x01\n")?;
        let mut out = Vec::new();
        ui_events(sys, &sys.join("dev"), &mut out)?;
        let output = String::from_utf8(out)?;
        assert_eq!(
            output,
            concat!(
                "BEGIN\n",
                "M\titem\tnvme0\tNVMe\tnvme0\tmissing\n",
                "M\thealth_query\t\tmissing\t\n",
                "M\titem\tmmcblk0\teMMC\tmmcblk0\tworn\n",
                "M\twear_a\t\texceeded\t\n",
                "M\twear_b\t\t10–20%\t\n",
                "M\treserve_state\t\tok\t\n",
                "END\n"
            )
        );
        Ok(())
    }

    #[test]
    fn smart_preserves_unknown_temperature_and_full_width_counters() {
        let mut log = [0; SMART_BYTES];
        log[0] = 0x12;
        log[3..6].copy_from_slice(&[97, 10, 106]);
        log[48..64].copy_from_slice(&u128::MAX.to_le_bytes());
        log[128..144].copy_from_slice(&77_u128.to_le_bytes());
        log[160..176].copy_from_slice(&9_u128.to_le_bytes());
        let smart = decode_smart(&log);
        assert_eq!(smart.temperature_kelvin, None);
        assert_eq!(smart.data_units_read, None);
        assert_eq!(smart.data_units_written, Some(u128::MAX.to_string()));
        assert_eq!(smart.percentage_used, 106);
        assert_eq!(smart.critical_warning, 0x12);
        assert_eq!(smart.power_on_hours, "77");
        assert_eq!(smart.media_errors, "9");
    }

    #[test]
    fn emmc_pages_exclude_sd_and_partitions_and_keep_partial_data() -> Result<()> {
        let root = tempfile::tempdir()?;
        let sys = root.path().join("sys");
        let dev = root.path().join("dev");
        let class = sys.join("class/block");
        for (index, card_type) in [
            ("0", "SD"),
            ("1", "MMC"),
            ("2", "MMC"),
            ("3", "MMC"),
            ("4", "MMC"),
            ("10", "MMC"),
            ("1p1", "MMC"),
        ] {
            let device = class.join(format!("mmcblk{index}/device"));
            fs::create_dir_all(&device)?;
            fs::write(device.join("type"), card_type)?;
        }
        let card = class.join("mmcblk1/device");
        fs::write(card.join("life_time"), "0x04 0x0b\n")?;
        fs::write(card.join("pre_eol_info"), "02\n")?;
        let page = read(&sys, &dev, "all", 0)?;
        assert_eq!(page.next_cursor, Some(4));
        assert_eq!(page.devices[0].device, "mmcblk1");
        let emmc = page.devices[0].emmc.as_ref().unwrap();
        assert_eq!(
            emmc.life_time_a.as_ref().unwrap().used_percent_range,
            Some([30, 40])
        );
        assert!(emmc.life_time_b.as_ref().unwrap().exceeds_estimate);
        assert_eq!(emmc.pre_eol_status, Some("warning"));
        let page = read(&sys, &dev, "all", 4)?;
        assert_eq!(page.devices[0].device, "mmcblk10");
        assert_eq!(page.next_cursor, None);
        fs::write(card.join("life_time"), "0x00 broken\n")?;
        let page = read(&sys, &dev, "mmcblk1", 0)?;
        let emmc = page.devices[0].emmc.as_ref().unwrap();
        assert!(matches!(
            emmc.life_time_error,
            Some(ReadError::InvalidValue)
        ));
        assert_eq!(emmc.pre_eol_status, Some("warning"));
        assert!(read(&sys, &dev, "mmcblk0", 0).is_err());
        assert!(read(&sys, &dev, "../nvme0", 0).is_err());
        assert!(read(&sys, &dev, "mmcblk1", 1).is_err());
        assert!(read(&sys, &dev, "nvme0n1", 0).is_err());
        Ok(())
    }

    #[test]
    fn mismatched_device_node_cannot_receive_nvme_ioctls() -> Result<()> {
        let root = tempfile::tempdir()?;
        fs::write(root.path().join("dev"), "0:0\n")?;
        let fake = root.path().join("nvme0");
        fs::write(&fake, b"regular file")?;
        assert!(matches!(
            nvme_log(root.path(), &fake),
            Err(ReadError::DeviceMismatch)
        ));
        Ok(())
    }

    #[test]
    fn includes_whole_scsi_disks_without_partitions_tapes_or_aliases() -> Result<()> {
        let root = tempfile::tempdir()?;
        let sys = root.path();
        let class = sys.join("class/block");
        for (name, kind) in [
            ("sda1", "0"), ("sda", "0"), ("sdaa", "0"),
            ("sdz", "20"), ("sdb", "1"), ("xvda", "0"),
        ] {
            let device = class.join(name).join("device");
            fs::create_dir_all(&device)?;
            fs::write(device.join("type"), kind)?;
        }
        let report = read(sys, &sys.join("dev"), "all", 0)?;
        let names: Vec<_> = report.devices.iter().map(|row| row.device.as_str()).collect();
        assert_eq!(names, ["sda", "sdz", "sdaa"]);
        assert!(report.devices.iter().all(|row| matches!(row.error, Some(ReadError::NotFound))));
        assert!(read(sys, &sys.join("dev"), "sda1", 0).is_err());
        assert!(read(sys, &sys.join("dev"), "/dev/sda", 0).is_err());
        assert!(read(sys, &sys.join("dev"), "sda", 1).is_err());
        Ok(())
    }
}
