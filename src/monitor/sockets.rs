//! 以程序的檔案描述元比對同一網路命名空間的通訊端紀錄。
use super::proc_entries::{ProcessDirectory, start_ticks};
use anyhow::{Context, Result};
use rustix::{
    fs::{Mode, OFlags, openat, readlinkat_raw},
    io::Errno,
    path::Arg,
};
use serde::Serialize;
use std::{
    collections::{BTreeMap, BTreeSet},
    fs::File,
    io::{BufRead, BufReader, Read},
    net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr},
    os::fd::AsFd,
};

const MAX_SCANNED: usize = 128;
const MAX_ROWS: usize = 12;
const TABLE_BYTES: u64 = 2 * 1024 * 1024;

#[derive(Clone, Serialize)]
pub struct Details {
    pub protocol: &'static str,
    pub state: &'static str,
    pub state_code: u8,
    pub local: Option<SocketAddr>,
    pub remote: Option<SocketAddr>,
    pub rx_queue: Option<u64>,
    pub tx_queue: Option<u64>,
    pub socket_type: Option<&'static str>,
    pub path: Option<String>,
}

#[derive(Serialize)]
pub struct Entry {
    pub fd: u32,
    pub inode: String,
    pub details: Option<Details>,
}

#[derive(Serialize)]
pub struct Page {
    pub pid: u32,
    pub start_ticks: u64,
    pub network_namespace: Option<u64>,
    pub scanned_fds: usize,
    pub changed_fds: usize,
    pub denied_fds: usize,
    pub unavailable_tables: Vec<&'static str>,
    pub limited_tables: Vec<&'static str>,
    pub entries: Vec<Entry>,
    pub next_cursor: Option<String>,
}

pub(super) fn link_inode(
    dir: impl AsFd,
    path: impl Arg,
    prefix: &str,
) -> rustix::io::Result<Option<u64>> {
    let mut target = [0u8; 64];
    let count = readlinkat_raw(dir, path, &mut target[..])?;
    Ok(std::str::from_utf8(&target[..count])
        .ok()
        .and_then(|s| s.strip_prefix(prefix))
        .and_then(|s| s.strip_suffix(']'))
        .and_then(|s| s.parse().ok()))
}

fn address(field: &str) -> Option<SocketAddr> {
    let (raw, port) = field.split_once(':')?;
    let port = u16::from_str_radix(port, 16).ok()?;
    let ip = match raw.len() {
        8 => IpAddr::V4(Ipv4Addr::from(
            u32::from_str_radix(raw, 16).ok()?.to_ne_bytes(),
        )),
        32 => {
            // Linux 以本機位元組序輸出 IPv6 的四個 32 位元字。
            let mut ipv6 = [0; 16];
            for (index, part) in ipv6.chunks_exact_mut(4).enumerate() {
                let word = raw.get(index * 8..index * 8 + 8)?;
                part.copy_from_slice(&u32::from_str_radix(word, 16).ok()?.to_ne_bytes());
            }
            IpAddr::V6(Ipv6Addr::from(ipv6))
        }
        _ => return None,
    };
    Some(SocketAddr::new(ip, port))
}

pub(super) struct InetRow {
    pub inode: u64,
    pub socket_uid: u32,
    pub details: Details,
}

pub(super) fn inet_row(
    line: &str,
    protocol: &'static str,
    wanted: Option<&BTreeSet<u64>>,
) -> Option<InetRow> {
    let mut fields = line.split_ascii_whitespace();
    let local = fields.nth(1)?;
    let remote = fields.next()?;
    let state = fields.next()?;
    let queues = fields.next()?;
    let socket_uid = fields.nth(2)?.parse().ok()?;
    let inode = fields.nth(1)?.parse::<u64>().ok()?;
    if wanted.is_some_and(|wanted| !wanted.contains(&inode)) {
        return None;
    }
    let remote = address(remote)?;
    let state_code = u8::from_str_radix(state, 16).ok()?;
    let state = if protocol.starts_with("udp") && state_code == 7 {
        "UNCONN"
    } else {
        [
            "UNKNOWN",
            "ESTABLISHED",
            "SYN_SENT",
            "SYN_RECV",
            "FIN_WAIT1",
            "FIN_WAIT2",
            "TIME_WAIT",
            "CLOSE",
            "CLOSE_WAIT",
            "LAST_ACK",
            "LISTEN",
            "CLOSING",
            "NEW_SYN_RECV",
        ]
        .get(usize::from(state_code))
        .copied()
        .unwrap_or("UNKNOWN")
    };
    let (tx, rx) = queues.split_once(':')?;
    Some(InetRow {
        inode,
        socket_uid,
        details: Details {
            protocol,
            state,
            state_code,
            local: Some(address(local)?),
            remote: (!(remote.port() == 0 && remote.ip().is_unspecified())).then_some(remote),
            rx_queue: u64::from_str_radix(rx, 16).ok(),
            tx_queue: u64::from_str_radix(tx, 16).ok(),
            socket_type: None,
            path: None,
        },
    })
}

