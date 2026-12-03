//! 讀取執行工具所在群組的記憶體帳務，保留核心欄名與計數器單位。
use super::cgroup_scope::{self, Group, Location};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use serde_json::{Map, Value};
use std::{
    fs,
    io::{self, BufRead, BufReader},
    path::Path,
};

#[derive(Debug, Default, Serialize)]
struct Report {
    status: &'static str,
    version: Option<u8>,
    group: Option<String>,
    files: Map<String, Value>,
    #[serde(skip_serializing_if = "Option::is_none")]
    visible_v2_limit: Option<VisibleLimit>,
}

#[derive(Debug, Serialize)]
struct VisibleLimit {
    minimum_max_bytes: Option<u64>,
    reached_mount_root: bool,
}

#[derive(Clone, Copy)]
enum Format {
    Count,
    Limit,
    Events,
    Hierarchy,
}

fn metrics(directory: &Path, version: u8) -> Result<Map<String, Value>> {
    use Format::{Count, Events, Hierarchy, Limit};
    let files: &[(&str, Format)] = if version == 2 {
        &[
            ("memory.current", Count),
            ("memory.max", Limit),
            ("memory.high", Limit),
            ("memory.swap.current", Count),
            ("memory.swap.max", Limit),
            ("memory.events", Events),
            ("memory.events.local", Events),
        ]
    } else {
        &[
            ("memory.usage_in_bytes", Count),
            ("memory.limit_in_bytes", Count),
            ("memory.memsw.usage_in_bytes", Count),
            ("memory.memsw.limit_in_bytes", Count),
            ("memory.failcnt", Count),
            ("memory.oom_control", Events),
            ("memory.stat", Hierarchy),
        ]
    };
    let mut result = Map::new();
    for &(name, format) in files {
        let value = match fs::read_to_string(directory.join(name)) {
            Ok(text) => text,
            Err(e) if e.kind() == io::ErrorKind::NotFound => continue,
            Err(e) => return Err(e).with_context(|| format!("無法讀取 {name}")),
        };
        let number = |raw: &str| {
            raw.parse::<u64>()
                .map(Value::from)
                .with_context(|| format!("{name} 的數值無效"))
        };
        let parsed = match format {
            Limit if value.trim() == "max" => Value::String("max".into()),
            Limit | Count => number(value.trim())?,
            Events | Hierarchy => {
                let mut events = Map::new();
                for line in value.lines() {
                    let mut words = line.split_whitespace();
                    let (key, count) = words
                        .next()
                        .zip(words.next())
                        .context("cgroup 事件格式無效")?;
                    if matches!(format, Hierarchy)
                        && !matches!(
                            key,
                            "hierarchical_memory_limit" | "hierarchical_memsw_limit"
                        )
                    {
                        continue;
                    }
                    ensure!(
                        words.next().is_none() && !events.contains_key(key),
                        "{name} 事件格式無效"
                    );
                    events.insert(key.into(), number(count)?);
                }
                Value::Object(events)
            }
        };
        result.insert(name.into(), parsed);
    }
    Ok(result)
}

fn visible_limit(location: Location, own: Option<&Value>) -> Result<VisibleLimit> {
    let mut minimum_max_bytes = own.and_then(Value::as_u64);
    let reached_mount_root = location.walk_ancestors(|path, _| {
        match fs::read_to_string(path.join("memory.max")) {
            Ok(text) if text.trim() != "max" => {
                let n = text
                    .trim()
                    .parse::<u64>()
                    .context("上層 memory.max 的數值無效")?;
                minimum_max_bytes = Some(minimum_max_bytes.map_or(n, |old| old.min(n)));
            }
            Ok(_) => (),
            Err(e) if e.kind() == io::ErrorKind::NotFound => (),
            Err(e) if e.kind() == io::ErrorKind::PermissionDenied => return Ok(false),
            Err(e) => return Err(e).context("無法讀取上層 memory.max"),
        }
        Ok(true)
    })?;
    Ok(VisibleLimit {
        minimum_max_bytes,
        reached_mount_root,
    })
}

fn snapshot(membership: &[u8], mounts: impl BufRead) -> Result<Report> {
    let Some(group) = Group::current(membership, b"memory") else {
        return Ok(Report {
            status: "no_controller",
            ..Report::default()
        });
    };
    let mut report = Report {
        status: "group_not_visible",
        version: Some(group.version),
        group: Some(group.member.to_string_lossy().into_owned()),
        ..Report::default()
    };
    group.scan(mounts, |location| {
        report.files = metrics(&location.path(), group.version)?;
        if group.version == 2 {
            report.visible_v2_limit =
                Some(visible_limit(location, report.files.get("memory.max"))?);
        }
        let available = !report.files.is_empty();
        report.status = if available {
            "available"
        } else {
            "no_memory_files"
        };
        Ok(available)
    })?;
    Ok(report)
}

fn read() -> Result<Report> {
    let Some(membership) = cgroup_scope::read_membership()? else {
        return Ok(Report {
            status: "proc_cgroup_unavailable",
            ..Report::default()
        });
    };
    let report = snapshot(
        &membership,
        BufReader::new(fs::File::open("/proc/self/mountinfo")?),
    )?;
    cgroup_scope::verify_membership(&membership)?;
    Ok(report)
}

