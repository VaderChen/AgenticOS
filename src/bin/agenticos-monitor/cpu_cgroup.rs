//! 查詢執行工具所在群組的 CPU 頻寬與累計節流資料。
use super::cgroup_scope::{self, Group, Location};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs,
    io::{self, BufRead, BufReader},
    path::Path,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
struct Quota {
    quota_usec: Option<u64>,
    period_usec: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
pub(super) struct Bandwidth {
    pub(super) quota_usec: u64,
    pub(super) period_usec: u64,
    parent_levels: usize,
}

impl Bandwidth {
    fn finite(quota: Quota, parent_levels: usize) -> Option<Self> {
        Some(Self {
            quota_usec: quota.quota_usec?,
            period_usec: quota.period_usec,
            parent_levels,
        })
    }

    fn tighter_than(self, other: Self) -> bool {
        u128::from(self.quota_usec) * u128::from(other.period_usec)
            < u128::from(other.quota_usec) * u128::from(self.period_usec)
    }
}

#[derive(Debug, Serialize)]
struct VisibleBandwidth {
    minimum: Option<Bandwidth>,
    reached_mount_root: bool,
}

#[derive(Debug, Default, Serialize)]
pub(super) struct Report {
    status: &'static str,
    version: Option<u8>,
    group: Option<String>,
    quota: Option<Quota>,
    visible_bandwidth: Option<VisibleBandwidth>,
    cpu_stat: BTreeMap<String, u64>,
    usage_usec: Option<u64>,
    throttled_usec: Option<u64>,
    local_throttled_usec: Option<u64>,
}

impl Report {
    pub(super) fn process_limits(&self) -> (Option<Bandwidth>, Option<u64>, bool) {
        (
            self.visible_bandwidth
                .as_ref()
                .and_then(|view| view.minimum),
            self.cpu_stat.get("nr_throttled").copied(),
            self.status == "group_not_visible"
                || self
                    .visible_bandwidth
                    .as_ref()
                    .is_some_and(|view| !view.reached_mount_root),
        )
    }
}

fn control(path: &Path, name: &str) -> io::Result<Option<String>> {
    match fs::read_to_string(path.join(name)) {
        Ok(text) => Ok(Some(text)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

fn quota(path: &Path, version: u8) -> Result<Option<Quota>> {
    let read = |name| control(path, name).with_context(|| format!("無法讀取 {name}"));
    let (quota_usec, period_usec) = if version == 2 {
        let Some(text) = read("cpu.max")? else {
            return Ok(None);
        };
        let mut words = text.split_whitespace();
        let (raw, period) = words.next().zip(words.next()).context("cpu.max 格式無效")?;
        ensure!(words.next().is_none(), "cpu.max 格式無效");
        let quota = (raw != "max").then(|| raw.parse::<u64>()).transpose()?;
        (quota, period.parse::<u64>()?)
    } else {
        let (Some(raw), Some(period)) = (read("cpu.cfs_quota_us")?, read("cpu.cfs_period_us")?)
        else {
            return Ok(None);
        };
        let raw = raw.trim();
        let quota = (raw != "-1").then(|| raw.parse::<u64>()).transpose()?;
        (quota, period.trim().parse::<u64>()?)
    };
    ensure!(
        period_usec > 0 && quota_usec != Some(0),
        "cgroup CPU 額度或週期無效"
    );
    Ok(Some(Quota {
        quota_usec,
        period_usec,
    }))
}

fn counters(path: &Path, name: &str) -> Result<BTreeMap<String, u64>> {
    let mut result = BTreeMap::new();
    if let Some(raw) = control(path, name).with_context(|| format!("無法讀取 {name}"))? {
        for line in raw.lines() {
            let mut parts = line.split_whitespace();
            let (key, raw) = parts
                .next()
                .zip(parts.next())
                .context("CPU 計數器格式無效")?;
            let value = raw
                .parse::<u64>()
                .with_context(|| format!("{name} 的 {key} 數值無效"))?;
            ensure!(
                parts.next().is_none() && result.insert(key.into(), value).is_none(),
                "{name} 的 {key} 欄位格式無效"
            );
        }
    }
    Ok(result)
}

fn visible_bandwidth(
    location: Location,
    version: u8,
    local: Option<Quota>,
) -> Result<VisibleBandwidth> {
    let mut minimum = local.and_then(|q| Bandwidth::finite(q, 0));
    let reached_mount_root = location.walk_ancestors(|path, levels| {
        let upper = match quota(path, version) {
            Ok(result) => result,
            Err(e)
                if e.downcast_ref::<io::Error>()
                    .is_some_and(|e| e.kind() == io::ErrorKind::PermissionDenied) =>
            {
                return Ok(false);
            }
            Err(e) => return Err(e),
        };
        if let Some(bound) = upper.and_then(|q| Bandwidth::finite(q, levels))
            && minimum.is_none_or(|old| bound.tighter_than(old))
        {
            minimum = Some(bound);
        }
        Ok(true)
    })?;
    Ok(VisibleBandwidth {
        minimum,
        reached_mount_root,
    })
}

pub(super) fn snapshot(membership: &[u8], mounts: impl BufRead, pid: u32) -> Result<Report> {
    let Some(group) = Group::current(membership, b"cpu") else {
        return Ok(Report {
            status: "no_controller",
            ..Report::default()
        });
    };
    let mut report = Report {
        status: "group_not_visible",
        version: Some(group.version),
        group: Some(group.member.to_string_lossy().into_owned()),
        ..Report::default()
    };
    let Some(location) = group.widest(mounts, pid)? else {
        return Ok(report);
    };
    let path = location.path();
    report.quota = quota(&path, group.version)?;
    report.cpu_stat = counters(&path, "cpu.stat")?;
    if group.version == 2 {
        report.usage_usec = report.cpu_stat.get("usage_usec").copied();
        report.throttled_usec = report.cpu_stat.get("throttled_usec").copied();
        report.local_throttled_usec = counters(&path, "cpu.stat.local")?
            .get("throttled_usec")
            .copied();
    } else {
        report.throttled_usec = report.cpu_stat.get("throttled_time").map(|ns| ns / 1000);
        // v1 的 cpuacct 若掛載在不同階層，該用量不一定屬於同一群組。
        if let Some(text) = control(&path, "cpuacct.usage").context("無法讀取 cpuacct.usage")? {
            report.usage_usec = Some(
                text.trim()
                    .parse::<u64>()
                    .context("cpuacct.usage 數值無效")?
                    / 1000,
            );
        }
    }
    let bandwidth = visible_bandwidth(location, group.version, report.quota)?;
    report.status = if report.quota.is_some()
        || !report.cpu_stat.is_empty()
        || report.usage_usec.is_some()
        || report.local_throttled_usec.is_some()
        || bandwidth.minimum.is_some()
    {
        "available"
    } else {
        "no_cpu_files"
    };
    report.visible_bandwidth = Some(bandwidth);
    Ok(report)
}

fn read() -> Result<Report> {
    let Some(membership) = cgroup_scope::read_membership()? else {
        return Ok(Report {
            status: "proc_cgroup_unavailable",
            ..Report::default()
        });
    };
    let report = snapshot(
        &membership,
        BufReader::new(fs::File::open("/proc/self/mountinfo")?),
        std::process::id(),
    )?;
    cgroup_scope::verify_membership(&membership)?;
    Ok(report)
}

pub(super) fn print(json: bool) -> Result<()> {
    let report = read()?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    if let (Some(version), Some(group)) = (report.version, &report.group) {
        println!("CPU 控制群組 v{version}\t{}", super::clean(group));
    }
    if let Some(quota) = report.quota {
        let value = quota
            .quota_usec
            .map_or_else(|| "無限額".into(), |n| format!("{n} µs"));
        println!("本群組額度／週期\t{value}／{} µs", quota.period_usec);
    }
    if let Some(visible) = report.visible_bandwidth {
        if let Some(bound) = visible.minimum {
            let cores = bound.quota_usec as f64 / bound.period_usec as f64;
            println!(
                "可見的最緊額度\t{} µs／{} µs（約 {cores:.3} 個邏輯核心，距本群組 {} 層）",
                bound.quota_usec, bound.period_usec, bound.parent_levels
            );
        }
        if !visible.reached_mount_root {
            println!("部分可見上層無法查閱");
        }
    }
    for (label, value) in [
        ("累計 CPU 使用時間", report.usage_usec),
        ("本群組額度造成的累計節流時間", report.throttled_usec),
        ("本群組執行佇列的累計節流時間", report.local_throttled_usec),
    ] {
        if let Some(value) = value {
            println!("{label}\t{value} µs");
        }
    }
    match report.status {
        "proc_cgroup_unavailable" => println!("核心沒有提供程序的 cgroup 資料"),
        "no_controller" => println!("程序沒有 CPU 控制群組"),
        "group_not_visible" => println!("目前的掛載命名空間看不到這個群組"),
        "no_cpu_files" => println!("核心未在此群組提供 CPU 額度或統計"),
        _ => {
            for (name, count) in report.cpu_stat {
                println!("{name}\t{count}");
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mount(path: &Path, root: &str, kind: &str, controllers: &str) -> Result<String> {
        let id = super::super::system_io::fd_mount_id(&fs::File::open(path)?)?
            .context("測試主機未提供掛載 ID")?;
        Ok(format!(
            "{id} 1 0:1 {root} {} rw - {kind} cgroup {controllers}\n",
            path.display()
        ))
    }

    #[test]
    fn v2_compares_quota_ratios_and_prefers_the_mount_with_visible_ancestors() -> Result<()> {
        let root = tempfile::tempdir()?;
        let parent = root.path().join("app");
        let leaf = parent.join("worker");
        fs::create_dir_all(&leaf)?;
        fs::write(root.path().join("cpu.max"), "160000 200000\n")?;
        fs::write(parent.join("cpu.max"), "175000 250000\n")?;
        fs::write(leaf.join("cpu.max"), "100000 100000\n")?;
        fs::write(
            leaf.join("cpu.stat"),
            "usage_usec 6780\nnr_periods 89\nnr_throttled 0\nthrottled_usec 0\n",
        )?;
        fs::write(leaf.join("cpu.stat.local"), "throttled_usec 182\n")?;
        let shallow = mount(&leaf, "/app/worker", "cgroup2", "rw")?;
        let deeper = mount(root.path(), "/", "cgroup2", "rw")?;
        let report = snapshot(
            b"0::/app/worker\n",
            format!("{shallow}{deeper}").as_bytes(),
            std::process::id(),
        )?;
        assert_eq!(report.status, "available");
        assert_eq!(report.version, Some(2));
        assert_eq!(report.usage_usec, Some(6780));
        assert_eq!(report.throttled_usec, Some(0));
        assert_eq!(report.local_throttled_usec, Some(182));
        let bound = report.visible_bandwidth.unwrap();
        assert!(bound.reached_mount_root);
        assert_eq!(
            bound.minimum,
            Some(Bandwidth {
                quota_usec: 175000,
                period_usec: 250000,
                parent_levels: 1,
            })
        );
        assert_eq!(
            snapshot(b"0::/app/worker\n", shallow.as_bytes(), std::process::id())?
                .visible_bandwidth
                .unwrap()
                .minimum
                .unwrap()
                .parent_levels,
            0
        );
        Ok(())
    }

    #[test]
    fn v1_prefers_cpu_over_unified_and_normalizes_nanoseconds() -> Result<()> {
        let root = tempfile::tempdir()?;
        let leaf = root.path().join("client");
        fs::create_dir(&leaf)?;
        for (path, value) in [(root.path(), "25000"), (leaf.as_path(), "-1")] {
            fs::write(path.join("cpu.cfs_period_us"), "100000\n")?;
            fs::write(path.join("cpu.cfs_quota_us"), value)?;
        }
        fs::write(
            leaf.join("cpu.stat"),
            "nr_periods 100\nnr_throttled 25\nthrottled_time 3478110\n",
        )?;
        fs::write(leaf.join("cpuacct.usage"), "12300001\n")?;
        let mut mounts = mount(root.path(), "/", "cgroup2", "rw")?;
        mounts.push_str(&mount(
            root.path(),
            "/team\\040A",
            "cgroup",
            "rw,cpu,cpuacct",
        )?);
        let report = snapshot(
            b"0::/\n5:cpu,cpuacct:/team A/client\n",
            mounts.as_bytes(),
            std::process::id(),
        )?;
        assert_eq!(report.status, "available");
        assert_eq!(report.version, Some(1));
        assert_eq!(report.quota.unwrap().quota_usec, None);
        assert_eq!(report.cpu_stat["nr_throttled"], 25);
        assert_eq!(report.throttled_usec, Some(3478));
        assert_eq!(report.usage_usec, Some(12300));
        assert_eq!(report.local_throttled_usec, None);
        assert_eq!(
            report
                .visible_bandwidth
                .unwrap()
                .minimum
                .unwrap()
                .quota_usec,
            25000
        );
        Ok(())
    }

    #[test]
    fn missing_limits_counters_and_out_of_namespace_paths_are_distinct() -> Result<()> {
        let root = tempfile::tempdir()?;
        let mounts = mount(root.path(), "/", "cgroup2", "rw")?;
        let sample = || snapshot(b"0::/\n", mounts.as_bytes(), std::process::id());
        assert_eq!(sample()?.status, "no_cpu_files");
        fs::write(root.path().join("cpu.stat"), "usage_usec 0\n")?;
        let report = sample()?;
        assert_eq!(report.status, "available");
        assert!(report.quota.is_none());
        assert_eq!(report.usage_usec, Some(0));
        assert_eq!(report.throttled_usec, None);
        assert_eq!(
            snapshot(b"0::/../outside\n", mounts.as_bytes(), std::process::id())?.status,
            "group_not_visible"
        );
        fs::write(root.path().join("cpu.max"), "max 0\n")?;
        assert!(sample().is_err());
        Ok(())
    }
}
