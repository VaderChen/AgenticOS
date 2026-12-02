use super::clean;
use anyhow::Result;
use std::{
    collections::{BTreeMap, HashMap},
    ffi::{CStr, CString},
    fs,
    io::{self, Write},
    net::{Ipv4Addr, Ipv6Addr},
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
        let cols: Vec<_> = line.split_ascii_whitespace().collect();
        if cols.len() < 10 {
            continue;
        }
        let sectors = |s: &str| s.parse::<u64>().ok().and_then(|v| v.checked_mul(512));
        if let (Some(r), Some(w)) = (sectors(cols[5]), sectors(cols[9])) {
            counts.insert(format!("{}:{}", cols[0], cols[1]), (r, w));
        }
    }
    counts
}
fn disks(out: &mut impl Write, prev: &Counts, elapsed: f64) -> Result<Counts> {
    let next = disk_counts();
    let mounts = fs::read("/proc/self/mountinfo")?;
    let mut entries = Vec::new();
    for line in mounts.split(|b| *b == b'\n') {
        let parts: Vec<_> = line.split(|b| *b == b' ').collect();
        let Some(i) = parts.iter().position(|s| *s == b"-") else {
            continue;
        };
        if i < 6 || i + 2 >= parts.len() {
            continue;
        }
        let device = String::from_utf8_lossy(parts[2]);
        let kind = String::from_utf8_lossy(parts[i + 1]);
        let path = unescape(parts[4]);
        if path != b"/"
            && device.starts_with("0:")
            && !parts[i + 2].starts_with(b"/dev/")
            && !matches!(
                &*kind,
                "overlay" | "nfs" | "nfs4" | "cifs" | "smb3" | "zfs" | "9p" | "virtiofs"
            )
            && !kind.starts_with("fuse.")
        {
            continue;
        }
        entries.push((path, device, kind, parts[0], parts[i + 2], parts[5]));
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
fn addresses() -> BTreeMap<String, Vec<String>> {
    let mut result = BTreeMap::<String, Vec<String>>::new();
    let mut head = std::ptr::null_mut();
    if unsafe { libc::getifaddrs(&mut head) } != 0 {
        return result;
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
    result
}
fn network(out: &mut impl Write, prev: &Counts, elapsed: f64) -> Result<Counts> {
    let mut next = Counts::new();
    let addresses = addresses();
    let counters = fs::read_to_string("/proc/net/dev")?;
    let mut interfaces: Vec<_> = counters
        .lines()
        .filter_map(|s| s.trim().rsplit_once(':'))
        .collect();
    interfaces.sort_by_cached_key(|(n, _)| {
        let dir = Path::new("/sys/class/net").join(n);
        let physical = dir.join("device").exists() || dir.join("wireless").exists();
        (*n == "lo", !physical, *n)
    });
    for (name, line) in interfaces {
        let cols: Vec<_> = line.split_ascii_whitespace().collect();
        if cols.len() < 16 {
            continue;
        }
        let (Ok(rx), Ok(tx)) = (cols[0].parse(), cols[8].parse()) else {
            continue;
        };
        let dir = Path::new("/sys/class/net").join(name);
        let attr = |key: &str| {
            fs::read_to_string(dir.join(key))
                .ok()
                .map(|v| v.trim().to_owned())
        };
        let id = attr("ifindex").unwrap_or_else(|| name.to_owned());
        let (r, t) = rates(prev.get(&id), Some(&(rx, tx)), elapsed);
        group(out, &id, name, &format!("↓ {r}   ↑ {t}"))?;
        field(
            out,
            "link",
            attr("operstate").as_deref().unwrap_or("unknown"),
        )?;
        if let Some(list) = addresses.get(name) {
            for ip in list {
                field(out, if ip.contains(':') { "ipv6" } else { "ipv4" }, ip)?;
            }
        }
        if let Some(mac) = attr("address") {
            field(out, "mac", &mac)?;
        }
        field(out, "rxrate", &r)?;
        field(out, "txrate", &t)?;
        field(out, "rx", &size(rx))?;
        field(out, "tx", &size(tx))?;
        field(out, "rxerr", cols[2])?;
        field(out, "txerr", cols[10])?;
        next.insert(id, (rx, tx));
    }
    Ok(next)
}
pub(super) fn run(disk: bool, watch: bool) -> Result<()> {
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut prev = Counts::new();
    let mut when = Instant::now();
    loop {
        writeln!(out, "BEGIN")?;
        out.flush()?;
        let now = Instant::now();
        let dt = now.duration_since(when).as_secs_f64();
        prev = if disk {
            disks(&mut out, &prev, dt)?
        } else {
            network(&mut out, &prev, dt)?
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
    fn mount_paths_and_counter_discontinuities() {
        assert_eq!(unescape(br"/vol/a\040b\134c"), br"/vol/a b\c");
        assert_eq!(
            rates(Some(&(100, 50)), Some(&(90, 2098)), 2.),
            ("—".into(), "1.0 KiB/s".into())
        );
    }
}