pub(super) fn print(json: bool) -> Result<()> {
    let report = read()?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    if let (Some(version), Some(group)) = (report.version, &report.group) {
        println!("記憶體控制群組 v{version}\t{}", super::clean(group));
    }
    if let Some(visible) = report.visible_v2_limit {
        match visible.minimum_max_bytes {
            Some(bytes) => println!("可見群組中最低的 memory.max\t{bytes} B"),
            None => println!("已查閱的群組沒有數值型 memory.max"),
        }
        if !visible.reached_mount_root {
            println!("部分上層群組無法查閱");
        }
    }
    match report.status {
        "proc_cgroup_unavailable" => println!("核心沒有提供程序的 cgroup 資料"),
        "no_controller" => println!("程序沒有記憶體控制群組"),
        "group_not_visible" => println!("目前的掛載命名空間看不到這個群組"),
        "no_memory_files" => println!("核心未在此群組提供記憶體帳務檔案"),
        _ => {
            println!("用量與本群組的配置上限以位元組表示。上層群組也可能限制用量。");
            if report.version == Some(1) {
                println!("v1 的 memsw 為記憶體加交換區，極大上限保留核心原值。");
            }
            for (name, value) in report.files {
                println!(
                    "{name}\t{}",
                    value
                        .as_str()
                        .map_or_else(|| value.to_string(), str::to_owned)
                );
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn memory_controller_on_hybrid_mounts() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let group = dir.path().join("app:worker");
        fs::create_dir(&group)?;
        fs::write(group.join("memory.usage_in_bytes"), "6208\n")?;
        fs::write(group.join("memory.limit_in_bytes"), "9223372036854771712\n")?;
        fs::write(group.join("memory.failcnt"), "12\n")?;
        fs::write(
            group.join("memory.stat"),
            "cache 100\nhierarchical_memory_limit 12345\nhierarchical_memsw_limit 23456\n",
        )?;
        fs::write(
            group.join("memory.oom_control"),
            "oom_kill_disable 0\nunder_oom 0\n",
        )?;
        let id = super::super::system_io::fd_mount_id(&fs::File::open(&group)?)?.unwrap();
        let mounts = format!(
            "12 1 0:1 / /unified rw - cgroup2 cgroup rw\n\
             32 1 0:2 /team\\040A /other rw - cgroup cgroup rw,cpu\n\
             {id} 1 0:3 /team\\040A {} ro - cgroup cgroup rw,memory,cpuset\n",
            dir.path().display()
        );
        let report = snapshot(
            b"0::/other\n7:memory,cpuset:/team A/app:worker\n",
            mounts.as_bytes(),
        )?;
        assert_eq!(report.version, Some(1));
        assert_eq!(report.status, "available");
        assert_eq!(
            report.files["memory.limit_in_bytes"],
            json!(9223372036854771712u64)
        );
        assert_eq!(report.files["memory.failcnt"], 12);
        assert_eq!(
            report.files["memory.stat"],
            json!({"hierarchical_memory_limit":12345,"hierarchical_memsw_limit":23456})
        );
        assert_eq!(report.files["memory.oom_control"]["under_oom"], 0);
        assert!(!report.files.contains_key("memory.memsw.usage_in_bytes"));
        assert!(!report.files.contains_key("memory.events"));
        Ok(())
    }

    #[test]
    fn visible_limits_include_ancestors_only_inside_mount() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let outer = dir.path().join("outer");
        let leaf = outer.join("leaf");
        fs::create_dir_all(&leaf)?;
        let id = super::super::system_io::fd_mount_id(&fs::File::open(&leaf)?)?.unwrap();
        fs::write(dir.path().join("memory.max"), "50\n")?;
        fs::write(outer.join("memory.max"), "250\n")?;
        fs::write(leaf.join("memory.max"), "max\n")?;
        let sample = |root: &str, mount: &Path| -> Result<Option<u64>> {
            let mounts = format!(
                "{id} 1 0:1 {root} {} ro - cgroup2 cgroup rw\n",
                mount.display()
            );
            let limit = snapshot(b"0::/outer/leaf\n", mounts.as_bytes())?
                .visible_v2_limit
                .unwrap();
            assert!(limit.reached_mount_root);
            Ok(limit.minimum_max_bytes)
        };
        assert_eq!(sample("/", dir.path())?, Some(50));
        assert_eq!(sample("/outer", &outer)?, Some(250));
        fs::write(leaf.join("memory.max"), "125\n")?;
        assert_eq!(sample("/outer", &outer)?, Some(125));
        Ok(())
    }

    #[test]
    fn v2_missing_files_are_distinct_from_zero_and_max() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let id = super::super::system_io::fd_mount_id(&fs::File::open(dir.path())?)?.unwrap();
        let mounts = format!(
            "{id} 1 0:1 / {} ro - cgroup2 cgroup rw\n",
            dir.path().display()
        );
        let sample = || snapshot(b"0::/\n", mounts.as_bytes());
        assert_eq!(sample()?.status, "no_memory_files");
        fs::write(dir.path().join("memory.max"), "max\n")?;
        fs::write(dir.path().join("memory.current"), "0\n")?;
        fs::write(
            dir.path().join("memory.events"),
            "oom_kill 3\nfuture_event 9\n",
        )?;
        let report = sample()?;
        assert_eq!(report.version, Some(2));
        assert_eq!(report.files["memory.max"], "max");
        assert_eq!(report.files["memory.current"], 0);
        assert!(!report.files.contains_key("memory.swap.current"));
        assert_eq!(report.files["memory.events"]["future_event"], 9);
        assert_eq!(report.files["memory.events"]["oom_kill"], 3);
        let masked = mounts.replacen(&id.to_string(), "0", 1);
        assert_eq!(
            snapshot(b"0::/\n", masked.as_bytes())?.status,
            "group_not_visible"
        );
        assert_eq!(
            snapshot(b"0::/../neighbour\n", mounts.as_bytes())?.status,
            "group_not_visible"
        );
        assert_eq!(
            snapshot(b"7:cpu:/example\n", mounts.as_bytes())?.status,
            "no_controller"
        );
        fs::write(dir.path().join("memory.current"), "max\n")?;
        assert!(sample().is_err());
        Ok(())
    }
}
