use anyhow::{Context, Result, ensure};
use rustix::fs::{Dir, Mode, OFlags, openat};
use std::{
    ffi::CStr,
    fs::File,
    io::{ErrorKind, Read},
    os::fd::AsFd,
};

pub(super) struct ProcessDirectory {
    pub pid: u32,
    pub start_ticks: u64,
    pub dir: Dir,
    pub identity: String,
    pub offset: i64,
}

pub(super) fn parse_pid(pid: &str) -> Result<u32> {
    ensure!(pid.bytes().all(|c| c.is_ascii_digit()), "PID 必須是正整數");
    Ok(pid
        .parse::<i32>()
        .ok()
        .filter(|&n| n > 0)
        .context("PID 必須是正整數")? as u32)
}

pub(super) fn start_ticks(dir: impl AsFd, stat_path: &CStr) -> Result<u64> {
    let stat = openat(
        dir,
        stat_path,
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let mut raw = Vec::new();
    File::from(stat).take(4096).read_to_end(&mut raw)?;
    String::from_utf8_lossy(&raw)
        .rsplit_once(')')
        .and_then(|(_, rest)| rest.split_ascii_whitespace().nth(19))
        .and_then(|s| s.parse::<u64>().ok())
        .context("無法辨識程序啟動時間")
}

impl ProcessDirectory {
    pub fn open(pid: &str, subdir: &str, cursor: &str) -> Result<Self> {
        Self::open_expected(pid, subdir, cursor, None)
    }

    pub fn open_expected(
        pid: &str,
        subdir: &str,
        cursor: &str,
        expected: Option<u64>,
    ) -> Result<Self> {
        let pid = parse_pid(pid)?;
        let file = File::open(format!("/proc/{pid}/{subdir}")).map_err(|e| {
            let why = match e.kind() {
                ErrorKind::PermissionDenied => "權限不足",
                ErrorKind::NotFound => "目前看不到這個程序或目錄",
                _ => "無法開啟目錄",
            };
            anyhow::Error::new(e).context(format!("PID {pid} 的 {subdir} 目錄：{why}"))
        })?;
        let mut dir = Dir::new(file)?;
        // 從已開啟的目錄讀身分與項目，查詢期間即使 PID 回收也不會讀到新程序。
        let start = start_ticks(dir.fd()?, c"../stat")?;
        if expected.is_some_and(|ticks| ticks != start) {
            return Err(rustix::io::Errno::STALE).context("程序啟動時間已變更");
        }
        // 描述元保留既有游標格式。其他目錄只接受自己發出的游標。
        let identity = if subdir == "fd" {
            format!("{pid}:{start}:")
        } else {
            format!("{subdir}:{pid}:{start}:")
        };
        let mut offset = 0;
        if !cursor.is_empty() && cursor != "0" {
            offset = cursor
                .strip_prefix(&identity)
                .and_then(|s| s.parse::<i64>().ok())
                .filter(|n| (2..=i64::from(i32::MAX) + 2).contains(n))
                .context("分頁位置無效或 PID 已變更，請從第一頁重新查詢")?;
            dir.seek(offset)?;
        }
        Ok(Self {
            pid,
            start_ticks: start,
            dir,
            identity,
            offset,
        })
    }
}
