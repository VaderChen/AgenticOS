//! 比較同一個程序兩次讀取的核心儲存帳務，依實際取樣間隔排列活躍程序。
use super::{activity, clean, process_ticks};
use anyhow::{Result, bail};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{
    collections::HashMap,
    fmt::Write as _,
    fs::File,
    io::{self, Write},
    path::Path,
    time::{Duration, Instant},
};

struct Sample {
    start: u64,
    at: Instant,
    read: u64,
    written: u64,
    calls: Option<(u64, u64)>,
    logical: Option<(u64, u64)>,
}

#[derive(Default, Serialize)]
struct Coverage {
    visible: usize,
    readable: usize,
    permission_denied: usize,
    unavailable_or_exited: usize,
}

fn scan(root: &Path, mut found: impl FnMut(u32, &str, Sample)) -> Result<Coverage> {
    let procfs = File::open(root)?;
    let mut pids = Vec::new();
    activity::collect_pids(&procfs, &mut pids)?;
    let mut coverage = Coverage {
        visible: pids.len(),
        ..Default::default()
    };
    let mut number = String::with_capacity(12);
    let mut io_text = String::with_capacity(256);
    let mut stat = [0; 1024];
    for pid in pids {
        number.clear();
        write!(number, "{pid}")?;
        let mut read = || -> io::Result<()> {
            // 每個樣本中由同一個目錄讀 stat 和 io，避免取到被重用 PID 的另一個程序。
            let directory = File::from(openat(
                &procfs,
                number.as_str(),
                OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
                Mode::empty(),
            )?);
            activity::read_io(&directory, &mut io_text)?;
            let at = Instant::now();
            let (mut read, mut written) = (None, None);
            let (mut reads, mut writes) = (None, None);
            let (mut rchar, mut wchar) = (None, None);
            for (key, n) in activity::io_counters(&io_text) {
                match key {
                    "rchar" => rchar = Some(n),
                    "wchar" => wchar = Some(n),
                    "syscr" => reads = Some(n),
                    "syscw" => writes = Some(n),
                    "read_bytes" => read = Some(n),
                    "write_bytes" => written = Some(n),
                    _ => (),
                }
            }
            let (read, written) = read.zip(written).ok_or(io::ErrorKind::InvalidData)?;
            let fd = openat(
                &directory,
                "stat",
                OFlags::RDONLY | OFlags::CLOEXEC,
                Mode::empty(),
            )?;
            let text = activity::read_stat_file(fd.into(), &mut stat)?;
            let (name, start, _) = process_ticks(&text).ok_or(io::ErrorKind::InvalidData)?;
            found(
                pid,
                name,
                Sample {
                    start,
                    at,
                    read,
                    written,
                    calls: reads.zip(writes),
                    logical: rchar.zip(wchar),
                },
            );
            Ok(())
        };
        match read() {
            Ok(()) => coverage.readable += 1,
            Err(e) if e.kind() == io::ErrorKind::PermissionDenied => {
                coverage.permission_denied += 1
            }
            Err(_) => coverage.unavailable_or_exited += 1,
        }
    }
    Ok(coverage)
}

#[derive(Serialize)]
struct Row {
    pid: u32,
    name: String,
    start_ticks: u64,
    elapsed_seconds: f64,
    read_bytes: u64,
    write_bytes: u64,
    read_bytes_per_sec: f64,
    write_bytes_per_sec: f64,
    total_bytes_per_sec: f64,
    #[serde(flatten, skip_serializing_if = "Option::is_none")]
    calls: Option<Calls>,
    #[serde(flatten, skip_serializing_if = "Option::is_none")]
    logical: Option<Logical>,
}

#[derive(Serialize)]
struct Logical {
    logical_read_bytes: u64,
    logical_write_bytes: u64,
    logical_read_bytes_per_sec: f64,
    logical_write_bytes_per_sec: f64,
    logical_total_bytes_per_sec: f64,
}

#[derive(Serialize)]
struct Calls {
    read_calls_per_sec: f64,
    write_calls_per_sec: f64,
    total_calls_per_sec: f64,
}

impl Row {
    fn rates(&self) -> [f64; 3] {
        if let Some(l) = &self.logical {
            return [l.logical_read_bytes_per_sec, l.logical_write_bytes_per_sec, l.logical_total_bytes_per_sec];
        }
        match &self.calls {
            Some(c) => [
                c.read_calls_per_sec,
                c.write_calls_per_sec,
                c.total_calls_per_sec,
            ],
            None => [
                self.read_bytes_per_sec,
                self.write_bytes_per_sec,
                self.total_bytes_per_sec,
            ],
        }
    }
}

