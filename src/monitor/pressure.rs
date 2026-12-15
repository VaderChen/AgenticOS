//! 全機資源停等與排程負載。舊版文字輸出與結構化查詢使用同一份取樣。
use super::Metric;
use anyhow::{Result, ensure};
use serde::Serialize;
use std::{
    fmt::Write as _,
    fs::File,
    io::{BufRead, BufReader, Read},
    path::Path,
};

const RESOURCES: [&str; 3] = ["cpu", "memory", "io"];

#[derive(Serialize)]
pub struct Pressure {
    pub some: Option<Stall>,
    pub full: Option<Stall>,
}

#[derive(Default, Serialize)]
pub struct Stall {
    pub avg10: Option<f64>,
    pub avg60: Option<f64>,
    pub avg300: Option<f64>,
    pub total_microseconds: Option<u64>,
}

fn stall(raw: &str, name: &str) -> Option<Stall> {
    let fields = raw.lines().find_map(|line| {
        let mut fields = line.split_ascii_whitespace();
        (fields.next()? == name).then_some(fields)
    })?;
    let mut output = Stall::default();
    for (key, value) in fields.filter_map(|field| field.split_once('=')) {
        let percent = || {
            value
                .parse::<f64>()
                .ok()
                .filter(|n| (0.0..=100.0).contains(n))
        };
        match key {
            "avg10" => output.avg10 = percent(),
            "avg60" => output.avg60 = percent(),
            "avg300" => output.avg300 = percent(),
            "total" => output.total_microseconds = value.parse().ok(),
            _ => {}
        }
    }
    (output.avg10.is_some()
        || output.avg60.is_some()
        || output.avg300.is_some()
        || output.total_microseconds.is_some())
    .then_some(output)
}

pub(super) fn parse(raw: &str, full_defined: bool) -> Option<Pressure> {
    let some = stall(raw, "some");
    let full = full_defined.then(|| stall(raw, "full")).flatten();
    (some.is_some() || full.is_some()).then_some(Pressure { some, full })
}

#[derive(Clone, Copy, Serialize)]
struct Tasks {
    runnable: u64,
    total: u64,
}

#[derive(Serialize)]
pub struct Report {
    pub agent_dispatch: super::dispatch::Budget,
    cpu: Option<Pressure>,
    memory: Option<Pressure>,
    io: Option<Pressure>,
    load_average_1_5_15_minutes: Option<[f64; 3]>,
    load_average_tasks: Option<Tasks>,
    procs_running: Option<u64>,
    procs_blocked: Option<u64>,
}

struct Snapshot {
    apple_memory: Option<String>,
    psi: [Option<String>; 3],
    load: Option<[String; 3]>,
    tasks: Option<Tasks>,
    running: Option<u64>,
    blocked: Option<u64>,
}

pub(super) fn small_file(path: &Path) -> Option<String> {
    const LIMIT: usize = 1024;
    let mut contents = String::new();
    File::open(path)
        .ok()?
        .take((LIMIT + 1) as u64)
        .read_to_string(&mut contents)
        .ok()?;
    (contents.len() <= LIMIT).then_some(contents)
}

fn stat_counts(path: &Path) -> (Option<u64>, Option<u64>) {
    let Ok(file) = File::open(path) else {
        return (None, None);
    };
    let mut input = BufReader::new(file);
    let mut line = Vec::with_capacity(96);
    let (mut running, mut blocked) = (None, None);
    // 略過大型主機可能包含數千個 IRQ 的長行，避免配置整行的記憶體。
    loop {
        line.clear();
        match (&mut input).take(96).read_until(b'\n', &mut line) {
            Ok(0) | Err(_) => break,
            Ok(96) if line.last() != Some(&b'\n') => {
                if input.skip_until(b'\n').is_err() {
                    break;
                }
                continue;
            }
            _ => {}
        }
        let Ok(text) = std::str::from_utf8(&line) else {
            continue;
        };
        let mut fields = text.split_ascii_whitespace();
        let value = match fields.next() {
            Some("procs_running") => &mut running,
            Some("procs_blocked") => &mut blocked,
            _ => continue,
        };
        *value = fields.next().and_then(|n| n.parse().ok());
        if running.is_some() && blocked.is_some() {
            break;
        }
    }
    (running, blocked)
}

