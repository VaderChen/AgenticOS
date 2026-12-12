use super::layout_storage;
use anyhow::{Context, Result, bail, ensure};
use jiff::{
    Timestamp,
    tz::{TimeZone, db},
};
use serde::Serialize;
use std::{
    fs::{self, OpenOptions},
    io::Write,
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::Path,
};

const MAX_CLOCKS: usize = 12;
const MAX_SEARCH: usize = 24;
const LIMIT: usize = 2048;
const USAGE: &str = "用法  agenticos --world-clock open\n      agenticos --world-clock list [--at RFC3339] [--json]\n      agenticos --world-clock add|remove 時區 [--json]\n      agenticos --world-clock now 時區 [--at RFC3339] [--json]\n      agenticos --world-clock search 城市或時區 [--json]";
const FULL: &str = "請先移除一個時鐘";

fn cities() -> impl Iterator<Item = (&'static str, [&'static str; 4])> {
    include_str!("../../../assets/world-clock.tsv")
        .lines()
        .map(|line| {
            let mut columns = line.split('\t');
            (
                columns.next().unwrap(),
                std::array::from_fn(|_| columns.next().unwrap()),
            )
        })
}

#[derive(Serialize)]
struct Place {
    zone: String,
    name: String,
}

impl Place {
    fn new(id: &str, locale: usize) -> Self {
        let name = cities()
            .find(|(zone, _)| zone.eq_ignore_ascii_case(id))
            .map_or_else(
                || id.rsplit('/').next().unwrap_or(id).replace('_', " "),
                |(_, names)| names[locale].into(),
            );
        Self {
            zone: id.into(),
            name,
        }
    }
}

fn valid_zone(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 64
        && id.split('/').all(|part| {
            !part.is_empty()
                && part
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_+-".contains(&b))
        })
}

fn resolve(query: &str) -> Result<TimeZone> {
    let text = query.trim().replace('臺', "台");
    let id = cities()
        .find(|(_, names)| names.iter().any(|name| name.eq_ignore_ascii_case(&text)))
        .map_or(text.as_str(), |(id, _)| id);
    ensure!(valid_zone(id), "請輸入 IANA 時區或完整城市名稱");
    db().get(id).context("找不到指定時區")
}

fn search(query: &str, locale: usize) -> Result<Vec<Place>> {
    ensure!(
        query.len() <= 128 && !query.chars().any(char::is_control),
        "搜尋文字無效"
    );
    let query = query
        .trim()
        .replace('_', " ")
        .replace('臺', "台")
        .to_lowercase();
    let matches = |name: &str| name.replace('_', " ").to_lowercase().contains(&query);
    let mut results: Vec<_> = cities()
        .filter(|(id, names)| matches(id) || names.iter().any(|name| matches(name)))
        .take(MAX_SEARCH)
        .map(|(id, _)| Place::new(id, locale))
        .collect();
    if !query.is_empty() && results.len() < MAX_SEARCH {
        for name in db().available() {
            let id = name.as_str();
            if id.contains('/')
                && valid_zone(id)
                && matches(id)
                && !results.iter().any(|place| place.zone == id)
            {
                results.push(Place::new(id, locale));
                if results.len() == MAX_SEARCH {
                    break;
                }
            }
        }
    }
    Ok(results)
}

#[derive(Serialize)]
struct Reading {
    #[serde(flatten)]
    place: Place,
    date: String,
    time: String,
    offset: String,
}

fn reading(zone: TimeZone, now: Timestamp, locale: usize) -> Reading {
    let place = Place::new(zone.iana_name().unwrap_or("Etc/UTC"), locale);
    let local = now.to_zoned(zone);
    Reading {
        place,
        date: local.strftime("%Y-%m-%d").to_string(),
        time: local.strftime("%H:%M").to_string(),
        offset: local.strftime("%:z").to_string(),
    }
}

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
        [verb, at, text] if verb == "list" && at == "--at" => {
            (&args[..1], text.parse().context("請輸入 RFC3339 格式的時間")?)
        }
        [verb, _, at, text] if verb == "now" && at == "--at" => {
            (&args[..2], text.parse().context("請輸入 RFC3339 格式的時間")?)
        }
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
