//! 讀取指定程序所在 cgroup v2 的資源等待時間。
use super::cgroup_scope::Group;
use agenticos::monitor::cgroups::ProcessMembership;
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::File,
    io::{self, BufReader, Read},
    path::Path,
    thread,
    time::{Duration, Instant},
};

const FILES: [(&str, &str); 3] = [
    ("cpu", "cpu.pressure"),
    ("memory", "memory.pressure"),
    ("io", "io.pressure"),
];

type Readings = BTreeMap<&'static str, Pressure>;
type Resources = BTreeMap<&'static str, Readings>;

#[derive(Debug, Serialize)]
pub(super) struct Pressure {
    pub(super) avg10_percent: f64,
    pub(super) avg60_percent: f64,
    pub(super) avg300_percent: f64,
    pub(super) total_usec: u64,
}

pub(super) fn parse(raw: &str) -> Result<Readings> {
    let mut pressure = BTreeMap::new();
    for line in raw.lines() {
        let mut words = line.split_ascii_whitespace();
        let scope = match words.next() {
            Some("some") => "some",
            Some("full") => "full",
            _ => continue,
        };
        let fields: BTreeMap<_, _> = words.filter_map(|word| word.split_once('=')).collect();
        let percent = |key| -> Result<f64> {
            let value: f64 = fields.get(key).context("PSI 缺少平均值")?.parse()?;
            ensure!(
                value.is_finite() && (0.0..=100.0).contains(&value),
                "PSI 百分比無效"
            );
            Ok(value)
        };
        pressure.insert(
            scope,
            Pressure {
                avg10_percent: percent("avg10")?,
                avg60_percent: percent("avg60")?,
                avg300_percent: percent("avg300")?,
                total_usec: fields.get("total").context("PSI 缺少累計值")?.parse()?,
            },
        );
    }
    Ok(pressure)
}

struct Snapshot {
    resources: Resources,
    unreadable_files: Vec<&'static str>,
    time: Instant,
}

impl Snapshot {
    fn read(dir: &Path) -> Result<Self> {
        let mut resources = BTreeMap::new();
        let mut unreadable_files = Vec::new();
        for (resource, name) in FILES {
            const MAX_BYTES: u64 = 1024;
            let raw = (|| -> io::Result<String> {
                let mut text = String::new();
                File::open(dir.join(name))?
                    .take(MAX_BYTES + 1)
                    .read_to_string(&mut text)?;
                Ok(text)
            })();
            match raw {
                Ok(text) => {
                    ensure!(text.len() as u64 <= MAX_BYTES, "{name} 資料超過讀取上限");
                    let readings = parse(&text).with_context(|| format!("{name} 格式無效"))?;
                    if !readings.is_empty() {
                        resources.insert(resource, readings);
                    }
                }
                Err(error) if error.kind() == io::ErrorKind::NotFound => (),
                Err(error)
                    if matches!(
                        error.kind(),
                        io::ErrorKind::PermissionDenied | io::ErrorKind::Unsupported
                    ) =>
                {
                    unreadable_files.push(name);
                }
                Err(error) => return Err(error).with_context(|| format!("無法讀取 {name}")),
            }
        }
        Ok(Self {
            resources,
            unreadable_files,
            time: Instant::now(),
        })
    }
}

#[derive(Serialize)]
struct Sample {
    elapsed_usec: u64,
    stall_percent: BTreeMap<&'static str, BTreeMap<&'static str, Option<f64>>>,
}

fn sample(before: &Snapshot, after: &Snapshot) -> Sample {
    let elapsed_usec = after.time.duration_since(before.time).as_micros() as u64;
    let stall_percent = after
        .resources
        .iter()
        .map(|(&resource, readings)| {
            let prior = before.resources.get(resource);
            let percentages = readings.iter().map(|(&scope, current)| {
                let percent = prior
                    .and_then(|rows| rows.get(scope))
                    .and_then(|previous| current.total_usec.checked_sub(previous.total_usec))
                    .filter(|&delta| elapsed_usec != 0 && delta <= elapsed_usec)
                    .map(|delta| 100.0 * delta as f64 / elapsed_usec as f64);
                (scope, percent)
            });
            (resource, percentages.collect())
        })
        .collect();
    Sample {
        elapsed_usec,
        stall_percent,
    }
}

#[derive(Serialize)]
struct Report {
    status: &'static str,
    pid: u32,
    start_ticks: u64,
    group: Option<String>,
    resources: Resources,
    unreadable_files: Vec<&'static str>,
    sample: Option<Sample>,
}

