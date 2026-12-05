//! 從同一個 procfs 程序目錄讀取執行檔與工作位置。
use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result};
use rustix::fs::{AtFlags, Mode, OFlags, open, readlinkat, stat, statat};
use rustix::io::Errno;
use std::{
    ffi::OsString,
    fmt::Write as _,
    fs::File,
    os::unix::ffi::{OsStrExt, OsStringExt},
    path::{Path, PathBuf},
};

pub struct Location {
    pub path: Option<PathBuf>,
    pub status: &'static str,
}

pub struct Report {
    pub pid: u32,
    pub start_ticks: u64,
    pub executable: Location,
    pub working_directory: Location,
}

pub fn hex_path(path: &Path) -> String {
    let bytes = path.as_os_str().as_bytes();
    let mut encoded = String::with_capacity(bytes.len() * 2);
    for byte in bytes {
        write!(encoded, "{byte:02x}").expect("String 可接受十六進位輸出");
    }
    encoded
}

impl Report {
    pub fn json(&self) -> serde_json::Value {
        let location = |place: &Location| {
            serde_json::json!({
                "status": place.status,
                "path": place.path.as_deref().map(Path::to_string_lossy),
                "path_hex": place.path.as_deref().filter(|path| path.to_str().is_none()).map(hex_path),
            })
        };
        serde_json::json!({
            "pid": self.pid, "start_ticks": self.start_ticks,
            "executable": location(&self.executable), "working_directory": location(&self.working_directory),
        })
    }
}

fn location(directory: &File, entry: &str) -> Location {
    let target = match readlinkat(directory, entry, Vec::new()) {
        Ok(target) => target,
        Err(error) => {
            return Location {
                path: None,
                status: match error {
                    Errno::ACCESS | Errno::PERM => "permission",
                    Errno::NOENT | Errno::SRCH => "unavailable",
                    _ => "io",
                },
            };
        }
    };
    let path = PathBuf::from(OsString::from_vec(target.into_bytes()));
    // 路徑可能已被刪除、重用，或位於不同的掛載命名空間。核對本機看到的物件。
    let reachable = path.is_absolute()
        && statat(directory, entry, AtFlags::empty())
            .and_then(|target| {
                stat(&path)
                    .map(|local| local.st_dev == target.st_dev && local.st_ino == target.st_ino)
            })
            .unwrap_or(false);
    Location {
        path: Some(path),
        status: if reachable { "ok" } else { "unreachable" },
    }
}

pub fn read(pid: &str, expected: Option<u64>) -> Result<Report> {
    let pid = parse_pid(pid)?;
    let directory = File::from(
        open(
            format!("/proc/{pid}"),
            OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
            Mode::empty(),
        )
        .with_context(|| format!("無法開啟 PID {pid} 的程序目錄"))?,
    );
    let start = start_ticks(&directory, c"stat")?;
    if expected.is_some_and(|ticks| ticks != start) {
        return Err(Errno::STALE).context("程序啟動時間已變更");
    }
    let report = Report {
        pid,
        start_ticks: start,
        executable: location(&directory, "exe"),
        working_directory: location(&directory, "cwd"),
    };
    start_ticks(&directory, c"stat")?;
    Ok(report)
}
