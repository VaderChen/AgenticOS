use super::{collect_pids, parse, sample_identity, split_stat, units};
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

#[derive(Default)]
struct Thresholds {
    cpu: Option<u32>,
    rss: Option<u32>,
    virt: Option<u32>,
    threads: Option<u32>,
    time: Option<u32>,
}

impl Thresholds {
    fn matches(&self, info: Option<&super::Activity<'_>>, cpu: Option<i64>) -> bool {
        self.cpu
            .is_none_or(|n| cpu.is_some_and(|v| v >= i64::from(n) * 10))
            && self.rss.is_none_or(|n| {
                info.is_some_and(|p| p.mem_kib != u64::MAX && p.mem_kib / 1024 >= u64::from(n))
            })
            && self
                .virt
                .is_none_or(|n| info.is_some_and(|p| p.virtual_kib / 1024 >= u64::from(n)))
            && self
                .threads
                .is_none_or(|n| info.is_some_and(|p| p.threads >= n))
            && self
                .time
                .is_none_or(|n| info.is_some_and(|p| p.cpu_seconds >= u64::from(n)))
    }
}

enum Search<'a> {
    All,
    Pid(u32),
    Parent(u32),
    Name(&'a str),
}

fn number(raw: &str) -> Result<u32> {
    ensure!(
        raw.bytes().all(|b| b.is_ascii_digit()),
        "程序識別碼必須是整數"
    );
    raw.parse().context("程序識別碼無效")
}

fn parse_query<'a>(
    mut raw: &'a str,
    uid: &mut Option<u32>,
    limits: &mut Thresholds,
) -> Result<Search<'a>> {
    ensure!(
        raw.len() <= 2048 && !raw.chars().any(char::is_control),
        "搜尋條件過長或包含控制字元"
    );
    if raw.get(..4).is_some_and(|s| s.eq_ignore_ascii_case("uid:")) {
        ensure!(uid.is_none(), "請只指定一次 UID");
        let (id, rest) = raw[4..].split_once(' ').unwrap_or((&raw[4..], ""));
        *uid = Some(number(id)?);
        raw = rest.trim_start_matches(' ');
    }
    while let Some((key, value)) = raw.split_once(">=") {
        let target = match key.to_ascii_lowercase().as_str() {
            "cpu" => &mut limits.cpu,
            "rss" => &mut limits.rss,
            "virt" => &mut limits.virt,
            "threads" => &mut limits.threads,
            "time" => &mut limits.time,
            _ => break,
        };
        ensure!(target.is_none(), "程序資源條件重複");
        let (value, tail) = value.split_once(' ').unwrap_or((value, ""));
        *target = Some(number(value).context("資源門檻須為非負整數")?);
        raw = tail.trim_start_matches(' ');
    }
    if raw.is_empty() {
        return Ok(Search::All);
    }
    if let Some((key, value)) = raw.split_once(':') {
        if key.eq_ignore_ascii_case("pid") {
            return Ok(Search::Pid(number(value)?));
        }
        if key.eq_ignore_ascii_case("ppid") {
            return Ok(Search::Parent(number(value)?));
        }
        if key.eq_ignore_ascii_case("name") {
            ensure!(!value.is_empty(), "請指定程序名稱");
            return Ok(Search::Name(value));
        }
    }
    if raw.bytes().all(|b| b.is_ascii_digit()) {
        return Ok(Search::Pid(number(raw)?));
    }
    Ok(Search::Name(raw))
}

impl Search<'_> {
    fn matches(&self, pid: u32, info: Option<&super::Activity<'_>>) -> bool {
        match self {
            Self::All => true,
            Self::Pid(id) => pid == *id,
            Self::Parent(id) => info.is_some_and(|p| p.ppid == *id),
            Self::Name(name) => info.is_some_and(|p| {
                p.name
                    .as_bytes()
                    .windows(name.len())
                    .any(|w| w.eq_ignore_ascii_case(name.as_bytes()))
            }),
        }
    }
}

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
    effective_uid: Option<u32>,
    group: &'static str,
    state: Option<String>,
    name: Option<String>,
    ppid: Option<u32>,
    start_ticks: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    resources: Option<Resources>,
}

#[derive(Serialize)]
struct Resources {
    rss_kib: Option<u64>,
    virtual_kib: u64,
    threads: u32,
    cpu_seconds: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    cpu_percent: Option<f64>,
}

#[derive(Serialize)]
struct Report<'a> {
    filter: &'a str,
    uid_filter: Option<u32>,
    query: &'a str,
    unknown_uid: usize,
    total: usize,
    counts: BTreeMap<&'static str, usize>,
    unreadable: usize,
    vanished: usize,
    next_cursor: Option<u32>,
    entries: Vec<Row>,
}

