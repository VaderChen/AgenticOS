//! 只匯入本機日曆能完整表示的日期、時間和標題。預覽與寫入共用解析及去重。
use super::{Event, agenda, calendar_zone, conflict_ids, save, validate_event};
use anyhow::{Context, Result, bail, ensure};
use chrono::NaiveDate;
use jiff::{civil::DateTime, tz::TimeZone};
use serde::Deserialize;
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{collections::HashSet, fs::File, io::Read, os::unix::fs::OpenOptionsExt, path::Path};
use uuid::Uuid;

const MAX_SOURCE: usize = 64 * 1024;
const MAX_EVENTS: usize = 128;
pub(super) const REQUEST_LIMIT: usize = 160 * 1024;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Input {
    op: String,
    icalendar: String,
    #[serde(default)]
    category: u8,
    calendar_zone: Option<String>,
    revision: Option<String>,
    preview: Option<String>,
    indices: Option<Vec<usize>>,
}

pub(super) fn read_file(path: &Path) -> Result<String> {
    ensure!(
        path.is_absolute()
            && path
                .extension()
                .is_some_and(|s| s.eq_ignore_ascii_case("ics")),
        "請提供 .ics 絕對路徑"
    );
    let file = File::options()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    ensure!(file.metadata()?.is_file(), "請選取一般檔案");
    let mut text = String::new();
    file.take(MAX_SOURCE as u64 + 1).read_to_string(&mut text)?;
    ensure!(text.len() <= MAX_SOURCE, "日曆檔超過 64 KiB");
    Ok(text)
}

// RFC 5545 §3.1。只移除續行開頭的一個空白。巢狀提醒、附件與時區定義不當作行程欄位。
fn components(source: &str) -> Result<Vec<Vec<String>>> {
    ensure!(
        source.len() <= MAX_SOURCE && !source.contains('\0'),
        "日曆文字無效或過長"
    );
    let mut lines: Vec<String> = Vec::new();
    for line in source.trim_start_matches('\u{feff}').lines() {
        ensure!(!line.contains('\r'), "日曆換行無效");
        if let Some(rest) = line.strip_prefix([' ', '\t']) {
            lines.last_mut().context("日曆續行無效")?.push_str(rest);
        } else if !line.is_empty() {
            lines.push(line.to_owned());
        }
    }
    let mut stack = Vec::new();
    let mut events = Vec::new();
    let (mut root, mut version) = (false, false);
    let mut cancelled = false;
    for line in lines {
        let (name, value) = line.split_once(':').context("日曆缺少欄位分隔符號")?;
        match name.to_ascii_uppercase().as_str() {
            "BEGIN" => {
                let kind = value.to_ascii_uppercase();
                ensure!(stack.len() < 8 && !kind.is_empty(), "日曆結構無效");
                if stack.is_empty() {
                    ensure!(!root && kind == "VCALENDAR", "需有一份 VCALENDAR");
                    root = true;
                } else if kind == "VEVENT" {
                    ensure!(
                        stack.len() == 1 && events.len() < MAX_EVENTS,
                        "行程結構無效或超過 128 筆"
                    );
                    events.push(Vec::new());
                } else {
                    ensure!(kind != "VCALENDAR", "日曆巢狀結構無效");
                }
                stack.push(kind);
            }
            "END" => ensure!(
                stack.pop().as_deref() == Some(value.to_ascii_uppercase().as_str()),
                "日曆區段不符"
            ),
            _ if stack.is_empty() => bail!("欄位不在日曆內"),
            "VERSION" if stack.len() == 1 => {
                ensure!(!version && value == "2.0", "請提供 iCalendar 2.0");
                version = true;
            }
            "METHOD" if stack.len() == 1 => {
                if value.eq_ignore_ascii_case("CANCEL") {
                    cancelled = true;
                } else {
                    ensure!(
                        matches!(value.to_ascii_uppercase().as_str(), "PUBLISH" | "REQUEST"),
                        "不支援此邀請類型"
                    );
                }
            }
            _ if stack.len() == 2 && stack[1] == "VEVENT" => events.last_mut().unwrap().push(line),
            _ => {}
        }
    }
    ensure!(
        version && stack.is_empty() && !events.is_empty(),
        "日曆不完整或沒有行程"
    );
    if cancelled {
        for row in &mut events {
            row.push("STATUS:CANCELLED".into());
        }
    }
    Ok(events)
}

type Parsed<T> = std::result::Result<T, &'static str>;

struct When {
    date: String,
    time: String,
    absolute: bool,
}

