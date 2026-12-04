//! 唯讀列出 Linux 熱區、門檻、冷卻裝置及其綁定。
use agenticos::monitor::local::legacy_thermal_units;
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{fmt, fs, io, path::Path, str::FromStr};

const PAGE_SIZE: usize = 16;
const ZONE: &str = "thermal_zone";
const COOLING: &str = "cooling_device";

#[derive(Clone, Copy, Serialize)]
#[serde(rename_all = "snake_case")]
enum Section {
    Zones,
    Trips,
    Cooling,
    Bindings,
    Hwmon,
}

impl Section {
    fn parse(text: &str) -> Result<Self> {
        Ok(match text {
            "zones" => Self::Zones,
            "trips" => Self::Trips,
            "cooling" => Self::Cooling,
            "bindings" => Self::Bindings,
            "hwmon" => Self::Hwmon,
            _ => anyhow::bail!("請指定 zones、trips、cooling、bindings 或 hwmon"),
        })
    }
}

#[derive(Clone, Copy, Serialize, Debug, PartialEq, Eq)]
#[serde(tag = "unit", content = "value", rename_all = "snake_case")]
enum Temperature {
    Millicelsius(i32),
    Raw(i32),
}

impl fmt::Display for Temperature {
    fn fmt(&self, out: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Millicelsius(value) => write!(out, "{:.3} °C", f64::from(*value) / 1000.0),
            Self::Raw(value) => write!(out, "{value} raw"),
        }
    }
}

fn field(dir: &Path, name: &str) -> Option<String> {
    let text = fs::read_to_string(dir.join(name)).ok()?;
    let text = text.trim();
    (!text.is_empty()).then(|| text.into())
}

fn number<T: FromStr>(dir: &Path, name: &str) -> Option<T> {
    field(dir, name)?.parse().ok()
}

fn temperature(dir: &Path, name: &str, legacy: bool) -> Option<Temperature> {
    let value: i32 = number(dir, name)?;
    // 低於絕對零度的值由核心保留給無效或未初始化的溫度。
    if value < -273_150 {
        return None;
    }
    Some(if legacy && value.unsigned_abs() < 1000 {
        Temperature::Raw(value)
    } else {
        Temperature::Millicelsius(value)
    })
}

fn id(name: &str, prefix: &str) -> Option<u32> {
    let digits = name.strip_prefix(prefix)?;
    if !digits.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    digits.parse().ok()
}

fn scan(path: &Path, parse: impl Fn(&str) -> Option<u32>) -> io::Result<Option<Vec<u32>>> {
    let entries = match fs::read_dir(path) {
        Ok(entries) => entries,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error),
    };
    let mut ids = Vec::new();
    for entry in entries {
        let name = entry?.file_name();
        if let Some(value) = name.to_str().and_then(&parse) {
            ids.push(value);
        }
    }
    ids.sort_unstable();
    ids.dedup();
    Ok(Some(ids))
}

#[derive(Serialize)]
#[serde(untagged)]
enum Row {
    Zone {
        zone: u32,
        #[serde(rename = "type")]
        kind: Option<String>,
        mode: Option<String>,
        policy: Option<String>,
        temperature: Option<Temperature>,
    },
    Trip {
        zone: u32,
        trip: u32,
        #[serde(rename = "type")]
        kind: Option<String>,
        temperature: Option<Temperature>,
        threshold: Option<Temperature>,
        margin_millicelsius: Option<i64>,
    },
    Cooling {
        device: u32,
        #[serde(rename = "type")]
        kind: Option<String>,
        current_state: Option<u64>,
        max_state: Option<u64>,
        total_transitions: Option<u64>,
    },
    Binding {
        zone: u32,
        binding: u32,
        device: Option<u32>,
        trip: Option<i32>,
    },
    Hwmon {
        chip: u32,
        channel: u32,
        name: Option<String>,
        label: Option<String>,
        input_raw: Option<i32>,
        max_raw: Option<i32>,
        critical_raw: Option<i32>,
        alarm: Option<bool>,
        critical_alarm: Option<bool>,
        fault: Option<bool>,
    },
}

#[derive(Serialize)]
struct Report {
    section: Section,
    available: bool,
    total: usize,
    next_cursor: Option<usize>,
    rows: Vec<Row>,
}

