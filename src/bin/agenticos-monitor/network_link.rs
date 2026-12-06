//! 從 Linux sysfs 取得網路介面的鏈路狀態。
use anyhow::{Context, Result, bail, ensure};
use rustix::fd::OwnedFd;
use rustix::fs::{AtFlags, Mode, OFlags, open, openat, statat};
use rustix::io::Errno;
use serde::Serialize;
use std::{fs, io::Read, path::Path, str::FromStr};

const PAGE_SIZE: usize = 12;
const WIFI_LINK_STATE: &str = "/run/agenticos-wifi-link";
const USAGE: &str =
    "用法：agenticos-monitor network-link [--interface IFACE | --cursor N] [--json]";

#[derive(Serialize)]
struct Link {
    interface: String,
    ifindex: u32,
    wireless: bool,
    admin_up: Option<bool>,
    operstate: Option<String>,
    carrier: Option<bool>,
    speed_mbps: Option<u32>,
    duplex: Option<&'static str>,
    mtu: Option<u32>,
    carrier_changes: Option<u32>,
    carrier_up_count: Option<u32>,
    carrier_down_count: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    wifi_radio: Option<WifiRadio>,
}

#[derive(Debug, PartialEq, Eq, Serialize)]
struct WifiRadio {
    frequency_mhz: Option<u32>,
    band_ghz: Option<String>,
    channel: Option<u32>,
    channel_width_mhz: Option<String>,
    signal_dbm: Option<i32>,
    noise_dbm: Option<i32>,
    tx_rate_mbps: Option<u32>,
    key_management: Option<String>,
}

#[derive(Serialize)]
struct Report {
    interfaces: Vec<Link>,
    total: usize,
    next_cursor: Option<usize>,
}

fn valid_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() < libc::IFNAMSIZ
        && !matches!(name, "." | "..")
        && !name.contains(['/', ':'])
        && !name
            .bytes()
            .any(|b| b.is_ascii_whitespace() || b.is_ascii_control())
}

fn parse_wifi_radio(record: &str, boot_seconds: u64) -> Option<(&str, WifiRadio)> {
    let fields: Vec<_> = record.strip_suffix('\n')?.splitn(12, '\t').collect();
    let [
        "v1",
        stamp,
        interface,
        frequency,
        band,
        channel,
        width,
        signal,
        noise,
        rate,
        key_mgmt,
    ] = fields.as_slice()
    else {
        return None;
    };
    if !valid_name(interface) || boot_seconds.checked_sub(stamp.parse().ok()?)? > 8 {
        return None;
    }
    let number = |s: &str, max: u32| s.parse::<u32>().ok().filter(|n| *n > 0 && *n <= max);
    let dbm = |s: &str| s.parse::<i32>().ok().filter(|n| (-127..=-1).contains(n));
    let band = matches!(*band, "2.4" | "4.9" | "5" | "6" | "60").then(|| (*band).to_owned());
    let width =
        matches!(*width, "20" | "40" | "80" | "80+80" | "160" | "320").then(|| (*width).to_owned());
    let key_management = (*key_mgmt != "-"
        && !key_mgmt.is_empty()
        && key_mgmt.len() <= 32
        && key_mgmt
            .bytes()
            .all(|b| b.is_ascii_uppercase() || b.is_ascii_digit() || b"_+/.-".contains(&b)))
    .then(|| (*key_mgmt).to_owned());
    Some((
        interface,
        WifiRadio {
            frequency_mhz: number(frequency, 99_999),
            band_ghz: band,
            channel: number(channel, 233),
            channel_width_mhz: width,
            signal_dbm: dbm(signal),
            noise_dbm: dbm(noise),
            tx_rate_mbps: number(rate, 99_999),
            key_management,
        },
    ))
}

