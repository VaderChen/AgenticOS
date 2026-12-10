//! 日曆與天氣使用獨立的資料目錄，WebView 只能呼叫目前應用程式的操作。
use anyhow::{Context, Result, bail, ensure};
use chrono::{NaiveDate, NaiveTime, Utc};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
};
use tempfile::NamedTempFile;
use uuid::Uuid;

fn data_dir() -> Result<PathBuf> {
    let base = std::env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| std::env::var_os("HOME").map(|home| PathBuf::from(home).join(".local/share")))
        .context("找不到個人資料目錄")?;
    let dir = base.join("agenticos");
    fs::create_dir_all(&dir)?;
    Ok(dir)
}

fn load<T: serde::de::DeserializeOwned + Default>(path: &Path) -> Result<T> {
    match File::open(path) {
        Ok(file) => Ok(serde_json::from_reader(file)?),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(T::default()),
        Err(e) => Err(e.into()),
    }
}

fn save(path: &Path, data: &impl Serialize) -> Result<()> {
    let mut file = NamedTempFile::new_in(path.parent().context("資料路徑無效")?)?;
    serde_json::to_writer(&mut file, data)?;
    file.flush()?;
    file.as_file().sync_all()?;
    file.persist(path)?;
    Ok(())
}

#[derive(Serialize, Deserialize)]
struct Event {
    id: String,
    date: String,
    time: String,
    title: String,
    category: u8,
}

fn calendar(dir: &Path, request: &Value) -> Result<Value> {
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("calendar.lock"))?;
    lock.lock()?;
    let path = dir.join("calendar.json");
    let mut events: Vec<Event> = load(&path)?;
    match request["op"].as_str() {
        Some("list") => {}
        Some("save") => {
            let mut event: Event = serde_json::from_value(request["event"].clone())?;
            event.title = event.title.trim().to_owned();
            ensure!(
                !event.title.is_empty()
                    && event.title.chars().count() <= 120
                    && !event.title.chars().any(char::is_control)
                    && event.category < 4
                    && event.date.len() == 10
                    && NaiveDate::parse_from_str(&event.date, "%Y-%m-%d").is_ok()
                    && (event.time.is_empty()
                        || (event.time.len() == 5
                            && NaiveTime::parse_from_str(&event.time, "%H:%M").is_ok())),
                "行程欄位無效"
            );
            if event.id.is_empty() {
                ensure!(events.len() < 2048, "行程已達上限");
                event.id = Uuid::new_v4().to_string();
                events.push(event);
            } else {
                let existing = events
                    .iter_mut()
                    .find(|e| e.id == event.id)
                    .context("找不到行程")?;
                *existing = event;
            }
            save(&path, &events)?;
        }
        Some("delete") => {
            let id = request["id"].as_str().context("缺少行程識別碼")?;
            events.retain(|e| e.id != id);
            save(&path, &events)?;
        }
        _ => bail!("未知的日曆操作"),
    }
    Ok(json!({"events":events}))
}

fn weather(dir: &Path, request: &Value) -> Result<Value> {
    let path = dir.join("weather-cache.json");
    let cache: Option<Value> = load(&path).unwrap_or_default();
    ensure!(request["op"] == "forecast", "未知的天氣操作");
    let locale = request["locale"].as_str().unwrap_or("en");
    let last = cache
        .as_ref()
        .and_then(|v| v["data"]["place"]["id"].as_u64());
    let default = format!("id:{}", last.unwrap_or(1668341));
    let query = request["location"]
        .as_str()
        .filter(|s| !s.trim().is_empty())
        .unwrap_or(&default);
    let matching = cache.as_ref().filter(|v| {
        (v["query"] == query
            || v["data"]["place"]["id"]
                .as_u64()
                .is_some_and(|id| query == format!("id:{id}")))
            && v["locale"] == locale
    });
    let now = Utc::now().timestamp();
    if request["refresh"] != true
        && let Some(v) = matching
        && v["updated"]
            .as_i64()
            .is_some_and(|at| (0..1200).contains(&(now.saturating_sub(at))))
    {
        return Ok(v.clone());
    }
    match crate::weather::forecast(query, "", locale, None, None, true) {
        Ok(data) if data["status"] == "ok" => {
            let result = json!({"query":query,"locale":locale,"updated":now,"data":data});
            save(&path, &result)?;
            Ok(result)
        }
        Ok(data) => Ok(json!({"data":data})),
        Err(e) => {
            if let Some(v) = matching {
                let mut old = v.clone();
                old["stale"] = json!(true);
                Ok(old)
            } else {
                Err(e)
            }
        }
    }
}

pub fn run(is_weather: bool) -> Result<()> {
    let mut input = Vec::new();
    io::stdin().take(4097).read_to_end(&mut input)?;
    ensure!(input.len() <= 4096, "要求過長");
    let request: Value = serde_json::from_slice(&input)?;
    let dir = data_dir()?;
    let result = if is_weather {
        weather(&dir, &request)
    } else {
        calendar(&dir, &request)
    }?;
    serde_json::to_writer(io::stdout().lock(), &result)?;
    Ok(())
}