fn read(root: &Path, section: Section, cursor: usize, legacy: bool) -> Result<Report> {
    let prefix = match section {
        Section::Hwmon => "hwmon",
        Section::Cooling => COOLING,
        _ => ZONE,
    };
    let devices = scan(root, |name| id(name, prefix)).context("無法列出 Linux 熱管理裝置")?;
    let mut report = Report {
        section,
        available: devices.is_some(),
        total: 0,
        next_cursor: None,
        rows: Vec::new(),
    };
    let mut current = None;
    for element in devices.into_iter().flatten() {
        let dir = root.join(format!("{prefix}{element}"));
        let children = match section {
            Section::Zones | Section::Cooling => None,
            Section::Trips => Some(
                scan(&dir, |name| {
                    let trip = name
                        .strip_suffix("_temp")
                        .or_else(|| name.strip_suffix("_type"))?;
                    id(trip, "trip_point_")
                })?
                .unwrap_or_default(),
            ),
            Section::Bindings => Some(scan(&dir, |name| id(name, "cdev"))?.unwrap_or_default()),
            Section::Hwmon => Some(
                scan(&dir, |name| id(name.strip_suffix("_input")?, "temp"))?.unwrap_or_default(),
            ),
        };
        for &index in children.as_deref().unwrap_or(&[0]) {
            report.total += 1;
            if report.total <= cursor || report.rows.len() >= PAGE_SIZE {
                continue;
            }
            let row = match section {
                Section::Zones => Row::Zone {
                    zone: element,
                    kind: field(&dir, "type"),
                    mode: field(&dir, "mode"),
                    policy: field(&dir, "policy"),
                    temperature: temperature(&dir, "temp", legacy),
                },
                Section::Trips => {
                    // 同頁同一熱區的門檻共用一次溫度取樣。
                    if current.is_none_or(|(zone, _)| zone != element) {
                        current = Some((element, temperature(&dir, "temp", legacy)));
                    }
                    let observed = current.and_then(|(_, reading)| reading);
                    let threshold = temperature(&dir, &format!("trip_point_{index}_temp"), legacy);
                    let margin = match (threshold, observed) {
                        (
                            Some(Temperature::Millicelsius(t)),
                            Some(Temperature::Millicelsius(v)),
                        ) => Some(i64::from(t) - i64::from(v)),
                        _ => None,
                    };
                    Row::Trip {
                        zone: element,
                        trip: index,
                        kind: field(&dir, &format!("trip_point_{index}_type")),
                        temperature: observed,
                        threshold,
                        margin_millicelsius: margin,
                    }
                }
                Section::Cooling => Row::Cooling {
                    device: element,
                    kind: field(&dir, "type"),
                    current_state: number(&dir, "cur_state"),
                    max_state: number(&dir, "max_state"),
                    total_transitions: number(&dir, "stats/total_trans"),
                },
                Section::Bindings => Row::Binding {
                    zone: element,
                    binding: index,
                    device: fs::read_link(dir.join(format!("cdev{index}")))
                        .ok()
                        .and_then(|target| id(target.file_name()?.to_str()?, COOLING)),
                    trip: number(&dir, &format!("cdev{index}_trip_point")),
                },
                Section::Hwmon => {
                    let flag = |name| match number::<u8>(&dir, &format!("temp{index}_{name}")) {
                        Some(0) => Some(false),
                        Some(1) => Some(true),
                        _ => None,
                    };
                    // 部分晶片以電壓回報熱敏電阻。保留核心原始值及警報，不推測刻度。
                    Row::Hwmon {
                        chip: element,
                        channel: index,
                        name: field(&dir, "name"),
                        label: field(&dir, &format!("temp{index}_label")),
                        input_raw: number(&dir, &format!("temp{index}_input")),
                        max_raw: number(&dir, &format!("temp{index}_max")),
                        critical_raw: number(&dir, &format!("temp{index}_crit")),
                        alarm: flag("alarm"),
                        critical_alarm: flag("crit_alarm"),
                        fault: flag("fault"),
                    }
                }
            };
            report.rows.push(row);
        }
    }
    let end = cursor.saturating_add(report.rows.len());
    report.next_cursor = (end < report.total).then_some(end);
    Ok(report)
}

