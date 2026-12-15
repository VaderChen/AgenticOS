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
            for (key, n) in activity::io_counters(&io_text) {
                match key {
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
}

#[derive(Serialize, Copy, Clone, Debug, PartialEq)]
#[serde(rename_all = "lowercase")]
enum Metric {
    Read,
    Write,
    Total,
}

impl Metric {
    fn rate(self, read: f64, write: f64) -> f64 {
        match self {
            Self::Read => read,
            Self::Write => write,
            Self::Total => read + write,
        }
    }
    fn title(self) -> &'static str {
        match self {
            Self::Read => "讀取",
            Self::Write => "寫入",
            Self::Total => "合計",
        }
    }
}

#[derive(Serialize)]
struct Report {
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
        compared_processes += 1;
        if sort_by.rate(read_bytes as f64, write_bytes as f64) == 0. {
            return;
        }
        active_processes += 1;
        let read_bytes_per_sec = read_bytes as f64 / elapsed_seconds;
        let write_bytes_per_sec = write_bytes as f64 / elapsed_seconds;
        let total_bytes_per_sec = read_bytes_per_sec + write_bytes_per_sec;
        let rate = sort_by.rate(read_bytes_per_sec, write_bytes_per_sec);
        let pos = processes.partition_point(|r| {
            let previous = sort_by.rate(r.read_bytes_per_sec, r.write_bytes_per_sec);
            previous > rate || (previous == rate && r.pid < pid)
        });
        if pos < 10 {
            processes.insert(
                pos,
                Row {
                    pid,
                    name: clean(name).into_owned(),
                    start_ticks: now.start,
                    elapsed_seconds,
                    read_bytes,
                    write_bytes,
                    read_bytes_per_sec,
                    write_bytes_per_sec,
                    total_bytes_per_sec,
                },
            );
            processes.truncate(10);
        }
    })?;
    Ok(Report {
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
                _ => bail!("請指定 read、write 或 total"),
            },
            rest,
        ),
        _ => (Metric::Total, args),
    };
    match rest {
        [] => Ok((metric, "")),
        [format] if format == "--json" || format == "--ui-events" => Ok((metric, format)),
        _ => bail!("用法：agenticos-monitor top-io [--sort read|write|total] [--json]"),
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
        println!("PID\t讀取 B/s\t寫入 B/s\t合計 B/s\t程序");
        for row in report.processes {
            println!(
                "{}\t{:.0}\t{:.0}\t{:.0}\t{}",
                row.pid,
                row.read_bytes_per_sec,
                row.write_bytes_per_sec,
                row.total_bytes_per_sec,
                row.name
            );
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
        writeln!(
            out,
            "M\ttop_io_process\t{}\t{}\tB/s\t-\t{}\t{}\t{}\t{}",
            row.name,
            row.read_bytes_per_sec.round() as u64,
            row.pid,
            row.start_ticks,
            row.write_bytes_per_sec.round() as u64,
            row.total_bytes_per_sec.round() as u64,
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
