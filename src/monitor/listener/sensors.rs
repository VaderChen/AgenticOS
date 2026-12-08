use std::{
    fs,
    path::{Path, PathBuf},
};

pub(super) struct Temperature {
    pub id: String,
    pub label: String,
    path: PathBuf,
}

pub(super) fn text(path: impl AsRef<Path>) -> Option<String> {
    let value = fs::read_to_string(path).ok()?.trim().to_owned();
    (!value.is_empty()).then_some(value)
}

fn entries(dir: impl AsRef<Path>) -> Vec<PathBuf> {
    let mut paths: Vec<_> = fs::read_dir(dir)
        .into_iter()
        .flatten()
        .flatten()
        .map(|entry| entry.path())
        .collect();
    paths.sort_unstable();
    paths
}

impl Temperature {
    pub fn read(&self) -> Option<f64> {
        let raw: f64 = text(&self.path)?.parse().ok()?;
        if self.id.starts_with("thermal")
            && super::super::local::legacy_thermal_units()
            && raw.abs() < 1000.0
        {
            return None;
        }
        let celsius = raw / 1000.0;
        (-128.0..=254.0).contains(&celsius).then_some(celsius)
    }
}

pub(super) fn temperatures() -> Vec<Temperature> {
    let mut sensors = Vec::new();
    for dir in entries("/sys/class/thermal") {
        let Some(id) = dir.file_name().and_then(|name| name.to_str()) else {
            continue;
        };
        let Some(index) = id
            .strip_prefix("thermal_zone")
            .and_then(|n| n.parse::<u16>().ok())
        else {
            continue;
        };
        let label = text(dir.join("type")).unwrap_or_else(|| format!("Thermal zone {index}"));
        sensors.push(Temperature {
            id: format!("thermal-{index}"),
            label,
            path: dir.join("temp"),
        });
    }
    for dir in entries("/sys/class/hwmon") {
        let Some(index) = dir
            .file_name()
            .and_then(|name| name.to_str())
            .and_then(|n| n.strip_prefix("hwmon"))
            .and_then(|n| n.parse::<u16>().ok())
        else {
            continue;
        };
        let device = text(dir.join("name")).unwrap_or_else(|| format!("hwmon {index}"));
        for path in entries(&dir) {
            let Some(channel) = path
                .file_name()
                .and_then(|name| name.to_str())
                .and_then(|n| n.strip_prefix("temp"))
                .and_then(|n| n.strip_suffix("_input"))
                .and_then(|n| n.parse::<u16>().ok())
            else {
                continue;
            };
            let label = text(dir.join(format!("temp{channel}_label")))
                .unwrap_or_else(|| format!("{device} {channel}"));
            sensors.push(Temperature {
                id: format!("hwmon-{index}-{channel}"),
                label,
                path,
            });
        }
    }
    sensors.truncate(64);
    sensors
}
