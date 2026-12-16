//! 預設保留鐘面時間，指定日曆時區時將定時行程轉為 UTC。不發送邀請。
use super::{Event, Utc, validate_event};
use anyhow::{Context, Result, ensure};
use jiff::{civil::DateTime, tz::AmbiguousOffset};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Write};
use std::path::Path;
use tempfile::NamedTempFile;

// RFC 5545 §3.1。續行的空格也計入 75 個位元組。
fn line(out: &mut String, value: &str) {
    let mut bytes = 0;
    for c in value.chars() {
        if bytes + c.len_utf8() > 75 {
            out.push_str("\r\n ");
            bytes = 1;
        }
        out.push(c);
        bytes += c.len_utf8();
    }
    out.push_str("\r\n");
}

#[derive(Clone, Copy, Deserialize)]
#[serde(rename_all = "lowercase")]
pub(super) enum Fold {
    Earlier,
    Later,
}

pub(super) fn render(
    rows: &[&Event],
    current: &str,
    calendar_zone: Option<&str>,
    fold: Option<Fold>,
) -> Result<Value> {
    ensure!(
        calendar_zone.is_some() || fold.is_none(),
        "指定 fold 時須提供 calendar_zone"
    );
    let zone = if let Some(name) = calendar_zone {
        let Ok(zone) = super::calendar_zone(name) else {
            return Ok(json!({"error":"invalid_zone"}));
        };
        Some(zone)
    } else {
        None
    };
    let stamp = Utc::now().format("DTSTAMP:%Y%m%dT%H%M%SZ").to_string();
    let mut out = String::new();
    for header in [
        "BEGIN:VCALENDAR",
        "VERSION:2.0",
        "PRODID:-//AgenticOS//Calendar//EN",
    ] {
        line(&mut out, header);
    }
    for event in rows {
        let mut e = (*event).clone();
        validate_event(&mut e)?;
        let id = uuid::Uuid::parse_str(&e.id)?;
        line(&mut out, "BEGIN:VEVENT");
        line(&mut out, &format!("UID:{id}@agenticos.local"));
        line(&mut out, &stamp);
        let date = e.date.replace('-', "");
        if e.time.is_empty() {
            // 單一日期且沒有 DTEND 時涵蓋該日。
            line(&mut out, &format!("DTSTART;VALUE=DATE:{date}"));
        } else {
            for (key, clock) in [("DTSTART", &e.time), ("DTEND", &e.end)] {
                if clock.is_empty() {
                    continue;
                }
                // 分別換算起訖，不能假設同一天的 UTC 偏移固定。
                let value = if let Some(zone) = &zone {
                    let local =
                        DateTime::strptime("%Y-%m-%dT%H:%M", format!("{}T{clock}", e.date))?;
                    let candidate = zone.to_ambiguous_timestamp(local);
                    let problem = |error: &str| {
                        json!({
                            "error":error,"id":id.to_string(),"date":e.date,"time":clock,"field":key
                        })
                    };
                    let instant = match candidate.offset() {
                        AmbiguousOffset::Gap { .. } => return Ok(problem("nonexistent_time")),
                        AmbiguousOffset::Fold { .. } => match fold {
                            None => return Ok(problem("ambiguous_time")),
                            Some(Fold::Earlier) => candidate.earlier()?,
                            Some(Fold::Later) => candidate.later()?,
                        },
                        AmbiguousOffset::Unambiguous { .. } => candidate.unambiguous()?,
                    };
                    instant.strftime("%Y%m%dT%H%M%SZ").to_string()
                } else {
                    format!("{date}T{}00", clock.replace(':', ""))
                };
                line(&mut out, &format!("{key}:{value}"));
            }
        }
        let mut title = String::from("SUMMARY:");
        for c in e.title.chars() {
            if matches!(c, '\\' | ',' | ';') {
                title.push('\\');
            }
            title.push(c);
        }
        line(&mut out, &title);
        line(&mut out, "END:VEVENT");
    }
    line(&mut out, "END:VCALENDAR");
    Ok(json!({"revision":current,"count":rows.len(),"icalendar":out}))
}

pub(super) fn output(request: Value, path: Option<&Path>) -> Result<()> {
    ensure!(request.get("icalendar").is_some(), "請提供 icalendar.ids");
    let result = super::agenda::tool("calendar_query", &serde_json::to_string(&request)?)?;
    if let Some(error) = result["error"].as_str() {
        if path.is_some() {
            serde_json::to_writer(io::stdout().lock(), &result)?;
            return Ok(());
        }
        anyhow::bail!(
            "日曆匯出失敗 {error} {} {}",
            result["date"].as_str().unwrap_or(""),
            result["time"].as_str().unwrap_or("")
        );
    }
    let data = result["icalendar"]
        .as_str()
        .context("日曆已變更，請重新查詢")?;
    if let Some(path) = path {
        ensure!(
            path.is_absolute()
                && path
                    .extension()
                    .is_some_and(|ext| ext.eq_ignore_ascii_case("ics")),
            "請指定 .ics 絕對路徑"
        );
        let mut tmp = NamedTempFile::new_in(path.parent().context("無效路徑")?)?;
        tmp.write_all(data.as_bytes())?;
        tmp.as_file().sync_all()?;
        if let Err(error) = tmp.persist_noclobber(path) {
            if error.error.kind() == io::ErrorKind::AlreadyExists {
                serde_json::to_writer(io::stdout().lock(), &json!({"error":"exists"}))?;
                return Ok(());
            }
            return Err(error.error.into());
        }
        serde_json::to_writer(
            io::stdout().lock(),
            &json!({"saved":true,"count":result["count"]}),
        )?;
    } else {
        io::stdout().lock().write_all(data.as_bytes())?;
    }
    Ok(())
}