fn when(params: &[&str], raw: &str, target: Option<&TimeZone>) -> Parsed<When> {
    let (mut kind, mut zone) = (None, None);
    for param in params {
        let (key, value) = param.split_once('=').ok_or("invalid")?;
        let value = value
            .strip_prefix('"')
            .and_then(|s| s.strip_suffix('"'))
            .unwrap_or(value);
        match key.to_ascii_uppercase().as_str() {
            "VALUE" if kind.is_none() => kind = Some(value.to_ascii_uppercase()),
            "TZID" if zone.is_none() => zone = Some(value),
            _ => return Err("unsupported"),
        }
    }
    if kind.as_deref() == Some("DATE") {
        if zone.is_some() || raw.len() != 8 || !raw.bytes().all(|c| c.is_ascii_digit()) {
            return Err("invalid");
        }
        let date = NaiveDate::parse_from_str(raw, "%Y%m%d").map_err(|_| "invalid")?;
        return Ok(When {
            date: date.to_string(),
            time: String::new(),
            absolute: false,
        });
    }
    let utc = raw.ends_with(['Z', 'z']);
    let body = if utc { &raw[..raw.len() - 1] } else { raw };
    if (utc && zone.is_some())
        || kind.as_deref().is_some_and(|s| s != "DATE-TIME")
        || body.len() != 15
        || !body.bytes().enumerate().all(|(i, c)| {
            if i == 8 {
                c == b'T' || c == b't'
            } else {
                c.is_ascii_digit()
            }
        })
    {
        return Err("invalid");
    }
    if !body.ends_with("00") {
        return Err("seconds");
    }
    let dt =
        DateTime::strptime("%Y%m%dT%H%M%S", body.to_ascii_uppercase()).map_err(|_| "invalid")?;
    let absolute = utc || zone.is_some();
    let local = if absolute {
        let target = target.ok_or("zone_required")?;
        let source = match zone {
            Some(id) => calendar_zone(id).map_err(|_| "invalid_zone")?,
            None => TimeZone::UTC,
        };
        let stamp = source
            .to_ambiguous_timestamp(dt)
            .unambiguous()
            .map_err(|_| "dst")?;
        let local = stamp.to_zoned(target.clone()).datetime();
        // 本機格式無法表示重複時段的第一次和第二次。
        target
            .to_ambiguous_timestamp(local)
            .unambiguous()
            .map_err(|_| "dst")?;
        local
    } else {
        dt
    };
    Ok(When {
        date: local.date().to_string(),
        time: local.strftime("%H:%M").to_string(),
        absolute,
    })
}

fn title(raw: &str) -> Parsed<String> {
    let mut chars = raw.chars();
    let mut text = String::new();
    while let Some(c) = chars.next() {
        if c != '\\' {
            text.push(c);
            continue;
        }
        text.push(match chars.next() {
            Some(c @ ('\\' | ';' | ',')) => c,
            Some('n' | 'N') => ' ',
            _ => return Err("invalid"),
        });
    }
    Ok(text)
}

// 延用自己匯出的識別碼。外來 UID 只保留穩定的本機 UUID，後續變更不覆寫已有行程。
fn identity(uid: &str) -> String {
    if let Some(id) = uid
        .strip_suffix("@agenticos.local")
        .and_then(|s| Uuid::parse_str(s).ok())
    {
        return id.to_string();
    }
    let digest = Sha256::new()
        .chain_update(b"AgenticOS/icalendar/uid\0")
        .chain_update(uid)
        .finalize();
    let mut bytes = [0; 16];
    bytes.copy_from_slice(&digest[..16]);
    uuid::Builder::from_custom_bytes(bytes)
        .into_uuid()
        .to_string()
}

fn event(lines: &[String], target: Option<&TimeZone>, category: u8) -> Parsed<Event> {
    let (mut start, mut end, mut summary, mut uid) = (None, None, None, None);
    let mut seen = HashSet::new();
    for line in lines {
        let (header, value) = line.split_once(':').ok_or("invalid")?;
        let mut parts = header.split(';');
        let key = parts.next().unwrap().to_ascii_uppercase();
        match key.as_str() {
            "RRULE" | "RDATE" | "EXRULE" | "EXDATE" | "RECURRENCE-ID" => return Err("recurrence"),
            "DURATION" => return Err("duration"),
            "UID" | "DTSTART" | "DTEND" | "STATUS" | "SUMMARY" => {}
            _ => continue,
        }
        if !seen.insert(key.clone()) {
            return Err("invalid");
        }
        let params = parts.collect::<Vec<_>>();
        match key.as_str() {
            "STATUS" if value.eq_ignore_ascii_case("CANCELLED") => return Err("cancelled"),
            "UID" if value.trim().is_empty() || value.chars().any(char::is_control) => {
                return Err("invalid");
            }
            "UID" => uid = Some(value),
            "DTSTART" => start = Some(when(&params, value, target)?),
            "DTEND" => end = Some(when(&params, value, target)?),
            "SUMMARY" => {
                if params
                    .iter()
                    .any(|s| s.to_ascii_uppercase().starts_with("ENCODING="))
                {
                    return Err("unsupported");
                }
                summary = Some(title(value)?);
            }
            _ => {}
        }
    }
    let start = start.ok_or("invalid")?;
    if let Some(end) = &end {
        if start.absolute != end.absolute || start.time.is_empty() != end.time.is_empty() {
            return Err("invalid");
        }
        if start.time.is_empty() {
            let next = NaiveDate::parse_from_str(&start.date, "%Y-%m-%d")
                .ok()
                .and_then(|d| d.succ_opt())
                .ok_or("invalid")?;
            if end.date != next.to_string() {
                return Err("multi_day");
            }
        } else if start.date != end.date {
            return Err("multi_day");
        }
    }
    let mut event = Event {
        id: uid.map(identity).unwrap_or_default(),
        title: summary.ok_or("invalid")?,
        date: start.date,
        time: start.time,
        end: end.map(|e| e.time).unwrap_or_default(),
        category,
    };
    validate_event(&mut event).map_err(|_| "invalid")?;
    Ok(event)
}

