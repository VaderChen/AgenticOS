use super::clean;
use anyhow::{Result, bail};
use serde::Serialize;
use std::{
    fs::{self, DirEntry},
    io::{self, Write},
    os::unix::fs::DirEntryExt,
    path::Path,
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

fn supply(entry: &DirEntry, path: &Path) -> Option<PowerSupply> {
    let read = |name| attribute(path, name);
    let flag = |name| match read(name).as_deref() {
        Some("1") => Some(true),
        Some("0") => Some(false),
        _ => None,
    };
    Some(PowerSupply {
        kind: read("type")?,
        name: clean(&entry.file_name().to_string_lossy()).into_owned(),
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
        .filter_map(|entry| supply(entry, &entry.path()))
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
}

fn read_battery(entry: &DirEntry) -> Option<Battery> {
    let path = entry.path();
    let source = supply(entry, &path)?;
    if source.kind != "Battery"
        || source.scope.as_deref() == Some("Device")
        || source.present == Some(false)
    {
        return None;
    }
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
        [health, events] if health == "--health" && events == "--ui-events" => {
            ui_events(root, &mut io::BufWriter::new(io::stdout().lock()))
        }
        [health, json] if health == "--health" && json == "--json" => {
            let rows: Vec<_> = devices(root)?.iter().filter_map(read_battery).collect();
            println!("{}", serde_json::to_string(&rows)?);
            Ok(())
        }
        [health] if health == "--health" => {
            println!("NAME\tCHARGE\tMAXIMUM CAPACITY\tCYCLES\tTEMPERATURE\tKERNEL HEALTH");
            for r in devices(root)?.iter().filter_map(read_battery) {
                println!(
                    "{}\t{}\t{}\t{}\t{}\t{}",
                    r.name,
                    percent(r.charge_percent).unwrap_or_else(|| "-".into()),
                    r.maximum_capacity_percent
                        .map_or_else(|| "-".into(), |value| format!("{value:.1}%")),
                    r.cycle_count
                        .map_or_else(|| "-".into(), |value| value.to_string()),
                    r.temperature_celsius
                        .map_or_else(|| "-".into(), |value| format!("{value:.1} °C")),
                    r.kernel_health.as_deref().unwrap_or("-")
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
}
