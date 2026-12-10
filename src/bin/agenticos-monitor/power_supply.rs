use super::clean;
use anyhow::{Result, bail};
use serde::Serialize;
use std::{
    fs::{self, DirEntry},
    io::{self, Write},
    os::unix::fs::DirEntryExt,
    path::{Component, Path},
};

const UI_DEVICES: usize = 256;

#[derive(Serialize)]
struct PowerSupply {
    name: String,
    #[serde(rename = "type")]
    kind: String,
    scope: Option<String>,
    status: Option<String>,
    capacity_percent: Option<u8>,
    online: Option<bool>,
    present: Option<bool>,
}

fn devices(root: &Path) -> io::Result<Vec<DirEntry>> {
    let entries = match fs::read_dir(root) {
        Ok(entries) => entries,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(error) => return Err(error),
    };
    let mut entries = entries.collect::<io::Result<Vec<_>>>()?;
    entries.sort_by_key(DirEntry::file_name);
    Ok(entries)
}

fn attribute(path: &Path, name: &str) -> Option<String> {
    let value = fs::read_to_string(path.join(name)).ok()?;
    let value = value.trim();
    (!value.is_empty()).then(|| clean(value).into_owned())
}

fn supply(path: &Path) -> Option<PowerSupply> {
    let read = |name| attribute(path, name);
    let flag = |name| match read(name).as_deref() {
        Some("1") => Some(true),
        Some("0") => Some(false),
        _ => None,
    };
    Some(PowerSupply {
        kind: read("type")?,
        name: clean(&path.file_name()?.to_string_lossy()).into_owned(),
        capacity_percent: read("capacity")
            .and_then(|value| value.parse().ok())
            .filter(|&percent| percent <= 100),
        online: flag("online"),
        present: flag("present"),
        scope: read("scope"),
        status: read("status"),
    })
}

fn power_supplies(root: &Path) -> Result<Vec<PowerSupply>> {
    let mut supplies: Vec<_> = devices(root)?
        .iter()
        .filter_map(|entry| supply(&entry.path()))
        .collect();
    supplies.sort_by(|a, b| a.name.cmp(&b.name));
    Ok(supplies)
}

#[derive(Serialize)]
struct FullCapacity {
    full: u64,
    design: u64,
    unit: &'static str,
}

#[derive(Clone, Copy, Serialize)]
#[serde(rename_all = "snake_case")]
enum TimeSource {
    DriverAverage,
    DriverInstant,
    EnergyRate,
    ChargeRate,
}

#[derive(Clone, Copy, Serialize)]
struct BatteryTime {
    seconds: u64,
    source: TimeSource,
}

impl BatteryTime {
    fn display(self) -> String {
        let seconds = self.seconds;
        format!(
            "{}:{:02}:{:02}",
            seconds / 3600,
            seconds / 60 % 60,
            seconds % 60
        )
    }
}

fn time_estimate(path: &Path, charging: bool) -> Option<BatteryTime> {
    let read = |name| attribute(path, name);
    let unsigned = |name| read(name)?.parse::<u64>().ok();
    let (avg, now) = if charging {
        ("time_to_full_avg", "time_to_full_now")
    } else {
        ("time_to_empty_avg", "time_to_empty_now")
    };
    for (name, source) in [
        (avg, TimeSource::DriverAverage),
        (now, TimeSource::DriverInstant),
    ] {
        if let Some(seconds) = unsigned(name).filter(|&value| value > 0) {
            return Some(BatteryTime { seconds, source });
        }
    }
    let estimate = |now, full, empty, rate, source| {
        let current = unsigned(now)?;
        // 由充電狀態決定估算方向。ACPI 可在放電時回報速率的絕對值。
        let rate = read(rate)?.parse::<i64>().ok()?.unsigned_abs();
        if rate == 0 {
            return None;
        }
        let remaining = if charging {
            unsigned(full)?.checked_sub(current)?
        } else {
            current.checked_sub(unsigned(empty).unwrap_or(0))?
        };
        if remaining == 0 {
            return None;
        }
        let seconds =
            u64::try_from((u128::from(remaining) * 3600).div_ceil(u128::from(rate))).ok()?;
        Some(BatteryTime { seconds, source })
    };
    estimate(
        "energy_now",
        "energy_full",
        "energy_empty",
        "power_now",
        TimeSource::EnergyRate,
    )
    .or_else(|| {
        estimate(
            "charge_now",
            "charge_full",
            "charge_empty",
            "current_now",
            TimeSource::ChargeRate,
        )
    })
}

