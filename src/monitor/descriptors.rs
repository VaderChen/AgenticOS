use super::proc_entries::{ProcessDirectory, start_ticks};
use anyhow::{Context, Result};
use rustix::fs::readlinkat_raw;
use rustix::io::Errno;
use serde::Serialize;
use std::os::fd::AsRawFd;

const PAGE_SIZE: usize = 32;
// 預留 JSON 跳脫字元與欄位的空間，使單次查詢維持在工具的 32 KiB 文字預算內。
const TARGET_BYTES: usize = 4096;

#[derive(Serialize)]
pub struct Descriptor {
    pub fd: u32,
    pub target: String,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub truncated: bool,
}

#[derive(Serialize)]
pub struct Page {
    pub pid: u32,
    pub entries: Vec<Descriptor>,
    pub next_cursor: Option<String>,
}

pub fn read_page(pid: &str, cursor: &str) -> Result<Page> {
    read_page_for(pid, cursor, None)
}

pub fn read_page_for(pid: &str, cursor: &str, expected: Option<u64>) -> Result<Page> {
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
