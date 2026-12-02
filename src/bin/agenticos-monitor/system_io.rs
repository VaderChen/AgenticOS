use super::clean;
use anyhow::Result;
use std::{
    collections::{BTreeMap, HashMap},
    ffi::{CStr, CString},
    fs,
    io::{self, Write},
    net::{Ipv4Addr, Ipv6Addr},
    os::fd::{AsRawFd, OwnedFd},
    path::Path,
    time::{Duration, Instant},
};

fn size(bytes: u64) -> String {
    let mut n = bytes as f64;
    let mut unit = "B";
    for suffix in ["KiB", "MiB", "GiB", "TiB", "PiB"] {
        if n < 1024. {
            break;
        }
        n /= 1024.;
        unit = suffix;
    }
    if unit == "B" {
        format!("{bytes} B")
    } else {
        format!("{n:.1} {unit}")
    }
}
type Counts = HashMap<String, (u64, u64)>;
fn rates(
    previous: Option<&(u64, u64)>,
    now: Option<&(u64, u64)>,
    elapsed: f64,
) -> (String, String) {
    let rate = |first: u64, last: u64| {
        last.checked_sub(first)
            .filter(|_| elapsed > 0.)
            .map_or_else(
                || "—".into(),
                |v| format!("{}/s", size((v as f64 / elapsed).round() as u64)),
            )
    };
    match (previous, now) {
        (Some(a), Some(b)) => (rate(a.0, b.0), rate(a.1, b.1)),
        _ => ("—".into(), "—".into()),
    }
}
fn field(out: &mut impl Write, key: &str, value: &str) -> io::Result<()> {
    writeln!(out, "M\t{key}\t\t{}\t", clean(value))
}
fn group(out: &mut impl Write, id: &str, label: &str, summary: &str) -> io::Result<()> {
    writeln!(
        out,
        "M\titem\t{}\t{}\t{}",
        clean(label),
        clean(summary),
        clean(id)
    )?;
    out.flush()
}

