//! 讀取 Linux 回報的程序虛擬記憶體區段與來源。
use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result, ensure};
use rustix::{
    fs::{Mode, OFlags, openat},
    io::Errno,
};
use serde::Serialize;
use std::{
    fs::File,
    io::{BufRead, BufReader, Read},
    path::Path,
};

pub const CLI_ROWS: usize = 8;
const READ_LIMIT: u64 = 2 * 1024 * 1024;
const LINE_LIMIT: u64 = 8192;
const PATH_LIMIT: usize = 360;

#[derive(Serialize)]
pub struct Mapping {
    pub address_start: String,
    pub address_end: String,
    pub size_bytes: u64,
    pub permissions: String,
    pub offset_bytes: u64,
    pub device_major: u32,
    pub device_minor: u32,
    pub inode: u64,
    pub path: Option<String>,
    pub path_truncated: bool,
    pub path_lossy: bool,
}

#[derive(Serialize)]
pub struct Report {
    pub pid: u32,
    pub start_ticks: u64,
    pub mappings: Vec<Mapping>,
    pub next_cursor: Option<String>,
    pub partial: bool,
}

pub fn available(procfs: &Path) -> bool {
    procfs.join("self/maps").is_file()
}

fn word<'a>(line: &mut &'a [u8]) -> Option<&'a str> {
    *line = line.trim_ascii_start();
    let end = line
        .iter()
        .position(u8::is_ascii_whitespace)
        .unwrap_or(line.len());
    let (head, rest) = line.split_at(end);
    *line = rest;
    std::str::from_utf8(head).ok().filter(|s| !s.is_empty())
}

fn range(line: &mut &[u8]) -> Option<(u64, u64)> {
    let (beg, end) = word(line)?.split_once('-')?;
    let start = u64::from_str_radix(beg, 16).ok()?;
    let end = u64::from_str_radix(end, 16).ok()?;
    (end > start).then_some((start, end))
}

fn mapping(mut line: &[u8], start: u64, end: u64, chopped: bool) -> Option<Mapping> {
    let permissions = word(&mut line)?;
    if !matches!(
        permissions.as_bytes(),
        [b'r' | b'-', b'w' | b'-', b'x' | b'-', b'p' | b's']
    ) {
        return None;
    }
    let offset = u64::from_str_radix(word(&mut line)?, 16).ok()?;
    let (major, minor) = word(&mut line)?.split_once(':')?;
    let device_major = u32::from_str_radix(major, 16).ok()?;
    let device_minor = u32::from_str_radix(minor, 16).ok()?;
    let inode = word(&mut line)?.parse().ok()?;
    let raw = line.trim_ascii_start();
    let raw = raw.strip_suffix(b"\n").unwrap_or(raw);
    let path = String::from_utf8_lossy(raw);
    let path_lossy = matches!(path, std::borrow::Cow::Owned(_));
    let kept = path.floor_char_boundary(PATH_LIMIT.min(path.len()));
    Some(Mapping {
        address_start: format!("{start:#x}"),
        address_end: format!("{end:#x}"),
        size_bytes: end - start,
        permissions: permissions.into(),
        offset_bytes: offset,
        device_major,
        device_minor,
        inode,
        path: (!path.is_empty()).then(|| path[..kept].into()),
        path_truncated: chopped || kept < path.len(),
        path_lossy,
    })
}

fn cursor(text: &str) -> Option<(u64, Option<u64>)> {
    if text == "0" {
        return Some((0, None));
    }
    let (address, start) = text.split_once(':')?;
    let address = u64::from_str_radix(address, 16).ok()?;
    (address != 0).then_some((address, Some(start.parse().ok()?)))
}

fn scan(mut input: impl BufRead, report: &mut Report, first: u64, limit: usize) -> Result<()> {
    let mut line = Vec::with_capacity(512);
    let mut last_end = first;
    loop {
        line.clear();
        let read = input
            .by_ref()
            .take(LINE_LIMIT)
            .read_until(b'\n', &mut line)?;
        if read == 0 {
            break;
        }
        let chopped = line.last() != Some(&b'\n');
        if chopped && read as u64 == LINE_LIMIT {
            input.skip_until(b'\n')?;
        }
        let mut fields = line.as_slice();
        let Some((start, end)) = range(&mut fields) else {
            report.partial = true;
            continue;
        };
        if start < last_end {
            if start >= first {
                report.partial = true;
            }
            continue;
        }
        if report.mappings.len() == limit {
            report.next_cursor = Some(format!("{last_end:x}:{}", report.start_ticks));
            break;
        }
        let Some(row) = mapping(fields, start, end, chopped) else {
            report.partial = true;
            continue;
        };
        last_end = end;
        report.mappings.push(row);
    }
    Ok(())
}

pub fn read(pid: &str, position: &str, expected: Option<u64>, limit: usize) -> Result<Report> {
    let pid = parse_pid(pid)?;
    let (first, stamp) = cursor(position).context("記憶體映射分頁位置無效")?;
    let dir = File::open(format!("/proc/{pid}"))
        .with_context(|| format!("無法開啟 PID {pid} 的程序目錄"))?;
    let started = start_ticks(&dir, c"stat")?;
    let check = |value| value == started;
    if !stamp.is_none_or(check) || !expected.is_none_or(check) {
        return Err(Errno::STALE).context("程序啟動時間已變更");
    }
    let fd = openat(
        &dir,
        c"maps",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )
    .with_context(|| format!("無法讀取 PID {pid} 的記憶體映射"))?;
    let mut bytes = File::from(fd).take(READ_LIMIT);
    let mut report = Report {
        pid,
        start_ticks: started,
        mappings: Vec::new(),
        next_cursor: None,
        partial: false,
    };
    scan(BufReader::new(&mut bytes), &mut report, first, limit)?;
    report.partial |= bytes.limit() == 0;
    if start_ticks(&dir, c"stat")? != started {
        return Err(Errno::STALE).context("程序啟動時間已變更");
    }
    Ok(report)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mapping_pages_preserve_paths_and_large_addresses() -> Result<()> {
        let rows = b"1000-3000 rw-s 00002000 f0:01 5  /mnt/\xe6\x96\x87\xe4\xbb\xb6 with spaces  \n3000-4000 r--p 0 00:00 0\nffffffffff600000-ffffffffff601000 --xp 0 00:00 0 [vsyscall]\n";
        let mut report = Report {
            pid: 42,
            start_ticks: 7,
            mappings: Vec::new(),
            next_cursor: None,
            partial: false,
        };
        scan(&rows[..], &mut report, 0, 1)?;
        let entry = &report.mappings[0];
        assert_eq!(entry.path.as_deref(), Some("/mnt/文件 with spaces  "));
        assert_eq!(entry.device_major, 240);
        assert_eq!(entry.offset_bytes, 8192);
        assert_eq!(entry.size_bytes, 8192);
        let next = report.next_cursor.take().unwrap();
        let (first, stamp) = cursor(&next).unwrap();
        assert_eq!(stamp, Some(7));
        report.mappings.clear();
        scan(&rows[..], &mut report, first, 2)?;
        assert_eq!(report.mappings[0].path, None);
        assert_eq!(report.mappings[1].address_start, "0xffffffffff600000");
        assert!(report.next_cursor.is_none() && !report.partial);
        Ok(())
    }
}