fn show(value: Option<impl fmt::Display>) -> String {
    value.map_or_else(|| "—".into(), |value| value.to_string())
}

fn label(value: &Option<String>) -> std::borrow::Cow<'_, str> {
    super::clean(value.as_deref().unwrap_or("—"))
}

pub fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|s| s == "--json");
    let fields = &args[..args.len() - usize::from(json)];
    ensure!(
        fields.len() <= 2,
        "用法：agenticos-monitor thermal-status [zones|trips|cooling|bindings|hwmon [分頁位置]] [--json]"
    );
    let section = Section::parse(fields.first().map_or("zones", String::as_str))?;
    let cursor = fields
        .get(1)
        .map(|s| s.parse::<u32>())
        .transpose()?
        .unwrap_or(0) as usize;
    let root = if matches!(section, Section::Hwmon) {
        "/sys/class/hwmon"
    } else {
        "/sys/class/thermal"
    };
    let report = read(Path::new(root), section, cursor, legacy_thermal_units())?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    if report.rows.is_empty() {
        println!("目前沒有此項可讀取的熱管理資料");
    }
    for row in report.rows {
        match row {
            Row::Zone {
                zone,
                kind,
                mode,
                policy,
                temperature,
            } => println!(
                "熱區 {zone}\t{}\t溫度 {}\t模式 {}\t策略 {}",
                label(&kind),
                show(temperature),
                label(&mode),
                label(&policy)
            ),
            Row::Trip {
                zone,
                trip,
                kind,
                temperature,
                threshold,
                margin_millicelsius,
            } => println!(
                "熱區 {zone} 門檻 {trip}\t{}\t目前 {}\t門檻 {}\t距門檻 {}",
                label(&kind),
                show(temperature),
                show(threshold),
                margin_millicelsius
                    .map_or_else(|| "—".into(), |v| format!("{:.3} °C", v as f64 / 1000.0))
            ),
            Row::Cooling {
                device,
                kind,
                current_state,
                max_state,
                total_transitions,
            } => println!(
                "冷卻裝置 {device}\t{}\t狀態 {} / {}\t切換次數 {}",
                label(&kind),
                show(current_state),
                show(max_state),
                show(total_transitions)
            ),
            Row::Binding {
                zone,
                binding,
                device,
                trip,
            } => println!(
                "熱區 {zone} 綁定 {binding}\t冷卻裝置 {}\t門檻 {}",
                show(device),
                show(trip)
            ),
            Row::Hwmon {
                chip,
                channel,
                name,
                label: sensor,
                input_raw,
                max_raw,
                critical_raw,
                alarm,
                critical_alarm,
                fault,
            } => println!(
                "hwmon{chip} temp{channel}\t{}\t{}\t讀值 {} raw\t上限 {} raw\t臨界值 {} raw\t警報 {}\t臨界警報 {}\t感測器故障 {}",
                label(&name),
                label(&sensor),
                show(input_raw),
                show(max_raw),
                show(critical_raw),
                show_flag(alarm),
                show_flag(critical_alarm),
                show_flag(fault)
            ),
        }
    }
    if let Some(next) = report.next_cursor {
        println!("下一頁位置 {next}");
    }
    Ok(())
}

