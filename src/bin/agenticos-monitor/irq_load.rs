//! 排列 Linux 中斷來源的計數與各 CPU 的分布。
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::{self, File},
    io::{self, Read, Write},
    path::Path,
    time::{Duration, Instant},
};

const MAX_INPUT: u64 = 8 * 1024 * 1024;
const MAX_SOURCES: usize = 10;
const MAX_BUSY_CPUS: usize = 4;
const SAMPLE_INTERVAL: Duration = Duration::from_secs(1);
const UI_INTERVAL: Duration = Duration::from_secs(2);

#[derive(Clone, Copy, PartialEq, Serialize)]
#[serde(rename_all = "lowercase")]
enum Kind {
    Hard,
    Soft,
}

impl Kind {
    fn path(self) -> &'static str {
        match self {
            Self::Hard => "/proc/interrupts",
            Self::Soft => "/proc/softirqs",
        }
    }
}

struct Entry {
    label: String,
    global: bool,
    counts: Vec<u64>,
}

impl Entry {
    fn parse(kind: Kind, id: &str, raw: &str, columns: usize) -> Option<Self> {
        let global = kind == Kind::Hard
            && (id.eq_ignore_ascii_case("ERR") || id.eq_ignore_ascii_case("MIS"));
        let count_columns = if global { 1 } else { columns };
        let mut counts = Vec::with_capacity(count_columns);
        let mut tail = raw.trim_start();
        for _ in 0..count_columns {
            let end = tail.find(char::is_whitespace).unwrap_or(tail.len());
            let (count, rest) = tail.split_at(end);
            counts.push(count.parse().ok()?);
            tail = rest.trim_start();
        }
        if (kind == Kind::Soft || global) && !tail.is_empty() {
            return None;
        }
        Some(Self {
            label: tail.trim_end().into(),
            global,
            counts,
        })
    }

    fn total(&self, selected: Option<usize>) -> Option<u64> {
        if let Some(index) = selected {
            return self.counts.get(index).copied();
        }
        self.counts.iter().copied().try_fold(0, u64::checked_add)
    }

    fn delta(
        &self,
        previous: &Self,
        cpu: Option<(usize, usize)>,
        same_columns: bool,
    ) -> Option<u64> {
        if let Some((new, old)) = cpu {
            return self.counts[new].checked_sub(previous.counts[old]);
        }
        (self.global || same_columns).then_some(())?;
        self.counts
            .iter()
            .zip(&previous.counts)
            .try_fold(0u64, |sum, (&new, &old)| {
                sum.checked_add(new.checked_sub(old)?)
            })
    }
}

struct Snapshot {
    cpus: Vec<u32>,
    entries: BTreeMap<String, Entry>,
    skipped_rows: usize,
}

impl Snapshot {
    fn parse(kind: Kind, text: &str, filter: &str) -> Result<Self> {
        let mut lines = text.lines().filter(|line| !line.trim().is_empty());
        let header = lines.next().context("核心未提供中斷 CPU 欄位")?;
        let cpus = header
            .split_ascii_whitespace()
            .map(|field| field.strip_prefix("CPU")?.parse().ok())
            .collect::<Option<Vec<u32>>>()
            .context("中斷 CPU 欄位格式無效")?;
        ensure!(
            !cpus.is_empty() && cpus.windows(2).all(|pair| pair[0] < pair[1]),
            "中斷 CPU 編號缺漏或重複"
        );
        let mut entries = BTreeMap::<String, Entry>::new();
        let mut skipped_rows = 0;
        for line in lines {
            let Some((id, values)) = line.split_once(':') else {
                skipped_rows += 1;
                continue;
            };
            let id = id.trim();
            if id.is_empty()
                || id.len() > 32
                || !id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')
            {
                skipped_rows += 1;
                continue;
            }
            let Some(entry) = Entry::parse(kind, id, values, cpus.len()) else {
                skipped_rows += 1;
                continue;
            };
            if matches_filter(filter, id, &entry.label) {
                ensure!(
                    entries.insert(id.into(), entry).is_none(),
                    "核心回傳重複的中斷來源 {id}"
                );
            }
        }
        if entries.keys().any(|id| id.eq_ignore_ascii_case(filter)) {
            entries.retain(|id, _| id.eq_ignore_ascii_case(filter));
        }
        Ok(Self {
            cpus,
            entries,
            skipped_rows,
        })
    }

