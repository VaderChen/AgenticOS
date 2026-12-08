//! 讀取當前網路命名空間，並用目前可見的程序描述元比對持有者。
use super::{
    proc_entries::{ProcessDirectory, start_ticks},
    sockets::{self, InetRow, Scan},
};
use anyhow::{Context, Result, bail};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{
    collections::{BTreeMap, BTreeSet},
    fs::{self, File},
    io::Read,
    net::SocketAddr,
    os::fd::AsFd,
    time::{Duration, Instant},
};

const MAX_PROCESSES: usize = 8192;
const MAX_DESCRIPTORS: usize = 65536;
const MAX_OWNERS: usize = 4;
pub const PAGE_SIZE: usize = 48;
pub const GUI_SIZE: usize = 512;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Filter {
    All,
    Tcp,
    Udp,
    Listeners,
}

impl Filter {
    pub fn parse(value: &str) -> Result<Self> {
        Ok(match value {
            "all" => Self::All,
            "tcp" => Self::Tcp,
            "udp" => Self::Udp,
            "listeners" => Self::Listeners,
            _ => bail!("請選擇 all、tcp、udp 或 listeners"),
        })
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::All => "all",
            Self::Tcp => "tcp",
            Self::Udp => "udp",
            Self::Listeners => "listeners",
        }
    }

    fn tables(self) -> &'static [&'static str] {
        match self {
            Self::All | Self::Listeners => &["tcp", "tcp6", "udp", "udp6"],
            Self::Tcp => &["tcp", "tcp6"],
            Self::Udp => &["udp", "udp6"],
        }
    }

    fn offset(self, cursor: &str) -> Result<usize> {
        if cursor == "0" {
            return Ok(0);
        }
        cursor
            .split_once(':')
            .filter(|(filter, _)| *filter == self.name())
            .and_then(|(_, index)| index.parse::<usize>().ok())
            .filter(|index| (1..=100_000).contains(index))
            .context("通訊端的分頁位置無效或篩選條件不同")
    }
}

#[derive(Clone, Serialize)]
pub struct Owner {
    pub pid: u32,
    pub start_ticks: u64,
    pub name: String,
}

#[derive(Serialize)]
pub struct Connection {
    pub protocol: &'static str,
    pub state: &'static str,
    pub local: Option<SocketAddr>,
    pub remote: Option<SocketAddr>,
    pub socket_uid: u32,
    pub inode: String,
    pub rx_queue: Option<u64>,
    pub tx_queue: Option<u64>,
    pub owners: Vec<Owner>,
    pub visible_owner_count: usize,
}

#[derive(Serialize)]
pub struct Report {
    pub scope: &'static str,
    pub filter: &'static str,
    pub network_namespace: Option<u64>,
    pub entries: Vec<Connection>,
    pub next_cursor: Option<String>,
    pub unavailable_tables: Vec<&'static str>,
    pub limited_tables: Vec<&'static str>,
    pub owner_scan_limited: bool,
}

#[derive(Default)]
struct Owners {
    count: usize,
    visible: Vec<Owner>,
}

fn process_name(dir: impl AsFd) -> String {
    let mut name = Vec::new();
    if let Ok(file) = openat(
        dir,
        c"../comm",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    ) {
        let _ = File::from(file).take(128).read_to_end(&mut name);
    }
    String::from_utf8_lossy(name.strip_suffix(b"\n").unwrap_or(&name))
        .chars()
        .map(|c| if c.is_control() { '�' } else { c })
        .collect()
}