fn key(e: &Event) -> (&str, &str, &str, &str) {
    (&e.date, &e.time, &e.end, &e.title)
}

pub(super) fn apply(path: &Path, mut events: Vec<Event>, request: &Value) -> Result<Value> {
    let input: Input = serde_json::from_value(request.clone())?;
    let write = input.op == "calendar_import";
    ensure!(input.category < 4, "行程分類無效");
    if !write {
        ensure!(
            input.op == "calendar_import_preview"
                && input.indices.is_none()
                && input.preview.is_none()
                && input.revision.is_none(),
            "預覽不接受寫入欄位"
        );
    }
    let zone = match input
        .calendar_zone
        .as_deref()
        .map(calendar_zone)
        .transpose()
    {
        Ok(zone) => zone,
        Err(_) => return Ok(json!({"error":"invalid_zone"})),
    };
    let revision = agenda::revision(&events)?;
    let token = format!(
        "{:x}",
        Sha256::digest(serde_json::to_vec(&(
            &input.icalendar,
            &input.calendar_zone,
            input.category
        ))?)
    );
    if write {
        ensure!(
            input.revision.is_some() && input.preview.is_some(),
            "請先預覽並提供 revision、preview"
        );
        if input.revision.as_deref() != Some(&revision) {
            return Ok(json!({"error":"calendar_changed"}));
        }
        if input.preview.as_deref() != Some(&token) {
            return Ok(json!({"error":"source_changed"}));
        }
    }
    let components = components(&input.icalendar)?;
    let mut ids: HashSet<String> = events.iter().map(|e| e.id.clone()).collect();
    let mut occupied: HashSet<_> = events.iter().map(key).collect();
    let mut candidates = Vec::new();
    let mut rows = Vec::new();
    let parsed: Vec<_> = components
        .iter()
        .map(|lines| event(lines, zone.as_ref(), input.category))
        .collect();
    for (n, entry) in parsed.iter().enumerate() {
        let index = n + 1;
        let e = match entry {
            Ok(e) => e,
            Err(reason) => {
                rows.push(json!({"index":index,"status":"skipped","reason":reason}));
                continue;
            }
        };
        let duplicate = (!e.id.is_empty() && !ids.insert(e.id.clone())) || !occupied.insert(key(e));
        let mut row = json!({"index":index,"title":e.title,"date":e.date,"time":e.time,"end":e.end,
                           "status":if duplicate {"duplicate"}else{"ready"}});
        if !duplicate {
            let mut next = e.clone();
            if next.id.is_empty() {
                next.id = Uuid::new_v4().to_string();
            }
            row["overlap"] = json!(false);
            candidates.push((index, next));
        }
        rows.push(row);
    }
    let capacity = 2048usize.saturating_sub(events.len());
    if !write {
        let previous = events.len();
        events.extend(candidates.iter().map(|(_, e)| e.clone()));
        let (_, overlap) = conflict_ids(&events);
        for (index, e) in &candidates {
            rows[index - 1]["overlap"] = json!(overlap.contains(&e.id));
        }
        return Ok(
            json!({"revision":revision,"preview":token,"rows":rows,"ready":candidates.len(),
                         "capacity":capacity,"existing":previous}),
        );
    }
    let indices = input.indices.context("請提供勾選的 indices")?;
    let chosen: HashSet<usize> = indices.iter().copied().collect();
    ensure!(
        !chosen.is_empty() && chosen.len() == indices.len(),
        "請選擇不重複的行程"
    );
    ensure!(chosen.len() <= capacity, "行程已達上限");
    let added: Vec<_> = candidates
        .into_iter()
        .filter(|(n, _)| chosen.contains(n))
        .map(|(_, e)| e)
        .collect();
    ensure!(
        added.len() == chosen.len(),
        "所選行程不存在、重複或無法匯入"
    );
    events.extend_from_slice(&added);
    let revision = agenda::revision(&events)?;
    save(path, &events)?;
    Ok(json!({"created":added.len(),"events":added,"revision":revision}))
}
