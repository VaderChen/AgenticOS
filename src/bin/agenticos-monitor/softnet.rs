//! 讀取各 CPU 的核心網路接收計數與佇列長度。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    fs::File,
    io::{Read, Seek},
    time::{Duration, Instant},
};

const PATH: &str = "/proc/net/softnet_stat";
const CPU_ONLINE: &str = "/sys/devices/system/cpu/online";
const PAGE: usize = 16;

#[derive(Clone, Copy, Serialize)]
struct Counters {
    processed: Option<u64>,
    dropped: Option<u64>,
    budget_exhausted: Option<u64>,
}

impl Counters {
    fn new(processed: u64, dropped: u64, budget_exhausted: u64) -> Self {
        Self {
            processed: Some(processed),
            dropped: Some(dropped),
            budget_exhausted: Some(budget_exhausted),
        }
    }

    fn combine(self, other: Self, f: impl Fn(u64, u64) -> Option<u64>) -> Self {
        let join = |a: Option<u64>, b: Option<u64>| f(a?, b?);
        Self {
            processed: join(self.processed, other.processed),
            dropped: join(self.dropped, other.dropped),
            budget_exhausted: join(self.budget_exhausted, other.budget_exhausted),
        }
    }
}

#[derive(Serialize)]
struct Cpu {
    row: usize,
    cpu: Option<u32>,
    counters: Counters,
    backlog_packets: Option<u32>,
    input_queue_packets: Option<u32>,
    process_queue_packets: Option<u32>,
    delta: Option<Counters>,
}

#[derive(Clone, Copy, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
enum CpuIds {
    Kernel,
    SysfsOnline,
    Unavailable,
}

struct Snapshot {
    rows: Vec<Cpu>,
    cpu_ids: CpuIds,
}

fn parse(text: &str) -> Result<Snapshot> {
    let mut rows = Vec::new();
    for line in text.lines().filter(|line| !line.trim().is_empty()) {
        let mut columns = [None; 15];
        for (field, text) in columns.iter_mut().zip(line.split_ascii_whitespace()) {
            *field = Some(u32::from_str_radix(text, 16).with_context(|| {
                format!("softnet_stat 第 {} 列含無效的十六進位數值", rows.len() + 1)
            })?);
        }
        let [Some(processed), Some(dropped), Some(budget), ..] = columns else {
            anyhow::bail!("softnet_stat 第 {} 列缺少接收計數", rows.len() + 1);
        };
        rows.push(Cpu {
            row: rows.len(),
            cpu: columns[12],
            counters: Counters::new(processed.into(), dropped.into(), budget.into()),
            backlog_packets: columns[11],
            input_queue_packets: columns[13],
            process_queue_packets: columns[14],
            delta: None,
        });
    }

    let first = rows.first().context("softnet_stat 未回傳 CPU 資料")?;
    let cpu_ids = if first.cpu.is_some() {
        ensure!(
            rows.iter().all(|row| row.cpu.is_some())
                && rows.windows(2).all(|pair| pair[0].cpu < pair[1].cpu),
            "softnet_stat 的 CPU 編號缺漏、重複或順序異常"
        );
        CpuIds::Kernel
    } else {
        ensure!(
            rows.iter().all(|row| row.cpu.is_none()),
            "softnet_stat 的 CPU 編號缺漏"
        );
        CpuIds::Unavailable
    };
    Ok(Snapshot { rows, cpu_ids })
}

fn online_ids(text: &str, expected: usize) -> Option<Vec<u32>> {
    let mut ids = Vec::new();
    for part in text.trim().split(',') {
        let (first, last) = part.split_once('-').unwrap_or((part, part));
        let first: u32 = first.parse().ok()?;
        let last: u32 = last.parse().ok()?;
        let count = u64::from(last.checked_sub(first)?) + 1;
        if count > (expected - ids.len()) as u64 || ids.last().is_some_and(|&prev| prev >= first) {
            return None;
        }
        ids.extend(first..=last);
    }
    (ids.len() == expected).then_some(ids)
}

impl Snapshot {
    fn resolve_legacy_ids(&mut self, before: Option<&str>, after: Option<&str>) {
        let Some(before) = before.filter(|text| Some(*text) == after) else {
            return;
        };
        if let Some(ids) = online_ids(before, self.rows.len()) {
            for (row, id) in self.rows.iter_mut().zip(ids) {
                row.cpu = Some(id);
            }
            self.cpu_ids = CpuIds::SysfsOnline;
        }
    }

