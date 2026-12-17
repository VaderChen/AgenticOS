//! 日曆與天氣使用獨立的資料目錄，WebView 只能呼叫目前應用程式的操作。
pub(crate) mod agenda;
mod availability;
mod icalendar;
use anyhow::{Context, Result, bail, ensure};
use chrono::{NaiveDate, NaiveTime, Utc};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    collections::HashSet,
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
};
use tempfile::NamedTempFile;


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

#[derive(Clone, PartialEq, Serialize, Deserialize)]
struct Event {
    id: String,
    date: String,
    time: String,
    #[serde(default, skip_serializing_if = "String::is_empty")]
    end: String,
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
    #[serde(default)]
    same_start: bool,
    #[serde(default)]
    overlaps: bool,
}

fn valid_calendar_date(value: &str) -> bool {
    value.len() == 10 && NaiveDate::parse_from_str(value, "%Y-%m-%d").is_ok()
}

// 先比對整份日曆，再套用分類、搜尋與分頁，避免漏掉另一分類的行程。
fn conflict_ids(events: &[Event]) -> (HashSet<String>, HashSet<String>) {
    let mut timed: Vec<_> = events.iter().filter(|e| !e.time.is_empty()).collect();
    timed.sort_unstable_by_key(|e| (&e.date, &e.time));
    let mut same = HashSet::new();
    let mut overlaps = HashSet::new();
    let mut longest: Option<&Event> = None;
    // 同時開始的行程必相鄰。其餘只須追蹤同日結束最晚的一筆，
    // 因為其他尚未結束的區間已與它重疊。結束端點不包含在內。
    for (i, event) in timed.iter().copied().enumerate() {
        if i > 0 {
            let prev = timed[i - 1];
            if prev.date == event.date && prev.time == event.time {
                same.insert(prev.id.clone());
                same.insert(event.id.clone());
            }
        }
        if let Some(prev) = longest
            && prev.date == event.date
            && prev.end > event.time
        {
            overlaps.insert(prev.id.clone());
            overlaps.insert(event.id.clone());
            if prev.end >= event.end {
                continue;
            }
        }
        longest = Some(event);
    }
    overlaps.extend(same.iter().cloned());
    (same, overlaps)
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
    let matches = (query.same_start || query.overlaps).then(|| {
        let (same, overlaps) = conflict_ids(events);
        if query.same_start { same } else { overlaps }
    });
    events.retain(|event| {
        matches.as_ref().is_none_or(|ids| ids.contains(&event.id))
            && query.from.as_ref().is_none_or(|from| &event.date >= from)
            && query.to.as_ref().is_none_or(|to| &event.date <= to)
            && query.category.is_none_or(|id| event.category == id)
            && (text.is_empty() || event.title.to_lowercase().contains(&text))
    });
    events.sort_by(|a, b| (&a.date, &a.time, &a.title).cmp(&(&b.date, &b.time, &b.title)));
    Ok(())
}

fn calendar_zone(name: &str) -> Result<jiff::tz::TimeZone> {
    ensure!(
        name.len() <= 128 && !name.chars().any(char::is_control),
        "時區名稱無效"
    );
    crate::world_time::resolve(name)
}

fn valid_clock(value: &str) -> bool {
    value.len() == 5
        && value.as_bytes()[2] == b':'
        && NaiveTime::parse_from_str(value, "%H:%M").is_ok()
        && value
            .bytes()
            .enumerate()
            .all(|(i, b)| i == 2 || b.is_ascii_digit())
}

fn validate_event(event: &mut Event) -> Result<()> {
    event.title = event.title.trim().to_owned();
    ensure!(
        !event.title.is_empty()
            && event.title.chars().count() <= 120
            && !event.title.chars().any(char::is_control)
            && event.category < 4
            && valid_calendar_date(&event.date)
            && (event.time.is_empty() || valid_clock(&event.time))
            && (event.end.is_empty()
                || (!event.time.is_empty() && valid_clock(&event.end) && event.time < event.end)),
        "行程欄位無效"
    );
    Ok(())
}

