//! 日曆的分頁與條件寫入。版本比對及儲存都在日曆鎖內完成。
use super::{Event, calendar, data_dir, query_events, save, validate_event};
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::path::Path;
use uuid::Uuid;

const PAGE: usize = 12;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Change {
    revision: String,
    id: Option<String>,
    event: Option<Fields>,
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
        if token.is_some_and(|v| v != current) {
            return Ok(json!({"error":"calendar_changed","hint":"日曆已變更，請從第一頁重新查詢"}));
        }
        if op == "calendar_availability" {
            let slots = super::availability::search(&events, request)?;
            let total = slots.len();
            ensure!(offset <= total, "空檔查詢位置無效");
            let end = (offset + PAGE).min(total);
            return Ok(
                json!({"slots":&slots[offset..end],"total":total,"revision":current,
                "next_offset":(end<total).then_some(end)}),
            );
        }
        fields.insert("op".into(), json!("query"));
        query_events(&mut events, &request)?;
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
    let index = if op == "calendar_create" {
        ensure!(change.id.is_none(), "新增時不可指定 id");
        ensure!(events.len() < 2048, "行程已達上限");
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
            ensure!(change.event.is_none(), "刪除時不接受 event");
            events.remove(index.context("缺少行程識別碼")?)
        }
        "calendar_create" | "calendar_update" => {
            let Fields {
                title,
                date,
                time,
                end,
                category,
            } = change.event.context("缺少行程")?;
            let id = index
                .map(|i| events[i].id.clone())
                .unwrap_or_else(|| Uuid::new_v4().to_string());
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
            validate_event(&mut event)?;
            if let Some(i) = index {
                events[i] = event.clone()
            } else {
                events.push(event.clone())
            }
            event
        }
        _ => bail!("未知的日曆操作"),
    };
    let result =
        json!({"event":event,"revision":revision(&events)?,"deleted":op=="calendar_delete"});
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