#[derive(Serialize, Copy, Clone, Debug, PartialEq)]
#[serde(rename_all = "snake_case")]
enum Metric {
    Read,
    Write,
    Total,
    ReadCalls,
    WriteCalls,
    Calls,
    LogicalRead,
    LogicalWrite,
    LogicalTotal,
}

impl Metric {
    fn logical(self) -> bool {
        matches!(self, Self::LogicalRead | Self::LogicalWrite | Self::LogicalTotal)
    }
    fn calls(self) -> bool {
        matches!(self, Self::ReadCalls | Self::WriteCalls | Self::Calls)
    }
    fn unit(self) -> &'static str {
        if self.calls() { "calls/s" } else { "B/s" }
    }
    fn column(self) -> usize {
        match self {
            Self::Read | Self::ReadCalls | Self::LogicalRead => 0,
            Self::Write | Self::WriteCalls | Self::LogicalWrite => 1,
            Self::Total | Self::Calls | Self::LogicalTotal => 2,
        }
    }
    fn title(self) -> &'static str {
        if self.logical() {
            ["邏輯讀取", "邏輯寫入", "邏輯讀寫"][self.column()]
        } else if self.calls() {
            ["讀取系統呼叫", "寫入系統呼叫", "讀寫系統呼叫"][self.column()]
        } else {
            ["讀取", "寫入", "合計"][self.column()]
        }
    }
}

// 只累加同一組可比較的程序。排行有十筆上限，不能用前十名推算全體。
#[derive(Default, Serialize)]
struct Rates {
    unit: &'static str,
    read: f64,
    write: f64,
}

#[derive(Serialize)]
struct Report {
    compared_rates: Rates,
    sort_by: Metric,
    first_scan: Coverage,
    second_scan: Coverage,
    compared_processes: usize,
    active_processes: usize,
    processes: Vec<Row>,
}

fn sample(root: &Path, sort_by: Metric, between_samples: impl FnOnce()) -> Result<Report> {
    let mut first = HashMap::new();
    let first_scan = scan(root, |pid, _, s| {
        first.insert(pid, s);
    })?;
    between_samples();
    let mut compared_processes = 0;
    let mut active_processes = 0;
    let mut compared_rates = Rates { unit: sort_by.unit(), ..Rates::default() };
    let mut processes: Vec<Row> = Vec::with_capacity(11);
    let second_scan = scan(root, |pid, name, now| {
        let Some(old) = first.get(&pid).filter(|old| old.start == now.start) else {
            return;
        };
        let elapsed_seconds = now.at.duration_since(old.at).as_secs_f64();
        let Some((read_bytes, write_bytes)) = now
            .read
            .checked_sub(old.read)
            .zip(now.written.checked_sub(old.written))
        else {
            return;
        };
        if elapsed_seconds <= 0. {
            return;
        }
        // rchar/wchar 包含命中快取的傳輸，不能以儲存層的計數器代替。
        let (mut calls, mut logical) = (None, None);
        if sort_by.calls() || sort_by.logical() {
            let counters = if sort_by.calls() {
                now.calls.zip(old.calls)
            } else {
                now.logical.zip(old.logical)
            };
            let Some(((r, w), (r0, w0))) = counters else {
                return;
            };
            let Some((r, w)) = r.checked_sub(r0).zip(w.checked_sub(w0)) else {
                return;
            };
            let read = r as f64 / elapsed_seconds;
            let write = w as f64 / elapsed_seconds;
            if sort_by.calls() {
                calls = Some(Calls {
                    read_calls_per_sec: read,
                    write_calls_per_sec: write,
                    total_calls_per_sec: read + write,
                });
            } else {
                logical = Some(Logical {
                    logical_read_bytes: r,
                    logical_write_bytes: w,
                    logical_read_bytes_per_sec: read,
                    logical_write_bytes_per_sec: write,
                    logical_total_bytes_per_sec: read + write,
                });
            }
        }
        compared_processes += 1;
        let read_bytes_per_sec = read_bytes as f64 / elapsed_seconds;
        let write_bytes_per_sec = write_bytes as f64 / elapsed_seconds;
        let total_bytes_per_sec = read_bytes_per_sec + write_bytes_per_sec;
        let mut row = Row {
            pid,
            name: String::new(),
            start_ticks: now.start,
            elapsed_seconds,
            read_bytes,
            write_bytes,
            read_bytes_per_sec,
            write_bytes_per_sec,
            total_bytes_per_sec,
            calls,
            logical,
        };
        let rates = row.rates();
        compared_rates.read += rates[0];
        compared_rates.write += rates[1];
        let rate = rates[sort_by.column()];
        if rate == 0. {
            return;
        }
        active_processes += 1;
        let pos = processes.partition_point(|r| {
            let previous = r.rates()[sort_by.column()];
            previous > rate || (previous == rate && r.pid < pid)
        });
        if pos < 10 {
            row.name = clean(name).into_owned();
            processes.insert(pos, row);
            processes.truncate(10);
        }
    })?;
    Ok(Report {
        compared_rates,
        sort_by,
        first_scan,
        second_scan,
        compared_processes,
        active_processes,
        processes,
    })
}