fn battery_source(path: &Path) -> Option<PowerSupply> {
    let source = supply(path)?;
    (source.kind == "Battery"
        && source.scope.as_deref() != Some("Device")
        && source.present != Some(false))
    .then_some(source)
}

fn battery_times(path: &Path, status: Option<&str>) -> (Option<BatteryTime>, Option<BatteryTime>) {
    match status {
        Some("Discharging") => (time_estimate(path, false), None),
        Some("Charging") => (None, time_estimate(path, true)),
        _ => (None, None),
    }
}

fn ui_estimate(root: &Path, name: &str, out: &mut impl Write) -> Result<()> {
    let path = Path::new(name);
    if !matches!(path.components().next(), Some(Component::Normal(part)) if part == path.as_os_str())
    {
        bail!("電池裝置名稱不正確");
    }
    let path = root.join(path);
    if let Some(source) = battery_source(&path) {
        let (empty, full) = battery_times(&path, source.status.as_deref());
        if let Some(time) = empty {
            writeln!(out, "D\t{}", time.display())?;
        } else if let Some(time) = full {
            writeln!(out, "C\t{}", time.display())?;
        }
    }
    Ok(())
}

#[derive(Serialize)]
struct Battery {
    name: String,
    model: Option<String>,
    status: Option<String>,
    charge_percent: Option<u8>,
    kernel_health: Option<String>,
    cycle_count: Option<u32>,
    temperature_celsius: Option<f64>,
    full_capacity: Option<FullCapacity>,
    maximum_capacity_percent: Option<f64>,
    time_to_empty: Option<BatteryTime>,
    time_to_full: Option<BatteryTime>,
}

fn read_battery(entry: &DirEntry) -> Option<Battery> {
    let path = entry.path();
    let source = battery_source(&path)?;
    let read = |name| attribute(&path, name);
    let positive = |name| read(name)?.parse::<u64>().ok().filter(|&value| value > 0);
    let pair = |full, design, unit| {
        Some(FullCapacity {
            full: positive(full)?,
            design: positive(design)?,
            unit,
        })
    };
    // 容量比例只能由同單位的完整讀值計算。充電百分比不參與估算。
    let full_capacity = pair("energy_full", "energy_full_design", "uWh")
        .or_else(|| pair("charge_full", "charge_full_design", "uAh"));
    let maximum_capacity_percent = full_capacity
        .as_ref()
        .map(|capacity| (capacity.full as f64 * 1_000.0 / capacity.design as f64).round() / 10.0);
    let (time_to_empty, time_to_full) = battery_times(&path, source.status.as_deref());
    Some(Battery {
        name: source.name,
        model: read("model_name"),
        status: source.status,
        charge_percent: source.capacity_percent,
        kernel_health: read("health"),
        cycle_count: read("cycle_count").and_then(|value| value.parse().ok()),
        temperature_celsius: read("temp")
            .and_then(|value| value.parse::<i32>().ok())
            .filter(|&value| value >= -2731)
            .map(|value| f64::from(value) / 10.0),
        full_capacity,
        maximum_capacity_percent,
        time_to_empty,
        time_to_full,
    })
}

fn battery_field(out: &mut impl Write, key: &str, value: Option<&str>) -> io::Result<()> {
    writeln!(out, "M\t{key}\t\t{}\t", value.unwrap_or(""))
}

fn percent<T: std::fmt::Display>(value: Option<T>) -> Option<String> {
    value.map(|value| format!("{value}%"))
}