impl Snapshot {
    fn read(root: &Path) -> Result<Self> {
        let psi = RESOURCES.map(|name| {
            small_file(&root.join("pressure").join(name))
                .filter(|raw| raw.lines().any(|line| !line.is_empty()))
        });
        let loadavg = small_file(&root.join("loadavg")).unwrap_or_default();
        let mut fields = loadavg.split_ascii_whitespace();
        let load = match (fields.next(), fields.next(), fields.next()) {
            (Some(one), Some(five), Some(fifteen))
                if [one, five, fifteen]
                    .iter()
                    .all(|s| s.parse::<f64>().is_ok_and(|v| v.is_finite() && v >= 0.0)) =>
            {
                Some([one, five, fifteen].map(str::to_owned))
            }
            _ => None,
        };
        let tasks = fields.next().and_then(|field| {
            let (runnable, total) = field.split_once('/')?;
            Some(Tasks {
                runnable: runnable.parse().ok()?,
                total: total.parse().ok()?,
            })
        });
        let (running, blocked) = stat_counts(&root.join("stat"));
        let apple_memory = if psi.iter().all(Option::is_none) && load.is_none()
            && tasks.is_none() && running.is_none() && blocked.is_none()
        {
            let memory = std::fs::read_to_string(root.join("meminfo")).ok()
                .filter(|raw| super::dispatch::apple_memory(raw));
            ensure!(memory.is_some(), "目前無法讀取 PSI 或核心排程負載資料");
            memory
        } else {
            None
        };
        Ok(Self {
            apple_memory,
            psi,
            load,
            tasks,
            running,
            blocked,
        })
    }

    fn text(&self) -> Result<String> {
        let mut text = String::new();
        for (name, data) in RESOURCES.into_iter().zip(&self.psi) {
            if let Some(data) = data {
                for line in data.lines().filter(|s| !s.is_empty()) {
                    writeln!(text, "{name} {line}")?;
                }
            }
        }
        if let Some([one, five, fifteen]) = &self.load {
            writeln!(text, "loadavg 1m={one} 5m={five} 15m={fifteen}")?;
        }
        if let Some(Tasks { runnable, total }) = self.tasks {
            writeln!(text, "loadavg_tasks runnable={runnable} total={total}")?;
        }
        for (key, count) in [
            ("procs_running", self.running),
            ("procs_blocked", self.blocked),
        ] {
            if let Some(count) = count {
                writeln!(text, "{key} {count}")?;
            }
        }
        if let Some(level) = self.apple_memory.as_deref().and_then(super::dispatch::host_pressure) {
            writeln!(text, "host_memory_pressure {level}")?;
        }
        if let Some(memory) = self.apple_memory.as_deref() {
            let (thermal, saving) = super::dispatch::host_energy(memory);
            if let Some(state) = thermal {
                writeln!(text, "host_thermal_state {state}")?;
            }
            if let Some(low) = saving {
                writeln!(text, "host_low_power {low}")?;
            }
        }
        if self.psi.iter().all(Option::is_none) {
            text.push_str("PSI unavailable\n");
        }
        Ok(text)
    }

    fn report(&self, root: &Path) -> Report {
        let read = |index: usize| {
            self.psi[index]
                .as_deref()
                .and_then(|raw| parse(raw, index != 0))
        };
        let load = self.load.as_ref().and_then(|[one, five, fifteen]| {
            Some([one.parse().ok()?, five.parse().ok()?, fifteen.parse().ok()?])
        });
        let [cpu, memory, io] = [0, 1, 2].map(read);
        let wait = [cpu.as_ref(), memory.as_ref(), io.as_ref()];
        Report {
            agent_dispatch: match self.apple_memory.as_deref() {
                Some(memory) => super::dispatch::apple_budget(memory),
                None => super::dispatch::from_readings(wait, root),
            },
            cpu, memory, io,
            load_average_1_5_15_minutes: load,
            load_average_tasks: self.tasks,
            procs_running: self.running,
            procs_blocked: self.blocked,
        }
    }
}

