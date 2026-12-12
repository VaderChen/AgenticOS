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

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct CalendarQuery {
    #[serde(rename = "op")]
    _op: String,
    from: Option<String>,
    to: Option<String>,
    category: Option<u8>,
    #[serde(default)]
    text: String,
}

fn valid_calendar_date(value: &str) -> bool {
    value.len() == 10 && NaiveDate::parse_from_str(value, "%Y-%m-%d").is_ok()
}

fn query_events(events: &mut Vec<Event>, request: &Value) -> Result<()> {
    let query: CalendarQuery = serde_json::from_value(request.clone())?;
    for date in query.from.iter().chain(&query.to) {
        ensure!(valid_calendar_date(date), "查詢日期無效");
    }
    if let (Some(from), Some(to)) = (&query.from, &query.to) {
        ensure!(from <= to, "開始日期不得晚於結束日期");
    }
    ensure!(query.category.is_none_or(|id| id < 4), "行程分類無效");
    let text = query.text.trim().to_lowercase();
    events.retain(|event| {
        query.from.as_ref().is_none_or(|from| &event.date >= from)
            && query.to.as_ref().is_none_or(|to| &event.date <= to)
            && query.category.is_none_or(|id| event.category == id)
            && (text.is_empty() || event.title.to_lowercase().contains(&text))
    });
    events.sort_by(|a, b| (&a.date, &a.time, &a.title).cmp(&(&b.date, &b.time, &b.title)));
    Ok(())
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
        Some("query") => query_events(&mut events, request)?,
        Some("save") => {
            let mut event: Event = serde_json::from_value(request["event"].clone())?;
            event.title = event.title.trim().to_owned();
            ensure!(
                !event.title.is_empty()
                    && event.title.chars().count() <= 120
                    && !event.title.chars().any(char::is_control)
                    && event.category < 4
                    && valid_calendar_date(&event.date)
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

fn widget_field(value: &str, max_bytes: usize) -> String {
    let mut end = value.len().min(max_bytes);
    while !value.is_char_boundary(end) {
        end -= 1;
    }
    value[..end]
        .chars()
        .map(|ch| if ch.is_control() { ' ' } else { ch })
        .collect()
}

pub fn widget_snapshot(date: &str, locale: &str, recent: &str) -> Result<()> {
    let dir = data_dir()?;
    let date = NaiveDate::parse_from_str(date, "%Y-%m-%d")?.to_string();
    let today = chrono::Local::now();
    let today_date = today.format("%Y-%m-%d").to_string();
    let now = today.format("%H:%M").to_string();
    let mut events: Vec<Event> = load(&dir.join("calendar.json")).unwrap_or_default();
    events.sort_by(|a, b| a.date.cmp(&b.date).then(a.time.cmp(&b.time)));
    let mut output = io::stdout().lock();
    writeln!(output, "recent\t{}", widget_field(recent, 220))?;
    if let Some(event) = events
        .iter()
        .find(|event| event.date == today_date && (event.time.is_empty() || event.time >= now))
    {
        writeln!(
            output,
            "next\t{}  {}",
            widget_field(&event.time, 5),
            widget_field(&event.title, 180)
        )?;
    }
    for event in events.iter().filter(|event| event.date == date).take(5) {
        writeln!(
            output,
            "event\t{}\t{}",
            widget_field(&event.time, 5),
            widget_field(&event.title, 180)
        )?;
    }
    output.flush()?;
    if !locale.is_empty() {
        let cache = weather(&dir, &json!({"op":"forecast","locale":locale}))
            .ok()
            .or_else(|| {
                load::<Option<Value>>(&dir.join("weather-cache.json"))
                    .ok()
                    .flatten()
            });
        if let Some(cache) = cache {
            let data = &cache["data"];
            if let Some(temp) = data["current"]["temperature_2m"]
                .as_f64()
                .filter(|v| v.is_finite())
            {
                let city = data["place"]["name"].as_str().unwrap_or_default();
                let aqi = data["aqi"]["us_aqi"].as_i64().unwrap_or(-1);
                let code = data["current"]["weather_code"].as_i64().unwrap_or(-1);
                let updated = cache["updated"].as_i64().unwrap_or(0);
                writeln!(
                    output,
                    "weather\t{temp:.0}\t{aqi}\t{code}\t{updated}\t{}",
                    widget_field(city, 150)
                )?;
            }
        }
    }
    Ok(())
}

pub fn widget_exchange_rate() -> Result<()> {
    use std::time::Duration;

    let dir = data_dir()?;
    let path = dir.join("widget-usd-twd.json");
    let cached = load::<Option<Value>>(&path).unwrap_or_default();
    let now = Utc::now().timestamp();
    let fresh = cached
        .as_ref()
        .and_then(|v| v["updated"].as_i64())
        .is_some_and(|at| (0..3600).contains(&(now.saturating_sub(at))));
    let result = if fresh {
        cached
    } else {
        let agent: ureq::Agent = ureq::Agent::config_builder()
            .timeout_global(Some(Duration::from_secs(5)))
            .build()
            .into();
        let received = agent
            .get("https://api.frankfurter.dev/v2/rate/USD/TWD")
            .call()
            .ok()
            .and_then(|mut response| {
                let mut body = Vec::new();
                response
                    .body_mut()
                    .as_reader()
                    .take(4097)
                    .read_to_end(&mut body)
                    .ok()?;
                if body.len() > 4096 {
                    return None;
                }
                serde_json::from_slice::<Value>(&body).ok()
            })
            .filter(|v| {
                v["base"] == "USD"
                    && v["quote"] == "TWD"
                    && v["rate"]
                        .as_f64()
                        .is_some_and(|rate| rate.is_finite() && rate > 0.0)
                    && v["date"]
                        .as_str()
                        .is_some_and(|date| NaiveDate::parse_from_str(date, "%Y-%m-%d").is_ok())
            })
            .map(|data| json!({"data":data,"updated":now}));
        if let Some(value) = &received {
            let _ = save(&path, value);
        }
        received.or(cached)
    };
    if let Some(result) = result {
        if let (Some(rate), Some(date)) = (
            result["data"]["rate"].as_f64(),
            result["data"]["date"].as_str(),
        ) {
            if rate.is_finite() && rate > 0.0 && NaiveDate::parse_from_str(date, "%Y-%m-%d").is_ok()
            {
                println!("rate\t{rate:.8}\t{date}");
            }
        }
    }
    Ok(())
}