    fn apply_sample(&mut self, previous: &Self) -> usize {
        let mut matched = 0;
        for row in &mut self.rows {
            let Some(cpu) = row.cpu else { continue };
            if let Ok(i) = previous
                .rows
                .binary_search_by_key(&Some(cpu), |old| old.cpu)
            {
                // 計數下降可能是 32 位元回捲或重置，保留其他仍能比較的欄位。
                row.delta = Some(
                    row.counters
                        .combine(previous.rows[i].counters, u64::checked_sub),
                );
                matched += 1;
            }
        }
        matched
    }
}

fn bounded_read(file: &mut File, max: u64) -> Result<String> {
    let mut text = String::new();
    file.take(max + 1).read_to_string(&mut text)?;
    ensure!(text.len() as u64 <= max, "核心接收統計超出讀取上限");
    Ok(text)
}

fn snapshot(file: &mut File) -> Result<Snapshot> {
    let online = || bounded_read(&mut File::open(CPU_ONLINE).ok()?, 64 * 1024).ok();
    let before = online();
    let mut sample = parse(&bounded_read(file, 2 * 1024 * 1024)?)?;
    if sample.cpu_ids == CpuIds::Unavailable {
        sample.resolve_legacy_ids(before.as_deref(), online().as_deref());
    }
    Ok(sample)
}

#[derive(Serialize)]
struct Report {
    scope: &'static str,
    cpu_ids: CpuIds,
    online_cpus: usize,
    elapsed_seconds: Option<f64>,
    compared_cpus: Option<usize>,
    totals: Counters,
    backlog_packets: Option<u64>,
    delta: Option<Counters>,
    cpus: Vec<Cpu>,
    next_cursor: Option<usize>,
}

fn report(mut after: Snapshot, before: Option<(&Snapshot, Duration)>, cursor: usize) -> Report {
    let online_cpus = after.rows.len();
    let totals = after.rows.iter().fold(Counters::new(0, 0, 0), |sum, row| {
        sum.combine(row.counters, u64::checked_add)
    });
    let backlog_packets = after
        .rows
        .iter()
        .map(|row| row.backlog_packets.map(u64::from))
        .sum::<Option<u64>>();
    let compared_cpus = before.map(|(old, _)| after.apply_sample(old));
    let delta = before
        .filter(|(old, _)| old.rows.len() == online_cpus && compared_cpus == Some(online_cpus))
        .and_then(|_| {
            after
                .rows
                .iter()
                .try_fold(Counters::new(0, 0, 0), |sum, row| {
                    Some(sum.combine(row.delta?, u64::checked_add))
                })
        });
    let next = cursor.saturating_add(PAGE);
    Report {
        scope: "kernel",
        cpu_ids: after.cpu_ids,
        online_cpus,
        elapsed_seconds: before.map(|(_, elapsed)| elapsed.as_secs_f64()),
        compared_cpus,
        totals,
        backlog_packets,
        delta,
        cpus: after.rows.into_iter().skip(cursor).take(PAGE).collect(),
        next_cursor: (next < online_cpus).then_some(next),
    }
}

fn number(value: Option<u64>) -> String {
    value.map_or_else(|| "—".to_owned(), |n| n.to_string())
}

