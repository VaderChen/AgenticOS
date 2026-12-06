use super::proc_entries::ProcessDirectory;
use anyhow::{Context, Result};
use rustix::fs::{CWD, Mode, OFlags, major, minor, openat, readlinkat_raw};
use serde::Serialize;
use std::{
    ffi::CStr,
    fs::File,
    io,
    os::{
        fd::{AsFd, AsRawFd},
        unix::fs::MetadataExt,
    },
};

const MAX_SCANNED: usize = 128;
const MAX_ROWS: usize = 16;
const NAME_BYTES: usize = 256;

#[derive(Serialize)]
pub struct Entry {
    pub fd: u32,
    pub device: String,
    pub inode: String,
    pub size_bytes: u64,
    pub allocated_bytes: Option<u64>,
    pub target: Option<String>,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub truncated: bool,
}

#[derive(Serialize)]
pub struct Page {
    pub pid: u32,
    pub scanned_fds: usize,
    pub vanished_fds: usize,
    pub denied_fds: usize,
    pub entries: Vec<Entry>,
    pub next_cursor: Option<String>,
}

fn inspect(dir: impl AsFd, name: &CStr, fd: u32) -> io::Result<Option<Entry>> {
    // O_PATH 固定描述元當下指向的物件，只取中繼資料，不會讀取檔案或阻塞在管線。
    let file = File::from(openat(
        dir,
        name,
        OFlags::PATH | OFlags::CLOEXEC,
        Mode::empty(),
    )?);
    let meta = file.metadata()?;
    if !meta.is_file() || meta.nlink() != 0 {
        return Ok(None);
    }
    // 名稱也從固定的物件取得，避免原程序關閉並重用 FD 後與 inode 對不上。
    let mut buffer = [0u8; NAME_BYTES + 1];
    let n = readlinkat_raw(
        CWD,
        format!("/proc/self/fd/{}", file.as_raw_fd()),
        &mut buffer,
    )
    .ok();
    Ok(Some(Entry {
        fd,
        device: format!("{}:{}", major(meta.dev()), minor(meta.dev())),
        inode: meta.ino().to_string(),
        size_bytes: meta.size(),
        allocated_bytes: meta.blocks().checked_mul(512),
        target: n.map(|n| String::from_utf8_lossy(&buffer[..n.min(NAME_BYTES)]).into_owned()),
        truncated: n.is_some_and(|n| n > NAME_BYTES),
    }))
}

pub fn read_page(pid: &str, cursor: &str) -> Result<Page> {
    read_page_for(pid, cursor, None)
}

pub fn read_page_for(pid: &str, cursor: &str, start_ticks: Option<u64>) -> Result<Page> {
    let cursor = match cursor {
        "" | "0" => "0",
        value => value
            .strip_prefix("unlinked:")
            .filter(|s| !s.is_empty() && *s != "0")
            .context("未連結檔案的分頁位置無效")?,
    };
    let ProcessDirectory {
        pid,
        mut dir,
        identity,
        mut offset,
        ..
    } = ProcessDirectory::open_expected(pid, "fd", cursor, start_ticks)?;
    let own_directory = (pid == std::process::id()).then_some(dir.fd()?.as_raw_fd() as u32);
    let mut page = Page {
        pid,
        scanned_fds: 0,
        vanished_fds: 0,
        denied_fds: 0,
        entries: Vec::new(),
        next_cursor: None,
    };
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
        if Some(fd) == own_directory {
            offset = entry.offset();
            continue;
        }
        if page.scanned_fds == MAX_SCANNED || page.entries.len() == MAX_ROWS {
            page.next_cursor = Some(format!("unlinked:{identity}{offset}"));
            break;
        }
        page.scanned_fds += 1;
        match inspect(dir.fd()?, entry.file_name(), fd) {
            Ok(Some(row)) => page.entries.push(row),
            Ok(None) => {}
            Err(err) if err.kind() == io::ErrorKind::NotFound => page.vanished_fds += 1,
            Err(err) if err.kind() == io::ErrorKind::PermissionDenied => page.denied_fds += 1,
            Err(err) => {
                return Err(err).with_context(|| format!("無法查詢 PID {pid} 的描述元 {fd}"));
            }
        }
        offset = entry.offset();
    }
    Ok(page)
}
