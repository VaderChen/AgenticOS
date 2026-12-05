use super::proc_entries::ProcessDirectory;
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{
    ffi::CStr,
    fs::File,
    io::{self, Read},
    os::fd::{AsFd, OwnedFd},
};

const PAGE_SIZE: usize = 32;

#[derive(Serialize)]
pub struct Thread {
    pub tid: u32,
    pub name: String,
    pub state: String,
    pub user_seconds: f64,
    pub system_seconds: f64,
    pub start_ticks: u64,
    pub last_cpu: Option<u32>,
    pub wait_channel: Option<String>,
}

#[derive(Serialize)]
pub struct Page {
    pub pid: u32,
    pub entries: Vec<Thread>,
    pub next_cursor: Option<String>,
}

fn read_field(dir: &OwnedFd, name: &CStr, max: u64) -> io::Result<String> {
    let file = openat(dir, name, OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty())?;
    let mut bytes = Vec::new();
    File::from(file).take(max).read_to_end(&mut bytes)?;
    Ok(String::from_utf8_lossy(&bytes).into_owned())
}

fn parse_stat(tid: u32, stat: &str, hz: f64) -> Option<Thread> {
    let (name, rest) = stat.split_once('(')?.1.rsplit_once(')')?;
    let mut fields = rest.split_ascii_whitespace();
    let state = fields.next()?.to_owned();
    let user = fields.nth(10)?.parse::<u64>().ok()?; // 第 14 欄 utime
    let system = fields.next()?.parse::<u64>().ok()?;
    let start_ticks = fields.nth(6)?.parse().ok()?; // 第 22 欄 starttime
    let last_cpu = fields.nth(16).and_then(|v| v.parse().ok()); // 第 39 欄 processor
    Some(Thread {
        tid,
        name: name.to_owned(),
        state,
        user_seconds: user as f64 / hz,
        system_seconds: system as f64 / hz,
        start_ticks,
        last_cpu,
        wait_channel: None,
    })
}

fn read_thread(dir: impl AsFd, name: &CStr, tid: u32, hz: f64) -> io::Result<Thread> {
    let task = openat(
        dir,
        name,
        OFlags::DIRECTORY | OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let mut thread = parse_stat(tid, &read_field(&task, c"stat", 4096)?, hz)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "無法解析執行緒狀態"))?;
    if matches!(thread.state.as_str(), "S" | "D" | "I")
        && let Ok(channel) = read_field(&task, c"wchan", 256)
    {
        let name = channel.trim();
        // 權限或核心組態可能隱藏等待位置。
        if !name.is_empty() && name != "0" {
            thread.wait_channel = Some(name.to_owned());
        }
    }
    Ok(thread)
}

pub fn read_page(pid: &str, cursor: &str) -> Result<Page> {
    read_page_for(pid, cursor, None)
}

pub fn read_page_for(pid: &str, cursor: &str, expected_start: Option<u64>) -> Result<Page> {
    let ProcessDirectory {
        pid,
        mut dir,
        identity,
        mut offset,
        ..
    } = ProcessDirectory::open_expected(pid, "task", cursor, expected_start)?;
    let hz = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    ensure!(hz > 0, "無法取得核心計時頻率");
    let mut page = Page {
        pid,
        entries: Vec::new(),
        next_cursor: None,
    };
    let mut visited = 0;
    while let Some(entry) = dir.read() {
        let entry = entry?;
        let Some(tid) = entry
            .file_name()
            .to_str()
            .ok()
            .and_then(|n| n.parse::<u32>().ok())
        else {
            continue;
        };
        if visited == PAGE_SIZE {
            page.next_cursor = Some(format!("{identity}{offset}"));
            break;
        }
        visited += 1;
        let next = entry.offset();
        match read_thread(dir.fd()?, entry.file_name(), tid, hz as f64) {
            Ok(thread) => page.entries.push(thread),
            Err(e) if matches!(e.raw_os_error(), Some(libc::ENOENT | libc::ESRCH)) => {}
            Err(e) => return Err(e).with_context(|| format!("無法讀取 PID {pid} 的 TID {tid}")),
        }
        offset = next;
    }
    Ok(page)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn thread_stat_keeps_names_ticks_and_cpu_number() {
        let mut fields: Vec<String> = (3..=40).map(|n| n.to_string()).collect();
        fields[0] = "S".into();
        fields[14 - 3] = "251".into();
        fields[15 - 3] = "25".into();
        let name = "兩個 )\n(括號";
        let stat = format!("27 ({name}) {}", fields.join(" "));
        let thread = parse_stat(27, &stat, 100.0).unwrap();
        assert_eq!((thread.name.as_str(), thread.state.as_str()), (name, "S"));
        assert_eq!((thread.user_seconds, thread.system_seconds), (2.51, 0.25));
        assert_eq!((thread.start_ticks, thread.last_cpu), (22, Some(39)));
        let short = format!("27 (older) {}", fields[..20].join(" "));
        assert!(parse_stat(27, &short, 100.).unwrap().last_cpu.is_none());
    }
}