fn word<'a>(line: &mut &'a str) -> Option<&'a str> {
    let text = line.trim_start_matches(' ');
    let end = text.find(' ').unwrap_or(text.len());
    let (value, rest) = text.split_at(end);
    *line = rest;
    (!value.is_empty()).then_some(value)
}

fn unix_row(mut line: &str, wanted: &BTreeSet<u64>) -> Option<(u64, Details)> {
    for _ in 0..3 {
        word(&mut line)?;
    }
    let flags = word(&mut line)?;
    let kind = word(&mut line)?;
    let state = word(&mut line)?;
    let inode = word(&mut line)?.parse::<u64>().ok()?;
    if !wanted.contains(&inode) {
        return None;
    }
    let state_code = u8::from_str_radix(state, 16).ok()?;
    let state = if u32::from_str_radix(flags, 16).ok()? & 0x10000 != 0 {
        "LISTEN"
    } else {
        ["FREE", "UNCONN", "CONNECTING", "CONNECTED", "DISCONNECTING"]
            .get(usize::from(state_code))
            .copied()
            .unwrap_or("UNKNOWN")
    };
    let socket_type = match u16::from_str_radix(kind, 16).ok()? {
        1 => "stream",
        2 => "datagram",
        5 => "seqpacket",
        _ => "unknown",
    };
    // 核心在 inode 後只加入一個分隔空格，名稱本身可以空格開頭。
    let path = line
        .strip_prefix(' ')
        .filter(|s| !s.is_empty())
        .map(str::to_owned);
    Some((
        inode,
        Details {
            protocol: "unix",
            state,
            state_code,
            local: None,
            remote: None,
            rx_queue: None,
            tx_queue: None,
            socket_type: Some(socket_type),
            path,
        },
    ))
}

pub(super) enum Scan {
    Done,
    Unavailable,
    Limited,
}

pub(super) fn scan_lines(
    dir: impl AsFd,
    path: &str,
    check: &impl Fn() -> Result<()>,
    mut visit: impl FnMut(&str) -> bool,
) -> Result<Scan> {
    let Ok(file) = openat(
        dir,
        path,
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    ) else {
        return Ok(Scan::Unavailable);
    };
    let mut reader = BufReader::new(File::from(file).take(TABLE_BYTES + 1));
    let mut line = Vec::with_capacity(256);
    let mut rows = 0;
    let mut bytes = 0;
    loop {
        if rows % 128 == 0 {
            check()?;
        }
        line.clear();
        let read = match reader.read_until(b'\n', &mut line) {
            Ok(0) => return Ok(Scan::Done),
            Err(_) => return Ok(Scan::Unavailable),
            Ok(read) => read as u64,
        };
        rows += 1;
        bytes += read;
        if bytes > TABLE_BYTES {
            return Ok(Scan::Limited);
        }
        if let Some(data) = line.strip_suffix(b"\n") {
            let text = String::from_utf8_lossy(data);
            if !visit(&text) {
                return Ok(Scan::Done);
            }
        }
    }
}

fn scan_table(
    dir: impl AsFd,
    table: &'static str,
    wanted: &mut BTreeSet<u64>,
    found: &mut BTreeMap<u64, Details>,
    check: &impl Fn() -> Result<()>,
) -> Result<Scan> {
    scan_lines(dir, &format!("../net/{table}"), check, |line| {
        let record = if table == "unix" {
            unix_row(line, wanted)
        } else {
            inet_row(line, table, Some(wanted)).map(|row| (row.inode, row.details))
        };
        if let Some((inode, details)) = record {
            wanted.remove(&inode);
            found.insert(inode, details);
        }
        !wanted.is_empty()
    })
}