fn add_wifi_radio(report: &mut Report) {
    if !report
        .interfaces
        .iter()
        .any(|row| row.wireless && row.carrier != Some(false))
    {
        return;
    }
    let Ok(mut file) = fs::File::open(WIFI_LINK_STATE) else {
        return;
    };
    let mut record = String::new();
    if (&mut file).take(257).read_to_string(&mut record).is_err() || record.len() > 256 {
        return;
    }
    let mut clock = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    // 使用和 /proc/uptime 相同、包含休眠時間的時基。
    if unsafe { libc::clock_gettime(libc::CLOCK_BOOTTIME, &mut clock) } != 0 || clock.tv_sec < 0 {
        return;
    }
    if let Some((name, radio)) = parse_wifi_radio(&record, clock.tv_sec as u64)
        && let Some(device) = report
            .interfaces
            .iter_mut()
            .find(|row| row.interface == name && row.wireless && row.carrier != Some(false))
    {
        device.wifi_radio = Some(radio);
    }
}

fn attribute(dir: &OwnedFd, name: &str) -> Option<String> {
    let fd = openat(
        dir,
        name,
        OFlags::RDONLY | OFlags::CLOEXEC | OFlags::NOFOLLOW | OFlags::NONBLOCK,
        Mode::empty(),
    )
    .ok()?;
    let mut value = String::new();
    fs::File::from(fd)
        .take(64)
        .read_to_string(&mut value)
        .ok()?;
    if value.len() >= 64 {
        return None;
    }
    let value = value.trim();
    (!value.is_empty() && !value.chars().any(char::is_control)).then(|| value.to_owned())
}

fn number<T: FromStr>(dir: &OwnedFd, name: &str) -> Option<T> {
    attribute(dir, name)?.parse().ok()
}

fn link(root: &Path, name: &str) -> Result<Option<Link>> {
    // 固定介面目錄，在重新命名或移除時避免拼入另一個同名介面的資料。
    let dir = match open(
        root.join(name),
        OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    ) {
        Ok(dir) => dir,
        Err(Errno::NOENT | Errno::NODEV | Errno::NOTDIR) => return Ok(None),
        Err(error) => return Err(error).with_context(|| format!("無法開啟網路介面 {name}")),
    };
    let Some(ifindex) = number(&dir, "ifindex").filter(|&index| index != 0) else {
        return Ok(None);
    };
    let wireless = ["phy80211", "wireless"]
        .iter()
        .any(|path| statat(&dir, *path, AtFlags::SYMLINK_NOFOLLOW).is_ok());
    let flags = attribute(&dir, "flags")
        .and_then(|value| u32::from_str_radix(value.strip_prefix("0x")?, 16).ok());
    Ok(Some(Link {
        interface: name.into(),
        ifindex,
        wireless,
        admin_up: flags.map(|flags| flags & libc::IFF_UP as u32 != 0),
        operstate: attribute(&dir, "operstate"),
        carrier: match number::<u8>(&dir, "carrier") {
            Some(0) => Some(false),
            Some(1) => Some(true),
            _ => None,
        },
        speed_mbps: number(&dir, "speed").filter(|&speed| speed > 0 && speed != u32::MAX),
        duplex: match attribute(&dir, "duplex").as_deref() {
            Some("full") => Some("full"),
            Some("half") => Some("half"),
            _ => None,
        },
        mtu: number(&dir, "mtu"),
        carrier_changes: number(&dir, "carrier_changes"),
        carrier_up_count: number(&dir, "carrier_up_count"),
        carrier_down_count: number(&dir, "carrier_down_count"),
        wifi_radio: None,
    }))
}