    fn matching_entry(&self, id: &str, current: &Entry) -> Option<&Entry> {
        self.entries
            .get(id)
            .filter(|old| old.global == current.global && old.label == current.label)
    }
}

fn matches_filter(filter: &str, id: &str, label: &str) -> bool {
    filter.is_empty()
        || id.eq_ignore_ascii_case(filter)
        || (!filter.bytes().all(|b| b.is_ascii_digit())
            && label.to_ascii_lowercase().contains(filter))
}

fn read(kind: Kind, filter: &str) -> Result<(Snapshot, Instant)> {
    let online = || fs::read_to_string("/sys/devices/system/cpu/online").ok();
    let before = (kind == Kind::Hard).then(online).flatten();
    let mut bytes = Vec::new();
    let path = kind.path();
    let start = Instant::now();
    File::open(path)
        .with_context(|| format!("無法讀取 {path}"))?
        .take(MAX_INPUT + 1)
        .read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= MAX_INPUT, "核心中斷統計超出讀取上限");
    if let Some(before) = before
        && let Some(after) = online()
    {
        ensure!(
            before == after,
            "讀取中斷統計時 CPU 上線狀態已變更，請重新查詢"
        );
    }
    Ok((
        Snapshot::parse(kind, &String::from_utf8_lossy(&bytes), filter)?,
        start,
    ))
}

fn irq_affinity(root: &Path, id: &str, name: &str) -> Option<String> {
    let mut value = String::new();
    File::open(root.join(id).join(name))
        .ok()?
        .take(257)
        .read_to_string(&mut value)
        .ok()?;
    let cpus = value.trim();
    (value.len() <= 256
        && !cpus.is_empty()
        && cpus
            .bytes()
            .all(|b| b.is_ascii_digit() || matches!(b, b'-' | b',')))
    .then(|| cpus.to_owned())
}

#[derive(Serialize)]
struct Cpu {
    cpu: u32,
    events: u64,
    delta: Option<u64>,
}

#[derive(Serialize)]
struct Source<'a> {
    id: &'a str,
    label: &'a str,
    global: bool,
    events: Option<u64>,
    delta: Option<u64>,
    events_per_second: Option<f64>,
    busiest_cpus: Vec<Cpu>,
    configured_affinity: Option<String>,
    effective_affinity: Option<String>,
}

#[derive(Serialize)]
struct Report<'a> {
    scope: &'static str,
    kind: Kind,
    selected_cpu: Option<u32>,
    cpu_columns: usize,
    elapsed_seconds: Option<f64>,
    matched_sources: usize,
    skipped_rows: usize,
    sources: Vec<Source<'a>>,
}

