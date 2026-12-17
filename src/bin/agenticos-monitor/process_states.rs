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
struct Bounds {
    lower: Option<u64>,
    upper: Option<u64>,
}

impl Bounds {
    fn active(&self) -> bool {
        self.lower.is_some() || self.upper.is_some()
    }

    fn matches(&self, value: Option<u64>) -> bool {
        !self.active() || value.is_some_and(|v| {
            self.lower.is_none_or(|n| v >= n)
                && self.upper.is_none_or(|n| v <= n)
        })
    }
}

#[derive(Default)]
struct Thresholds {
    cpu: Bounds,
    rss: Bounds,
    virt: Bounds,
    threads: Bounds,
    time: Bounds,
    age: Bounds,
    nice: Bounds,
    minflt: Bounds,
    majflt: Bounds,
}

impl Thresholds {
    fn matches(&self, info: Option<&super::Activity<'_>>, cpu: Option<i64>, age: Option<u64>) -> bool {
        self.cpu.matches(cpu.and_then(|v| v.try_into().ok()))
            && self.rss.matches(info.map(|p| p.mem_kib).filter(|&v| v != u64::MAX))
            && self.virt.matches(info.map(|p| p.virtual_kib))
            && self.threads.matches(info.map(|p| u64::from(p.threads)))
            && self.age.matches(age)
            && self.nice.matches(info.and_then(|p| nice_index(p.nice)))
            && self.time.matches(info.map(|p| p.cpu_seconds))
    }
}

enum Search<'a> {
    All,
    Pid(Vec<u32>),
    Parent(Vec<u32>),
    Group(Vec<u32>),
    Session(Vec<u32>),
    Name(&'a str),
}

// 一次篩選同類識別碼，仍按快照順序輸出，每個程序最多一列。
fn identifiers(raw: &str) -> Result<Vec<u32>> {
    let mut ids = Vec::new();
    for part in raw.split(',') {
        ensure!(ids.len() < 16, "一次最多指定 16 個程序識別碼");
        ids.push(number(part)?);
    }
    Ok(ids)
}

fn number(raw: &str) -> Result<u32> {
    ensure!(
        raw.bytes().all(|b| b.is_ascii_digit()),
        "程序識別碼必須是整數"
    );
    raw.parse().context("程序識別碼無效")
}

// 將 Nice 的 -20 至 19 映射為 0 至 39，沿用其他資源的無號區間判斷。
fn nice_index(value: i32) -> Option<u64> {
    (-20..=19).contains(&value).then(|| (value + 20) as u64)
}

fn threshold(key: &str, token: &str) -> Result<u64> {
    if key == "nice" {
        return token.parse::<i32>().ok().and_then(nice_index)
            .context("Nice 須為 -20 至 19 的整數");
    }
    let digits = token.bytes().take_while(u8::is_ascii_digit).count();
    let (raw, suffix) = token.split_at(digits);
    if matches!(key, "minflt" | "majflt") {
        ensure!(suffix.is_empty(), "缺頁次數不加單位");
        return raw.parse::<u64>().context("缺頁次數須為非負整數");
    }
    let value = raw.parse::<u32>().context("資源門檻須為非負整數")?;
    let scale: u64 = match (key, suffix.to_ascii_lowercase().as_str()) {
        ("cpu", "" | "%") => 10,
        ("rss" | "virt", "kib") => 1,
        ("rss" | "virt", "" | "mib") => 1 << 10,
        ("rss" | "virt", "gib") => 1 << 20,
        ("rss" | "virt", "tib") => 1 << 30,
        ("time" | "age", "m") => 60,
        ("time" | "age", "h") => 3600,
        ("time" | "age", "d") => 86400,
        ("time" | "age", "" | "s") | ("threads", "") => 1,
        _ => anyhow::bail!("資源單位無效。CPU 可用 %，記憶體用 KiB、MiB、GiB、TiB，時間用 s、m、h、d，執行緒只填整數"),
    };
    Ok(u64::from(value) * scale)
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
    while let Some(pos) = raw.find(['<', '>', ' ']) {
        let (key, rest) = raw.split_at(pos);
        let (upper, value) = if let Some(value) = rest.strip_prefix("<=") {
            (true, value)
        } else if let Some(value) = rest.strip_prefix(">=") {
            (false, value)
        } else {
            break;
        };
        let key = key.to_ascii_lowercase();
        let target = match key.as_str() {
            "cpu" => &mut limits.cpu,
            "rss" => &mut limits.rss,
            "virt" => &mut limits.virt,
            "threads" => &mut limits.threads,
            "age" => &mut limits.age,
            "nice" => &mut limits.nice,
            "minflt" => &mut limits.minflt,
            "majflt" => &mut limits.majflt,
            "time" => &mut limits.time,
            _ => break,
        };
        let bound = if upper { &mut target.upper } else { &mut target.lower };
        ensure!(bound.is_none(), "程序資源條件重複");
        let (value, tail) = value.split_once(' ').unwrap_or((value, ""));
        *bound = Some(threshold(&key, value)?);
        ensure!(
            !matches!((target.lower, target.upper), (Some(lo), Some(hi)) if lo > hi),
            "程序資源下限不可超過上限"
        );
        raw = tail.trim_start_matches(' ');
    }
    if raw.is_empty() {
        return Ok(Search::All);
    }
    if let Some((key, value)) = raw.split_once(':') {
        if key.eq_ignore_ascii_case("pid") {
            return Ok(Search::Pid(identifiers(value)?));
        }
        if key.eq_ignore_ascii_case("ppid") {
            return Ok(Search::Parent(identifiers(value)?));
        }
        if key.eq_ignore_ascii_case("pgid") {
            return Ok(Search::Group(identifiers(value)?));
        }
        if key.eq_ignore_ascii_case("sid") {
            return Ok(Search::Session(identifiers(value)?));
        }
        if key.eq_ignore_ascii_case("name") {
            ensure!(!value.is_empty(), "請指定程序名稱");
            return Ok(Search::Name(value));
        }
    }
    if raw.bytes().all(|b| b.is_ascii_digit()) {
        return Ok(Search::Pid(vec![number(raw)?]));
    }
    Ok(Search::Name(raw))
}