fn print_table(report: &Report, sample: bool) {
    println!("核心網路接收共 {} 個上線 CPU", report.online_cpus);
    if let (Some(elapsed), Some(compared)) = (report.elapsed_seconds, report.compared_cpus) {
        println!("取樣 {elapsed:.3} 秒，核對 {compared} 個 CPU");
    }
    println!(
        "CPU\t累計處理\t累計丟棄\t累計耗盡預算\t佇列封包{}",
        if sample {
            "\t新增處理\t新增丟棄\t新增耗盡預算"
        } else {
            ""
        }
    );
    let row = |label: &str, counters: Counters, backlog, delta: Option<Counters>| {
        print!(
            "{label}\t{}\t{}\t{}\t{}",
            number(counters.processed),
            number(counters.dropped),
            number(counters.budget_exhausted),
            number(backlog)
        );
        if sample {
            print!(
                "\t{}\t{}\t{}",
                number(delta.and_then(|d| d.processed)),
                number(delta.and_then(|d| d.dropped)),
                number(delta.and_then(|d| d.budget_exhausted))
            );
        }
        println!();
    };
    row("合計", report.totals, report.backlog_packets, report.delta);
    for cpu in &report.cpus {
        let label = cpu
            .cpu
            .map_or_else(|| format!("第 {} 列", cpu.row + 1), |n| n.to_string());
        row(
            &label,
            cpu.counters,
            cpu.backlog_packets.map(u64::from),
            cpu.delta,
        );
    }
    if let Some(next) = report.next_cursor {
        let sample_flag = if sample { " --sample" } else { "" };
        println!("下一頁  agenticos-monitor net-rx {next}{sample_flag}");
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|arg| arg == "--json");
    let args = &args[..args.len() - usize::from(json)];
    let sample = args.last().is_some_and(|arg| arg == "--sample");
    let args = &args[..args.len() - usize::from(sample)];
    let cursor = match args {
        [] => 0,
        [cursor] => cursor.parse::<u32>().context("網路接收統計分頁位置無效")? as usize,
        _ => anyhow::bail!("用法：agenticos-monitor net-rx [CURSOR] [--sample] [--json]"),
    };
    let mut file = File::open(PATH).with_context(|| format!("無法開啟 {PATH}"))?;
    let first = snapshot(&mut file)?;
    let report = if sample {
        let start = Instant::now();
        std::thread::sleep(Duration::from_secs(1));
        file.rewind()?;
        let second = snapshot(&mut file)?;
        report(second, Some((&first, start.elapsed())), cursor)
    } else {
        report(first, None, cursor)
    };
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        print_table(&report, sample);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn legacy_rows_use_only_a_matching_online_cpu_list() -> Result<()> {
        const LEGACY: &str = "ff 02 08 0 0 0 0 0 1 4 5\n1f 0 0 0 0 0 0 0 0 0 0\n";
        let mut first = parse(LEGACY)?;
        first.resolve_legacy_ids(Some("0,3\n"), Some("0,4\n"));
        assert!(first.rows.iter().all(|row| row.cpu.is_none()));
        first.resolve_legacy_ids(Some("0-2\n"), Some("0-2\n"));
        assert!(first.rows.iter().all(|row| row.cpu.is_none()));
        first.resolve_legacy_ids(Some("0,3\n"), Some("0,3\n"));
        assert!(first.cpu_ids == CpuIds::SysfsOnline);
        assert_eq!(first.rows[1].cpu, Some(3));
        assert!(first.rows[0].backlog_packets.is_none());
        assert_eq!(first.rows[0].counters.processed, Some(255));
        let mut second = parse(LEGACY)?;
        second.resolve_legacy_ids(Some("0,3"), Some("0,3"));
        let result = report(second, Some((&first, Duration::from_secs(1))), 0);
        assert_eq!(result.delta.unwrap().processed, Some(0));
        Ok(())
    }

    #[test]
    fn hotplug_and_decreasing_counters_do_not_inflate_deltas() -> Result<()> {
        let old = parse("ffffffff 4 a 0 0 0 0 0 0 0 0 0 2\n8 0 3 0 0 0 0 0 0 0 0 0 4\n")?;
        let current = "5 6 d 0 0 0 0 0 0 0 0 3 2 1 2\n";
        let next = parse(current)?;
        let report = report(next, Some((&old, Duration::from_secs(1))), 0);
        assert_eq!(report.compared_cpus, Some(1));
        assert!(report.delta.is_none());
        assert_eq!(report.backlog_packets, Some(3));
        let cpu = &report.cpus[0];
        assert_eq!(cpu.cpu, Some(2));
        assert_eq!(cpu.input_queue_packets, Some(1));
        assert_eq!(cpu.process_queue_packets, Some(2));
        let delta = cpu.delta.unwrap();
        assert_eq!(delta.processed, None);
        assert_eq!(delta.dropped, Some(2));
        assert_eq!(delta.budget_exhausted, Some(3));
        assert!(parse(&format!("{current}{current}")).is_err());
        assert!(parse("1 0\n").is_err());
        Ok(())
    }

    #[test]
    fn cursor_changes_rows_without_changing_total_coverage() -> Result<()> {
        let raw: String = (0..20)
            .map(|n| format!("2 0 1 0 0 0 0 0 0 0 0 0 {:x}\n", n * 2))
            .collect();
        let a = report(parse(&raw)?, None, 0);
        assert_eq!(a.next_cursor, Some(PAGE));
        assert_eq!(a.cpus.len(), PAGE);
        assert_eq!(a.totals.processed, Some(40));
        let b = report(parse(&raw)?, None, a.next_cursor.unwrap());
        assert_eq!(b.online_cpus, 20);
        assert_eq!(b.cpus[0].cpu, Some(32));
        assert_eq!(b.totals.budget_exhausted, Some(20));
        assert_eq!(b.next_cursor, None);
        Ok(())
    }
}
