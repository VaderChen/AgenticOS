//! 讀取執行工具所在群組的記憶體帳務，保留核心欄名與計數器單位。
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, open, openat};
use serde::Serialize;
use serde_json::{Map, Value};
use std::{
    ffi::OsStr,
    fs,
    io::{self, BufRead, BufReader},
    os::fd::{AsRawFd, OwnedFd},
    os::unix::ffi::OsStrExt,
    path::{Component, Path, PathBuf},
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

fn memory_group(membership: &[u8]) -> Option<(u8, &Path)> {
    let mut unified = None;
    for line in membership.split(|b| *b == b'\n') {
        let mut parts = line.splitn(3, |b| *b == b':');
        let (Some(id), Some(controllers), Some(raw)) = (parts.next(), parts.next(), parts.next())
        else {
            continue;
        };
        let path = Path::new(OsStr::from_bytes(raw));
        if !path.is_absolute() {
            continue;
        }
        if controllers.split(|b| *b == b',').any(|c| c == b"memory") {
            return Some((1, path));
        }
        if id == b"0" && controllers.is_empty() {
            unified = Some((2, path));
        }
    }
    unified
}

fn group_directory(line: &[u8], version: u8, member: &Path) -> Option<(u64, PathBuf, usize)> {
    let sep = line.windows(3).position(|s| s == b" - ")?;
    let mut fs = line[sep + 3..].split(|b| *b == b' ');
    let kind = fs.next()?;
    let options = fs.nth(1)?;
    let matches = if version == 2 {
        kind == b"cgroup2"
    } else {
        kind == b"cgroup" && options.split(|b| *b == b',').any(|c| c == b"memory")
    };
    if !matches {
        return None;
    }
    let mut fields = line[..sep].split(|b| *b == b' ');
    let id = std::str::from_utf8(fields.next()?).ok()?.parse().ok()?;
    let root = super::system_io::unescape(fields.nth(2)?);
    let mount = super::system_io::unescape(fields.next()?);
    let root = Path::new(OsStr::from_bytes(&root));
    let mount = Path::new(OsStr::from_bytes(&mount));
    // 不從命名空間之外的上層掛載猜測群組的相對位置。
    if !root.is_absolute()
        || !mount.is_absolute()
        || member
            .components()
            .chain(root.components())
            .any(|c| c == Component::ParentDir)
    {
        return None;
    }
    let relative = member.strip_prefix(root).ok()?;
    Some((id, mount.join(relative), relative.components().count()))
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

fn visible_limit(
    mut fd: OwnedFd,
    depth: usize,
    id: u64,
    own: Option<&Value>,
) -> Result<VisibleLimit> {
    let mut limit = VisibleLimit {
        minimum_max_bytes: own.and_then(Value::as_u64),
        reached_mount_root: false,
    };
    for _ in 0..depth {
        fd = match openat(
            &fd,
            "..",
            OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
            Mode::empty(),
        ) {
            Ok(parent) => parent,
            Err(rustix::io::Errno::ACCESS | rustix::io::Errno::NOENT) => return Ok(limit),
            Err(e) => return Err(e).context("無法讀取上層控制群組"),
        };
        if super::system_io::fd_mount_id(&fd)? != Some(id) {
            return Ok(limit);
        }
        let path = format!("/proc/self/fd/{}/memory.max", fd.as_raw_fd());
        match fs::read_to_string(path) {
            Ok(text) if text.trim() != "max" => {
                let n = text
                    .trim()
                    .parse::<u64>()
                    .context("上層 memory.max 的數值無效")?;
                limit.minimum_max_bytes = Some(limit.minimum_max_bytes.map_or(n, |old| old.min(n)));
            }
            Ok(_) => (),
            Err(e) if e.kind() == io::ErrorKind::NotFound => (),
            Err(e) if e.kind() == io::ErrorKind::PermissionDenied => return Ok(limit),
            Err(e) => return Err(e).context("無法讀取上層 memory.max"),
        }
    }
    limit.reached_mount_root = true;
    Ok(limit)
}

fn snapshot(membership: &[u8], mut mounts: impl BufRead) -> Result<Report> {
    let Some((version, member)) = memory_group(membership) else {
        return Ok(Report {
            status: "no_controller",
            ..Report::default()
        });
    };
    let mut report = Report {
        status: "group_not_visible",
        version: Some(version),
        group: Some(member.to_string_lossy().into_owned()),
        ..Report::default()
    };
    let mut line = Vec::new();
    loop {
        line.clear();
        if mounts.read_until(b'\n', &mut line)? == 0 {
            break;
        }
        let Some((id, path, depth)) =
            group_directory(line.strip_suffix(b"\n").unwrap_or(&line), version, member)
        else {
            continue;
        };
        let fd = match open(
            &path,
            OFlags::DIRECTORY | OFlags::PATH | OFlags::CLOEXEC,
            Mode::empty(),
        ) {
            Ok(fd) => fd,
            Err(rustix::io::Errno::NOENT | rustix::io::Errno::NOTDIR) => continue,
            Err(e) => return Err(e).context("無法讀取記憶體控制群組目錄"),
        };
        let directory = PathBuf::from(format!("/proc/self/fd/{}", fd.as_raw_fd()));
        // 此位置可能被另外的掛載蓋住。讀取時持有目錄描述元，避免路徑重新指向其他群組。
        if let Some(actual) = super::system_io::fd_mount_id(&fd)? {
            if actual != id {
                continue;
            }
        } else {
            // Linux 3.15 之前 fdinfo 沒有掛載 ID，直接核對本程序是否在該群組。
            let procs = fs::File::open(directory.join("cgroup.procs"))?;
            let pid = std::process::id().to_string();
            let mut found = false;
            for line in BufReader::new(procs).lines() {
                if line? == pid {
                    found = true;
                    break;
                }
            }
            if !found {
                continue;
            }
        }
        report.files = metrics(&directory, version)?;
        if version == 2 {
            report.visible_v2_limit = Some(visible_limit(
                fd,
                depth,
                id,
                report.files.get("memory.max"),
            )?);
        }
        if !report.files.is_empty() {
            report.status = "available";
            break;
        }
        report.status = "no_memory_files";
    }
    Ok(report)
}

fn read() -> Result<Report> {
    let proc_group = "/proc/self/cgroup";
    let membership = match fs::read(proc_group) {
        Ok(value) => value,
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            return Ok(Report {
                status: "proc_cgroup_unavailable",
                ..Report::default()
            });
        }
        Err(e) => return Err(e).context("無法讀取 /proc/self/cgroup"),
    };
    let report = snapshot(
        &membership,
        BufReader::new(fs::File::open("/proc/self/mountinfo")?),
    )?;
    ensure!(
        membership == fs::read(proc_group)?,
        "讀取期間控制群組已變更，請重試"
    );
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