impl Report {
    pub fn metrics(&self) -> Vec<Metric> {
        let readings = [
            ("pressure_cpu", "CPU", self.cpu.as_ref()),
            ("pressure_memory", "RAM", self.memory.as_ref()),
            ("pressure_io", "I/O", self.io.as_ref()),
        ];
        let reading = |r: Option<f64>| r.map_or_else(|| "—".into(), |n| format!("{n:.2}"));
        let mut rows = Vec::with_capacity(20);
        for (key, label, pressure) in readings {
            let avg10 = pressure.and_then(|p| p.some.as_ref()).and_then(|s| s.avg10);
            rows.push(Metric::text(
                key,
                label,
                &reading(avg10),
                if avg10.is_some() { "%" } else { "" },
            ));
        }
        rows.push(self.agent_dispatch.metric());
        rows.extend(self.agent_dispatch.resource_metrics());
        if let Some(pct) = self.agent_dispatch.discharging_pct() {
            rows.push(Metric::text("agent_battery", "放電中剩餘電量", &pct.to_string(), "%"));
        }
        for (index, (key, label, pressure)) in readings.into_iter().enumerate() {
            let scopes = [
                ("some", pressure.and_then(|p| p.some.as_ref())),
                ("full", pressure.and_then(|p| p.full.as_ref())),
            ];
            for (scope, data) in scopes.into_iter().take(if index == 0 { 1 } else { 2 }) {
                let values =
                    data.map_or([None; 3], |stall| [stall.avg10, stall.avg60, stall.avg300]);
                rows.push(Metric::text(
                    &format!("{key}_{scope}"),
                    label,
                    &values.map(reading).join(" / "),
                    "",
                ));
            }
        }
        let load = self
            .load_average_1_5_15_minutes
            .map_or([None; 3], |values| values.map(Some));
        rows.push(Metric::text(
            "pressure_load",
            "平均負載",
            &load.map(reading).join(" / "),
            "",
        ));
        for (key, label, count) in [
            ("pressure_running", "可執行工作", self.procs_running),
            ("pressure_blocked", "等待 I/O 的工作", self.procs_blocked),
        ] {
            let value = count.map_or_else(|| "—".into(), |n| n.to_string());
            rows.push(Metric::text(key, label, &value, ""));
        }
        rows
    }
}

pub(super) fn text_at(root: &Path) -> Result<String> {
    Snapshot::read(root)?.text()
}

pub fn read() -> Result<Report> {
    let root = Path::new("/proc");
    Ok(Snapshot::read(root)?.report(root))
}

