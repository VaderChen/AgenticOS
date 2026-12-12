use super::{collect_pids, open_pid_field, parse, read_stat_file, split_stat, units};
use agenticos::monitor::PROCESS_STATES;
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::File,
    io::{self, Write},
    path::Path,
};

const PAGE: usize = 32;

fn group(code: &str) -> &'static str {
    match code {
        "R" => "running",
        "T" | "t" => "stopped",
        "D" => "waiting",
        "Z" => "zombie",
        "S" => "sleeping",
        "I" => "idle",
        _ => "unknown",
    }
}

#[derive(Serialize)]
struct Row {
    pid: u32,
    group: &'static str,
    state: Option<String>,
    name: Option<String>,
    ppid: Option<u32>,
    start_ticks: Option<u64>,
}

#[derive(Serialize)]
struct Report<'a> {
    filter: &'a str,
    total: usize,
    counts: BTreeMap<&'static str, usize>,
    unreadable: usize,
    vanished: usize,
    next_cursor: Option<u32>,
    entries: Vec<Row>,
}

fn read<'a>(root: &Path, filter: &'a str, cursor: u32) -> Result<Report<'a>> {
    ensure!(
        PROCESS_STATES.contains(&filter),
        "程序狀態應為 {}",
        PROCESS_STATES.join(", ")
    );
    let (hz, page) = units()?;
    let directory = File::open(root)?;
    let mut pids = Vec::new();
    collect_pids(&directory, &mut pids)?;
    pids.sort_unstable();
    let mut result = Report {
        filter,
        total: 0,
        counts: PROCESS_STATES[1..].iter().map(|&k| (k, 0)).collect(),
        unreadable: 0,
        vanished: 0,
        next_cursor: None,
        entries: Vec::new(),
    };
    let mut path = String::with_capacity(16);
    let mut buf = [0; 1024];
    for pid in pids {
        let text = match open_pid_field(&directory, &mut path, pid, "stat")
            .and_then(|f| read_stat_file(f, &mut buf))
        {
            Ok(s) => Some(s),
            Err(e)
                if e.kind() == io::ErrorKind::NotFound || e.raw_os_error() == Some(libc::ESRCH) =>
            {
                result.vanished += 1;
                continue;
            }
            Err(_) => None,
        };
        let info = text
            .as_deref()
            .and_then(split_stat)
            .and_then(|fields| parse(pid, fields, hz, page));
        let key = info.as_ref().map_or("unknown", |p| group(p.state));
        result.unreadable += usize::from(info.is_none());
        result.total += 1;
        *result.counts.entry(key).or_default() += 1;
        // 只保留本頁的名稱。續頁以 PID 為界，整體計數仍涵蓋同一輪所有程序。
        if pid <= cursor || (filter != "all" && filter != key) {
            continue;
        }
        if result.entries.len() == PAGE {
            result.next_cursor = result.entries.last().map(|row| row.pid);
            continue;
        }
        result.entries.push(Row {
            pid,
            group: key,
            state: info.as_ref().map(|p| p.state.to_owned()),
            ppid: info.as_ref().map(|p| p.ppid),
            start_ticks: info.as_ref().map(|p| p.start_ticks),
            name: info.map(|p| p.name.into_owned()),
        });
    }
    Ok(result)
}

pub(crate) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|s| s == "--json");
    let args = &args[..args.len() - usize::from(json)];
    ensure!(
        matches!(args.len(), 1 | 2),
        "用法：agenticos-monitor processes --state GROUP [CURSOR] [--json]"
    );
    let raw = args.get(1).map_or("0", String::as_str);
    ensure!(raw.bytes().all(|b| b.is_ascii_digit()), "程序分頁位置無效");
    let report = read(
        Path::new("/proc"),
        &args[0],
        raw.parse().context("程序分頁位置無效")?,
    )?;
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &report)?;
        writeln!(out)?;
    } else {
        writeln!(
            out,
            "總數 {}　無法讀取 {}　已離開 {}",
            report.total, report.unreadable, report.vanished
        )?;
        for key in &PROCESS_STATES[1..] {
            write!(out, "{key}={} ", report.counts[key])?;
        }
        writeln!(out, "\nPID\tPPID\tSTATE\tSTART_TICKS\tCOMMAND")?;
        for row in report.entries {
            if let (Some(parent), Some(state), Some(start), Some(name)) =
                (row.ppid, row.state, row.start_ticks, row.name)
            {
                writeln!(out, "{}\t{parent}\t{state}\t{start}\t{name}", row.pid)?;
            } else {
                writeln!(out, "{}\t—\t—\t—\t—", row.pid)?;
            }
        }
        if let Some(cursor) = report.next_cursor {
            writeln!(
                out,
                "下一頁  agenticos-monitor processes --state {} {cursor}",
                report.filter
            )?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn snapshot_and_pagination() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path();
        for (i, code) in "RTtDZSI?"
            .chars()
            .chain(std::iter::repeat_n('Z', PAGE))
            .enumerate()
        {
            let pid = i + 1;
            let dir = root.join(pid.to_string());
            fs::create_dir(&dir)?;
            fs::write(
                dir.join("stat"),
                format!(
                    "{pid} (task)\nname) {code} 2 1 1 0 0 0 0 1 7 1 200 100 0 0 20 -2 3 0 56 8192 0\n"
                ),
            )?;
        }
        fs::create_dir(root.join("90"))?;
        fs::write(root.join("90/stat"), "bad")?;
        fs::create_dir(root.join("91"))?;
        let first = read(root, "zombie", 0)?;
        assert_eq!(first.entries.len(), PAGE);
        assert_eq!(first.total, PAGE + 9);
        assert_eq!((first.unreadable, first.vanished), (1, 1));
        assert_eq!(first.entries[0].name.as_deref(), Some("task) name"));
        assert_eq!(first.entries[0].start_ticks, Some(56));
        assert_eq!(first.entries[0].ppid, Some(2));
        for (state, expected) in PROCESS_STATES[1..].iter().zip([1, 2, 1, PAGE + 1, 1, 1, 2]) {
            assert_eq!(first.counts[state], expected);
        }
        let last = read(root, "zombie", first.next_cursor.unwrap())?;
        assert_eq!(last.counts, first.counts);
        assert_eq!(last.entries.len(), 1);
        assert_eq!(last.entries[0].pid, PAGE as u32 + 8);
        assert!(last.next_cursor.is_none());
        let unknown = read(root, "unknown", 0)?;
        assert_eq!(unknown.entries[0].state.as_deref(), Some("?"));
        assert!(unknown.entries[1].state.is_none());
        assert!(read(root, "invalid", 0).is_err());
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn live_zombie() -> Result<()> {
        let mut child = std::process::Command::new("/bin/sh")
            .args(["-c", "exit 0"])
            .spawn()?;
        let pid = child.id();
        let found = (0..50).any(|_| {
            std::thread::sleep(std::time::Duration::from_millis(10));
            read(Path::new("/proc"), "zombie", pid - 1).is_ok_and(|page| {
                page.entries.first().is_some_and(|p| {
                    p.pid == pid
                        && p.ppid == Some(std::process::id())
                        && p.state.as_deref() == Some("Z")
                })
            })
        });
        child.wait()?;
        assert!(found);
        Ok(())
    }
}