fn ui_battery(out: &mut impl Write, battery: &Battery, id: u64) -> io::Result<()> {
    let status = match battery.kernel_health.as_deref() {
        Some("Good") => "ok",
        Some("Dead" | "Overheat" | "Over voltage" | "Hot") => "critical",
        Some(
            "Cold"
            | "Over current"
            | "Unspecified failure"
            | "Watchdog timer expire"
            | "Safety timer expire"
            | "Calibration required",
        ) => "warning",
        _ => "unknown",
    };
    let charge = percent(battery.charge_percent);
    writeln!(
        out,
        "M\titem\t{}\t{}\t{id}\t{status}",
        battery.name,
        charge.as_deref().unwrap_or("")
    )?;
    if let Some(model) = &battery.model {
        battery_field(out, "battery_model", Some(model))?;
    }
    battery_field(out, "battery_level", charge.as_deref())?;
    battery_field(out, "battery_status", battery.status.as_deref())?;
    for (key, time) in [
        ("battery_time_to_empty", battery.time_to_empty),
        ("battery_time_to_full", battery.time_to_full),
    ] {
        if let Some(time) = time {
            battery_field(out, key, Some(&time.display()))?;
        }
    }
    let maximum = battery
        .maximum_capacity_percent
        .map(|value| format!("{value:.1}%"));
    battery_field(out, "battery_maximum", maximum.as_deref())?;
    battery_field(out, "battery_condition", battery.kernel_health.as_deref())?;
    let cycles = battery.cycle_count.map(|value| value.to_string());
    battery_field(out, "battery_cycles", cycles.as_deref())?;
    let temperature = battery
        .temperature_celsius
        .map(|value| format!("{value:.1} °C"));
    battery_field(out, "temperature", temperature.as_deref())?;
    if let Some(capacity) = &battery.full_capacity {
        let (scale, unit) = if capacity.unit == "uWh" {
            (1_000_000.0, "Wh")
        } else {
            (1_000.0, "mAh")
        };
        let full = format!("{:.2} {unit}", capacity.full as f64 / scale);
        let design = format!("{:.2} {unit}", capacity.design as f64 / scale);
        battery_field(out, "battery_full", Some(&full))?;
        battery_field(out, "battery_design", Some(&design))?;
    }
    Ok(())
}