pub fn read_with_text() -> Result<(Report, String)> {
    let root = Path::new("/proc");
    let snapshot = Snapshot::read(root)?;
    let report = snapshot.report(root);
    let mut text = snapshot.text()?;
    if snapshot.apple_memory.is_none() && let Some(state) = report.agent_dispatch.thermal_state() {
        writeln!(text, "host_thermal_state {state}")?;
    }
    if snapshot.apple_memory.is_none() && let Some(low) = report.agent_dispatch.low_power() {
        writeln!(text, "host_low_power {low}")?;
    }
    if let Some(pct) = report.agent_dispatch.discharging_pct() {
        writeln!(text, "discharging_pct {pct}")?;
    }
    if let Some((input, output)) = report.agent_dispatch.paging_rates() {
        writeln!(text, "swap_in_kib_s {input}\nswap_out_kib_s {output}")?;
    }
    if let Some(event) = report.agent_dispatch.memory_event() {
        writeln!(text, "cgroup_memory_event {event}")?;
    }
    Ok((report, text))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn apple_memory_without_psi_preserves_the_original_sample() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        let path = root.join("meminfo");
        let old = "MemTotal: 1000000 kB\nMemAvailable: 700000 kB\nAgenticOSEstimated: 1 kB\n";
        fs::write(&path, format!("{old}AgenticOSMemoryPressure: critical\n"))?;
        let snapshot = Snapshot::read(root)?;
        fs::write(&path, old)?;
        let report = snapshot.report(root);
        assert!(snapshot.text()?.contains("host_memory_pressure critical"));
        assert_eq!(report.agent_dispatch.reason, "memory");
        assert_eq!(report.agent_dispatch.workers, 1);
        let data = serde_json::to_value(report)?;
        assert_eq!(data["agent_dispatch"]["load"]["host_memory_pressure"], "critical");
        assert!(data["memory"].is_null());
        assert_eq!(Snapshot::read(root)?.report(root).agent_dispatch.reason, "capacity");
        Ok(())
    }

    #[test]
    fn dispatch_full_stalls_use_current_snapshot_and_recover() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        fs::create_dir(root.join("pressure"))?;
        let file = root.join("pressure/memory");
        fs::write(&file, "some avg10=3.20\nfull avg10=2.50\n")?;
        let snapshot = Snapshot::read(root)?;
        fs::write(&file, "some avg10=0\nfull avg10=0\n")?;
        let report = snapshot.report(root);
        assert_eq!((report.agent_dispatch.workers, report.agent_dispatch.reason), (1, "memory"));
        let data = serde_json::to_value(report)?;
        assert_eq!(data["agent_dispatch"]["load"]["full_wait_pct"]["memory"], 2.5);
        assert!(data["agent_dispatch"]["load"]["full_wait_pct"]["io"].is_null());
        assert_ne!(Snapshot::read(root)?.report(root).agent_dispatch.reason, "memory");
        Ok(())
    }

    #[test]
    fn system_pressure_separates_unavailable_values_and_undefined_cpu_full() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let proc = dir.path();
        fs::create_dir(proc.join("pressure"))?;
        fs::write(
            proc.join("pressure/cpu"),
            "some avg10=0.20 avg60=3.50 avg300=NaN total=4294967297\nfull avg10=0.00 total=0\n",
        )?;
        fs::write(proc.join("pressure/memory"), "full avg10=0.00 avg60=0.50\n")?;
        fs::write(proc.join("stat"), "procs_running 3\nprocs_blocked 0\n")?;
        fs::write(proc.join("loadavg"), "0.45 0.29 0.03 2/68 5\n")?;
        let snapshot = Snapshot::read(proc)?;
        assert!(snapshot.text()?.contains("cpu full avg10=0.00"));
        fs::write(proc.join("meminfo"), "MemTotal: 1000 kB\nMemAvailable: 34 kB\n")?;
        // 報表不得再次讀取已變化的 PSI。
        fs::write(proc.join("pressure/cpu"), "some avg10=88.00\n")?;
        let report = snapshot.report(proc);
        let json = serde_json::to_value(&report)?;
        assert_eq!(json["cpu"]["some"]["total_microseconds"], 4_294_967_297_u64);
        assert!(json["cpu"]["some"]["avg300"].is_null());
        assert!(json["cpu"]["full"].is_null());
        assert!(json["io"].is_null());
        assert_eq!(json["procs_blocked"], 0);
        assert_eq!(json["load_average_tasks"]["total"], 68);
        let rows = report.metrics();
        assert_eq!(
            (&rows[0].key[..], &rows[0].value[..]),
            ("pressure_cpu", "0.20")
        );
        assert_eq!(rows[1].value, "—");
        assert_eq!(json["agent_dispatch"]["load"]["cpu_wait_pct"], 0.2);
        assert_eq!(json["agent_dispatch"]["load"]["available_pct"], 3.4);
        assert_eq!(rows[3].key, "agent_dispatch");
        assert_eq!(rows[3].unit, "memory");
        assert_eq!(rows[3].value, format!("1 / {}", report.agent_dispatch.capacity));
        assert_eq!(rows[16].value, "0.00 / 0.50 / —");
        assert_eq!(rows[19].value, "0.45 / 0.29 / 0.03");
        Ok(())
    }
}
