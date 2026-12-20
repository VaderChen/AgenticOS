//! 比對兩次可讀取的程序，將增加和減少分開排行。保留首輪必要欄位和前十名即可。
use super::{open_pid_field, parse, read_stat_file, split_stat, units, visit_pids};
use anyhow::Result;
use serde::Serialize;
use std::{
    collections::HashMap,
    fs::File,
    path::Path,
    time::{Duration, Instant},
};

#[derive(Serialize)]
struct Change {
    pid: u32,
    start_ticks: u64,
    name: String,
    before_kib: i64,
    rss_kib: i64,
    delta_kib: i64,
}

#[derive(Default, Serialize)]
struct Report {
    elapsed_ms: u128,
    first_readable: usize,
    second_readable: usize,
    compared: usize,
    increased: usize,
    decreased: usize,
    largest_increases: Vec<Change>,
    largest_decreases: Vec<Change>,
}

fn scan(root: &Path, mut sample: impl FnMut(u32, u64, &str, i64)) -> Result<()> {
    let (hz, page) = units()?;
    let directory = File::open(root)?;
    let mut path = String::with_capacity(24);
    let mut buf = [0; 1024];
    let own = std::process::id();
    visit_pids(&directory, |pid| {
        if pid == own {
            return;
        }
        let Ok(file) = open_pid_field(&directory, &mut path, pid, "stat") else {
            return;
        };
        let Ok(text) = read_stat_file(file, &mut buf) else {
            return;
        };
        let Some(proc) = split_stat(&text).and_then(|s| parse(pid, s, hz, page)) else {
            return;
        };
        // 相容層無法提供 RSS 時會標為 u64::MAX。未知值不可當成零。
        if let Ok(rss) = i64::try_from(proc.mem_kib) {
            sample(pid, proc.start_ticks, &proc.name, rss);
        }
    })
}

fn measure(root: &Path, wait: impl FnOnce()) -> Result<Report> {
    let mut prior = HashMap::new();
    let start = Instant::now();
    scan(root, |pid, ticks, _, rss| {
        prior.insert(pid, (ticks, rss));
    })?;
    let mut report = Report {
        first_readable: prior.len(),
        ..Report::default()
    };
    wait();
    report.elapsed_ms = start.elapsed().as_millis();
    scan(root, |pid, start_ticks, name, rss_kib| {
        report.second_readable += 1;
        let Some(&(old, before_kib)) = prior.get(&pid) else {
            return;
        };
        if old != start_ticks {
            return;
        }
        report.compared += 1;
        let delta_kib = rss_kib - before_kib;
        if delta_kib == 0 {
            return;
        }
        let rows = if delta_kib > 0 {
            report.increased += 1;
            &mut report.largest_increases
        } else {
            report.decreased += 1;
            &mut report.largest_decreases
        };
        let pos = rows.partition_point(|r| {
            r.delta_kib.abs() > delta_kib.abs() || (r.delta_kib == delta_kib && r.pid < pid)
        });
        if pos < 10 {
            if rows.len() == 10 {
                rows.pop();
            }
            rows.insert(
                pos,
                Change {
                    pid,
                    start_ticks,
                    name: name.to_owned(),
                    before_kib,
                    rss_kib,
                    delta_kib,
                },
            );
        }
    })?;
    Ok(report)
}

pub(crate) fn print(json: bool) -> Result<()> {
    let report = measure(Path::new("/proc"), || {
        std::thread::sleep(Duration::from_secs(1))
    })?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        println!(
            "兩輪起點相隔 {} ms，已比對 {} 個程序，增加 {}，減少 {}",
            report.elapsed_ms, report.compared, report.increased, report.decreased
        );
        println!("PID\tDELTA_KiB\tRSS_KiB\tCOMMAND");
        for row in report
            .largest_increases
            .iter()
            .chain(&report.largest_decreases)
        {
            println!(
                "{}\t{:+}\t{}\t{}",
                row.pid, row.delta_kib, row.rss_kib, row.name
            );
        }
    }
    Ok(())
}

#[test]
fn ranks_both_directions_and_matches_identity() -> Result<()> {
    let root = tempfile::tempdir()?;
    let set = |pid: u32, start: u64, pages: i32| {
        let dir = root.path().join(pid.to_string());
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(
            dir.join("stat"),
            format!(
                "{pid} (web) tab\n1) S {} 1 0 {start} 4096 {pages}\n",
                "0 ".repeat(16)
            ),
        )
        .unwrap();
    };
    let first = std::process::id() + 1;
    for i in 0..=19 {
        set(first + i, 10, 20);
    }
    let r = measure(root.path(), || {
        for i in 0..=12 {
            set(first + i, 10, 21 + (i / 2) as i32);
        }
        set(first + 13, 10, 2);
        set(first + 14, 10, 19);
        set(first + 15, 11, 2000);
        set(first + 16, 10, -1);
        std::fs::remove_file(root.path().join((first + 17).to_string()).join("stat")).unwrap();
        set(first + 20, 11, 1000);
    })?;
    let page = units()?.1 as i64;
    assert_eq!(
        (r.first_readable, r.second_readable, r.compared),
        (20, 19, 17)
    );
    assert_eq!((r.increased, r.decreased), (13, 2));
    assert_eq!(r.largest_increases.len(), 10);
    assert_eq!(r.largest_increases[0].delta_kib, 7 * page);
    assert_eq!(r.largest_increases[1].pid, first + 10);
    assert_eq!(r.largest_increases[2].pid, first + 11);
    assert_eq!(r.largest_decreases[0].delta_kib, -18 * page);
    assert_eq!(r.largest_decreases[0].name, "web) tab 1");
    Ok(())
}
