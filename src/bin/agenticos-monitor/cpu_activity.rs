//! 同時查閱 Linux 的每核心使用率與共用的 CPUFreq 政策。
use super::cpu_list::CpuList;
use agenticos::monitor::cpu_usage::{CpuTicks, Usage, compare};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::{BTreeMap, BTreeSet},
    fs,
    io::{self, Write},
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

const PAGE_SIZE: usize = 16;
// 桌面最多接收 4096 列，每個邏輯 CPU 至多有一列及一份調頻政策。
const DESKTOP_LIMIT: usize = 2048;
const CPU_SYSFS: &str = "/sys/devices/system/cpu";
const PROC_STAT: &str = "/proc/stat";
const SAMPLE_PERIOD: Duration = Duration::from_secs(1);
const POLICY_PERIOD: Duration = Duration::from_secs(5);

fn parse_ticks(text: &str) -> Result<BTreeMap<u32, CpuTicks>> {
    let mut per_cpu = BTreeMap::new();
    for line in text.lines() {
        let mut cells = line.split_ascii_whitespace();
        let Some(label) = cells.next().and_then(|label| label.strip_prefix("cpu")) else {
            continue;
        };
        if label.is_empty() {
            continue;
        }
        let cpu: u32 = label.parse().context("核心的 CPU 編號無效")?;
        let ticks =
            CpuTicks::parse(cells).with_context(|| format!("CPU {cpu} 的計數無效或不完整"))?;
        ensure!(per_cpu.insert(cpu, ticks).is_none(), "CPU {cpu} 的計數重複");
    }
    Ok(per_cpu)
}

fn cpu_list(sys: &Path, name: &str) -> Option<CpuList> {
    CpuList::parse(&fs::read_to_string(sys.join(name)).ok()?)
}

struct Snapshot {
    aggregate: Option<CpuTicks>,
    ticks: BTreeMap<u32, CpuTicks>,
    online: Option<CpuList>,
}

impl Snapshot {
    fn read(sys: &Path, stat: &Path) -> Result<Self> {
        let ticks = fs::read_to_string(stat).context("無法讀取 /proc/stat")?;
        Ok(Self {
            aggregate: CpuTicks::aggregate(&ticks),
            ticks: parse_ticks(&ticks)?,
            online: cpu_list(sys, "online"),
        })
    }

    fn online(&self, cpu: u32) -> Option<bool> {
        self.online.as_ref().map(|ids| ids.contains(cpu))
    }

    fn usage(&self, previous: &Self, cpu: u32) -> Option<Usage> {
        if self.online(cpu) == Some(false) || previous.online(cpu) == Some(false) {
            return None;
        }
        compare(previous.ticks.get(&cpu)?, self.ticks.get(&cpu)?)
    }

    fn overall(&self, previous: &Self) -> Option<Usage> {
        compare(previous.aggregate.as_ref()?, self.aggregate.as_ref()?)
    }

    fn topology_changed(&self, previous: &Self) -> bool {
        self.online != previous.online || !self.ticks.keys().eq(previous.ticks.keys())
    }
}

#[derive(Serialize)]
struct Policy {
    id: String,
    driver: Option<String>,
    governor: Option<String>,
    scaling_current_khz: Option<u64>,
    hardware_current_khz: Option<u64>,
    scaling_min_khz: Option<u64>,
    scaling_max_khz: Option<u64>,
    hardware_min_khz: Option<u64>,
    hardware_max_khz: Option<u64>,
}

impl Policy {
    fn read(path: &Path, cpu: u32) -> Self {
        let named = |name: &str, prefix: &str| {
            name.strip_prefix(prefix)
                .is_some_and(|n| n.parse::<u32>().is_ok())
        };
        let id = path
            .file_name()
            .and_then(|name| name.to_str())
            .filter(|name| named(name, "policy"))
            .or_else(|| {
                path.parent()?
                    .file_name()?
                    .to_str()
                    .filter(|name| named(name, "cpu"))
            })
            .map_or_else(|| format!("cpu{cpu}"), str::to_owned);
        let text = |file| {
            let data = fs::read_to_string(path.join(file)).ok()?;
            let data = data.trim();
            (!data.is_empty() && data.len() <= 64 && !data.chars().any(char::is_control))
                .then(|| data.to_owned())
        };
        let khz = |file| text(file)?.parse::<u64>().ok().filter(|value| *value > 0);
        Self {
            id,
            driver: text("scaling_driver"),
            governor: text("scaling_governor"),
            scaling_current_khz: khz("scaling_cur_freq"),
            hardware_current_khz: khz("cpuinfo_cur_freq"),
            scaling_min_khz: khz("scaling_min_freq"),
            scaling_max_khz: khz("scaling_max_freq"),
            hardware_min_khz: khz("cpuinfo_min_freq"),
            hardware_max_khz: khz("cpuinfo_max_freq"),
        }
    }
}

