use super::proc_entries::{ProcessDirectory, start_ticks};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat, readlinkat_raw};
use rustix::io::Errno;
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{fs::File, io::Read, os::fd::{AsFd, AsRawFd}};

const PAGE_SIZE: usize = 32;
// 預留 JSON 跳脫字元與欄位的空間，使單次查詢維持在工具的 32 KiB 文字預算內。
const TARGET_BYTES: usize = 4096;

#[derive(Serialize)]
pub struct Descriptor {
    pub fd: u32,
    pub target: String,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub truncated: bool,
    #[serde(skip)]
    pub target_id: Option<String>,
}

#[derive(Serialize)]
pub struct Page {
    pub pid: u32,
    pub entries: Vec<Descriptor>,
    pub next_cursor: Option<String>,
}

#[derive(Default, Serialize)]
pub struct Metadata {
    pub position_bytes: Option<i64>,
    pub flags_octal: Option<String>,
    pub access: Option<&'static str>,
    pub mount_id: Option<u64>,
    pub inode: Option<u64>,
}

impl Metadata {
    fn parse(text: &str) -> Self {
        let mut result = Self::default();
        for line in text.lines() {
            let Some((key, value)) = line.split_once(':') else { continue };
            let value = value.trim();
            match key {
                "pos" => result.position_bytes = value.parse().ok(),
                "flags" if let Ok(flags) = u32::from_str_radix(value, 8) => {
                    result.flags_octal = Some(format!("0{flags:o}"));
                    result.access = Some(if flags & libc::O_PATH as u32 != 0 {
                        "path"
                    } else {
                        match flags & libc::O_ACCMODE as u32 {
                            n if n == libc::O_RDONLY as u32 => "read_only",
                            n if n == libc::O_WRONLY as u32 => "write_only",
                            n if n == libc::O_RDWR as u32 => "read_write",
                            _ => "special",
                        }
                    });
                }
                "mnt_id" => result.mount_id = value.parse().ok(),
                "ino" => result.inode = value.parse().ok(),
                _ => {}
            }
        }
        result
    }

    fn read(dir: impl AsFd, path: &str) -> Result<Self> {
        let file = openat(dir, path, OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty())?;
        // 核心在專屬欄位之前輸出共用欄位。保持緩衝有限，忽略最後未讀完的一行。
        let mut raw = Vec::new();
        File::from(file).take(512).read_to_end(&mut raw)?;
        let end = raw.iter().rposition(|&b| b == b'\n').map_or(0, |n| n + 1);
        Ok(Self::parse(&String::from_utf8_lossy(&raw[..end])))
    }
}

#[derive(Serialize)]
pub struct Detail {
    pub pid: u32,
    pub start_ticks: u64,
    pub fd: u32,
    pub target: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub target_hex: Option<String>,
    #[serde(skip)]
    pub target_id: String,
    #[serde(flatten)]
    pub metadata: Metadata,
}

pub fn read_detail(pid: &str, fd: &str, expected: Option<u64>) -> Result<Detail> {
    ensure!(fd.bytes().all(|b| b.is_ascii_digit()), "檔案描述元必須是非負整數");
    let fd = fd.parse::<i32>().ok().filter(|fd| *fd >= 0)
        .context("檔案描述元必須是非負整數")? as u32;
    let process = ProcessDirectory::open_expected(pid, "fd", "0", expected)?;
    let dir = process.dir.fd()?;
    if process.pid == std::process::id() {
        ensure!(fd != dir.as_raw_fd() as u32, "查詢所用的描述元");
    }
    let link = fd.to_string();
    let info = format!("../fdinfo/{fd}");
    let mut raw = [0; TARGET_BYTES + 1];
    let mut previous = [0; TARGET_BYTES + 1];
    let size = readlinkat_raw(dir, link.as_str(), &mut previous[..])?;
    let first = Metadata::read(dir, &info)?;
    let size_now = readlinkat_raw(dir, link.as_str(), &mut raw[..])?;
    let metadata = Metadata::read(dir, &info)?;
    if size != size_now || raw[..size_now] != previous[..size]
        || metadata.inode != first.inode || metadata.mount_id != first.mount_id
        || start_ticks(dir, c"../stat")? != process.start_ticks
    {
        return Err(Errno::STALE).context("查詢期間程序或描述元已變更");
    }
    ensure!(size <= TARGET_BYTES, "描述元的目標名稱超過讀取上限");
    let bytes = &raw[..size];
    Ok(Detail {
        pid: process.pid,
        start_ticks: process.start_ticks,
        fd,
        target: String::from_utf8_lossy(bytes).into_owned(),
        target_hex: std::str::from_utf8(bytes).is_err().then(|| {
            bytes.iter().map(|byte| format!("{byte:02x}")).collect()
        }),
        target_id: target_id(bytes),
        metadata,
    })
}

fn target_id(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}