fn options(args: &[String]) -> Result<(Metric, &str)> {
    let (metric, rest) = match args {
        [flag, key, rest @ ..] if flag == "--sort" => (
            match key.as_str() {
                "read" => Metric::Read,
                "write" => Metric::Write,
                "total" => Metric::Total,
                "calls" => Metric::Calls,
                "logical_read" => Metric::LogicalRead,
                "logical_write" => Metric::LogicalWrite,
                "logical_total" => Metric::LogicalTotal,
                "read_calls" => Metric::ReadCalls,
                "write_calls" => Metric::WriteCalls,
                _ => bail!("請指定 read、write、total、read_calls、write_calls、calls、logical_read、logical_write 或 logical_total"),
            },
            rest,
        ),
        _ => (Metric::Total, args),
    };
    match rest {
        [] => Ok((metric, "")),
        [format] if format == "--json" || format == "--ui-events" => Ok((metric, format)),
        _ => bail!(
            "用法：agenticos-monitor top-io [--sort read|write|total|read_calls|write_calls|calls|logical_read|logical_write|logical_total] [--json]"
        ),
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let (metric, format) = options(args)?;
    let report = sample(Path::new("/proc"), metric, || {
        std::thread::sleep(Duration::from_secs(1))
    })?;
    if format == "--ui-events" {
        write_ui(&report, io::BufWriter::new(io::stdout().lock()))?;
        return Ok(());
    }
    if format == "--json" {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        println!(
            "依{}速率排名，比較 {} 個程序，{} 個符合。第二次掃描可見 {} 個，權限不足 {} 個，無法讀取或已結束 {} 個。",
            metric.title(),
            report.compared_processes,
            report.active_processes,
            report.second_scan.visible,
            report.second_scan.permission_denied,
            report.second_scan.unavailable_or_exited
        );
        let unit = metric.unit();
        println!("可比對程序速率合計（含榜外）　讀取 {:.1} {unit}　寫入 {:.1} {unit}",
                 report.compared_rates.read, report.compared_rates.write);
        println!("PID\t讀取 {unit}\t寫入 {unit}\t合計 {unit}\t程序");
        for row in report.processes {
            let [r, w, t] = row.rates();
            println!("{}\t{r:.0}\t{w:.0}\t{t:.0}\t{}", row.pid, row.name);
        }
    }
    Ok(())
}

fn write_ui(report: &Report, mut out: impl Write) -> io::Result<()> {
    writeln!(out, "BEGIN\ttop-io")?;
    writeln!(
        out,
        "M\ttop_io_coverage\t-\t{}\t-\t-\t{}\t{}\t{}\t{}",
        report.compared_processes,
        report.active_processes,
        report.second_scan.visible,
        report.second_scan.permission_denied,
        report.second_scan.unavailable_or_exited,
    )?;
    for row in &report.processes {
        let [r, w, t] = row.rates();
        writeln!(
            out,
            "M\ttop_io_process\t{}\t{}\t{}\t-\t{}\t{}\t{}\t{}",
            row.name,
            r.round() as u64,
            report.sort_by.unit(),
            row.pid,
            row.start_ticks,
            w.round() as u64,
            t.round() as u64,
        )?;
    }
    writeln!(out, "END")?;
    out.flush()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn logical_io_without_storage_and_incomplete_counters() -> Result<()> {
        let root = tempfile::tempdir()?;
        for (key, metric, active) in [
            ("logical_read", Metric::LogicalRead, 1),
            ("logical_write", Metric::LogicalWrite, 1),
            ("logical_total", Metric::LogicalTotal, 2),
        ] {
            assert_eq!(options(&["--sort".into(), key.into()])?.0, metric);
            for pid in 1..=5 {
                let dir = root.path().join(pid.to_string());
                fs::create_dir_all(&dir)?;
                fs::write(dir.join("stat"),
                    format!("{pid} (test) R 1 2 3 4 5 6 7 8 9 10 0 0 0 0 0 0 0 0 42 8192 2\n"))?;
                fs::write(dir.join("io"), "read_bytes: 0\nwrite_bytes: 0\nrchar: 10\nwchar: 7\n")?;
            }
            let report = sample(root.path(), metric, || {
                for (pid, values) in [(1, "rchar: 4106\nwchar: 7"), (2, "rchar: 10\nwchar: 39"),
                    (3, "rchar: 10\nwchar: 7"), (4, "rchar: 9\nwchar: 100"), (5, "rchar: 8000")] {
                    fs::write(root.path().join(format!("{pid}/io")),
                        format!("read_bytes: 0\nwrite_bytes: 0\n{values}\n")).unwrap();
                }
            })?;
            assert_eq!(report.compared_processes, 3);
            assert_eq!(report.active_processes, active);
            for row in &report.processes {
                assert_eq!(row.total_bytes_per_sec, 0.);
                let expected = if row.pid == 1 { 4096. } else { 32. };
                assert_eq!((row.rates()[metric.column()] * row.elapsed_seconds).round(), expected);
                assert!(row.calls.is_none());
            }
            let mut wire = Vec::new();
            write_ui(&report, &mut wire)?;
            assert!(String::from_utf8(wire)?.contains("\tB/s\t"));
        }
        Ok(())
    }

    #[test]
    fn cached_calls_and_reset() -> Result<()> {
        let root = tempfile::tempdir()?;
        for pid in 1..=3 {
            let path = root.path().join(pid.to_string());
            fs::create_dir(&path)?;
            fs::write(
                path.join("stat"),
                format!("{pid} (test) R 1 2 3 4 5 6 7 8 9 10 0 0 0 0 0 0 0 0 42 8192 2\n"),
            )?;
            fs::write(
                path.join("io"),
                "read_bytes: 0\nwrite_bytes: 0\nsyscr: 3\nsyscw: 1\n",
            )?;
        }
        let report = sample(root.path(), Metric::Calls, || {
            for (pid, counters) in [
                (1, "syscr: 10\nsyscw: 2"),
                (2, "syscr: 0\nsyscw: 99"),
                (3, "syscr: 50"),
            ] {
                fs::write(
                    root.path().join(format!("{pid}/io")),
                    format!("read_bytes: 0\nwrite_bytes: 0\n{counters}\n"),
                )
                .unwrap();
            }
        })?;
        assert_eq!(report.compared_processes, 1);
        assert_eq!(report.compared_rates.unit, "calls/s");
        assert_eq!(report.compared_rates.read, report.processes[0].rates()[0]);
        assert_eq!(report.compared_rates.write, report.processes[0].rates()[1]);
        let row = &report.processes[0];
        assert_eq!(row.pid, 1);
        assert_eq!(row.total_bytes_per_sec, 0.);
        assert_eq!((row.rates()[2] * row.elapsed_seconds).round(), 8.);
        let mut wire = Vec::new();
        write_ui(&report, &mut wire)?;
        assert!(String::from_utf8(wire)?.contains("\tcalls/s\t"));
        Ok(())
    }

    #[test]
    fn directional_rank_scans_beyond_total_top_ten() -> Result<()> {
        assert_eq!(options(&[])?.0, Metric::Total);
        assert!(options(&["--sort".into(), "bad".into()]).is_err());
        for metric in [Metric::Read, Metric::Write, Metric::Total] {
            let root = tempfile::tempdir()?;
            for pid in 1..=24 {
                let path = root.path().join(pid.to_string());
                fs::create_dir(&path)?;
                fs::write(
                    path.join("stat"),
                    format!("{pid} (test) R 1 2 3 4 5 6 7 8 9 10 0 0 0 0 0 0 0 0 42 8192 2\n"),
                )?;
                fs::write(path.join("io"), "read_bytes: 0\nwrite_bytes: 0\n")?;
            }
            let report = sample(root.path(), metric, || {
                for pid in 1..=24 {
                    let (r, w) = if pid <= 12 {
                        (1u64 << pid, 0)
                    } else {
                        (0, 1u64 << (pid + 12))
                    };
                    fs::write(
                        root.path().join(pid.to_string()).join("io"),
                        format!("read_bytes: {r}\nwrite_bytes: {w}\n"),
                    )
                    .unwrap();
                }
                std::thread::sleep(Duration::from_millis(20));
            })?;
            assert_eq!(report.processes.len(), 10);
            assert_eq!(
                report.active_processes,
                if metric == Metric::Total { 24 } else { 12 }
            );
            assert!(
                report
                    .processes
                    .iter()
                    .all(|row| (row.pid <= 12) == (metric == Metric::Read))
            );
        }
        Ok(())
    }

    #[test]
    fn ranks_only_changed_storage_counters_of_matching_processes() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let put = |pid, start, io: &str| -> io::Result<()> {
            let p = dir.path().join(format!("{pid}"));
            fs::create_dir_all(&p)?;
            fs::write(
                p.join("stat"),
                format!(
                    "{pid} (a ) worker\n(1)) R 1 2 3 4 5 6 7 8 9 10 0 0 0 0 0 0 0 0 {start} 8192 2\n"
                ),
            )?;
            fs::write(p.join("io"), io)
        };
        for pid in 1..=18 {
            put(pid, 8, "read_bytes: 100\nwrite_bytes: 0\n")?;
        }
        let rows = sample(dir.path(), Metric::Total, || {
            for pid in 1..=12 {
                let written = 1u64 << pid;
                put(
                    pid,
                    8,
                    &format!("write_bytes: {written}\nread_bytes: 101\n"),
                )
                .unwrap();
            }
            put(13, 9, "read_bytes: 9000\nwrite_bytes: 22222\n").unwrap(); // PID 重用
            put(14, 8, "read_bytes: 5\nwrite_bytes: 11111\n").unwrap(); // 計數器倒退
            put(15, 8, "read_bytes: 100\nwrite_bytes: 0\nwchar: 999999\n").unwrap(); // 僅有系統呼叫流量
            put(16, 8, "read_bytes: 100\n").unwrap();
            fs::remove_dir_all(dir.path().join("17")).unwrap();
            put(19, 8, "read_bytes: 9999\nwrite_bytes: 9999\n").unwrap(); // 新程序
            std::thread::sleep(Duration::from_millis(25));
        })?;
        assert_eq!(rows.first_scan.readable, 18);
        assert_eq!(rows.second_scan.visible, 18);
        assert_eq!(rows.second_scan.unavailable_or_exited, 1);
        assert_eq!((rows.compared_processes, rows.active_processes), (14, 12));
        assert_eq!(rows.processes.len(), 10);
        assert_eq!(rows.compared_rates.unit, "B/s");
        assert!(rows.compared_rates.read > rows.processes.iter().map(|r| r.read_bytes_per_sec).sum::<f64>());
        assert!(rows.compared_rates.write > rows.processes.iter().map(|r| r.write_bytes_per_sec).sum::<f64>());
        assert!(
            rows.processes
                .windows(2)
                .all(|w| w[0].total_bytes_per_sec >= w[1].total_bytes_per_sec)
        );
        for row in &rows.processes {
            assert!((1..=12).contains(&row.pid));
            assert_eq!(row.name, "a ) worker (1)");
            assert_eq!(row.read_bytes, 1);
            assert_eq!(row.write_bytes, 1u64 << row.pid);
            assert_eq!(
                row.write_bytes_per_sec,
                row.write_bytes as f64 / row.elapsed_seconds
            );
        }
        let mut wire = Vec::new();
        write_ui(&rows, &mut wire)?;
        let wire = std::str::from_utf8(&wire)?;
        assert!(wire.starts_with("BEGIN\ttop-io\nM\ttop_io_coverage\t-\t14\t-\t-\t12\t18\t0\t1\n"));
        let mut items = wire.lines().skip(2);
        for row in &rows.processes {
            let item = format!(
                "M\ttop_io_process\t{}\t{:.0}\tB/s\t-\t{}\t8\t{:.0}\t{:.0}",
                row.name,
                row.read_bytes_per_sec,
                row.pid,
                row.write_bytes_per_sec,
                row.total_bytes_per_sec,
            );
            assert_eq!(items.next(), Some(item.as_str()));
        }
        assert_eq!(items.next(), Some("END"));
        Ok(())
    }
}