fn report<'a>(
    kind: Kind,
    before: Option<(&Snapshot, Duration)>,
    after: &'a Snapshot,
    cpu: Option<u32>,
    irq_root: &Path,
) -> Result<Report<'a>> {
    let selected = cpu
        .map(|id| {
            after
                .cpus
                .binary_search(&id)
                .ok()
                .with_context(|| format!("核心中斷表沒有列出 CPU{id}"))
        })
        .transpose()?;
    let seconds = before.map(|(_, elapsed)| elapsed.as_secs_f64());
    let previous = before.map(|(old, _)| old);
    let same_columns = previous.is_some_and(|old| old.cpus == after.cpus);
    let cpu_offsets = after
        .cpus
        .iter()
        .map(|id| previous.and_then(|old| old.cpus.binary_search(id).ok()))
        .collect::<Vec<_>>();
    let mut ranked = after
        .entries
        .iter()
        .filter(|(_, entry)| selected.is_none() || !entry.global)
        .map(|(id, entry)| {
            let events = entry.total(selected);
            let delta = previous
                .and_then(|old| old.matching_entry(id, entry))
                .and_then(|old| {
                    let cpu = if let Some(i) = selected {
                        Some((i, cpu_offsets[i]?))
                    } else {
                        None
                    };
                    entry.delta(old, cpu, same_columns)
                });
            (id.as_str(), events, delta)
        })
        .collect::<Vec<_>>();
    ranked.sort_unstable_by(|a, b| {
        b.2.cmp(&a.2)
            .then_with(|| b.1.cmp(&a.1))
            .then_with(|| a.0.cmp(b.0))
    });
    let matched_sources = ranked.len();
    let sources = ranked
        .into_iter()
        .take(MAX_SOURCES)
        .map(|(id, events, delta)| {
            let entry = &after.entries[id];
            let old = previous.and_then(|old| old.matching_entry(id, entry));
            let mut busiest_cpus = Vec::new();
            if !entry.global {
                busiest_cpus.extend(
                    entry
                        .counts
                        .iter()
                        .enumerate()
                        .filter(|(i, _)| selected.is_none_or(|cpu| cpu == *i))
                        .map(|(i, &events)| Cpu {
                            cpu: after.cpus[i],
                            events,
                            delta: old
                                .and_then(|old| events.checked_sub(old.counts[cpu_offsets[i]?])),
                        }),
                );
                busiest_cpus.sort_unstable_by(|a, b| {
                    b.delta
                        .cmp(&a.delta)
                        .then_with(|| b.events.cmp(&a.events))
                        .then_with(|| a.cpu.cmp(&b.cpu))
                });
                busiest_cpus.truncate(MAX_BUSY_CPUS);
            }
            let hardware = kind == Kind::Hard && id.bytes().all(|b| b.is_ascii_digit());
            let affinity = |name| hardware.then(|| irq_affinity(irq_root, id, name)).flatten();
            Source {
                id,
                label: &entry.label[..end_of_label(&entry.label)],
                global: entry.global,
                events,
                delta,
                events_per_second: delta
                    .zip(seconds.filter(|&s| s > 0.0))
                    .map(|(n, s)| n as f64 / s),
                busiest_cpus,
                configured_affinity: affinity("smp_affinity_list"),
                effective_affinity: affinity("effective_affinity_list"),
            }
        })
        .collect();
    Ok(Report {
        scope: "kernel",
        kind,
        selected_cpu: cpu,
        cpu_columns: after.cpus.len(),
        elapsed_seconds: seconds,
        matched_sources,
        skipped_rows: after.skipped_rows,
        sources,
    })
}

fn end_of_label(label: &str) -> usize {
    label_end(label, 192)
}

fn label_end(label: &str, limit: usize) -> usize {
    let mut end = label.len().min(limit);
    while !label.is_char_boundary(end) {
        end -= 1;
    }
    end
}