#[cfg(test)]
fn read<'a>(root: &Path, filter: &'a str, cursor: u32, uid: Option<u32>) -> Result<Report<'a>> {
    search(root, filter, cursor, uid, "")
}

fn search<'a>(
    root: &Path,
    filter: &'a str,
    cursor: u32,
    mut uid_filter: Option<u32>,
    query: &'a str,
) -> Result<Report<'a>> {
    ensure!(
        PROCESS_STATES.contains(&filter),
        "程序狀態應為 {}",
        PROCESS_STATES.join(", ")
    );
    let mut limits = Thresholds::default();
    let matcher = parse_query(query, &mut uid_filter, &mut limits)?;
    let scoped = [
        limits.cpu,
        limits.rss,
        limits.virt,
        limits.threads,
        limits.time,
    ]
    .iter()
    .any(Option::is_some);
    let (hz, page) = units()?;
    let mut baseline = std::collections::HashMap::new();
    if limits.cpu.is_some() {
        super::super::visit_cpu_times(root, |pid, _, start, ticks| {
            baseline.insert(
                pid,
                super::Sample {
                    pid,
                    start,
                    ticks,
                    at: std::time::Instant::now(),
                },
            );
        })?;
        std::thread::sleep(std::time::Duration::from_secs(1));
    }
    let directory = File::open(root)?;
    let mut pids = Vec::new();
    collect_pids(&directory, &mut pids)?;
    pids.sort_unstable();
    let mut result = Report {
        filter,
        uid_filter,
        query,
        unknown_uid: 0,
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
        let (text, uid) = match sample_identity(&directory, &mut path, pid, &mut buf) {
            Ok((s, uid)) => (Some(s), uid),
            Err(e)
                if e.kind() == io::ErrorKind::NotFound || e.raw_os_error() == Some(libc::ESRCH) =>
            {
                result.vanished += 1;
                continue;
            }
            Err(_) => (None, None),
        };
        let info = text
            .as_deref()
            .and_then(split_stat)
            .and_then(|fields| parse(pid, fields, hz, page));
        result.unknown_uid += usize::from(uid.is_none());
        if (uid_filter.is_some() && uid != uid_filter) || !matcher.matches(pid, info.as_ref()) {
            continue;
        }
        let cpu = info.as_ref().and_then(|p| {
            baseline
                .get(&pid)?
                .cpu_tenths(p, hz, std::time::Instant::now())
        });
        if !limits.matches(info.as_ref(), cpu) {
            continue;
        }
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
            effective_uid: uid,
            group: key,
            state: info.as_ref().map(|p| p.state.to_owned()),
            ppid: info.as_ref().map(|p| p.ppid),
            start_ticks: info.as_ref().map(|p| p.start_ticks),
            resources: info.as_ref().filter(|_| scoped).map(|p| Resources {
                rss_kib: (p.mem_kib != u64::MAX).then_some(p.mem_kib),
                virtual_kib: p.virtual_kib,
                threads: p.threads,
                cpu_seconds: p.cpu_seconds,
                cpu_percent: cpu.map(|v| v as f64 / 10.0),
            }),
            name: info.map(|p| p.name.into_owned()),
        });
    }
    Ok(result)
}