// mountinfo 以八進位表示路徑中的空白、反斜線與控制字元。
fn unescape(raw: &[u8]) -> Vec<u8> {
    let mut result = Vec::with_capacity(raw.len());
    let mut i = 0;
    while i < raw.len() {
        if raw[i] == b'\\'
            && i + 3 < raw.len()
            && (b'0'..=b'3').contains(&raw[i + 1])
            && raw[i + 2..i + 4].iter().all(|v| (b'0'..=b'7').contains(v))
        {
            result.push((raw[i + 1] - b'0') * 64 + (raw[i + 2] - b'0') * 8 + (raw[i + 3] - b'0'));
            i += 4;
        } else {
            result.push(raw[i]);
            i += 1;
        }
    }
    result
}
fn capacity(path: &[u8]) -> Option<(u64, u64, u64)> {
    let name = CString::new(path).ok()?;
    let mut raw = std::mem::MaybeUninit::uninit();
    if unsafe { libc::statvfs(name.as_ptr(), raw.as_mut_ptr()) } != 0 {
        return None;
    }
    let s = unsafe { raw.assume_init() };
    let bytes = |blocks: u64| blocks.saturating_mul(s.f_frsize as u64);
    Some((
        bytes(s.f_blocks as u64),
        bytes((s.f_blocks - s.f_bfree.min(s.f_blocks)) as u64),
        bytes(s.f_bavail as u64),
    ))
}
fn disk_counts() -> Counts {
    let mut counts = HashMap::new();
    for line in fs::read_to_string("/proc/diskstats")
        .unwrap_or_default()
        .lines()
    {
        let mut cols = line.split_ascii_whitespace();
        let (Some(major), Some(minor)) = (cols.next(), cols.next()) else {
            continue;
        };
        let sectors = |s: &str| s.parse::<u64>().ok()?.checked_mul(512);
        if let (Some(r), Some(w)) = (cols.nth(3).and_then(sectors), cols.nth(3).and_then(sectors)) {
            counts.insert(format!("{major}:{minor}"), (r, w));
        }
    }
    counts
}
fn disks(out: &mut impl Write, prev: &Counts, elapsed: f64) -> Result<Counts> {
    let next = disk_counts();
    let mounts = fs::read("/proc/self/mountinfo")?;
    let mut entries = Vec::new();
    for line in mounts.split(|b| *b == b'\n') {
        let mut parts = line.split(|b| *b == b' ');
        let (Some(id), Some(dev), Some(path), Some(options)) =
            (parts.next(), parts.nth(1), parts.nth(1), parts.next())
        else {
            continue;
        };
        if !parts.any(|s| s == b"-") {
            continue;
        }
        let (Some(kind), Some(src)) = (parts.next(), parts.next()) else {
            continue;
        };
        let device = String::from_utf8_lossy(dev);
        let kind = String::from_utf8_lossy(kind);
        if path != b"/"
            && device.starts_with("0:")
            && !src.starts_with(b"/dev/")
            && !matches!(
                &*kind,
                "overlay" | "nfs" | "nfs4" | "cifs" | "smb3" | "zfs" | "9p" | "virtiofs"
            )
            && !kind.starts_with("fuse.")
        {
            continue;
        }
        entries.push((unescape(path), device, kind, id, src, options));
    }
    entries.sort_by(|a, b| a.0.cmp(&b.0));
    for (mount, dev, kind, id, src, options) in entries {
        let data = capacity(&mount);
        let label = String::from_utf8_lossy(&mount);
        let summary = data.map_or_else(
            || "—".into(),
            |(total, used, _)| format!("{} / {}", size(used), size(total)),
        );
        group(out, &String::from_utf8_lossy(id), &label, &summary)?;
        field(out, "mount", &label)?;
        field(out, "device", &String::from_utf8_lossy(&unescape(src)))?;
        field(out, "fs", &kind)?;
        field(
            out,
            "access",
            if options.split(|&b| b == b',').any(|v| v == b"ro") {
                "ro"
            } else {
                "rw"
            },
        )?;
        for (key, value) in [
            ("size", data.map(|v| v.0)),
            ("used", data.map(|v| v.1)),
            ("avail", data.map(|v| v.2)),
        ] {
            field(out, key, &value.map_or_else(|| "—".into(), size))?;
        }
        let (read, write) = rates(prev.get(&*dev), next.get(&*dev), elapsed);
        field(out, "read", &read)?;
        field(out, "write", &write)?;
    }
    Ok(next)
}
fn addresses() -> Option<BTreeMap<String, Vec<String>>> {
    let mut result = BTreeMap::<String, Vec<String>>::new();
    let mut head = std::ptr::null_mut();
    if unsafe { libc::getifaddrs(&mut head) } != 0 {
        return None;
    }
    let mut ptr = head;
    while !ptr.is_null() {
        let a = unsafe { &*ptr };
        ptr = a.ifa_next;
        if a.ifa_addr.is_null() || a.ifa_name.is_null() {
            continue;
        }
        let family = unsafe { (*a.ifa_addr).sa_family } as i32;
        let ip = match family {
            libc::AF_INET => Ipv4Addr::from(
                unsafe { (*(a.ifa_addr as *const libc::sockaddr_in)).sin_addr.s_addr }
                    .to_ne_bytes(),
            )
            .to_string(),
            libc::AF_INET6 => Ipv6Addr::from(unsafe {
                (*(a.ifa_addr as *const libc::sockaddr_in6))
                    .sin6_addr
                    .s6_addr
            })
            .to_string(),
            _ => continue,
        };
        let name = unsafe { CStr::from_ptr(a.ifa_name) }
            .to_string_lossy()
            .into_owned();
        result.entry(name).or_default().push(ip);
    }
    unsafe { libc::freeifaddrs(head) };
    Some(result)
}
#[derive(serde::Serialize, Debug, PartialEq)]
struct NetCounters<'a> {
    interface: &'a str,
    rx_bytes: u64,
    rx_packets: u64,
    rx_errors: u64,
    rx_dropped: u64,
    tx_bytes: u64,
    tx_packets: u64,
    tx_errors: u64,
    tx_dropped: u64,
}

