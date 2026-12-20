//! 直接讀取各程序 stat 的排行欄位，無須遍歷每個 task 目錄。
use super::{activity, clean};
use anyhow::Result;
use std::{cmp::Reverse, fs::File, path::Path};

#[derive(Clone, Copy)]
pub(super) enum Metric {
    Threads,
    Virtual,
    MajorFaults,
    MinorFaults,
}

struct Row {
    pid: u32,
    start_ticks: u64,
    value: u64,
    name: String,
}

// 所有排行只保留前十名。只有進榜時才配置名稱，掃描成本不隨程序數平方增長。
fn insert_top<T>(top: &mut Vec<T>, before: impl FnMut(&T) -> bool, make: impl FnOnce() -> T) {
    let pos = top.partition_point(before);
    if pos < 10 {
        if top.len() == 10 {
            top.pop();
        }
        top.insert(pos, make());
    }
}

fn leaders(root: &Path, metric: Metric) -> Result<Vec<Row>> {
    if matches!(metric, Metric::MajorFaults | Metric::MinorFaults)
        && root.join(".agenticos-userland").is_file()
    {
        anyhow::bail!("此執行環境沒有提供缺頁計數");
    }
    let directory = File::open(root)?;
    let mut top: Vec<Row> = Vec::with_capacity(10);
    let mut path = String::with_capacity(24);
    let mut buf = [0; 1024];
    activity::visit_pids(&directory, |pid| {
        let Ok(file) = activity::open_pid_field(&directory, &mut path, pid, "stat") else {
            return;
        };
        let Ok(line) = activity::read_stat_file(file, &mut buf) else {
            return;
        };
        let Some((name, fields)) = activity::split_stat(&line) else {
            return;
        };
        // 名稱後從第 3 欄開始，第 20 欄為執行緒數，第 22 欄為啟動時間。
        let stat = fields;
        let mut fields = stat.split_ascii_whitespace();
        let Some(threads) = fields.nth(17).and_then(|v| v.parse::<u32>().ok()) else {
            return;
        };
        let Some(start_ticks) = fields.nth(1).and_then(|v| v.parse().ok()) else {
            return;
        };
        let value = match metric {
            Metric::Threads => u64::from(threads),
            Metric::MajorFaults | Metric::MinorFaults => {
                let faults = activity::page_faults(stat);
                let count = if matches!(metric, Metric::MajorFaults) {
                    faults.major
                } else {
                    faults.minor
                };
                let Some(count) = count else { return };
                count
            }
            Metric::Virtual => {
                // 第 23 欄為虛擬位址空間大小，與桌面相同以 KiB 表示。
                let Some(bytes) = fields.next().and_then(|v| v.parse::<u64>().ok()) else {
                    return;
                };
                bytes / 1024
            }
        };
        insert_top(
            &mut top,
            |r| (Reverse(r.value), r.pid) < (Reverse(value), pid),
            || Row {
                pid,
                start_ticks,
                value,
                name: clean(name).into_owned(),
            },
        );
    })?;
    Ok(top)
}

pub(super) fn print(metric: Metric, json: bool) -> Result<()> {
    let top = leaders(Path::new("/proc"), metric)?;
    let (field, title) = match metric {
        Metric::Threads => ("threads", "THREADS"),
        Metric::Virtual => ("virtual_kib", "VIRTUAL_KiB"),
        Metric::MajorFaults => ("majflt", "MAJFLT"),
        Metric::MinorFaults => ("minflt", "MINFLT"),
    };
    if json {
        let records: Vec<_> = top.into_iter().map(|row| {
            serde_json::json!({"pid":row.pid,"start_ticks":row.start_ticks,(field):row.value,"name":row.name})
        }).collect();
        println!("{}", serde_json::to_string(&records)?);
    } else {
        println!("PID\t{title}\tCOMMAND");
        for row in top {
            println!("{}\t{}\t{}", row.pid, row.value, row.name);
        }
    }
    Ok(())
}

#[derive(Clone, Copy)]
pub(super) enum TimeOrder {
    Cpu,
    Oldest,
    Newest,
}

impl TimeOrder {
    fn key(self, pid: u32, start: u64, cpu: u64) -> (u64, u32) {
        let rank = match self {
            Self::Cpu => u64::MAX - cpu,
            Self::Oldest => start,
            Self::Newest => u64::MAX - start,
        };
        (rank, pid)
    }
}

#[derive(serde::Serialize)]
struct TimeRow {
    pid: u32,
    name: String,
    start_ticks: u64,
    cpu_ticks: u64,
    ticks_per_second: u64,
    age_seconds: u64,
    cpu_seconds: u64,
}

fn time_leaders(
    root: &Path,
    order: TimeOrder,
    now: u64,
    hz: u64,
    sampler: u32,
) -> Result<Vec<TimeRow>> {
    let mut top = Vec::<TimeRow>::with_capacity(10);
    super::visit_cpu_times(root, |pid, name, start, cpu| {
        // 查詢期間剛出現的程序可能晚於取樣基準，留待下一輪。
        if pid == sampler || start > now {
            return;
        }
        let key = order.key(pid, start, cpu);
        insert_top(
            &mut top,
            |r| order.key(r.pid, r.start_ticks, r.cpu_ticks) < key,
            || TimeRow {
                pid,
                name: clean(name).into_owned(),
                start_ticks: start,
                cpu_ticks: cpu,
                ticks_per_second: hz,
                age_seconds: (now - start) / hz,
                cpu_seconds: cpu / hz,
            },
        );
    })?;
    Ok(top)
}