fn resolve_owners(
    wanted: &BTreeSet<u64>,
    check: &impl Fn() -> Result<()>,
) -> Result<(BTreeMap<u64, Owners>, bool)> {
    let mut owners: BTreeMap<u64, Owners> = BTreeMap::new();
    if wanted.is_empty() {
        return Ok((owners, false));
    }
    let Ok(processes) = fs::read_dir("/proc") else {
        return Ok((owners, true));
    };
    let mut descriptors = 0;
    let mut visited = 0;
    let deadline = Instant::now() + Duration::from_secs(2);
    for path in processes.flatten() {
        let name = path.file_name();
        let Some(pid) = name
            .to_str()
            .filter(|value| value.bytes().all(|c| c.is_ascii_digit()))
        else {
            continue;
        };
        check()?;
        if visited == MAX_PROCESSES || Instant::now() >= deadline {
            return Ok((owners, true));
        }
        visited += 1;
        let Ok(mut process) = ProcessDirectory::open(pid, "fd", "0") else {
            continue;
        };
        let mut matches = BTreeSet::new();
        let mut limited = false;
        while let Some(Ok(entry)) = process.dir.read() {
            if descriptors % 128 == 0 {
                check()?;
            }
            if descriptors == MAX_DESCRIPTORS || Instant::now() >= deadline {
                limited = true;
                break;
            }
            descriptors += 1;
            if let Ok(Some(inode)) =
                sockets::link_inode(process.dir.fd()?, entry.file_name(), "socket:[")
                && wanted.contains(&inode)
            {
                matches.insert(inode);
            }
        }
        if !matches.is_empty()
            && start_ticks(process.dir.fd()?, c"../stat").ok() == Some(process.start_ticks)
        {
            let owner = Owner {
                pid: process.pid,
                start_ticks: process.start_ticks,
                name: process_name(process.dir.fd()?),
            };
            for inode in matches {
                let record = owners.entry(inode).or_default();
                record.count += 1;
                if record.visible.len() < MAX_OWNERS {
                    record.visible.push(owner.clone());
                }
            }
        }
        if limited {
            return Ok((owners, true));
        }
    }
    Ok((owners, false))
}

pub fn read(
    filter: Filter,
    cursor: &str,
    limit: usize,
    check: &impl Fn() -> Result<()>,
) -> Result<Report> {
    check()?;
    anyhow::ensure!((1..=GUI_SIZE).contains(&limit), "通訊端的分頁大小無效");
    let offset = filter.offset(cursor)?;
    let net = File::open("/proc/self/net").context("無法開啟目前網路命名空間的通訊端資料")?;
    let mut records = Vec::new();
    let mut unavailable_tables = Vec::new();
    let mut limited_tables = Vec::new();
    let mut skipped = 0;
    let mut has_next = false;
    for &table in filter.tables() {
        let scan = sockets::scan_lines(&net, table, check, |line| {
            let Some(record) = sockets::inet_row(line, table, None) else {
                return true;
            };
            if filter == Filter::Listeners && !matches!(record.details.state, "LISTEN" | "UNCONN") {
                return true;
            }
            if skipped < offset {
                skipped += 1;
            } else if records.len() == limit {
                has_next = true;
                return false;
            } else {
                records.push(record);
            }
            true
        })?;
        match scan {
            Scan::Done => {}
            Scan::Unavailable => unavailable_tables.push(table),
            Scan::Limited => limited_tables.push(table),
        }
        if has_next {
            break;
        }
    }
    let wanted = records
        .iter()
        .map(|row| row.inode)
        .filter(|inode| *inode != 0)
        .collect();
    let (owners, owner_scan_limited) = resolve_owners(&wanted, check)?;
    let entries = records
        .into_iter()
        .map(
            |InetRow {
                 inode,
                 socket_uid,
                 details,
             }| {
                let owner = owners.get(&inode);
                Connection {
                    protocol: details.protocol,
                    state: details.state,
                    local: details.local,
                    remote: details.remote,
                    socket_uid,
                    inode: inode.to_string(),
                    rx_queue: details.rx_queue,
                    tx_queue: details.tx_queue,
                    owners: owner.map_or_else(Vec::new, |owner| owner.visible.clone()),
                    visible_owner_count: owner.map_or(0, |owner| owner.count),
                }
            },
        )
        .collect();
    check()?;
    Ok(Report {
        scope: "current_network_namespace",
        filter: filter.name(),
        network_namespace: sockets::link_inode(&net, "../ns/net", "net:[")
            .ok()
            .flatten(),
        entries,
        next_cursor: has_next.then(|| format!("{}:{}", filter.name(), offset + limit)),
        unavailable_tables,
        limited_tables,
        owner_scan_limited,
    })
}