#[derive(Serialize)]
struct Cpu {
    cpu: u32,
    online: Option<bool>,
    usage: Option<Usage>,
    frequency_policy: Option<String>,
}

#[derive(Serialize)]
struct Report {
    scope: &'static str,
    sample_ms: Option<u128>,
    overall: Option<Usage>,
    cpus: Vec<Cpu>,
    frequency_policies: Vec<Policy>,
    next_cursor: Option<u32>,
}

fn page(
    sys: &Path,
    current: &Snapshot,
    previous: Option<&Snapshot>,
    cursor: u32,
    limit: usize,
) -> Report {
    let present = cpu_list(sys, "present");
    let mut ids = BTreeSet::new();
    for list in [present.as_ref(), current.online.as_ref()]
        .into_iter()
        .flatten()
    {
        ids.extend(list.ids_from(cursor).take(limit + 1));
    }
    ids.extend(
        current
            .ticks
            .range(cursor..)
            .map(|(&cpu, _)| cpu)
            .take(limit + 1),
    );
    let mut ids = ids.into_iter();
    let mut paths = BTreeMap::<PathBuf, usize>::new();
    let mut frequency_policies = Vec::<Policy>::new();
    let cpus = ids
        .by_ref()
        .take(limit)
        .map(|cpu| {
            // 新版核心使用每核心連結，舊版也可能直接在 cpuN 下建立目錄。
            // 同一政策即使被多個核心引用，每頁只讀一次屬性。
            let frequency_policy = fs::canonicalize(sys.join(format!("cpu{cpu}/cpufreq")))
                .ok()
                .map(|path| {
                    let index = *paths.entry(path).or_insert_with_key(|path| {
                        let index = frequency_policies.len();
                        frequency_policies.push(Policy::read(path, cpu));
                        index
                    });
                    frequency_policies[index].id.clone()
                });
            Cpu {
                cpu,
                online: current.online(cpu),
                usage: previous.and_then(|previous| current.usage(previous, cpu)),
                frequency_policy,
            }
        })
        .collect();
    Report {
        scope: "kernel_visible_cpus",
        sample_ms: None,
        overall: previous.and_then(|prev| current.overall(prev)),
        cpus,
        frequency_policies,
        next_cursor: ids.next(),
    }
}

fn write_ui_frame(out: &mut impl Write, report: &Report) -> io::Result<()> {
    let percent =
        |value: Option<f64>| value.map_or_else(String::new, |value| format!("{value:.1}%"));
    let mhz = |value: Option<u64>| {
        value.map_or_else(String::new, |value| {
            format!("{:.1} MHz", value as f64 / 1000.0)
        })
    };
    // 總量不占核心與調頻政策的列數上限。
    if let Some(all) = &report.overall {
        writeln!(out, "CPU\t{:.1}", all.busy_percent)?;
    }
    for cpu in &report.cpus {
        let usage = cpu.usage.as_ref();
        let state = cpu
            .online
            .map_or("", |online| if online { "online" } else { "offline" });
        writeln!(
            out,
            "M\titem\tCPU {}\t{}\t{}\t{state}\t{}\t{}\t{}\t{}",
            cpu.cpu,
            percent(usage.map(|usage| usage.busy_percent)),
            cpu.cpu,
            percent(usage.map(|usage| usage.idle_percent)),
            percent(usage.and_then(|usage| usage.iowait_percent)),
            percent(usage.and_then(|usage| usage.steal_percent)),
            cpu.frequency_policy.as_deref().unwrap_or_default(),
        )?;
    }
    for policy in &report.frequency_policies {
        writeln!(
            out,
            "M\tcpu_policy\t{}\t{}\t{}\t\t{}\t{}\t{}\t{}\t{}\t{}",
            policy.id,
            policy.driver.as_deref().unwrap_or_default(),
            policy.governor.as_deref().unwrap_or_default(),
            mhz(policy.scaling_current_khz),
            mhz(policy.hardware_current_khz),
            mhz(policy.scaling_min_khz),
            mhz(policy.scaling_max_khz),
            mhz(policy.hardware_min_khz),
            mhz(policy.hardware_max_khz),
        )?;
    }
    if report.next_cursor.is_some() {
        writeln!(out, "LIMIT")?;
    }
    writeln!(out, "END")?;
    out.flush()
}

