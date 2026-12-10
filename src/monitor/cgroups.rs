use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{fs::File, io::Read};

#[derive(Serialize)]
pub struct Membership {
    pub version: u8,
    pub hierarchy_id: u32,
    pub controllers: Vec<String>,
    pub path: String,
}

#[derive(Serialize)]
pub struct Report {
    pub pid: u32,
    pub start_ticks: u64,
    pub memberships: Vec<Membership>,
}

fn parse(raw: &str) -> Result<Vec<Membership>> {
    raw.split_terminator('\n')
        .map(|line| {
            let mut fields = line.splitn(3, ':');
            let id: u32 = fields.next().unwrap_or_default().parse()?;
            let controllers = fields.next().context("核心未回報 cgroup 控制器欄位")?;
            let path = fields.next().context("核心未回報 cgroup 路徑")?;
            ensure!(
                path.starts_with('/') && (id != 0 || controllers.is_empty()),
                "核心提供的 cgroup 紀錄格式無法辨識"
            );
            Ok(Membership {
                version: if id == 0 { 2 } else { 1 },
                hierarchy_id: id,
                controllers: controllers
                    .split_terminator(',')
                    .map(str::to_owned)
                    .collect(),
                path: path.to_owned(),
            })
        })
        .collect()
}

fn read_membership(dir: &File, pid: u32) -> Result<Vec<u8>> {
    let file = openat(
        dir,
        c"cgroup",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )
    .with_context(|| format!("無法讀取 PID {pid} 的 cgroup 隸屬"))?;
    const MAX_BYTES: u64 = 128 * 1024;
    let mut raw = Vec::new();
    File::from(file).take(MAX_BYTES + 1).read_to_end(&mut raw)?;
    ensure!(raw.len() as u64 <= MAX_BYTES, "cgroup 紀錄超過讀取上限");
    Ok(raw)
}

pub struct ProcessMembership {
    dir: File,
    pub pid: u32,
    pub start_ticks: u64,
    pub raw: Vec<u8>,
}

impl ProcessMembership {
    pub fn open(raw_pid: &str) -> Result<Self> {
        let pid = parse_pid(raw_pid)?;
        // 使用同一個 procfs 目錄讀取身分和 cgroup，避免 PID 回收時混用新舊程序資料。
        let dir = File::open(format!("/proc/{pid}"))
            .with_context(|| format!("無法開啟 PID {pid} 的程序目錄"))?;
        let start_ticks = start_ticks(&dir, c"stat")?;
        let raw = read_membership(&dir, pid)?;
        Ok(Self {
            dir,
            pid,
            start_ticks,
            raw,
        })
    }

    pub fn verify(&self) -> Result<()> {
        if self.raw != read_membership(&self.dir, self.pid)? {
            return Err(rustix::io::Errno::STALE)
                .with_context(|| format!("讀取期間 PID {} 的控制群組已變更，請重試", self.pid));
        }
        Ok(())
    }

    pub fn report(&self) -> Result<Report> {
        Ok(Report {
            pid: self.pid,
            start_ticks: self.start_ticks,
            memberships: parse(&String::from_utf8_lossy(&self.raw))?,
        })
    }
}

pub fn read(raw_pid: &str) -> Result<Report> {
    ProcessMembership::open(raw_pid)?.report()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hybrid_hierarchies_preserve_controller_names_and_namespace_paths() -> Result<()> {
        let groups = parse(
            "7:cpu,cpuacct:/units/app:demo\n2:name=systemd:/user\n0::/../worker (deleted)\n",
        )?;
        assert_eq!(groups.len(), 3);
        assert_eq!(groups[0].version, 1);
        assert_eq!(groups[0].hierarchy_id, 7);
        assert_eq!(groups[0].controllers, ["cpu", "cpuacct"]);
        assert_eq!(groups[0].path, "/units/app:demo");
        assert_eq!(groups[1].controllers, ["name=systemd"]);
        assert_eq!(groups[2].version, 2);
        assert!(groups[2].controllers.is_empty());
        assert_eq!(groups[2].path, "/../worker (deleted)");
        assert!(parse("")?.is_empty());
        assert!(parse("0:cpu:/app\n").is_err());
        Ok(())
    }
}