fn ui_frame(report: &Report<'_>, out: &mut impl Write) -> io::Result<()> {
    let elapsed = report
        .elapsed_seconds
        .map(|n| format!("{n:.3}"))
        .unwrap_or_default();
    writeln!(out, "BEGIN\tirq-load")?;
    writeln!(
        out,
        "M\tirq_summary\t{}\t{elapsed}\t{}\t{}",
        report.matched_sources, report.cpu_columns, report.skipped_rows
    )?;
    if report.matched_sources > report.sources.len() {
        writeln!(out, "LIMIT")?;
    }
    for row in &report.sources {
        let label = super::clean(row.label);
        let display_id = if report.kind == Kind::Hard && row.id.bytes().all(|b| b.is_ascii_digit())
        {
            format!("IRQ {}", row.id)
        } else {
            row.id.to_owned()
        };
        let rate = row
            .events_per_second
            .map(|n| format!("{n:.1}"))
            .unwrap_or_default();
        let count = row.events.map(|n| n.to_string()).unwrap_or_default();
        let value = if report.elapsed_seconds.is_some() {
            &rate
        } else {
            &count
        };
        writeln!(out, "M\titem\t{display_id}\t{value}\t{}", row.id)?;
        let mut field = |key, title, value| writeln!(out, "M\t{key}\t{title}\t{value}\t");
        if !label.is_empty() {
            field(
                "irq_driver",
                String::new(),
                label[..label_end(&label, 119)].to_owned(),
            )?;
        }
        field("irq_events", String::new(), count)?;
        if report.elapsed_seconds.is_some() {
            field(
                "irq_delta",
                String::new(),
                row.delta.map(|n| n.to_string()).unwrap_or_default(),
            )?;
            field("irq_rate", String::new(), rate)?;
        }
        if row.global {
            field("irq_scope", String::new(), "global".into())?;
        }
        for (key, affinity) in [
            ("irq_configured", &row.configured_affinity),
            ("irq_effective", &row.effective_affinity),
        ] {
            if let Some(cpus) = affinity {
                // 桌面欄位顯示可容納的範圍。CLI JSON 仍提供完整 CPU 清單。
                let cpus = if cpus.len() <= 119 {
                    cpus.clone()
                } else {
                    format!("{}…", &cpus[..116])
                };
                field(key, String::new(), cpus)?;
            }
        }
        for cpu in &row.busiest_cpus {
            let title = format!("CPU {}", cpu.cpu);
            field("irq_cpu_events", title.clone(), cpu.events.to_string())?;
            if report.elapsed_seconds.is_some() {
                field(
                    "irq_cpu_delta",
                    title,
                    cpu.delta.map(|n| n.to_string()).unwrap_or_default(),
                )?;
            }
        }
        out.flush()?;
    }
    writeln!(out, "END")?;
    out.flush()
}