fn net_counters(input: &str) -> Vec<NetCounters<'_>> {
    input
        .lines()
        .filter_map(|line| {
            let (name, values) = line.trim().rsplit_once(':')?;
            let mut fields = values.split_ascii_whitespace();
            let mut number = || fields.next()?.parse::<u64>().ok();
            let (rx_bytes, rx_packets, rx_errors, rx_dropped) =
                (number()?, number()?, number()?, number()?);
            let tx_bytes = fields.nth(4)?.parse().ok()?;
            let row = NetCounters {
                interface: name,
                rx_bytes,
                rx_packets,
                rx_errors,
                rx_dropped,
                tx_bytes,
                tx_packets: fields.next()?.parse().ok()?,
                tx_errors: fields.next()?.parse().ok()?,
                tx_dropped: fields.next()?.parse().ok()?,
            };
            fields.nth(3)?;
            Some(row)
        })
        .collect()
}

pub(super) fn print_net_counters(json: bool) -> Result<()> {
    let text = fs::read_to_string("/proc/net/dev")?;
    let rows = net_counters(&text);
    if json {
        println!("{}", serde_json::to_string(&rows)?);
    } else {
        println!(
            "IFACE\tRX_BYTES\tRX_PACKETS\tRX_ERRORS\tRX_DROPPED\tTX_BYTES\tTX_PACKETS\tTX_ERRORS\tTX_DROPPED"
        );
        for r in rows {
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                r.interface,
                r.rx_bytes,
                r.rx_packets,
                r.rx_errors,
                r.rx_dropped,
                r.tx_bytes,
                r.tx_packets,
                r.tx_errors,
                r.tx_dropped
            );
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn link_events() -> Option<OwnedFd> {
    use std::os::fd::FromRawFd;
    let raw = unsafe {
        libc::socket(
            libc::AF_NETLINK,
            libc::SOCK_RAW | libc::SOCK_CLOEXEC | libc::SOCK_NONBLOCK,
            libc::NETLINK_ROUTE,
        )
    };
    if raw < 0 {
        return None;
    }
    let fd = unsafe { OwnedFd::from_raw_fd(raw) };
    let mut addr: libc::sockaddr_nl = unsafe { std::mem::zeroed() };
    addr.nl_family = libc::AF_NETLINK as _;
    addr.nl_groups = (libc::RTMGRP_LINK | libc::RTMGRP_IPV4_IFADDR | libc::RTMGRP_IPV6_IFADDR) as _;
    let ret = unsafe {
        libc::bind(
            raw,
            (&raw const addr).cast(),
            std::mem::size_of_val(&addr) as _,
        )
    };
    (ret == 0).then_some(fd)
}

#[derive(Default)]
struct Network {
    events: Option<OwnedFd>,
    links: HashMap<String, Link>,
    refresh_at: Option<Instant>,
}
struct Link {
    physical: bool,
    id: String,
    state: String,
    mac: Option<String>,
    addresses: Vec<String>,
}
impl Network {
    fn changed(&self) -> bool {
        let Some(fd) = &self.events else { return true };
        // 通知僅用來標記資料失效。丟失通知或連續事件都會重新取得完整快照。
        let mut byte = 0u8;
        for i in 0..64 {
            let n = unsafe {
                libc::recv(
                    fd.as_raw_fd(),
                    (&raw mut byte).cast(),
                    1,
                    libc::MSG_DONTWAIT,
                )
            };
            if n < 0 {
                return i != 0 || io::Error::last_os_error().kind() != io::ErrorKind::WouldBlock;
            }
        }
        true
    }

    fn read(&mut self, out: &mut impl Write, prev: &Counts, elapsed: f64) -> Result<Counts> {
        let text = fs::read_to_string("/proc/net/dev")?;
        let mut rows = net_counters(&text);
        let now = Instant::now();
        if self.changed()
            || self.refresh_at.is_none_or(|deadline| now >= deadline)
            || rows.len() != self.links.len()
            || rows.iter().any(|r| !self.links.contains_key(r.interface))
        {
            let ips = addresses();
            let mut complete = ips.is_some();
            let mut ips = ips.unwrap_or_default();
            self.links.clear();
            for r in &rows {
                let name = r.interface;
                let dir = Path::new("/sys/class/net").join(name);
                let attr = |key| {
                    fs::read_to_string(dir.join(key))
                        .ok()
                        .map(|v| v.trim().to_owned())
                };
                let id = attr("ifindex");
                let state = attr("operstate");
                let mac = attr("address");
                complete &= id.is_some() && state.is_some() && mac.is_some();
                self.links.insert(
                    name.to_owned(),
                    Link {
                        physical: dir.join("device").exists() || dir.join("wireless").exists(),
                        id: id.unwrap_or_else(|| name.to_owned()),
                        state: state.unwrap_or_else(|| "unknown".into()),
                        mac,
                        addresses: ips.remove(name).unwrap_or_default(),
                    },
                );
            }
            self.refresh_at = complete.then_some(now + Duration::from_secs(30));
        }
        rows.sort_unstable_by_key(|r| {
            (
                r.interface == "lo",
                !self.links[r.interface].physical,
                r.interface,
            )
        });
        let mut next = Counts::with_capacity(rows.len());
        for row in rows {
            let link = &self.links[row.interface];
            let bytes = (row.rx_bytes, row.tx_bytes);
            let (r, t) = rates(prev.get(&link.id), Some(&bytes), elapsed);
            group(out, &link.id, row.interface, &format!("↓ {r}   ↑ {t}"))?;
            field(out, "link", &link.state)?;
            for ip in &link.addresses {
                field(out, if ip.contains(':') { "ipv6" } else { "ipv4" }, ip)?;
            }
            if let Some(mac) = &link.mac {
                field(out, "mac", mac)?;
            }
            field(out, "rxrate", &r)?;
            field(out, "txrate", &t)?;
            field(out, "rx", &size(row.rx_bytes))?;
            field(out, "tx", &size(row.tx_bytes))?;
            field(out, "rxerr", &row.rx_errors.to_string())?;
            field(out, "txerr", &row.tx_errors.to_string())?;
            next.insert(link.id.clone(), bytes);
        }
        Ok(next)
    }
}

pub(super) fn run(disk: bool, watch: bool) -> Result<()> {
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut prev = Counts::new();
    let mut network = Network::default();
    #[cfg(target_os = "linux")]
    if watch && !disk {
        network.events = link_events();
    }
    let mut when = Instant::now();
    loop {
        writeln!(out, "BEGIN")?;
        out.flush()?;
        let now = Instant::now();
        let dt = now.duration_since(when).as_secs_f64();
        prev = if disk {
            disks(&mut out, &prev, dt)?
        } else {
            network.read(&mut out, &prev, dt)?
        };
        writeln!(out, "END")?;
        out.flush()?;
        if !watch {
            return Ok(());
        }
        when = now;
        std::thread::sleep(Duration::from_secs(2));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn network_columns_preserve_counters_and_names() {
        let raw = "face |bytes packets errs drop\n\
            eth2:7: 4294967298 12 3 4 50 60 70 80 8589934593 21 6 8 15 16 17 18\n\
            short: 1 2 3 4 5 6 7 8 9 10 11 12\n";
        let rows = net_counters(raw);
        assert_eq!(
            rows,
            [NetCounters {
                interface: "eth2:7",
                rx_bytes: 4294967298,
                rx_packets: 12,
                rx_errors: 3,
                rx_dropped: 4,
                tx_bytes: 8589934593,
                tx_packets: 21,
                tx_errors: 6,
                tx_dropped: 8
            }]
        );
    }
    #[test]
    fn link_events_invalidate_and_drain() -> Result<()> {
        use std::os::unix::net::UnixDatagram;
        let (rx, tx) = UnixDatagram::pair()?;
        rx.set_nonblocking(true)?;
        let mut network = Network::default();
        assert!(network.changed());
        network.events = Some(rx.into());
        assert!(!network.changed());
        tx.send(b"one")?;
        tx.send(b"two")?;
        assert!(network.changed());
        assert!(!network.changed());
        Ok(())
    }
    #[test]
    fn mount_paths_and_counter_discontinuities() {
        assert_eq!(unescape(br"/vol/a\040b\134c"), br"/vol/a b\c");
        assert_eq!(
            rates(Some(&(100, 50)), Some(&(90, 2098)), 2.),
            ("—".into(), "1.0 KiB/s".into())
        );
    }
}
