use super::layout_storage;
use agenticos::calc::world_time::{
    MAX_CLOCKS, Place, Reading, convert, reading, resolve, search, valid_zone,
};
use anyhow::{Context, Result, bail, ensure};
use jiff::Timestamp;
use std::{
    fs::{self, OpenOptions},
    io::Write,
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::Path,
};

const LIMIT: usize = 2048;
const USAGE: &str = "用法  agenticos --world-clock open\n      agenticos --world-clock list [--at RFC3339] [--json]\n      agenticos --world-clock add|remove 時區 [--json]\n      agenticos --world-clock now 時區 [--at RFC3339] [--json]\n      agenticos --world-clock meeting RFC3339 分鐘 [城市...] [--json]\n      agenticos --world-clock convert YYYY-MM-DDTHH:MM 來源城市 目標城市... [--json]\n      agenticos --world-clock search 城市或時區 [--json]";
const FULL: &str = "請先移除一個時鐘";

fn load(path: &Path) -> Result<Vec<String>> {
    let rows = match layout_storage::load(path, LIMIT)? {
        Some(bytes) => serde_json::from_slice::<Vec<String>>(&bytes)?,
        None => [
            "Etc/UTC",
            "Asia/Taipei",
            "Europe/London",
            "America/New_York",
        ]
        .map(str::to_owned)
        .to_vec(),
    };
    ensure!(
        rows.len() <= MAX_CLOCKS && rows.iter().all(|id| valid_zone(id)),
        "世界時鐘清單格式不符"
    );
    Ok(rows)
}

fn update(path: &Path, add: bool, target: &str) -> Result<Vec<String>> {
    let zone = resolve(target)?;
    let id = zone.iana_name().context("找不到指定時區")?;
    fs::create_dir_all(path.parent().context("找不到世界時鐘資料夾")?)?;
    let lock = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path.with_extension("lock"))?;
    let meta = lock.metadata()?;
    ensure!(
        meta.is_file() && meta.uid() == unsafe { libc::geteuid() } && meta.mode() & 0o077 == 0,
        "世界時鐘配置的鎖定檔案無效"
    );
    rustix::fs::flock(&lock, rustix::fs::FlockOperation::NonBlockingLockExclusive)
        .context("另一個操作正在更新世界時鐘")?;
    let mut rows = load(path)?;
    let previous = rows.len();
    if add {
        if !rows.iter().any(|row| row.eq_ignore_ascii_case(id)) {
            ensure!(rows.len() < MAX_CLOCKS, "{FULL}");
            rows.push(id.into());
        }
    } else {
        rows.retain(|row| !row.eq_ignore_ascii_case(id));
    }
    if rows.len() != previous {
        layout_storage::save(path, &serde_json::to_vec(&rows)?)?;
    }
    Ok(rows)
}

enum Report {
    Places(Vec<Place>),
    Clocks(Vec<Reading>),
}

fn report(args: &[String], locale: usize) -> Result<Report> {
    let (args, now) = match args {
        [verb, at, text] if verb == "list" && at == "--at" => (
            &args[..1],
            text.parse().context("請輸入 RFC3339 格式的時間")?,
        ),
        [verb, _, at, text] if verb == "now" && at == "--at" => (
            &args[..2],
            text.parse().context("請輸入 RFC3339 格式的時間")?,
        ),
        _ => (args, Timestamp::now()),
    };
    let list = |ids: Vec<String>| -> Result<Report> {
        let rows = ids
            .into_iter()
            .map(|id| Ok(reading(resolve(&id)?, now, locale)))
            .collect::<Result<Vec<_>>>()?;
        Ok(Report::Clocks(rows))
    };
    match args {
        [verb, query] if verb == "search" => Ok(Report::Places(search(query, locale)?)),
        [verb, zone] if verb == "now" => {
            Ok(Report::Clocks(vec![reading(resolve(zone)?, now, locale)]))
        }
        [] => list(load(&layout_storage::location("world-clocks.json")?)?),
        [verb] if verb == "list" => list(load(&layout_storage::location("world-clocks.json")?)?),
        [verb, zone] if matches!(verb.as_str(), "add" | "remove") => list(update(
            &layout_storage::location("world-clocks.json")?,
            verb == "add",
            zone,
        )?),
        _ => bail!("{USAGE}"),
    }
}