pub fn read_page(pid: &str, cursor: &str, check: &impl Fn() -> Result<()>) -> Result<Page> {
    read_page_for(pid, cursor, None, check)
}

pub fn read_page_for(
    pid: &str,
    cursor: &str,
    expected: Option<u64>,
    check: &impl Fn() -> Result<()>,
) -> Result<Page> {
    check()?;
    let cursor = match cursor {
        "" | "0" => "0",
        value => value
            .strip_prefix("sockets:")
            .filter(|s| !s.is_empty() && *s != "0")
            .context("通訊端的分頁位置無效")?,
    };
    let ProcessDirectory {
        pid,
        start_ticks: started,
        mut dir,
        identity,
        mut offset,
    } = ProcessDirectory::open_expected(pid, "fd", cursor, expected)?;
    let namespace = link_inode(dir.fd()?, c"../ns/net", "net:[").ok().flatten();
    let mut page = Page {
        pid,
        start_ticks: started,
        network_namespace: namespace,
        scanned_fds: 0,
        changed_fds: 0,
        denied_fds: 0,
        unavailable_tables: Vec::new(),
        limited_tables: Vec::new(),
        entries: Vec::new(),
        next_cursor: None,
    };
    let mut descriptors = Vec::new();
    let mut wanted = BTreeSet::new();
    while let Some(entry) = dir.read() {
        let entry = entry?;
        let Some(fd) = entry
            .file_name()
            .to_str()
            .ok()
            .and_then(|n| n.parse::<u32>().ok())
        else {
            continue;
        };
        if page.scanned_fds == MAX_SCANNED || descriptors.len() == MAX_ROWS {
            page.next_cursor = Some(format!("sockets:{identity}{offset}"));
            break;
        }
        page.scanned_fds += 1;
        match link_inode(dir.fd()?, entry.file_name(), "socket:[") {
            Ok(Some(inode)) => {
                wanted.insert(inode);
                descriptors.push((fd, inode));
            }
            Ok(None) => {}
            Err(Errno::NOENT | Errno::SRCH) => page.changed_fds += 1,
            Err(Errno::ACCESS | Errno::PERM) => page.denied_fds += 1,
            Err(e) => return Err(e).with_context(|| format!("無法讀取 PID {pid} 的 FD {fd}")),
        }
        offset = entry.offset();
    }

    let mut found = BTreeMap::new();
    for table in ["tcp", "tcp6", "udp", "udp6", "unix"] {
        if wanted.is_empty() {
            break;
        }
        match scan_table(dir.fd()?, table, &mut wanted, &mut found, check)? {
            Scan::Done => {}
            Scan::Unavailable => page.unavailable_tables.push(table),
            Scan::Limited => page.limited_tables.push(table),
        }
    }
    check()?;
    let current_namespace = link_inode(dir.fd()?, c"../ns/net", "net:[").ok().flatten();
    if namespace != current_namespace || start_ticks(dir.fd()?, c"../stat")? != started {
        return Err(Errno::STALE).context("查詢期間程序或網路命名空間已變更，請重新查詢");
    }
    for (fd, inode) in descriptors {
        // 對表期間原程序可能重用 FD。僅列出目前仍指向相同 inode 的描述元。
        match link_inode(dir.fd()?, fd.to_string(), "socket:[") {
            Ok(Some(current)) if current == inode => page.entries.push(Entry {
                fd,
                inode: inode.to_string(),
                details: found.get(&inode).cloned(),
            }),
            Err(Errno::ACCESS | Errno::PERM) => page.denied_fds += 1,
            _ => page.changed_fds += 1,
        }
    }
    Ok(page)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        net::{TcpListener, TcpStream, UdpSocket},
        os::fd::AsRawFd,
        os::unix::net::{UnixListener, UnixStream},
    };

    #[test]
    fn parses_native_endian_endpoints_and_unix_paths() {
        let loopback4 = u32::from_ne_bytes([127, 0, 0, 1]);
        let loopback6 = u32::from_ne_bytes([0, 0, 0, 1]);
        assert_eq!(
            address(&format!("{loopback4:08X}:1F90"))
                .unwrap()
                .to_string(),
            "127.0.0.1:8080"
        );
        assert_eq!(
            address(&format!("000000000000000000000000{loopback6:08X}:01BB"))
                .unwrap()
                .to_string(),
            "[::1]:443"
        );
        assert!(address("0100007F:10000").is_none());
        assert!(address("不是IPv6:0000").is_none());
        let wanted = BTreeSet::from([123]);
        let udp = inet_row(
            "0: 00000000:1F90 00000000:0000 07 00000001:00000002 00:0 0 0 0 123",
            "udp",
            Some(&wanted),
        )
        .unwrap()
        .details;
        assert_eq!(
            (udp.state, udp.remote, udp.rx_queue, udp.tx_queue),
            ("UNCONN", None, Some(2), Some(1))
        );
        let (_, unix) = unix_row(
            "00000000: 00000002 00000000 00010000 0001 01   123  one two ",
            &wanted,
        )
        .unwrap();
        assert_eq!(
            (unix.state, unix.path.as_deref()),
            ("LISTEN", Some(" one two "))
        );
        assert!(
            unix_row(
                "00000000: 00000002 00000000 00010000 0001 01   124 @other",
                &wanted
            )
            .is_none()
        );
    }

    #[test]
    fn resolves_live_fds_and_paginates_without_crossing_processes() -> Result<()> {
        let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
        let local = listener.local_addr()?;
        let client = TcpStream::connect(local)?;
        let (accepted, client_addr) = listener.accept()?;
        let udp = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0))?;
        let duplicate = udp.try_clone()?;
        let directory = tempfile::tempdir()?;
        let path = directory.path().join("name with spaces.sock");
        let unix = UnixListener::bind(&path)?;
        let pairs = (0..MAX_ROWS)
            .map(|_| UnixStream::pair())
            .collect::<std::io::Result<Vec<_>>>()?;

        let pid = std::process::id().to_string();
        let mut cursor = "0".to_owned();
        let mut all = BTreeMap::new();
        let mut pages = 0;
        loop {
            let page = read_page(&pid, &cursor, &|| Ok(()))?;
            assert!(page.scanned_fds <= MAX_SCANNED && page.entries.len() <= MAX_ROWS);
            pages += 1;
            for row in page.entries {
                assert!(all.insert(row.fd, row).is_none());
            }
            let Some(next) = page.next_cursor else { break };
            assert_ne!(cursor, next);
            let foreign = next.replacen(&format!("sockets:{pid}:"), "sockets:2147483647:", 1);
            assert!(read_page(&pid, &foreign, &|| Ok(())).is_err());
            cursor = next;
        }
        assert!(pages > 1 && read_page(&pid, &cursor["sockets:".len()..], &|| Ok(())).is_err());
        let listening = all[&(listener.as_raw_fd() as u32)]
            .details
            .as_ref()
            .unwrap();
        assert_eq!(
            (
                listening.protocol,
                listening.state,
                listening.local,
                listening.remote
            ),
            ("tcp", "LISTEN", Some(local), None)
        );
        let peer = all[&(accepted.as_raw_fd() as u32)]
            .details
            .as_ref()
            .unwrap();
        assert_eq!(
            (peer.state, peer.remote),
            ("ESTABLISHED", Some(client_addr))
        );
        assert_eq!(client.local_addr()?, client_addr);
        let datagram = &all[&(udp.as_raw_fd() as u32)];
        assert_eq!(
            datagram.details.as_ref().unwrap().local,
            Some(udp.local_addr()?)
        );
        assert_eq!(datagram.inode, all[&(duplicate.as_raw_fd() as u32)].inode);
        let named = all[&(unix.as_raw_fd() as u32)].details.as_ref().unwrap();
        assert_eq!(
            (named.state, named.path.as_deref()),
            ("LISTEN", path.to_str())
        );
        for (left, right) in pairs {
            for fd in [left.as_raw_fd(), right.as_raw_fd()] {
                let row = all[&(fd as u32)].details.as_ref().unwrap();
                assert_eq!((row.protocol, row.path.as_ref()), ("unix", None));
            }
        }
        Ok(())
    }
}