pub(crate) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|s| s == "--json");
    let args = &args[..args.len() - usize::from(json)];
    let mut uid = None;
    let mut query = None;
    let mut positional = args;
    while let [rest @ .., flag, value] = positional {
        match flag.as_str() {
            "--uid" if uid.is_none() => uid = Some(number(value)?),
            "--search" if query.is_none() => {
                ensure!(!value.trim().is_empty(), "請指定搜尋條件");
                query = Some(value.as_str());
            }
            _ => break,
        }
        positional = rest;
    }
    let args = positional;
    ensure!(
        matches!(args.len(), 1 | 2),
        "用法：agenticos-monitor processes --state GROUP [CURSOR] [--uid UID] [--search QUERY] [--json]"
    );
    let raw = args.get(1).map_or("0", String::as_str);
    ensure!(raw.bytes().all(|b| b.is_ascii_digit()), "程序分頁位置無效");
    let report = search(
        Path::new("/proc"),
        &args[0],
        raw.parse().context("程序分頁位置無效")?,
        uid,
        query.unwrap_or(""),
    )?;
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &report)?;
        writeln!(out)?;
    } else {
        writeln!(
            out,
            "總數 {}　無法讀取 {}　已離開 {}　UID 未知 {}",
            report.total, report.unreadable, report.vanished, report.unknown_uid
        )?;
        for key in &PROCESS_STATES[1..] {
            write!(out, "{key}={} ", report.counts[key])?;
        }
        let resources = report.entries.iter().any(|r| r.resources.is_some());
        let extra = if resources {
            "CPU%\tCPU_S\tRSS_KIB\tVIRT_KIB\tTHREADS\t"
        } else {
            ""
        };
        writeln!(out, "\nPID\tPPID\tSTATE\tSTART_TICKS\tEUID\t{extra}COMMAND")?;
        for row in report.entries {
            let owner = row
                .effective_uid
                .map_or_else(|| "—".to_owned(), |id| id.to_string());
            if let (Some(parent), Some(state), Some(start), Some(name)) =
                (row.ppid, row.state, row.start_ticks, row.name)
            {
                write!(out, "{}\t{parent}\t{state}\t{start}\t{owner}\t", row.pid)?;
                if let Some(r) = row.resources {
                    let cpu = r
                        .cpu_percent
                        .map_or_else(|| "—".into(), |v| format!("{v:.1}"));
                    let rss = r.rss_kib.map_or_else(|| "—".into(), |v| v.to_string());
                    write!(
                        out,
                        "{cpu}\t{}\t{rss}\t{}\t{}\t",
                        r.cpu_seconds, r.virtual_kib, r.threads
                    )?;
                }
                writeln!(out, "{name}")?;
            } else {
                writeln!(out, "{}\t—\t—\t—\t{owner}\t—", row.pid)?;
            }
        }
        if let Some(cursor) = report.next_cursor {
            writeln!(
                out,
                "下一頁  agenticos-monitor processes --state {} {cursor}{}{}",
                report.filter,
                uid.map_or_else(String::new, |id| format!(" --uid {id}")),
                query.map_or_else(String::new, |text| format!(
                    " --search '{}' ",
                    text.replace('\'', "'\\''")
                ))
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
            let uid = if code == 'Z' { 1000 } else { 0 };
            fs::write(dir.join("status"), format!("Uid:\t42\t{uid}\t0\t0\n"))?;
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
        let mixed = search(root, "zombie", 0, None, "UID:1000 TaSk) NaMe")?;
        assert_eq!(mixed.total, PAGE + 1);
        let next = search(
            root,
            "zombie",
            mixed.next_cursor.unwrap(),
            None,
            mixed.query,
        )?;
        assert_eq!(next.entries.len(), 1);
        assert_eq!(next.counts, mixed.counts);
        assert_eq!(search(root, "all", 0, Some(0), "ppid:2")?.total, 7);
        assert_eq!(search(root, "all", 0, None, "uid:1000 pid:5")?.total, 1);
        assert_eq!(search(root, "all", 0, None, "uid:0 5")?.total, 0);
        assert_eq!(search(root, "unknown", 0, None, "90")?.total, 1);
        assert_eq!(search(root, "all", 0, None, "name:5")?.total, 0);
        for bad in ["uid:", "ppid:-1", "pid:4294967296", "name:", "a\nb"] {
            assert!(search(root, "all", 0, None, bad).is_err());
        }
        assert!(search(root, "all", 0, Some(0), "uid:1").is_err());
        let scoped = read(root, "all", 0, Some(1000))?;
        assert_eq!(scoped.total, PAGE + 1);
        assert_eq!(scoped.counts["zombie"], scoped.total);
        assert_eq!(scoped.unknown_uid, 1);
        assert!(scoped.entries.iter().all(|p| p.effective_uid == Some(1000)));
        let end = read(root, "zombie", scoped.next_cursor.unwrap(), Some(1000))?;
        assert_eq!(end.entries.len(), 1);
        assert_eq!(end.counts, scoped.counts);
        assert_eq!(read(root, "all", 0, Some(0))?.total, 7);
        assert_eq!(read(root, "all", 0, Some(42))?.total, 0);
        let first = read(root, "zombie", 0, None)?;
        assert_eq!(first.entries.len(), PAGE);
        assert_eq!(first.total, PAGE + 9);
        assert_eq!((first.unreadable, first.vanished), (1, 1));
        assert_eq!(first.entries[0].name.as_deref(), Some("task) name"));
        assert_eq!(first.entries[0].start_ticks, Some(56));
        assert_eq!(first.entries[0].ppid, Some(2));
        for (state, expected) in PROCESS_STATES[1..].iter().zip([1, 2, 1, PAGE + 1, 1, 1, 2]) {
            assert_eq!(first.counts[state], expected);
        }
        let last = read(root, "zombie", first.next_cursor.unwrap(), None)?;
        assert_eq!(last.counts, first.counts);
        assert_eq!(last.entries.len(), 1);
        assert_eq!(last.entries[0].pid, PAGE as u32 + 8);
        assert!(last.next_cursor.is_none());
        let unknown = read(root, "unknown", 0, None)?;
        assert_eq!(unknown.entries[0].state.as_deref(), Some("?"));
        assert!(unknown.entries[1].state.is_none());
        assert!(read(root, "invalid", 0, None).is_err());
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
            read(Path::new("/proc"), "zombie", pid - 1, None).is_ok_and(|page| {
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