pub(super) fn run(args: &[String]) -> Result<()> {
    if matches!(args, [option] if option == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    if matches!(args, [option] if option == "open") {
        return super::open::open_world_clock();
    }
    let (args, ui) = match args {
        [flag, locale, rest @ ..] if flag == "--ui" => {
            let locale: usize = locale.parse()?;
            ensure!(locale < 4, "介面語言無效");
            (rest, Some(locale))
        }
        _ => (args, None),
    };
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" && ui.is_none() => (rest, true),
        _ => (args, false),
    };
    let mut stdout = std::io::stdout().lock();
    if let [verb, at, minutes, cities @ ..] = args {
        if verb == "meeting" {
            let saved;
            let cities = if cities.is_empty() {
                saved = load(&layout_storage::location("world-clocks.json")?)?;
                &saved[..]
            } else {
                cities
            };
            let report = agenticos::calc::world_time::meeting(
                at,
                minutes,
                cities.iter().map(String::as_str),
                ui.unwrap_or(0),
            )?;
            if json {
                serde_json::to_writer(&mut stdout, &report)?;
                writeln!(stdout)?;
            } else if let Some(slot) = report.slot {
                if ui.is_some() {
                    writeln!(stdout, "M\t{}", slot.start.as_second().div_euclid(60))?;
                } else {
                    writeln!(stdout, "{} 至 {}", slot.start, slot.end)?;
                    for city in slot.cities {
                        writeln!(
                            stdout,
                            "{}\t{}\t{}–{}\t{}",
                            city.start.place.zone,
                            city.start.date,
                            city.start.time,
                            city.end.time,
                            city.start.offset
                        )?;
                    }
                }
            } else {
                writeln!(
                    stdout,
                    "{}",
                    if ui.is_some() {
                        "none"
                    } else {
                        "七天內沒有共同上班時段"
                    }
                )?;
            }
            return Ok(());
        }
    }
    if let [verb, local, from, targets @ ..] = args {
        if verb == "convert" && ui.is_none() {
            let result = convert(local, from, targets.iter().map(String::as_str))?;
            if json {
                serde_json::to_writer(&mut stdout, &result)?;
                writeln!(stdout)?;
            } else {
                writeln!(
                    stdout,
                    "{}\t{}\t{}",
                    result.status, result.source.zone, result.local
                )?;
                for item in result.matches {
                    writeln!(stdout, "{}\t{}", item.utc, item.source_offset)?;
                    for row in item.destinations {
                        writeln!(
                            stdout,
                            "{}\t{}\t{}\t{}\t{}",
                            row.place.zone, row.place.name, row.time, row.date, row.offset
                        )?;
                    }
                }
            }
            return Ok(());
        }
    }
    let result = match report(args, ui.unwrap_or(0)) {
        Ok(value) => value,
        Err(error) if ui.is_some() => {
            let code = if error.to_string() == FULL {
                "full"
            } else {
                "unavailable"
            };
            writeln!(stdout, "E\t{code}")?;
            return Ok(());
        }
        Err(error) => return Err(error),
    };
    if json {
        match result {
            Report::Places(rows) => serde_json::to_writer(&mut stdout, &rows)?,
            Report::Clocks(rows) if args.first().is_some_and(|arg| arg == "now") => {
                serde_json::to_writer(&mut stdout, &rows[0])?;
            }
            Report::Clocks(rows) => serde_json::to_writer(&mut stdout, &rows)?,
        }
        writeln!(stdout)?;
    } else {
        if ui.is_some() {
            writeln!(stdout, "v1")?;
        }
        match result {
            Report::Places(rows) => {
                for place in rows {
                    writeln!(stdout, "{}\t{}", place.zone, place.name)?;
                }
            }
            Report::Clocks(rows) => {
                for row in rows {
                    writeln!(
                        stdout,
                        "{}\t{}\t{}\t{}\t{}",
                        row.place.zone, row.place.name, row.time, row.date, row.offset
                    )?;
                }
            }
        }
    }
    Ok(())
}