const REPEAT_LIMIT: usize = 52;

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum Frequency {
    Daily,
    Weekly,
    Biweekly,
    Monthly,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Repeat {
    frequency: Frequency,
    count: usize,
}

// 每次都從原始日期推算，避免 1 月 31 日經過 2 月後偏移到 3 月 28 日。
fn append_events(events: &mut Vec<Event>, mut event: Event, repeat: Option<Repeat>) -> Result<()> {
    validate_event(&mut event)?;
    let count = repeat.as_ref().map_or(1, |rule| rule.count);
    ensure!(repeat.is_none() || (2..=REPEAT_LIMIT).contains(&count), "重複次數須為 2 至 {REPEAT_LIMIT} 次");
    ensure!(events.len() + count <= 2048, "行程已達上限");
    let start = NaiveDate::parse_from_str(&event.date, "%Y-%m-%d")?;
    for i in 0..count as u32 {
        let date = match repeat.as_ref().map(|rule| &rule.frequency) {
            None => Some(start),
            Some(Frequency::Daily) => start.checked_add_days(chrono::Days::new(i.into())),
            Some(Frequency::Weekly) => start.checked_add_days(chrono::Days::new(u64::from(i)*7)),
            Some(Frequency::Biweekly) => start.checked_add_days(chrono::Days::new(u64::from(i)*14)),
            Some(Frequency::Monthly) => start.checked_add_months(chrono::Months::new(i)),
        }.context("日期超出範圍")?;
        event.date = date.to_string();
        ensure!(valid_calendar_date(&event.date), "日期超出範圍");
        event.id = uuid::Uuid::new_v4().to_string();
        events.push(event.clone());
    }
    Ok(())
}

fn calendar(dir: &Path, request: &Value) -> Result<Value> {
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("calendar.lock"))?;
    let op = request["op"].as_str().unwrap_or_default();
    let tool = matches!(
        op,
        "calendar_query" | "calendar_availability" | "calendar_create" | "calendar_update" | "calendar_delete"
    );
    if tool {
        lock.try_lock().context("日曆忙碌中，請稍後再試")?;
    } else {
        lock.lock()?;
    }
    let path = dir.join("calendar.json");
    let mut events: Vec<Event> = load(&path)?;
    if tool {
        return agenda::apply(&path, events, op, request.clone());
    }
    if op == "save" && let Some(token) = request.get("revision")
        && token != &agenda::revision(&events)? {
        return Ok(json!({"error":"calendar_changed"}));
    }
    if matches!(op, "save" | "delete")
        && let Some(previous) = request.get("previous")
    {
        let previous: Event = serde_json::from_value(previous.clone())?;
        let id = if op == "save" {
            &request["event"]["id"]
        } else {
            &request["id"]
        };
        if id != &previous.id || !events.contains(&previous) {
            return Ok(json!({"error":"calendar_changed"}));
        }
    }
    match request["op"].as_str() {
        Some("list") => {}
        Some("query") => query_events(&mut events, request)?,
        Some("save") => {
            let mut event: Event = serde_json::from_value(request["event"].clone())?;
            if event.id.is_empty() {
                let repeat = request.get("repeat").cloned().map(serde_json::from_value).transpose()?;
                ensure!(repeat.is_none() || request.get("revision").is_some(), "重複新增需要日曆版本");
                append_events(&mut events, event, repeat)?;
            } else {
                ensure!(request.get("repeat").is_none(), "僅限新增行程時重複");
                validate_event(&mut event)?;
                let existing = events
                    .iter_mut()
                    .find(|e| e.id == event.id)
                    .context("找不到行程")?;
                if request["event"].get("end").is_none() && !event.time.is_empty() {
                    event.end.clone_from(&existing.end);
                    validate_event(&mut event)?;
                }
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
    if op == "query" {
        return Ok(json!({"events":events}));
    }
    let (same, overlaps) = conflict_ids(&events);
    Ok(json!({"events":events,"repeat_limit":REPEAT_LIMIT,"revision":agenda::revision(&events)?,"same_start_ids":same,"overlap_ids":overlaps}))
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

fn read_request() -> Result<Value> {
    let mut input = Vec::new();
    io::stdin().take(4097).read_to_end(&mut input)?;
    ensure!(input.len() <= 4096, "要求過長");
    Ok(serde_json::from_slice(&input)?)
}

pub fn export_ics(path: Option<&Path>) -> Result<()> {
    icalendar::output(read_request()?, path)
}

pub fn run(is_weather: bool) -> Result<()> {
    let request = read_request()?;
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

#[cfg(test)]
#[test]
fn calendar_overlap_sweep_matches_pairwise_comparison() {
    // 枚舉三筆行程的排列，涵蓋巢狀、接續、部分交疊、單點和跨日。
    let slots = [
        ("", ""),
        ("08:00", ""),
        ("08:00", "09:00"),
        ("08:00", "12:00"),
        ("09:00", ""),
        ("09:00", "10:00"),
        ("09:00", "13:00"),
        ("10:00", "11:00"),
        ("12:00", ""),
        ("12:00", "14:00"),
    ];
    for mut code in 0..(slots.len() * 2).pow(3) {
        let events: Vec<_> = (0..3)
            .map(|i| {
                let (time, end) = slots[code % slots.len()];
                let date = format!("2028-03-0{}", 1 + (code / slots.len()) % 2);
                code /= slots.len() * 2;
                Event {
                    id: i.to_string(),
                    date,
                    time: time.into(),
                    end: end.into(),
                    title: String::new(),
                    category: 0,
                }
            })
            .collect();
        let (same, overlaps) = conflict_ids(&events);
        for e in &events {
            let mut peers = events.iter().filter(|other| {
                other.id != e.id
                    && e.date == other.date
                    && !e.time.is_empty()
                    && !other.time.is_empty()
            });
            assert_eq!(
                same.contains(&e.id),
                peers.clone().any(|o| o.time == e.time)
            );
            assert_eq!(
                overlaps.contains(&e.id),
                peers.any(|o| o.time == e.time
                    || (o.time < e.time && e.time < o.end)
                    || (e.time < o.time && o.time < e.end))
            );
        }
    }
}