fn print_table(report: &Report<'_>) {
    println!(
        "{}　符合 {} 項，顯示 {} 項",
        report.kind.path(),
        report.matched_sources,
        report.sources.len()
    );
    if let Some(elapsed) = report.elapsed_seconds {
        println!("取樣 {elapsed:.3} 秒");
    }
    if report.skipped_rows > 0 {
        println!("略過格式不完整的 {} 列", report.skipped_rows);
    }
    println!("來源\t累計\t新增\t每秒\t中斷分布\t設定親和性\t生效親和性\t說明");
    let number = |value: Option<u64>| value.map_or_else(|| "—".to_owned(), |v| v.to_string());
    for row in &report.sources {
        let cpus = if row.global {
            "全域".to_owned()
        } else {
            row.busiest_cpus
                .iter()
                .map(|cpu| {
                    format!(
                        "CPU{}:{}{}",
                        cpu.cpu,
                        cpu.events,
                        cpu.delta
                            .map_or_else(String::new, |delta| format!(" (+{delta})"))
                    )
                })
                .collect::<Vec<_>>()
                .join(" ")
        };
        println!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
            row.id,
            number(row.events),
            number(row.delta),
            row.events_per_second
                .map_or_else(|| "—".into(), |r| format!("{r:.1}")),
            cpus,
            row.configured_affinity.as_deref().unwrap_or("—"),
            row.effective_affinity.as_deref().unwrap_or("—"),
            super::clean(row.label)
        );
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|arg| arg == "--json");
    let ui = args.last().is_some_and(|arg| arg == "--ui-events");
    let args = &args[..args.len() - usize::from(json || ui)];
    let sample = args.last().is_some_and(|arg| arg == "--sample");
    let args = &args[..args.len() - usize::from(sample)];
    let kind = match args.first().map(String::as_str) {
        Some("hard") => Kind::Hard,
        Some("soft") => Kind::Soft,
        _ => bail!(
            "用法　agenticos-monitor irq-load hard|soft [FILTER] [CPU|all] [--sample] [--json]"
        ),
    };
    let filter = args.get(1).map_or("", String::as_str);
    ensure!(
        args.len() <= 3 && filter.len() <= 96 && !filter.chars().any(char::is_control),
        "中斷篩選文字或參數無效"
    );
    let filter = filter.to_ascii_lowercase();
    let cpu = args
        .get(2)
        .filter(|arg| arg.as_str() != "all")
        .map(|arg| arg.parse::<u32>().context("CPU 必須為編號或 all"))
        .transpose()?;
    let (first, start) = read(kind, &filter)?;
    let irq_root = Path::new("/proc/irq");
    if ui && sample {
        let mut out = io::BufWriter::new(io::stdout().lock());
        let (mut previous, mut started) = (first, start);
        let mut interval = SAMPLE_INTERVAL;
        loop {
            std::thread::sleep(
                interval
                    .saturating_sub(started.elapsed())
                    .max(Duration::from_millis(200)),
            );
            let (current, at) = read(kind, &filter)?;
            let ranked = report(
                kind,
                Some((&previous, at.duration_since(started))),
                &current,
                cpu,
                irq_root,
            )?;
            ui_frame(&ranked, &mut out)?;
            previous = current;
            started = at;
            interval = UI_INTERVAL;
        }
    }
    let after;
    let report = if sample {
        std::thread::sleep(SAMPLE_INTERVAL);
        let (snapshot, stop) = read(kind, &filter)?;
        after = snapshot;
        report(
            kind,
            Some((&first, stop.duration_since(start))),
            &after,
            cpu,
            irq_root,
        )?
    } else {
        report(kind, None, &first, cpu, irq_root)?
    };
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else if ui {
        ui_frame(&report, &mut io::BufWriter::new(io::stdout().lock()))?;
    } else {
        print_table(&report);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ranks_recent_activity_and_joins_hardware_affinity() -> Result<()> {
        let root = tempfile::tempdir()?;
        let irq = root.path().join("9");
        fs::create_dir(&irq)?;
        fs::write(irq.join("smp_affinity_list"), "0-2,8\n")?;
        fs::write(irq.join("effective_affinity_list"), "2\n")?;
        let old = Snapshot::parse(
            Kind::Hard,
            "CPU0 CPU2\n9: 61 17 IO-APIC ethernet, other\n55: 80 9000 MSI SSD\nLOC: 31 32 Local timer\nERR: 8\n",
            "",
        )?;
        let new = Snapshot::parse(
            Kind::Hard,
            "CPU0 CPU2\n9: 61 48 IO-APIC ethernet, other\n55: 81 9000 MSI SSD\nLOC: 38 33 Local timer\nERR: 9\n99: 0 cut\n",
            "",
        )?;
        let report = report(
            Kind::Hard,
            Some((&old, Duration::from_secs(2))),
            &new,
            None,
            root.path(),
        )?;
        assert_eq!(report.matched_sources, 4);
        assert_eq!(report.skipped_rows, 1);
        let first = &report.sources[0];
        assert_eq!(first.id, "9");
        assert_eq!(first.events, Some(109));
        assert_eq!(first.delta, Some(31));
        assert_eq!(first.events_per_second, Some(15.5));
        assert_eq!(first.busiest_cpus[0].cpu, 2);
        assert_eq!(first.configured_affinity.as_deref(), Some("0-2,8"));
        assert_eq!(first.effective_affinity.as_deref(), Some("2"));
        let mut ui = Vec::new();
        ui_frame(&report, &mut ui)?;
        let ui = std::str::from_utf8(&ui)?;
        assert!(ui.starts_with("BEGIN\tirq-load\nM\tirq_summary\t4\t2.000\t2\t1\n"));
        assert!(ui.contains("M\titem\tIRQ 9\t15.5\t9\n"));
        assert!(ui.contains("M\tirq_cpu_delta\tCPU 2\t31\t\n"));
        assert!(ui.contains("M\tirq_effective\t\t2\t\n"));
        assert!(ui.ends_with("END\n"));
        let global = report.sources.iter().find(|row| row.id == "ERR").unwrap();
        assert_eq!(global.events, Some(9));
        assert_eq!(global.delta, Some(1));
        assert!(global.global && global.busiest_cpus.is_empty());
        let arm = Snapshot::parse(
            Kind::Hard,
            "CPU0\nErr: 10\nLOC: 42 Local timer interrupts\n",
            "err",
        )?;
        assert_eq!(arm.entries.len(), 1);
        assert!(arm.entries["Err"].global);
        Ok(())
    }

    #[test]
    fn checks_cpu_ids_and_counter_resets_without_losing_other_cpus() -> Result<()> {
        let root = Path::new("/nonexistent");
        let old = Snapshot::parse(Kind::Soft, "CPU0 CPU1 CPU4\nNET_RX: 5 6 99\n", "net_rx")?;
        let new = Snapshot::parse(Kind::Soft, "CPU0 CPU4 CPU5\nNET_RX: 7 100 300\n", "net_rx")?;
        let sample = Some((&old, Duration::from_secs(1)));
        let total = report(Kind::Soft, sample, &new, None, root)?;
        let first = &total.sources[0];
        assert_eq!(first.events, Some(407));
        assert_eq!(first.delta, None);
        let mut ui = Vec::new();
        ui_frame(&total, &mut ui)?;
        let ui = std::str::from_utf8(&ui)?;
        assert!(ui.contains("M\titem\tNET_RX\t\tNET_RX\n"));
        assert!(ui.contains("M\tirq_cpu_delta\tCPU 5\t\t\n"));
        assert_eq!(
            first
                .busiest_cpus
                .iter()
                .map(|cpu| (cpu.cpu, cpu.delta))
                .collect::<Vec<_>>(),
            [(0, Some(2)), (4, Some(1)), (5, None)]
        );
        let per_cpu = report(Kind::Soft, sample, &new, Some(4), root)?;
        assert_eq!(per_cpu.sources[0].delta, Some(1));
        assert!(report(Kind::Soft, sample, &new, Some(1), root).is_err());
        let reset = Snapshot::parse(Kind::Soft, "CPU0 CPU1 CPU4\nNET_RX: 8 4 400\n", "")?;
        let reset = report(Kind::Soft, sample, &reset, None, root)?;
        assert_eq!(reset.sources[0].delta, None);
        assert_eq!(reset.sources[0].busiest_cpus[0].delta, Some(301));
        Ok(())
    }

    #[test]
    fn filters_reassigned_irqs_and_caps_output() -> Result<()> {
        let root = Path::new("/nonexistent");
        let old = Snapshot::parse(Kind::Hard, "CPU0 CPU1\n4: 4 4 APIC Old\n", "4")?;
        let new = Snapshot::parse(
            Kind::Hard,
            "CPU0 CPU1\n4: 8 8 APIC New\n14: 9 9 APIC 4\nERR: 0\n",
            "4",
        )?;
        let ranked = report(
            Kind::Hard,
            Some((&old, Duration::from_secs(1))),
            &new,
            None,
            root,
        )?;
        assert_eq!(ranked.matched_sources, 1);
        assert_eq!(ranked.sources[0].id, "4");
        assert_eq!(ranked.sources[0].delta, None);
        let mut many = String::from("CPU0 CPU1 CPU2 CPU4 CPU5 CPU6\n");
        for id in 0..20 {
            many.push_str(&format!("{id}: 1 2 3 4 5 {id} MSI e1000\n"));
        }
        let many = Snapshot::parse(Kind::Hard, &many, "e1000")?;
        let ranked = report(Kind::Hard, None, &many, None, root)?;
        assert_eq!(ranked.matched_sources, 20);
        assert_eq!(ranked.sources.len(), MAX_SOURCES);
        assert_eq!(ranked.sources[0].id, "19");
        assert_eq!(ranked.sources[0].busiest_cpus.len(), MAX_BUSY_CPUS);
        assert!(Snapshot::parse(Kind::Soft, "CPU0 CPU0\nNET_RX: 0 0\n", "").is_err());
        Ok(())
    }
}