fn read(pid: &str, sampled: bool) -> Result<Report> {
    let self_pid = std::process::id().to_string();
    let process = ProcessMembership::open(if pid == "self" { &self_pid } else { pid })?;
    let mut report = Report {
        status: "no_v2_membership",
        pid: process.pid,
        start_ticks: process.start_ticks,
        group: None,
        resources: BTreeMap::new(),
        unreadable_files: Vec::new(),
        sample: None,
    };
    if let Some(group) = Group::unified(&process.raw) {
        report.group = Some(group.member.to_string_lossy().into_owned());
        report.status = "group_not_visible";
        let mounts = BufReader::new(File::open("/proc/self/mountinfo")?);
        if let Some(location) = group.widest(mounts, process.pid)? {
            let path = location.path();
            let first = Snapshot::read(&path)?;
            let current = if sampled && !first.resources.is_empty() {
                thread::sleep(Duration::from_secs(1));
                let second = Snapshot::read(&path)?;
                report.sample = Some(sample(&first, &second));
                second
            } else {
                first
            };
            report.resources = current.resources;
            report.unreadable_files = current.unreadable_files;
            report.status = if !report.resources.is_empty() {
                "available"
            } else if report.unreadable_files.is_empty() {
                "no_psi_files"
            } else {
                "permission_or_support_limited"
            };
        }
    }
    process.verify()?;
    Ok(report)
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|arg| arg == "--json");
    let fields = &args[..args.len() - usize::from(json)];
    let sampled = fields.last().is_some_and(|arg| arg == "--sample");
    let pid = match &fields[..fields.len() - usize::from(sampled)] {
        [] => "self",
        [pid] => pid.as_str(),
        _ => {
            anyhow::bail!("用法：agenticos-monitor cgroup-pressure [PID|self] [--sample] [--json]")
        }
    };
    let report = read(pid, sampled)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    println!("PID {}，啟動計數 {}", report.pid, report.start_ticks);
    if let Some(group) = &report.group {
        println!("控制群組 v2\t{}", super::clean(group));
    }
    if report.status != "available" {
        println!(
            "{}",
            match report.status {
                "no_v2_membership" => "該程序沒有 cgroup v2 隸屬紀錄",
                "group_not_visible" => "目前掛載命名空間無法查看該控制群組",
                "no_psi_files" => "該控制群組沒有核心壓力資料",
                _ => "權限或核心設定限制了壓力資料",
            }
        );
    }
    if !report.unreadable_files.is_empty() {
        println!("無法讀取 {}", report.unreadable_files.join("、"));
    }
    if let Some(sample) = &report.sample {
        println!("取樣 {:.3} 秒", sample.elapsed_usec as f64 / 1_000_000.0);
    }
    for (resource, readings) in &report.resources {
        for (scope, value) in readings {
            print!(
                "{resource}\t{scope}\t10 秒 {:.2}%\t60 秒 {:.2}%\t300 秒 {:.2}%\t累計 {} μs",
                value.avg10_percent, value.avg60_percent, value.avg300_percent, value.total_usec
            );
            if let Some(sample) = &report.sample {
                match sample.stall_percent[resource][scope] {
                    Some(percent) => print!("\t區間 {percent:.2}%"),
                    None => print!("\t區間 —"),
                }
            }
            println!();
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pressure_uses_the_unified_membership_only() {
        let legacy = b"7:cpu,cpuacct:/services\n4:blkio:/services\n";
        assert!(Group::unified(legacy).is_none());
        let hybrid = b"7:cpu,cpuacct:/services\n0::/unified\n4:blkio:/services\n";
        let group = Group::unified(hybrid).unwrap();
        assert_eq!(group.version, 2);
        assert_eq!(group.member, Path::new("/unified"));
        assert_eq!(Group::current(hybrid, b"cpu").unwrap().version, 1);
    }

    #[test]
    fn pressure_sample_checks_resets_and_missing_counters() -> Result<()> {
        let fixture = tempfile::tempdir()?;
        let some = "some avg10=1.01 avg60=0.50 avg300=0.10 total=";
        let full = "full avg10=0.00 avg60=0.00 avg300=0.00 total=";
        let dir = fixture.path();
        std::fs::write(
            dir.join("cpu.pressure"),
            format!("{some}5000\n{full}4000\n"),
        )?;
        std::fs::write(dir.join("io.pressure"), format!("{some}1\n"))?;
        let before = Snapshot::read(dir)?;
        assert_eq!(before.resources["cpu"]["some"].avg10_percent, 1.01);
        assert!(!before.resources.contains_key("memory"));
        std::fs::write(
            dir.join("cpu.pressure"),
            format!("{some}255000\n{full}3999\n"),
        )?;
        std::fs::write(dir.join("memory.pressure"), format!("{some}0\n"))?;
        std::fs::write(dir.join("io.pressure"), format!("{some}1500000\n"))?;
        let mut after = Snapshot::read(dir)?;
        after.time = before.time + Duration::from_secs(1);
        let interval = sample(&before, &after);
        assert_eq!(interval.elapsed_usec, 1_000_000);
        assert_eq!(interval.stall_percent["cpu"]["some"], Some(25.0));
        assert_eq!(interval.stall_percent["cpu"]["full"], None);
        assert_eq!(interval.stall_percent["memory"]["some"], None);
        assert_eq!(interval.stall_percent["io"]["some"], None);
        assert!(parse("some avg10=NaN avg60=0 avg300=0 total=1").is_err());
        Ok(())
    }
}