pub fn read_page(pid: &str, cursor: &str) -> Result<Page> {
    read_page_for(pid, cursor, None)
}

pub fn read_page_for(pid: &str, cursor: &str, expected: Option<u64>) -> Result<Page> {
    read_page_with_ids(pid, cursor, expected, false)
}

pub fn read_page_with_ids(pid: &str, cursor: &str, expected: Option<u64>, ids: bool) -> Result<Page> {
    let ProcessDirectory {
        pid,
        mut dir,
        identity,
        mut offset,
        ..
    } = ProcessDirectory::open_expected(pid, "fd", cursor, expected)?;
    let self_dir = (pid == std::process::id()).then_some(dir.fd()?.as_raw_fd() as u32);
    let mut page = Page {
        pid,
        entries: Vec::new(),
        next_cursor: None,
    };
    let mut visited = 0;
    let mut remaining = TARGET_BYTES;
    let mut target = [0u8; TARGET_BYTES + 1];
    while let Some(entry) = dir.read() {
        let entry = entry?;
        let Some(fd) = entry
            .file_name()
            .to_str()
            .ok()
            .and_then(|s| s.parse::<u32>().ok())
        else {
            continue;
        };
        if Some(fd) == self_dir {
            offset = entry.offset();
            continue;
        }
        if visited == PAGE_SIZE {
            page.next_cursor = Some(format!("{identity}{offset}"));
            break;
        }
        visited += 1;
        match readlinkat_raw(dir.fd()?, entry.file_name(), &mut target[..]) {
            Ok(n) => {
                let size = n.min(TARGET_BYTES);
                if size > remaining {
                    page.next_cursor = Some(format!("{identity}{offset}"));
                    break;
                }
                page.entries.push(Descriptor {
                    fd,
                    target: String::from_utf8_lossy(&target[..size]).into_owned(),
                    truncated: size < n,
                    target_id: (ids && size == n).then(|| target_id(&target[..size])),
                });
                remaining -= size;
            }
            Err(Errno::NOENT) => {} // 列舉期間描述元可能已關閉。
            Err(e) => {
                return Err(e).with_context(|| format!("無法讀取 PID {pid} 描述元 {fd} 的目標"));
            }
        }
        offset = entry.offset();
    }
    if let Some(expected) = expected
        && start_ticks(dir.fd()?, c"../stat")? != expected
    {
        return Err(Errno::STALE).context("查詢期間程序啟動時間已變更");
    }
    Ok(page)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{ffi::OsStr, io::{Seek, SeekFrom}, os::unix::ffi::OsStrExt};

    #[test]
    fn descriptor_detail_reads_offset_mode_and_inode_without_opening_target() -> Result<()> {
        use std::os::unix::fs::MetadataExt;
        let mut target = tempfile::NamedTempFile::new()?;
        target.as_file_mut().seek(SeekFrom::Start(8192))?;
        let pid = std::process::id().to_string();
        let fd = target.as_file().as_raw_fd().to_string();
        let detail = read_detail(&pid, &fd, None)?;
        assert_eq!(detail.target, target.path().to_string_lossy());
        assert_eq!(detail.metadata.position_bytes, Some(8192));
        assert_eq!(detail.metadata.access, Some("read_write"));
        assert_eq!(detail.metadata.inode, Some(target.as_file().metadata()?.ino()));
        assert!(detail.metadata.mount_id.is_some());
        assert!(read_detail(&pid, &fd, Some(detail.start_ticks.wrapping_add(1))).is_err());
        assert!(read_detail(&pid, "../stat", None).is_err());
        let reference = rustix::fs::open(target.path(), OFlags::PATH, Mode::empty())?;
        let detail = read_detail(&pid, &reference.as_raw_fd().to_string(), None)?;
        assert_eq!(detail.metadata.access, Some("path"));
        let older = Metadata::parse("pos:\t-1\nflags:\t02000001\ntfd:\t99\n");
        assert_eq!(older.position_bytes, Some(-1));
        assert_eq!(older.access, Some("write_only"));
        assert!(older.inode.is_none() && older.mount_id.is_none());
        let dir = tempfile::tempdir()?;
        let path = dir.path().join(OsStr::from_bytes(b"sample-\xff"));
        let file = File::create(&path)?;
        let fd = file.as_raw_fd() as u32;
        let report = read_detail(&pid, &fd.to_string(), None)?;
        assert!(report.target_hex.as_deref().is_some_and(|text| text.ends_with("ff")));
        let mut cursor = "0".to_owned();
        loop {
            let page = read_page_with_ids(&pid, &cursor, None, true)?;
            if let Some(row) = page.entries.iter().find(|row| row.fd == fd) {
                assert_eq!(row.target_id.as_deref(), Some(report.target_id.as_str()));
                break;
            }
            cursor = page.next_cursor.context("清單找不到測試用的描述元")?;
        }
        Ok(())
    }
}