pub(super) fn print_times(order: TimeOrder, json: bool) -> Result<()> {
    let (hz, _) = activity::units()?;
    let now = activity::boot_ticks(hz)?;
    let rows = time_leaders(Path::new("/proc"), order, now, hz, std::process::id())?;
    if json {
        println!("{}", serde_json::to_string(&rows)?);
    } else {
        println!("PID\tAGE_S\tCPU_S\tSTART_TICKS\tCPU_TICKS\tHZ\tCOMMAND");
        for p in rows {
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}\t{}",
                p.pid,
                p.age_seconds,
                p.cpu_seconds,
                p.start_ticks,
                p.cpu_ticks,
                p.ticks_per_second,
                p.name
            );
        }
    }
    Ok(())
}

#[test]
fn time_ranking() -> Result<()> {
    let root = tempfile::tempdir()?;
    for pid in 1..=18 {
        let path = root.path().join(pid.to_string());
        std::fs::create_dir(&path)?;
        let start = if pid == 4 { 3 } else { pid };
        let user = if pid == 16 { u64::MAX } else { pid / 2 };
        let child = 9999 - pid;
        let stat = format!(
            "{pid} (a) b\nc) S 1 2 3 4 5 6 7 8 9 10 {user} 202 {child} 0 0 0 1 0 {start} 0 0\n"
        );
        std::fs::write(path.join("stat"), stat)?;
    }
    let rows = |order| time_leaders(root.path(), order, 17, 100, 17);
    let ids = |order| -> Result<Vec<_>> { Ok(rows(order)?.iter().map(|p| p.pid).collect()) };
    // 16 溢位，17 是取樣器，18 在取樣之後開始。所有其餘程序均未滿一秒。
    assert_eq!(ids(TimeOrder::Oldest)?, [1, 2, 3, 4, 5, 6, 7, 8, 9, 10]);
    assert_eq!(
        ids(TimeOrder::Newest)?,
        [15, 14, 13, 12, 11, 10, 9, 8, 7, 6]
    );
    assert_eq!(ids(TimeOrder::Cpu)?, [14, 15, 12, 13, 10, 11, 8, 9, 6, 7]);
    let top = rows(TimeOrder::Cpu)?;
    assert_eq!(
        (
            top[0].age_seconds,
            top[0].cpu_seconds,
            top[0].cpu_ticks,
            top[0].name.as_str()
        ),
        (0, 2, 209, "a) b c")
    );
    let old = time_leaders(root.path(), TimeOrder::Oldest, 251, 250, 17)?;
    assert_eq!((old[0].age_seconds, old[1].age_seconds), (1, 0));
    Ok(())
}

#[test]
fn thread_ranking() -> Result<()> {
    let root = tempfile::tempdir()?;
    for pid in 1..=18 {
        let dir = root.path().join(pid.to_string());
        std::fs::create_dir(&dir)?;
        if pid == 18 {
            continue;
        }
        let stat = if pid == 17 {
            "17 (bad) S 1".to_string()
        } else {
            format!(
                "{pid} (a) b\nc) S {} {} 0 {pid}00 0 0\n",
                "0 ".repeat(16),
                pid / 2
            )
        };
        std::fs::write(dir.join("stat"), stat)?;
    }
    let rows = leaders(root.path(), Metric::Threads)?;
    assert_eq!(
        rows.iter().map(|r| r.pid).collect::<Vec<_>>(),
        [16, 14, 15, 12, 13, 10, 11, 8, 9, 6]
    );
    assert_eq!(
        (rows[0].value, rows[0].start_ticks, rows[0].name.as_str()),
        (8, 1600, "a) b c")
    );
    Ok(())
}

#[test]
fn fault_ranking() -> Result<()> {
    let root = tempfile::tempdir()?;
    for (pid, minor, major) in [
        (1, "123", "9"),
        (2, "4", "4294967297"),
        (3, "bad", "9"),
        (4, "8", "-1"),
    ] {
        let path = root.path().join(pid.to_string());
        std::fs::create_dir(&path)?;
        // 子程序計數刻意不同，不能混入本人的缺頁次數。
        let line = format!(
            "{pid} (a)b) S 1 2 3 4 5 6 {minor} 44 {major} 99 0 0 0 0 0 0 2 0 {pid}00 0 0\n"
        );
        std::fs::write(path.join("stat"), line)?;
    }
    let read = |metric| -> Result<Vec<_>> {
        Ok(leaders(root.path(), metric)?
            .into_iter()
            .map(|r| (r.pid, r.value, r.start_ticks))
            .collect())
    };
    assert_eq!(
        read(Metric::MajorFaults)?,
        [(2, 4294967297, 200), (1, 9, 100), (3, 9, 300)]
    );
    assert_eq!(
        read(Metric::MinorFaults)?,
        [(1, 123, 100), (4, 8, 400), (2, 4, 200)]
    );
    std::fs::write(root.path().join(".agenticos-userland"), "")?;
    assert!(read(Metric::MajorFaults).is_err());
    assert!(read(Metric::MinorFaults).is_err());
    assert_eq!(read(Metric::Threads)?.len(), 4);
    Ok(())
}