fn refresh_usages(report: &mut Report, current: &Snapshot, previous: &Snapshot) {
    report.overall = current.overall(previous);
    for cpu in &mut report.cpus {
        cpu.online = current.online(cpu.cpu);
        cpu.usage = current.usage(previous, cpu.cpu);
    }
}

fn watch(sys: &Path, stat: &Path, out: &mut impl Write) -> Result<()> {
    let mut previous: Option<Snapshot> = None;
    let mut report = None;
    let mut refresh_at = Instant::now();
    loop {
        let started = Instant::now();
        writeln!(out, "BEGIN")?;
        out.flush()?;
        let current = Snapshot::read(sys, stat)?;
        match (&mut report, previous.as_ref()) {
            (Some(report), Some(previous))
                if started < refresh_at && !current.topology_changed(previous) =>
            {
                refresh_usages(report, &current, previous);
            }
            _ => {
                report = Some(page(sys, &current, previous.as_ref(), 0, DESKTOP_LIMIT));
                refresh_at = started + POLICY_PERIOD;
            }
        }
        if let Some(report) = &report {
            write_ui_frame(out, report)?;
        }
        previous = Some(current);
        std::thread::sleep(
            SAMPLE_PERIOD
                .saturating_sub(started.elapsed())
                .max(Duration::from_millis(200)),
        );
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let sys = Path::new(CPU_SYSFS);
    let stat = Path::new(PROC_STAT);
    if args == ["--ui-events"] {
        return watch(sys, stat, &mut io::BufWriter::new(io::stdout().lock()));
    }
    let mut cursor = None;
    let mut sample = false;
    let mut json = false;
    for arg in args {
        match arg.as_str() {
            "--sample" if !sample => sample = true,
            "--json" if !json => json = true,
            _ if cursor.is_none() && arg.bytes().all(|byte| byte.is_ascii_digit()) => {
                cursor = Some(arg.parse::<u32>().context("CPU 分頁位置無效")?);
            }
            _ => {
                anyhow::bail!("用法：agenticos-monitor cpu-activity [分頁位置] [--sample] [--json]")
            }
        }
    }
    let previous = sample.then(|| Snapshot::read(sys, stat)).transpose()?;
    let started = Instant::now();
    if sample {
        std::thread::sleep(SAMPLE_PERIOD);
    }
    let current = Snapshot::read(sys, stat)?;
    let sample_ms = sample.then(|| started.elapsed().as_millis());
    let mut report = page(
        sys,
        &current,
        previous.as_ref(),
        cursor.unwrap_or_default(),
        PAGE_SIZE,
    );
    report.sample_ms = sample_ms;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    if let Some(ms) = report.sample_ms {
        println!("取樣 {ms} 毫秒");
    }
    println!("CPU\t狀態\t忙碌 %\t閒置 %\tI/O 等待 %\tSteal %\t調頻政策");
    let percent = |value: Option<f64>| value.map_or_else(|| "—".into(), |n| format!("{n:.1}"));
    if sample {
        let all = report.overall.as_ref();
        println!(
            "整機\t—\t{}\t{}\t{}\t{}\t—",
            percent(all.map(|u| u.busy_percent)),
            percent(all.map(|u| u.idle_percent)),
            percent(all.and_then(|u| u.iowait_percent)),
            percent(all.and_then(|u| u.steal_percent))
        );
    }
    for cpu in &report.cpus {
        println!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{}",
            cpu.cpu,
            cpu.online
                .map_or("未知", |v| if v { "上線" } else { "離線" }),
            percent(cpu.usage.as_ref().map(|v| v.busy_percent)),
            percent(cpu.usage.as_ref().map(|v| v.idle_percent)),
            percent(cpu.usage.as_ref().and_then(|v| v.iowait_percent)),
            percent(cpu.usage.as_ref().and_then(|v| v.steal_percent)),
            cpu.frequency_policy.as_deref().unwrap_or("—")
        );
    }
    if !report.frequency_policies.is_empty() {
        println!(
            "\n政策\t驅動\t調頻策略\t調頻讀值（kHz）\t硬體實測（kHz）\t設定下限（kHz）\t設定上限（kHz）\t硬體下限（kHz）\t硬體上限（kHz）"
        );
        let number = |value: Option<u64>| value.map_or_else(|| "—".into(), |n| n.to_string());
        for policy in &report.frequency_policies {
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                policy.id,
                policy.driver.as_deref().unwrap_or("—"),
                policy.governor.as_deref().unwrap_or("—"),
                number(policy.scaling_current_khz),
                number(policy.hardware_current_khz),
                number(policy.scaling_min_khz),
                number(policy.scaling_max_khz),
                number(policy.hardware_min_khz),
                number(policy.hardware_max_khz)
            );
        }
    }
    if let Some(next) = report.next_cursor {
        let flag = if sample { " --sample" } else { "" };
        println!("下一頁 agenticos-monitor cpu-activity {next}{flag}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    #[test]
    fn compares_matching_online_cpus_without_double_counting_guest_time() -> Result<()> {
        let snapshot = |text, online| -> Result<Snapshot> {
            Ok(Snapshot {
                aggregate: CpuTicks::aggregate(text),
                ticks: parse_ticks(text)?,
                online: CpuList::parse(online),
            })
        };
        let before = snapshot(
            "cpu 0 0 0 0\ncpu2 10 5 20 100 5 1 2 3 4 1\ncpu4 1 1 1 1",
            "2,4",
        )?;
        let after = snapshot(
            "cpu 0 0 0 0\ncpu2 30 10 30 150 10 4 4 8 200 100\ncpu4 1 1 2 2\ncpu9 30 0 0 70",
            "2,9",
        )?;
        let usage = after.usage(&before, 2).unwrap();
        assert_eq!((usage.busy_percent, usage.idle_percent), (40., 50.));
        assert_eq!(
            (usage.iowait_percent, usage.steal_percent),
            (Some(5.), Some(5.))
        );
        assert!(after.usage(&before, 4).is_none() && after.usage(&before, 9).is_none());
        assert!(after.usage(&after, 2).is_none());
        let reset = snapshot("cpu2 35 10 30 180 9 4 4 8", "2")?;
        assert!(reset.usage(&after, 2).is_none());
        let old_kernel = snapshot("cpu4 1 1 2 2", "4")?;
        let usage = old_kernel.usage(&before, 4).unwrap();
        assert_eq!((usage.busy_percent, usage.idle_percent), (50., 50.));
        assert!(usage.iowait_percent.is_none() && usage.steal_percent.is_none());
        assert!(parse_ticks("cpu0 1 2 3").is_err());
        assert!(parse_ticks("cpu0 0 0 0 1\ncpu0 0 0 0 1").is_err());
        Ok(())
    }

    #[test]
    fn cpu_usage_is_independent_of_page_and_missing_samples() -> Result<()> {
        let root = tempfile::tempdir()?;
        let stat = root.path().join("stat");
        fs::write(&stat, "cpu 0 0 0 0\ncpu0 0 0 0 0\ncpu16 0 0 0 0")?;
        let before = Snapshot::read(root.path(), &stat)?;
        fs::write(&stat, "cpu 30 0 0 70\ncpu0 30 0 0 0\ncpu16 0 0 0 70")?;
        let after = Snapshot::read(root.path(), &stat)?;
        for cursor in [0, 16, 17] {
            let report = page(root.path(), &after, Some(&before), cursor, 1);
            let mut wire = Vec::new();
            write_ui_frame(&mut wire, &report)?;
            assert!(wire.starts_with(b"CPU\t30.0\n"));
            assert_eq!(report.overall.unwrap().busy_percent, 30.);
        }
        assert!(page(root.path(), &after, None, 0, 1).overall.is_none());
        assert!(before.overall(&after).is_none());
        Ok(())
    }

    #[test]
    fn pages_cpu_ids_and_reuses_modern_and_legacy_policies() -> Result<()> {
        let sandbox = tempfile::tempdir()?;
        let sys = sandbox.path();
        fs::write(sys.join("present"), "0-19\n")?;
        let policy = sys.join("cpufreq/policy0");
        fs::create_dir_all(&policy)?;
        fs::write(policy.join("scaling_governor"), "schedutil\n")?;
        fs::write(policy.join("scaling_driver"), "fixture-cpufreq\n")?;
        fs::write(policy.join("scaling_cur_freq"), "1250000\n")?;
        fs::write(policy.join("cpuinfo_cur_freq"), "0\n")?;
        fs::write(policy.join("scaling_max_freq"), "1800000\n")?;
        fs::write(policy.join("cpuinfo_max_freq"), "2000000\n")?;
        for cpu in [0, 1, 16] {
            fs::create_dir(sys.join(format!("cpu{cpu}")))?;
        }
        for cpu in [0, 1] {
            symlink("../cpufreq/policy0", sys.join(format!("cpu{cpu}/cpufreq")))?;
        }
        let legacy = sys.join("cpu2/cpufreq");
        fs::create_dir_all(&legacy)?;
        fs::write(legacy.join("scaling_governor"), "performance\n")?;
        fs::write(legacy.join("cpuinfo_cur_freq"), "750000\n")?;
        symlink("../cpu2/cpufreq", sys.join("cpu16/cpufreq"))?;
        let current = Snapshot {
            aggregate: None,
            ticks: parse_ticks("cpu0 0 0 0 10\ncpu1 1 0 0 10")?,
            online: CpuList::parse("0-2,4-19"),
        };
        let first = page(sys, &current, None, 0, PAGE_SIZE);
        assert_eq!(first.cpus.len(), PAGE_SIZE);
        assert_eq!(first.next_cursor, Some(16));
        assert_eq!(first.cpus[3].online, Some(false));
        assert!(first.cpus[3].frequency_policy.is_none());
        assert_eq!(first.frequency_policies.len(), 2);
        for cpu in &first.cpus[..2] {
            assert_eq!(cpu.frequency_policy.as_deref(), Some("policy0"));
        }
        let policy = &first.frequency_policies[0];
        assert_eq!(policy.scaling_current_khz, Some(1_250_000));
        assert_eq!(policy.scaling_max_khz, Some(1_800_000));
        assert_eq!(policy.hardware_max_khz, Some(2_000_000));
        assert_eq!(policy.hardware_current_khz, None);
        let next = page(sys, &current, None, 16, PAGE_SIZE);
        assert_eq!(
            next.cpus.iter().map(|cpu| cpu.cpu).collect::<Vec<_>>(),
            [16, 17, 18, 19]
        );
        assert!(next.next_cursor.is_none());
        assert_eq!(next.cpus[0].frequency_policy.as_deref(), Some("cpu2"));
        assert_eq!(
            next.frequency_policies[0].hardware_current_khz,
            Some(750_000)
        );
        Ok(())
    }

    #[test]
    fn desktop_frame_has_one_row_per_core_and_shared_policy() -> Result<()> {
        let sandbox = tempfile::tempdir()?;
        let sys = sandbox.path();
        fs::write(sys.join("present"), "0-2048\n")?;
        let policy = sys.join("cpufreq/policy0");
        fs::create_dir_all(&policy)?;
        fs::write(policy.join("scaling_cur_freq"), "1250000\n")?;
        for cpu in [0, 1] {
            let core = sys.join(format!("cpu{cpu}"));
            fs::create_dir(&core)?;
            symlink("../cpufreq/policy0", core.join("cpufreq"))?;
        }
        let previous = Snapshot {
            aggregate: None,
            ticks: parse_ticks("cpu0 100 0 0 100\ncpu1 0 0 0 100")?,
            online: CpuList::parse("0-1"),
        };
        let current = Snapshot {
            aggregate: None,
            ticks: parse_ticks("cpu0 100 0 0 200\ncpu1 50 0 0 150")?,
            online: CpuList::parse("0-1"),
        };
        let mut report = page(sys, &previous, None, 0, DESKTOP_LIMIT);
        assert!(!current.topology_changed(&previous));
        refresh_usages(&mut report, &current, &previous);
        let mut wire = Vec::new();
        write_ui_frame(&mut wire, &report)?;
        let text = String::from_utf8(wire)?;
        assert_eq!(
            text.lines()
                .filter(|line| line.starts_with("M\titem\t"))
                .count(),
            DESKTOP_LIMIT
        );
        assert_eq!(
            text.lines()
                .filter(|line| line.starts_with("M\tcpu_policy\t"))
                .count(),
            1
        );
        assert!(text.contains("M\titem\tCPU 0\t0.0%\t0\tonline\t100.0%\t\t\tpolicy0\n"));
        assert!(text.contains("M\titem\tCPU 1\t50.0%\t1\tonline\t50.0%\t\t\tpolicy0\n"));
        assert!(text.contains("CPU 2\t\t2\toffline\t"));
        assert!(text.ends_with("LIMIT\nEND\n"));
        Ok(())
    }
}
