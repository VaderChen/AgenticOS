//! 日曆的分頁與條件寫入。版本比對及儲存都在日曆鎖內完成。
use super::{Event, calendar, data_dir, query_events, save, validate_event};
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::path::Path;


const PAGE: usize = 12;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Change {
    revision: String,
    id: Option<String>,
    event: Option<Fields>,
    copy_from: Option<CopySource>,
    repeat: Option<super::Repeat>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct CopySource {
    id: String,
    date: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Fields {
    title: String,
    date: String,
    time: String,
    end: Option<String>,
    category: u8,
}

pub(super) fn revision(events: &[Event]) -> Result<String> {
    let mut hash = Sha256::new();
    serde_json::to_writer(&mut hash, events)?;
    Ok(format!("{:x}", hash.finalize()))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Summary {
    locale: String,
    ids: Vec<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Export {
    ids: Vec<String>,
    calendar_zone: Option<String>,
    fold: Option<super::icalendar::Fold>,
}

// 摘要與匯出只取符合篩選的指定行程，沿用日曆順序。
fn selected_rows<'a>(events: &'a [Event], ids: &[String]) -> Result<Vec<&'a Event>> {
    ensure!((1..=12).contains(&ids.len()), "請選取 1 至 12 筆行程");
    let selected: std::collections::HashSet<_> = ids.iter().collect();
    ensure!(selected.len() == ids.len(), "行程不可重複");
    let rows: Vec<_> = events.iter().filter(|e| selected.contains(&e.id)).collect();
    ensure!(rows.len() == ids.len(), "所選行程不在查詢結果內");
    Ok(rows)
}

fn summary(events: &[Event], input: Value, current: &str) -> Result<Value> {
    let Summary { locale, ids } = serde_json::from_value(input)?;
    let (title, all_day, local) = match locale.as_str() {
        "zh-TW" => ("行程摘要", "全天", "時間以我的當地時間為準。"),
        "ja" => ("予定一覧", "終日", "時刻は送信者の現地時間です。"),
        "ko" => ("일정 요약", "종일", "보낸 사람의 현지 시간 기준입니다."),
        "en" => ("Agenda", "All day", "Times are in my local time."),
        _ => bail!("不支援的語言"),
    };
    let rows = selected_rows(events, &ids)?;
    let first = &rows[0].date;
    let last = &rows[rows.len() - 1].date;
    let mut subject = format!("{title} · {first}");
    if last != first {
        subject.push_str(&format!(" – {last}"));
    }
    let mut body = local.to_owned();
    let mut previous = "";
    for e in rows {
        if previous != e.date {
            body.push_str(&format!("\n\n{}", e.date));
            previous = &e.date;
        }
        let when = if e.time.is_empty() {
            all_day.to_owned()
        } else if e.end.is_empty() {
            e.time.clone()
        } else {
            format!("{}–{}", e.time, e.end)
        };
        body.push_str(&format!("\n{when} · {}", e.title));
    }
    let draft = crate::mailto::Draft { subject, body, ..Default::default() };
    // 郵件連結有長度限制，超長的多語文字仍保留完整草稿。
    let uri = crate::mailto::link(&serde_json::to_string(&draft)?).ok();
    Ok(json!({"draft":draft,"revision":current,"uri":uri}))
}

pub(super) fn apply(
    path: &Path,
    mut events: Vec<Event>,
    op: &str,
    mut request: Value,
) -> Result<Value> {
    let current = revision(&events)?;
    let fields = request.as_object_mut().context("日曆參數必須是物件")?;
    fields.remove("op");
    if matches!(op, "calendar_query" | "calendar_availability") {
        let offset = fields
            .remove("offset")
            .map(serde_json::from_value::<usize>)
            .transpose()?
            .unwrap_or(0);
        let token = fields.remove("revision");
        ensure!(offset == 0 || token.is_some(), "續查須提供 revision");
        let has_revision = token.is_some();
        if token.is_some_and(|v| v != current) {
            return Ok(json!({"error":"calendar_changed","hint":"日曆已變更，請從第一頁重新查詢"}));
        }
        if op == "calendar_availability" {
            // 版本一律以完整日曆計算，只略過查詢快照中的原行程。
            if let Some(id) = fields.remove("reschedule_id") {
                ensure!(has_revision, "改期查詢須提供 revision");
                let id = id.as_str().context("改期須提供行程識別碼")?;
                let index = events.iter().position(|event| event.id == id)
                    .context("找不到要改期的行程")?;
                events.swap_remove(index);
            }
            let proposal = fields.remove("proposal");
            let (slots, common_dates, zone) = super::availability::search(&events, request)?;
            if let Some(input) = proposal {
                ensure!(has_revision && offset == 0, "草稿須提供 revision 且不指定分頁");
                let mut result = super::availability::proposal(&slots, common_dates.as_deref(), zone.as_deref(), input)?;
                result["revision"] = json!(current);
                return Ok(result);
            }
            let total = slots.len();
            ensure!(offset <= total, "空檔查詢位置無效");
            let end = (offset + PAGE).min(total);
            let mut result = json!({"slots":slots.page(offset, PAGE),"total":total,"revision":current,
                "next_offset":(end<total).then_some(end)});
            if let Some(zone) = zone { result["calendar_zone"] = json!(zone); }
            if let Some(dates) = common_dates {
                result["common_dates"] = json!(dates);
            }
            return Ok(result);
        }
        let export = fields.remove("icalendar");
        let selection = fields.remove("summary");
        fields.insert("op".into(), json!("query"));
        query_events(&mut events, &request)?;
        if let Some(input) = export {
            ensure!(has_revision && offset == 0 && selection.is_none(), "日曆匯出須提供 revision，不可與摘要或分頁合用");
            let Export { ids, calendar_zone, fold } = serde_json::from_value(input)?;
            return super::icalendar::render(
                &selected_rows(&events, &ids)?, &current, calendar_zone.as_deref(), fold,
            );
        }
        if let Some(input) = selection {
            ensure!(has_revision && offset == 0, "行程摘要須提供 revision 且不指定分頁");
            return summary(&events, input, &current);
        }
        let total = events.len();
        ensure!(offset <= total, "日曆查詢位置無效");
        let end = (offset + PAGE).min(total);
        return Ok(
            json!({"events":&events[offset..end],"total":total,"revision":current,
                         "next_offset":(end<total).then_some(end)}),
        );
    }
    let change: Change = serde_json::from_value(request)?;
    if change.revision != current {
        return Ok(json!({"error":"calendar_changed","hint":"日曆已變更，請重新查詢並核對行程"}));
    }
    ensure!(change.repeat.is_none() || op == "calendar_create", "僅限新增行程時重複");
    let before = events.len();
    let fields = if let Some(source) = change.copy_from {
        ensure!(op == "calendar_create" && change.event.is_none(),
            "copy_from 限新增行程使用，且不可同時提供 event");
        let original = events.iter().find(|e| e.id == source.id).context("找不到來源行程")?;
        Some(Fields {
            title: original.title.clone(),
            date: source.date,
            time: original.time.clone(),
            end: Some(original.end.clone()),
            category: original.category,
        })
    } else {
        change.event
    };
    let index = if op == "calendar_create" {
        ensure!(change.id.is_none(), "新增時不可指定 id");
        None
    } else {
        let id = change.id.context("缺少行程識別碼")?;
        Some(
            events
                .iter()
                .position(|e| e.id == id)
                .context("找不到行程")?,
        )
    };
    let event = match op {
        "calendar_delete" => {
            ensure!(fields.is_none(), "刪除時不接受 event");
            events.remove(index.context("缺少行程識別碼")?)
        }
        "calendar_create" | "calendar_update" => {
            let Fields {
                title,
                date,
                time,
                end,
                category,
            } = fields.context("缺少行程")?;
            let id = index
                .map(|i| events[i].id.clone())
                .unwrap_or_default();
            let mut event = Event {
                id,
                title,
                date,
                end: end.unwrap_or_else(|| {
                    index
                        .filter(|_| !time.is_empty())
                        .map(|i| events[i].end.clone())
                        .unwrap_or_default()
                }),
                time,
                category,
            };
            if let Some(i) = index {
                validate_event(&mut event)?;
                events[i] = event.clone();
                event
            } else {
                super::append_events(&mut events, event, change.repeat)?;
                events[before].clone()
            }
        }
        _ => bail!("未知的日曆操作"),
    };
    let mut result =
        json!({"event":event,"revision":revision(&events)?,"deleted":op=="calendar_delete"});
    if events.len() > before + 1 {
        result["created"] = events[before..].iter()
            .map(|e| json!({"id":e.id,"date":e.date})).collect();
    }
    save(path, &events)?;
    Ok(result)
}

pub(crate) fn tool(name: &str, raw: &str) -> Result<Value> {
    ensure!(raw.len() <= 4096, "日曆參數過長");
    let mut request: Value = serde_json::from_str(raw)?;
    let fields = request.as_object_mut().context("日曆參數必須是物件")?;
    ensure!(!fields.contains_key("op"), "不接受自訂操作");
    fields.insert("op".into(), json!(name));
    ensure!(serde_json::to_vec(&request)?.len() <= 4096, "日曆要求過長");
    // 系統服務以桌面帳號存取，避免讀寫 root 的家目錄。
    #[cfg(target_os = "linux")]
    if unsafe { libc::geteuid() } == 0 {
        let (mut command, _) = crate::desktop_account::command()?;
        command.arg("--calendar");
        let (status, output) = crate::process::bounded_output(
            &mut command,
            &serde_json::to_vec(&request)?,
            None,
            32 * 1024,
            Some(std::time::Instant::now() + std::time::Duration::from_secs(5)),
        )?;
        ensure!(status.success(), "日曆操作未完成，請核對參數並重新查詢");
        return Ok(serde_json::from_slice(&output)?);
    }
    calendar(&data_dir()?, &request)
}