fn ui_events(root: &Path, out: &mut impl Write) -> Result<()> {
    writeln!(out, "BEGIN")?;
    out.flush()?;
    let mut count = 0;
    for device in devices(root)? {
        let Some(battery) = read_battery(&device) else {
            continue;
        };
        if count == UI_DEVICES {
            writeln!(out, "LIMIT")?;
            break;
        }
        ui_battery(out, &battery, device.ino())?;
        out.flush()?;
        count += 1;
    }
    writeln!(out, "END")?;
    out.flush()?;
    Ok(())
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let root = Path::new("/sys/class/power_supply");
    match args {
        [mode, name] if mode == "--estimate-ui" => {
            ui_estimate(root, name, &mut io::stdout().lock())
        }
        [health, events] if health == "--health" && events == "--ui-events" => {
            ui_events(root, &mut io::BufWriter::new(io::stdout().lock()))
        }
        [health, json] if health == "--health" && json == "--json" => {
            let rows: Vec<_> = devices(root)?.iter().filter_map(read_battery).collect();
            println!("{}", serde_json::to_string(&rows)?);
            Ok(())
        }
        [health] if health == "--health" => {
            println!(
                "NAME\tCHARGE\tMAXIMUM CAPACITY\tCYCLES\tTEMPERATURE\tKERNEL HEALTH\tRUNTIME LEFT\tTIME TO FULL"
            );
            for r in devices(root)?.iter().filter_map(read_battery) {
                println!(
                    "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                    r.name,
                    percent(r.charge_percent).unwrap_or_else(|| "-".into()),
                    r.maximum_capacity_percent
                        .map_or_else(|| "-".into(), |value| format!("{value:.1}%")),
                    r.cycle_count
                        .map_or_else(|| "-".into(), |value| value.to_string()),
                    r.temperature_celsius
                        .map_or_else(|| "-".into(), |value| format!("{value:.1} °C")),
                    r.kernel_health.as_deref().unwrap_or("-"),
                    r.time_to_empty
                        .map_or_else(|| "-".into(), BatteryTime::display),
                    r.time_to_full
                        .map_or_else(|| "-".into(), BatteryTime::display)
                );
            }
            Ok(())
        }
        [json] if json == "--json" => {
            println!("{}", serde_json::to_string(&power_supplies(root)?)?);
            Ok(())
        }
        [] => {
            println!("NAME\tTYPE\tSCOPE\tCAPACITY\tSTATUS\tONLINE\tPRESENT");
            let flag = |value| match value {
                Some(true) => "yes",
                Some(false) => "no",
                None => "-",
            };
            for r in power_supplies(root)? {
                println!(
                    "{}\t{}\t{}\t{}\t{}\t{}\t{}",
                    r.name,
                    r.kind,
                    r.scope.as_deref().unwrap_or("-"),
                    percent(r.capacity_percent).unwrap_or_else(|| "-".into()),
                    r.status.as_deref().unwrap_or("-"),
                    flag(r.online),
                    flag(r.present)
                );
            }
            Ok(())
        }
        _ => bail!("用法：agenticos-monitor power [--health] [--json]"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn write_supply(root: &Path, name: &str, fields: &[(&str, &str)]) -> io::Result<()> {
        let path = root.join(name);
        fs::create_dir(&path)?;
        for (key, value) in fields {
            fs::write(path.join(key), value)?;
        }
        Ok(())
    }

    #[test]
    fn power_supply_attributes_are_optional() -> Result<()> {
        let dir = tempfile::tempdir()?;
        assert!(power_supplies(&dir.path().join("missing"))?.is_empty());
        write_supply(dir.path(), "USB", &[("type", "USB\n"), ("online", "0\n")])?;
        write_supply(
            dir.path(),
            "BAT",
            &[("type", "Battery\n"), ("capacity", "0\n")],
        )?;
        let rows = power_supplies(dir.path())?;
        assert_eq!(rows.len(), 2);
        assert_eq!(rows[0].capacity_percent, Some(0));
        assert_eq!(rows[0].online, None);
        assert_eq!(rows[1].online, Some(false));
        fs::write(dir.path().join("BAT/capacity"), "101")?;
        assert_eq!(power_supplies(dir.path())?[0].capacity_percent, None);
        Ok(())
    }

    #[test]
    fn battery_health_separates_charge_and_maximum_capacity() -> Result<()> {
        let sys = tempfile::tempdir()?;
        write_supply(
            sys.path(),
            "BAT0",
            &[
                ("type", "Battery"),
                ("capacity", "42"),
                ("present", "1"),
                ("health", "Good"),
                ("energy_full", "43200000"),
                ("energy_full_design", "48000000"),
                ("charge_full", "500"),
                ("charge_full_design", "800"),
                ("cycle_count", "0"),
                ("temp", "-14"),
            ],
        )?;
        write_supply(
            sys.path(),
            "BAT1",
            &[
                ("type", "Battery"),
                ("energy_full_design", "50000000"),
                ("energy_full", "0"),
                ("charge_full", "5200000"),
                ("charge_full_design", "5000000"),
                ("cycle_count", "-1"),
            ],
        )?;
        write_supply(
            sys.path(),
            "BAT2",
            &[
                ("type", "Battery"),
                ("energy_full", "45000000"),
                ("charge_full_design", "5000000"),
                ("health", "Cold"),
                ("temp", "-3000"),
            ],
        )?;
        write_supply(
            sys.path(),
            "MOUSE",
            &[("type", "Battery"), ("scope", "Device")],
        )?;
        write_supply(
            sys.path(),
            "EMPTY",
            &[("type", "Battery"), ("present", "0")],
        )?;
        let reports: Vec<_> = devices(sys.path())?
            .iter()
            .filter_map(read_battery)
            .collect();
        assert_eq!(reports.len(), 3);
        assert_eq!(reports[0].charge_percent, Some(42));
        assert_eq!(reports[0].maximum_capacity_percent, Some(90.0));
        assert_eq!(reports[0].cycle_count, Some(0));
        assert_eq!(reports[0].temperature_celsius, Some(-1.4));
        assert_eq!(reports[0].full_capacity.as_ref().unwrap().unit, "uWh");
        assert_eq!(reports[1].maximum_capacity_percent, Some(104.0));
        assert_eq!(reports[1].full_capacity.as_ref().unwrap().unit, "uAh");
        assert_eq!(reports[1].cycle_count, None);
        assert!(reports[2].full_capacity.is_none());
        assert!(reports[2].temperature_celsius.is_none());
        let mut out = Vec::new();
        ui_events(sys.path(), &mut out)?;
        let output = String::from_utf8(out)?;
        assert!(output.starts_with("BEGIN\nM\titem\tBAT0\t42%\t"));
        assert!(output.contains("M\tbattery_maximum\t\t90.0%\t\n"));
        assert!(output.contains("M\tbattery_full\t\t5200.00 mAh\t\n"));
        assert!(output.contains("M\tbattery_condition\t\tCold\t\n") && output.ends_with("END\n"));
        assert!(!output.contains("MOUSE") && !output.contains("EMPTY"));
        Ok(())
    }

    #[test]
    fn battery_time_uses_matching_state_and_units() -> Result<()> {
        let sys = tempfile::tempdir()?;
        let estimates: &[(&str, &str, &[(&str, &str)], Option<(u64, &str)>)] = &[
            (
                "BAT0",
                "Discharging",
                &[
                    ("time_to_empty_avg", "5400"),
                    ("time_to_empty_now", "5000"),
                    ("time_to_full_now", "90"),
                ],
                Some((5400, "driver_average")),
            ),
            (
                "BAT1",
                "Charging",
                &[("time_to_full_avg", "-1"), ("time_to_full_now", "900")],
                Some((900, "driver_instant")),
            ),
            (
                "BAT2",
                "Discharging",
                &[
                    ("energy_now", "25000000"),
                    ("energy_empty", "1000000"),
                    ("power_now", "12000000"),
                ],
                Some((7200, "energy_rate")),
            ),
            (
                "BAT3",
                "Discharging",
                &[
                    ("energy_now", "24000000"),
                    ("power_now", "0"),
                    ("charge_now", "2500000"),
                    ("charge_empty", "100000"),
                    ("current_now", "-800000"),
                ],
                Some((10800, "charge_rate")),
            ),
            (
                "BAT4",
                "Charging",
                &[
                    ("charge_now", "2000000"),
                    ("charge_full", "3500000"),
                    ("current_now", "1000000"),
                ],
                Some((5400, "charge_rate")),
            ),
            (
                "BAT5",
                "Charging",
                &[
                    ("energy_now", "45000000"),
                    ("energy_full", "42000000"),
                    ("power_now", "2000000"),
                ],
                None,
            ),
            (
                "BAT6",
                "Full",
                &[("time_to_full_now", "5100"), ("time_to_empty_avg", "8000")],
                None,
            ),
            (
                "BAT7",
                "Discharging",
                &[("charge_now", "2500000"), ("power_now", "2000000")],
                None,
            ),
        ];
        for (name, status, fields, _) in estimates {
            let mut supply = vec![("type", "Battery"), ("status", *status)];
            supply.extend_from_slice(fields);
            write_supply(sys.path(), name, &supply)?;
        }
        let batteries: Vec<_> = devices(sys.path())?
            .iter()
            .filter_map(read_battery)
            .collect();
        assert_eq!(batteries.len(), estimates.len());
        for (battery, (name, state, _, expectation)) in batteries.iter().zip(estimates) {
            let record = serde_json::to_value(battery)?;
            assert_eq!(record["name"], *name);
            for (mode, key) in [
                ("Charging", "time_to_full"),
                ("Discharging", "time_to_empty"),
            ] {
                if let Some((seconds, source)) = expectation.filter(|_| mode == *state) {
                    assert_eq!(
                        record[key],
                        serde_json::json!({"seconds": seconds, "source": source})
                    );
                } else {
                    assert!(record[key].is_null(), "{name} {key}");
                }
            }
        }
        let mut events = Vec::new();
        ui_events(sys.path(), &mut events)?;
        let text = String::from_utf8(events)?;
        assert!(text.contains("M\tbattery_time_to_empty\t\t1:30:00\t\n"));
        assert!(text.contains("M\tbattery_time_to_full\t\t0:15:00\t\n"));
        assert_eq!(text.matches("M\tbattery_time_to_").count(), 5);

        for (name, expected) in [
            ("BAT0", "D\t1:30:00\n"),
            ("BAT1", "C\t0:15:00\n"),
            ("BAT6", ""),
            ("absent", ""),
        ] {
            let mut out = Vec::new();
            ui_estimate(sys.path(), name, &mut out)?;
            assert_eq!(out, expected.as_bytes());
        }
        for invalid in ["", "..", "../BAT0", "BAT0/", "/BAT0"] {
            assert!(ui_estimate(sys.path(), invalid, &mut Vec::new()).is_err());
        }
        Ok(())
    }
}
