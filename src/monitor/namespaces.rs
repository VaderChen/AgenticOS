use super::proc_entries::ProcessDirectory;
use anyhow::{Context, Result};
use rustix::{
    fs::{Dir, Mode, OFlags, openat, readlinkat_raw},
    io::Errno,
};
use serde::Serialize;
use std::fs::File;

#[derive(Serialize)]
pub struct Namespace {
    pub name: String,
    pub inode: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub unavailable: Option<&'static str>,
}

#[derive(Serialize)]
pub struct Report {
    pub pid: u32,
    pub start_ticks: u64,
    pub namespaces: Vec<Namespace>,
}

pub fn read(pid: &str) -> Result<Report> {
    let ProcessDirectory {
        pid,
        start_ticks,
        mut dir,
        ..
    } = ProcessDirectory::open(pid, "ns", "0")?;
    Ok(Report {
        pid,
        start_ticks,
        namespaces: read_entries(pid, &mut dir)?,
    })
}

/// 從與程序身分查詢相同的程序目錄讀取命名空間。
pub fn read_at(pid: u32, process: &File) -> Result<Vec<Namespace>> {
    let fd = openat(
        process,
        c"ns",
        OFlags::RDONLY | OFlags::CLOEXEC | OFlags::DIRECTORY,
        Mode::empty(),
    )?;
    read_entries(pid, &mut Dir::new(fd)?)
}

fn read_entries(pid: u32, dir: &mut Dir) -> Result<Vec<Namespace>> {
    let mut namespaces = Vec::new();
    let mut target = [0u8; 128];
    while let Some(entry) = dir.read() {
        let entry = entry?;
        let name = entry.file_name().to_str()?;
        if matches!(name, "." | "..") {
            continue;
        }
        let (inode, unavailable) =
            match readlinkat_raw(dir.fd()?, entry.file_name(), &mut target[..]) {
                Ok(0) | Err(Errno::NOENT) => (None, Some("not_available")),
                Err(Errno::ACCESS | Errno::PERM) => (None, Some("permission_denied")),
                Err(e) => {
                    return Err(e)
                        .with_context(|| format!("無法讀取 PID {pid} 的 {name} 命名空間"));
                }
                Ok(n) => {
                    let value = std::str::from_utf8(&target[..n])?;
                    // 例如 pid_for_children 的目標形式仍為 pid:[inum]。
                    let kind = name.strip_suffix("_for_children").unwrap_or(name);
                    let inode = value
                        .strip_prefix(kind)
                        .and_then(|s| s.strip_prefix(":["))
                        .and_then(|s| s.strip_suffix(']'))
                        .and_then(|s| s.parse::<u64>().ok())
                        .with_context(|| format!("無法解析 PID {pid} 的 {name} 命名空間編號"))?;
                    (Some(inode), None)
                }
            };
        namespaces.push(Namespace {
            name: name.into(),
            inode,
            unavailable,
        });
    }
    namespaces.sort_unstable_by(|a, b| a.name.cmp(&b.name));
    Ok(namespaces)
}