impl Search<'_> {
    fn matches(&self, pid: u32, info: Option<&super::Activity<'_>>, job: Option<(u32, u32)>) -> bool {
        match self {
            Self::All => true,
            Self::Pid(id) => id.contains(&pid),
            Self::Group(id) => job.is_some_and(|(group, _)| id.contains(&group)),
            Self::Session(id) => job.is_some_and(|(_, session)| id.contains(&session)),
            Self::Parent(id) => info.is_some_and(|p| id.contains(&p.ppid)),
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
    #[serde(skip_serializing_if = "Option::is_none")]
    pgid: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    sid: Option<u32>,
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
    age_seconds: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    nice: Option<i32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    minflt: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    majflt: Option<u64>,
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
    let faults = limits.minflt.active() || limits.majflt.active();
    let native = !root.join(".agenticos-userland").is_file();
    let read_faults = faults && native;
    let scoped = faults || [&limits.cpu, &limits.rss, &limits.virt, &limits.threads, &limits.time, &limits.age, &limits.nice]
        .into_iter().any(Bounds::active);
    let (hz, page) = units()?;
    let mut baseline = std::collections::HashMap::new();
    if limits.cpu.active() {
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
    // 同一輪共用開機時鐘，先扣除起始刻度再換算完整秒數。
    let boot_ticks = if limits.age.active() {
        #[cfg(target_os = "linux")]
        {
            let mut now = libc::timespec { tv_sec: 0, tv_nsec: 0 };
            if unsafe { libc::clock_gettime(libc::CLOCK_BOOTTIME, &mut now) } != 0 {
                return Err(io::Error::last_os_error()).context("無法取得開機時間");
            }
            Some(now.tv_sec as u64 * hz + now.tv_nsec as u64 * hz / 1_000_000_000)
        }
        #[cfg(not(target_os = "linux"))]
        anyhow::bail!("程序啟動時間篩選需要 Linux")
    } else {
        None::<u64>
    };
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
        let stat = text.as_deref().and_then(split_stat);
        let info = stat.and_then(|fields| parse(pid, fields, hz, page));
        result.unknown_uid += usize::from(uid.is_none());
        let job = stat.filter(|_| native && info.is_some()).and_then(|(_, fields)| super::job_ids(fields));
        if (uid_filter.is_some() && uid != uid_filter) || !matcher.matches(pid, info.as_ref(), job) {
            continue;
        }
        let cpu = info.as_ref().and_then(|p| {
            baseline
                .get(&pid)?
                .cpu_tenths(p, hz, std::time::Instant::now())
        });
        let age = info.as_ref().and_then(|p| boot_ticks?.checked_sub(p.start_ticks)).map(|ticks| ticks / hz);
        if !limits.matches(info.as_ref(), cpu, age) {
            continue;
        }
        let counters = stat.filter(|_| read_faults).map(|(_, fields)| super::page_faults(fields));
        let minflt = counters.as_ref().and_then(|c| c.minor);
        let majflt = counters.as_ref().and_then(|c| c.major);
        if faults && (info.is_none() || !limits.minflt.matches(minflt) || !limits.majflt.matches(majflt)) {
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
            pgid: job.map(|pair| pair.0),
            sid: job.map(|pair| pair.1),
            start_ticks: info.as_ref().map(|p| p.start_ticks),
            resources: info.as_ref().filter(|_| scoped).map(|p| Resources {
                rss_kib: (p.mem_kib != u64::MAX).then_some(p.mem_kib),
                virtual_kib: p.virtual_kib,
                threads: p.threads,
                cpu_seconds: p.cpu_seconds,
                age_seconds: age,
                nice: limits.nice.active().then_some(p.nice),
                minflt: minflt.filter(|_| limits.minflt.active()),
                majflt: majflt.filter(|_| limits.majflt.active()),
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
        let extra = if report.entries.iter().any(|r| r.resources.as_ref().is_some_and(|v| v.age_seconds.is_some())) {
            "CPU%\tCPU_S\tRSS_KIB\tVIRT_KIB\tTHREADS\tAGE_S\t"
        } else if resources {
            "CPU%\tCPU_S\tRSS_KIB\tVIRT_KIB\tTHREADS\t"
        } else {
            ""
        };
        let nice = if report.entries.iter().any(|row| row.resources.as_ref().is_some_and(|r| r.nice.is_some())) {
            "NICE\t"
        } else {
            ""
        };
        let minflt = if report.entries.iter().any(|row| row.resources.as_ref().is_some_and(|r| r.minflt.is_some())) { "MINFLT\t" } else { "" };
        let majflt = if report.entries.iter().any(|row| row.resources.as_ref().is_some_and(|r| r.majflt.is_some())) { "MAJFLT\t" } else { "" };
        let jobs = report.entries.iter().any(|row| row.pgid.is_some());
        let columns = if jobs { "PGID\tSID\t" } else { "" };
        writeln!(out, "\nPID\tPPID\t{columns}STATE\tSTART_TICKS\tEUID\t{extra}{nice}{minflt}{majflt}COMMAND")?;
        for row in report.entries {
            let owner = row
                .effective_uid
                .map_or_else(|| "—".to_owned(), |id| id.to_string());
            if let (Some(parent), Some(state), Some(start), Some(name)) =
                (row.ppid, row.state, row.start_ticks, row.name)
            {
                write!(out, "{}\t{parent}\t", row.pid)?;
                if jobs {
                    match (row.pgid, row.sid) {
                        (Some(group), Some(session)) => write!(out, "{group}\t{session}\t")?,
                        _ => write!(out, "—\t—\t")?,
                    }
                }
                write!(out, "{state}\t{start}\t{owner}\t")?;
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
                    if let Some(age) = r.age_seconds {
                        write!(out, "{age}\t")?;
                    }
                    for value in [r.nice.map(i128::from), r.minflt.map(i128::from), r.majflt.map(i128::from)].into_iter().flatten() {
                        write!(out, "{value}\t")?;
                    }
                }
                writeln!(out, "{name}")?;
            } else {
                let missing = if jobs { "—\t—\t" } else { "" };
                writeln!(out, "{}\t—\t{missing}—\t—\t{owner}\t—", row.pid)?;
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
        // 統計只取本身，不能加上子程序的 1 次次要和 1 次主要缺頁。
        let query = "uid:1000 minflt<=0 majflt>=7 majflt<=7";
        let faults = search(root, "zombie", 0, None, query)?;
        assert_eq!(faults.total, PAGE + 1);
        let first = faults.entries[0].resources.as_ref().unwrap();
        assert_eq!((first.minflt, first.majflt), (Some(0), Some(7)));
        let next = search(root, "zombie", faults.next_cursor.unwrap(), None, query)?;
        assert_eq!(next.entries.len(), 1);
        assert_eq!(search(root, "all", 0, None, "majflt>=8")?.total, 0);
        fs::write(root.join(".agenticos-userland"), "")?;
        assert_eq!(search(root, "all", 0, None, "minflt>=0")?.total, 0);
        fs::remove_file(root.join(".agenticos-userland"))?;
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