fn read(root: &Path, interface: Option<&str>, cursor: usize) -> Result<Report> {
    if let Some(interface) = interface {
        ensure!(valid_name(interface), "網路介面名稱無效");
        ensure!(cursor == 0, "指定網路介面時無須分頁");
        let interface = link(root, interface)?.context("找不到可讀取的網路介面")?;
        return Ok(Report {
            interfaces: vec![interface],
            total: 1,
            next_cursor: None,
        });
    }
    let mut names = Vec::new();
    for entry in fs::read_dir(root).context("無法列出 Linux 網路介面")? {
        if let Ok(name) = entry?.file_name().into_string()
            && valid_name(&name)
        {
            names.push(name);
        }
    }
    names.sort_unstable();
    let total = names.len();
    let start = cursor.min(total);
    let end = (start + PAGE_SIZE).min(total);
    let mut interfaces = Vec::with_capacity(end - start);
    for name in &names[start..end] {
        if let Some(row) = link(root, name)? {
            interfaces.push(row);
        }
    }
    Ok(Report {
        interfaces,
        total,
        next_cursor: (end < total).then_some(end),
    })
}

fn status(value: Option<bool>) -> &'static str {
    match value {
        Some(true) => "是",
        Some(false) => "否",
        None => "—",
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let (json, args) = match args {
        [flag, _] if flag == "--interface" => (false, args),
        [remaining @ .., flag] if flag == "--json" => (true, remaining),
        _ => (false, args),
    };
    let (interface, cursor) = match args {
        [] => (None, 0),
        [flag, name] if flag == "--interface" => (Some(name.as_str()), 0),
        [flag, value] if flag == "--cursor" => (None, value.parse().context("分頁位置無效")?),
        _ => bail!("{USAGE}"),
    };
    let mut report = read(Path::new("/sys/class/net"), interface, cursor)?;
    add_wifi_radio(&mut report);
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    let count = |value: Option<u32>| value.map_or_else(|| "—".into(), |value| value.to_string());
    println!("介面\t編號\t無線\t啟用\t運作狀態\t載波\t速率（Mbit/s）\t雙工\tMTU\t切換\t上線\t斷線");
    for row in &report.interfaces {
        let duplex = match row.duplex {
            Some("full") => "全雙工",
            Some("half") => "半雙工",
            _ => "—",
        };
        println!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{duplex}\t{}\t{}\t{}\t{}",
            row.interface,
            row.ifindex,
            status(Some(row.wireless)),
            status(row.admin_up),
            row.operstate.as_deref().unwrap_or("—"),
            status(row.carrier),
            count(row.speed_mbps),
            count(row.mtu),
            count(row.carrier_changes),
            count(row.carrier_up_count),
            count(row.carrier_down_count)
        );
    }
    for row in &report.interfaces {
        if let Some(radio) = &row.wifi_radio {
            let dbm = |value: Option<i32>| value.map_or_else(|| "—".into(), |v| v.to_string());
            println!("\n{} Wi-Fi 射頻資料", row.interface);
            println!(
                "頻段（GHz）\t頻道\t工作頻率（MHz）\t頻寬（MHz）\t訊號（dBm）\t雜訊（dBm）\t傳送速率（Mbit/s）\t金鑰管理"
            );
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                radio.band_ghz.as_deref().unwrap_or("—"),
                count(radio.channel),
                count(radio.frequency_mhz),
                radio.channel_width_mhz.as_deref().unwrap_or("—"),
                dbm(radio.signal_dbm),
                dbm(radio.noise_dbm),
                count(radio.tx_rate_mbps),
                radio.key_management.as_deref().unwrap_or("—")
            );
        }
    }
    if let Some(next) = report.next_cursor {
        println!("下一頁  agenticos-monitor network-link --cursor {next}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn radio_snapshot_handles_missing_measurements_and_expiry() {
        let record = "v1\t100\twlan0\t5955\t6\t1\t80+80\t-54\t0\t1200\tSAE\n";
        let (interface, radio) = parse_wifi_radio(record, 108).unwrap();
        assert_eq!(interface, "wlan0");
        assert_eq!(radio.frequency_mhz, Some(5955));
        assert_eq!(radio.band_ghz.as_deref(), Some("6"));
        assert_eq!(radio.channel, Some(1));
        assert_eq!(radio.channel_width_mhz.as_deref(), Some("80+80"));
        assert_eq!(radio.signal_dbm, Some(-54));
        assert_eq!(radio.noise_dbm, None);
        assert_eq!(radio.tx_rate_mbps, Some(1200));
        assert_eq!(radio.key_management.as_deref(), Some("SAE"));
        assert!(parse_wifi_radio(record, 109).is_none());
        assert!(parse_wifi_radio(record, 99).is_none());
        assert!(parse_wifi_radio(&record.replace("wlan0", "../wlan0"), 100).is_none());
        assert!(parse_wifi_radio(&record.replace("SAE", "SAE\tEXTRA"), 100).is_none());
    }

    #[test]
    fn preserves_legacy_carrier_counts_and_unknown_wifi_speed() -> Result<()> {
        let root = tempfile::tempdir()?;
        let wired = root.path().join("eth0");
        fs::create_dir(&wired)?;
        for (name, value) in [
            ("ifindex", "2"),
            ("flags", "0x1003"),
            ("operstate", "up"),
            ("carrier", "1"),
            ("duplex", "full"),
            ("speed", "2500"),
            ("mtu", "1500"),
            ("carrier_changes", "7"),
        ] {
            fs::write(wired.join(name), value)?;
        }
        let wifi = root.path().join("wlan0");
        fs::create_dir_all(wifi.join("wireless"))?;
        for (name, value) in [
            ("ifindex", "3"),
            ("flags", "0x1002"),
            ("operstate", "down"),
            ("carrier", "0"),
            ("speed", "-1"),
            ("duplex", "unknown"),
            ("carrier_up_count", "3"),
            ("carrier_down_count", "4"),
        ] {
            fs::write(wifi.join(name), value)?;
        }
        let report = read(root.path(), None, 0)?;
        assert_eq!(report.total, 2);
        let wired = &report.interfaces[0];
        assert_eq!(wired.interface, "eth0");
        assert_eq!(wired.speed_mbps, Some(2500));
        assert_eq!(wired.duplex, Some("full"));
        assert_eq!(wired.admin_up, Some(true));
        assert_eq!(wired.carrier, Some(true));
        assert_eq!(wired.carrier_changes, Some(7));
        assert_eq!(
            (wired.carrier_up_count, wired.carrier_down_count),
            (None, None)
        );
        let wifi = &report.interfaces[1];
        assert!(wifi.wireless);
        assert_eq!(wifi.admin_up, Some(false));
        assert_eq!(wifi.carrier, Some(false));
        assert_eq!((wifi.speed_mbps, wifi.duplex), (None, None));
        assert_eq!(
            (wifi.carrier_up_count, wifi.carrier_down_count),
            (Some(3), Some(4))
        );
        fs::write(root.path().join("wlan0/speed"), "4294967295")?;
        assert_eq!(
            read(root.path(), Some("wlan0"), 0)?.interfaces[0].speed_mbps,
            None
        );
        Ok(())
    }

    #[test]
    fn limits_live_pages_and_handles_removed_ports() -> Result<()> {
        let root = tempfile::tempdir()?;
        for i in 0..13 {
            let path = root.path().join(format!("veth{i:02}"));
            fs::create_dir(&path)?;
            if i != 1 {
                fs::write(path.join("ifindex"), (i + 1).to_string())?;
            }
        }
        let first = read(root.path(), None, 0)?;
        assert_eq!(first.next_cursor, Some(12));
        assert_eq!(first.interfaces.len(), 11);
        let last = read(root.path(), None, 12)?;
        assert_eq!(last.next_cursor, None);
        assert_eq!(last.interfaces[0].interface, "veth12");
        assert!(read(root.path(), None, usize::MAX)?.interfaces.is_empty());
        for bad in ["../veth00", "/veth00", ".", "veth:0", "veth 0", "veth01"] {
            assert!(read(root.path(), Some(bad), 0).is_err());
        }
        Ok(())
    }
}
