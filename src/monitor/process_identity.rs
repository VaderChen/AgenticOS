use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{fs::File, io::Read};

#[derive(Serialize)]
pub struct Ids {
    pub real: u32,
    pub effective: u32,
    pub saved: u32,
    pub filesystem: u32,
}

impl Ids {
    fn parse(value: &str) -> Option<Self> {
        let mut numbers = value.split_ascii_whitespace();
        let mut next = || numbers.next()?.parse().ok();
        let ids = Self {
            real: next()?,
            effective: next()?,
            saved: next()?,
            filesystem: next()?,
        };
        numbers.next().is_none().then_some(ids)
    }
}

#[derive(Default, Serialize)]
pub struct Capabilities {
    pub inheritable: Option<String>,
    pub permitted: Option<String>,
    pub effective: Option<String>,
    pub bounding: Option<String>,
    pub ambient: Option<String>,
}

#[derive(Default, Serialize)]
pub struct Report {
    pub pid: u32,
    pub start_ticks: u64,
    pub uid: Option<Ids>,
    pub gid: Option<Ids>,
    pub supplementary_groups: Option<Vec<u32>>,
    pub capabilities: Capabilities,
    pub no_new_privs: Option<bool>,
    pub seccomp_mode: Option<u32>,
    pub seccomp_filters: Option<u32>,
}

impl Report {
    fn from_status(pid: u32, start_ticks: u64, status: &[u8]) -> Self {
        let mut report = Self {
            pid,
            start_ticks,
            ..Self::default()
        };
        // 程序名稱可能不是 UTF-8。只解讀核心定義的身分與沙箱欄位。
        for line in String::from_utf8_lossy(status).lines() {
            let Some((name, value)) = line.split_once(':') else {
                continue;
            };
            let value = value.trim();
            let capability = || {
                (!value.is_empty() && value.bytes().all(|c| c.is_ascii_hexdigit()))
                    .then(|| value.to_owned())
            };
            match name {
                "Uid" => report.uid = Ids::parse(value),
                "Gid" => report.gid = Ids::parse(value),
                "Groups" => {
                    report.supplementary_groups = value
                        .split_ascii_whitespace()
                        .map(str::parse)
                        .collect::<Result<Vec<_>, _>>()
                        .ok();
                }
                "CapInh" => report.capabilities.inheritable = capability(),
                "CapPrm" => report.capabilities.permitted = capability(),
                "CapEff" => report.capabilities.effective = capability(),
                "CapBnd" => report.capabilities.bounding = capability(),
                "CapAmb" => report.capabilities.ambient = capability(),
                "NoNewPrivs" => {
                    report.no_new_privs = match value {
                        "0" => Some(false),
                        "1" => Some(true),
                        _ => None,
                    };
                }
                "Seccomp" => report.seccomp_mode = value.parse().ok(),
                "Seccomp_filters" => report.seccomp_filters = value.parse().ok(),
                _ => {}
            }
        }
        report
    }
}

pub fn read(pid: &str) -> Result<Report> {
    let pid = parse_pid(pid)?;
    // stat 與 status 以同一個程序目錄為基準，PID 回收時不會改讀新程序。
    let dir = File::open(format!("/proc/{pid}"))
        .with_context(|| format!("無法開啟 PID {pid} 的程序目錄"))?;
    read_at(pid, &dir)
}

/// 由呼叫端已持有的程序目錄讀取身分。
pub fn read_at(pid: u32, dir: &File) -> Result<Report> {
    let start = start_ticks(dir, c"stat")?;
    let status = openat(
        dir,
        c"status",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )
    .with_context(|| format!("無法讀取 PID {pid} 的程序狀態"))?;
    // 保留 Linux 所允許的補充群組容量。達到上限時回報錯誤，避免把截斷值當成完整清單。
    const STATUS_LIMIT: u64 = 1024 * 1024;
    let mut bytes = Vec::new();
    File::from(status)
        .take(STATUS_LIMIT + 1)
        .read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= STATUS_LIMIT, "程序狀態超過讀取上限");
    let report = Report::from_status(pid, start, &bytes);
    ensure!(
        report.uid.is_some() && report.gid.is_some(),
        "程序身分資料不完整"
    );
    Ok(report)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn distinguishes_unsupported_fields_from_reported_zero() {
        let old = Report::from_status(
            2,
            42,
            b"Name:\t\xff\nUid:\t101 102 103 104\nGid:\t201 202 203 204\nGroups:\t\nCapEff:\t0000000000000000\nSeccomp:\t0\n",
        );
        assert_eq!(old.uid.unwrap().filesystem, 104);
        assert_eq!(old.gid.unwrap().effective, 202);
        assert_eq!(old.supplementary_groups, Some(vec![]));
        assert_eq!(
            old.capabilities.effective.as_deref(),
            Some("0000000000000000")
        );
        assert_eq!(old.seccomp_mode, Some(0));
        assert_eq!(old.seccomp_filters, None);
        assert_eq!(old.no_new_privs, None);
        assert_eq!(old.capabilities.ambient, None);

        let modern = Report::from_status(
            3,
            21,
            b"NoNewPrivs:\t1\nSeccomp:\t2\nSeccomp_filters:\t1\nCapAmb:\t0000f\nGroups:\t4 7\nUid:\t0 0\n",
        );
        assert_eq!(modern.seccomp_mode, Some(2));
        assert_eq!(modern.seccomp_filters, Some(1));
        assert_eq!(modern.no_new_privs, Some(true));
        assert_eq!(modern.capabilities.ambient.as_deref(), Some("0000f"));
        assert_eq!(modern.supplementary_groups, Some(vec![4, 7]));
        assert!(modern.uid.is_none());
    }
}