fn show_flag(flag: Option<bool>) -> &'static str {
    match flag {
        Some(true) => "是",
        Some(false) => "否",
        None => "—",
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn thermal_thresholds_and_bindings_preserve_kernel_values() -> Result<()> {
        let root = tempfile::tempdir()?;
        let zone = root.path().join("thermal_zone2");
        let device = root.path().join("cooling_device4");
        fs::create_dir(&zone)?;
        fs::create_dir_all(device.join("stats"))?;
        for (name, value) in [
            ("type", "cpu-thermal"),
            ("temp", "80000"),
            ("mode", "enabled"),
            ("policy", "step_wise"),
            ("trip_point_3_temp", "75000"),
            ("trip_point_3_type", "passive"),
            ("trip_point_5_temp", "-274000"),
            ("trip_point_5_type", "critical"),
            ("trip_point_7_type", "hot"),
            ("cdev0_trip_point", "3"),
            ("cdev2_trip_point", "-1"),
        ] {
            fs::write(zone.join(name), value)?;
        }
        std::os::unix::fs::symlink("../cooling_device4", zone.join("cdev0"))?;
        std::os::unix::fs::symlink("../cooling_device4", zone.join("cdev2"))?;
        fs::write(device.join("type"), "Processor")?;
        fs::write(device.join("cur_state"), "0")?;
        fs::write(device.join("max_state"), "8")?;
        fs::write(device.join("stats/total_trans"), "42")?;

        let trips = serde_json::to_value(read(root.path(), Section::Trips, 0, false)?)?;
        assert_eq!(trips["total"], 3);
        assert_eq!(trips["rows"][0]["margin_millicelsius"], -5000);
        assert_eq!(trips["rows"][0]["type"], "passive");
        assert!(trips["rows"][1]["threshold"].is_null());
        assert!(trips["rows"][2]["margin_millicelsius"].is_null());
        let bindings = serde_json::to_value(read(root.path(), Section::Bindings, 0, false)?)?;
        assert_eq!(bindings["rows"][0]["device"], 4);
        assert_eq!(bindings["rows"][0]["trip"], 3);
        assert_eq!(bindings["rows"][1]["trip"], -1);
        assert_eq!(bindings["total"], 2);
        let cooling = serde_json::to_value(read(root.path(), Section::Cooling, 0, false)?)?;
        assert_eq!(cooling["rows"][0]["max_state"], 8);
        assert_eq!(cooling["rows"][0]["current_state"], 0);
        assert_eq!(cooling["rows"][0]["total_transitions"], 42);
        Ok(())
    }

    #[test]
    fn thermal_pagination_and_legacy_units_are_distinct() -> Result<()> {
        let root = tempfile::tempdir()?;
        assert!(!read(&root.path().join("missing"), Section::Zones, 0, false)?.available);
        for value in (1..=20).rev() {
            let zone = root.path().join(format!("thermal_zone{}", value * 2));
            fs::create_dir(&zone)?;
            fs::write(zone.join("temp"), "334")?;
            fs::write(zone.join("trip_point_0_temp"), "68000")?;
        }
        fs::create_dir(root.path().join("thermal_zone+7"))?;
        let first = serde_json::to_value(read(root.path(), Section::Zones, 0, true)?)?;
        assert_eq!(first["total"], 20);
        assert_eq!(first["rows"][0]["zone"], 2);
        assert_eq!(first["rows"][0]["temperature"]["unit"], "raw");
        assert_eq!(first["next_cursor"], 16);

        let second = serde_json::to_value(read(root.path(), Section::Zones, 16, false)?)?;
        assert_eq!(second["rows"][0]["zone"], 34);
        assert_eq!(second["rows"][0]["temperature"]["unit"], "millicelsius");
        assert!(second["next_cursor"].is_null());
        let trips = serde_json::to_value(read(root.path(), Section::Trips, 0, true)?)?;
        assert!(trips["rows"][0]["margin_millicelsius"].is_null());
        assert_eq!(trips["rows"][0]["threshold"]["value"], 68_000);
        Ok(())
    }

    #[test]
    fn hwmon_channels_preserve_raw_data_and_sensor_faults() -> Result<()> {
        let root = tempfile::tempdir()?;
        let chip = root.path().join("hwmon3");
        fs::create_dir(&chip)?;
        for (name, value) in [
            ("name", "board"),
            ("temp2_label", "external"),
            ("temp2_input", "1688"),
            ("temp2_crit", "1800"),
            ("temp2_alarm", "0"),
            ("temp2_fault", "1"),
            ("temp4_crit", "62000"),
        ] {
            fs::write(chip.join(name), value)?;
        }
        let data = serde_json::to_value(read(root.path(), Section::Hwmon, 0, false)?)?;
        assert_eq!(data["total"], 1);
        let row = &data["rows"][0];
        assert_eq!(row["channel"], 2);
        assert_eq!(row["label"], "external");
        assert_eq!(row["input_raw"], 1688);
        assert_eq!(row["critical_raw"], 1800);
        assert_eq!(row["alarm"], false);
        assert_eq!(row["fault"], true);
        assert!(row["critical_alarm"].is_null());
        Ok(())
    }
}
