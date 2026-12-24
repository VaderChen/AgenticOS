//! 逐行讀取用量。訊息本文、工具參數與模型輸出都不需要留在報表中。
use super::Record;
use crate::models::prompt_usage::RoundUsage;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json, value::RawValue};
use std::collections::HashMap;
use std::io::{BufRead, Read};

const MAX_LINE: usize = 8 * 1024 * 1024;
const MAX_RECORDS: usize = 1_000_000;

#[derive(Clone, Copy, Default, Deserialize, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(super) enum Format {
    #[default]
    Mixed,
    CodexExec,
    ChatTrailer,
}

// 使用同一套用量換算規則，只為計量欄位配置空間。附帶的模型輸出或工具內容由解析器跳過。
struct Metrics(Value);

impl<'de> Deserialize<'de> for Metrics {
    fn deserialize<D: serde::Deserializer<'de>>(de: D) -> Result<Self, D::Error> {
        struct Pick;
        impl<'de> serde::de::Visitor<'de> for Pick {
            type Value = Metrics;

            fn expecting(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
                f.write_str("用量物件")
            }

            fn visit_map<A: serde::de::MapAccess<'de>>(
                self,
                mut map: A,
            ) -> Result<Metrics, A::Error> {
                let mut out = serde_json::Map::new();
                while let Some(k) = map.next_key::<String>()? {
                    match k.as_str() {
                        "input_tokens"
                        | "prompt_tokens"
                        | "output_tokens"
                        | "completion_tokens"
                        | "cached_input_tokens"
                        | "reasoning_output_tokens"
                        | "input_tokens_details"
                        | "prompt_tokens_details"
                        | "output_tokens_details"
                        | "completion_tokens_details" => {
                            out.insert(k, map.next_value()?);
                        }
                        _ => {
                            map.next_value::<serde::de::IgnoredAny>()?;
                        }
                    }
                }
                Ok(Metrics(Value::Object(out)))
            }
        }
        de.deserialize_map(Pick)
    }
}

fn read_usage(text: &str) -> Result<RoundUsage> {
    let data: Metrics =
        serde_json::from_str(text).map_err(|_| anyhow::anyhow!("用量欄位格式錯誤"))?;
    Ok(RoundUsage::from_compatible(&data.0))
}

// 各層只讀需要的欄位。先確認事件類別，再解析內層，以免建立整棵對話物件。
#[derive(Default, Deserialize)]
#[serde(default)]
struct Event<'a> {
    #[serde(rename = "type")]
    kind: Value,
    method: Value,
    #[serde(borrow)]
    params: Option<&'a RawValue>,
    #[serde(borrow)]
    payload: Option<&'a RawValue>,
    #[serde(borrow)]
    response: Option<&'a RawValue>,
    #[serde(rename = "tokenUsage")]
    token_usage: Value,
    #[serde(rename = "threadId")]
    thread: Value,
    model: Value,
    info: Value,
    context_size: Value,
    preflight_tokens: Value,
    #[serde(borrow)]
    usage: Option<&'a RawValue>,
    object: Value,
    #[serde(borrow)]
    choices: Option<&'a RawValue>,
    input_tokens: Value,
    prompt_tokens: Value,
}

fn event(text: &str) -> Result<Event<'_>> {
    // 不把含有對話內容的原始資料放進錯誤或診斷中。
    ensure!(text.starts_with('{'), "每筆事件須為 JSON 物件");
    serde_json::from_str(text).map_err(|_| anyhow::anyhow!("事件 JSON 格式錯誤"))
}

#[derive(Default)]
struct Log {
    format: Format,
    failed: usize,
    current_model: Value,
    totals: HashMap<String, (u64, u64)>,
    events: usize,
    duplicates: usize,
    records: usize,
}

impl Log {
    // 只比對同一執行緒的上一個累計值。連續兩次用量相同仍可能是不同推論。
    fn duplicate(&mut self, key: &str, total: &Value, camel: bool) -> Result<bool> {
        ensure!(key.len() <= 256, "執行緒識別碼過長");
        let (input, output) = if camel {
            ("inputTokens", "outputTokens")
        } else {
            ("input_tokens", "output_tokens")
        };
        let (Some(a), Some(b)) = (total[input].as_u64(), total[output].as_u64()) else {
            self.totals.remove(key);
            return Ok(false);
        };
        ensure!(a < (1u64 << 53) && b < (1u64 << 53), "累計用量超出範圍");
        if let Some(last) = self.totals.get_mut(key) {
            if *last == (a, b) {
                self.duplicates += 1;
                return Ok(true);
            }
            *last = (a, b);
        } else {
            ensure!(self.totals.len() < 128, "最多支援 128 個執行緒");
            self.totals.insert(key.to_owned(), (a, b));
        }
        Ok(false)
    }

    fn extract(&mut self, text: &str) -> Result<Option<Record>> {
        let mut e = event(text)?;
        self.events += 1;
        let kind = e.kind.as_str().unwrap_or_default();
        // 同一份記錄可能同時有單次推論與整回合總量，先選來源以免重複計費。
        if self.format != Format::Mixed {
            let turn = self.format == Format::CodexExec;
            if turn {
                self.failed += usize::from(kind == "turn.failed");
                if kind != "turn.completed" {
                    return Ok(None);
                }
            } else if e.object != "chat.completion.chunk"
                || !e.choices.is_some_and(|raw| {
                    raw.get()
                        .strip_prefix('[')
                        .and_then(|s| s.strip_suffix(']'))
                        .is_some_and(|s| s.trim().is_empty())
                })
            {
                return Ok(None);
            }
            let Some(usage) = e.usage else {
                return Ok(None);
            };
            return Ok(Some(Record {
                usage: read_usage(usage.get())?,
                model: e.model,
                window: if turn { None } else { e.context_size.as_u64() },
                estimate: if turn {
                    Value::Null
                } else {
                    e.preflight_tokens
                },
            }));
        }
        if kind == "session_meta" {
            self.current_model = Value::Null;
            self.totals.remove("rollout");
            return Ok(None);
        }
        if kind == "turn_context" {
            let model = e
                .payload
                .map(|p| event(p.get()))
                .transpose()?
                .unwrap_or_default()
                .model;
            ensure!(
                model.is_null()
                    || model
                        .as_str()
                        .is_some_and(|s| s.len() <= 128 && !s.contains(char::is_control)),
                "模型名稱無效"
            );
            self.current_model = model;
            return Ok(None);
        }
        // 多數片段只有文字或工具狀態。確定這次需要統計才配置輸出物件。
        let mut model = e.model.take();
        let estimate = e.preflight_tokens.take();
        let window = e.context_size.take();
        let mut window = window.as_u64();
        let usage;
        if kind == "event_msg" || kind == "token_count" {
            let envelope = if kind == "event_msg" {
                let Some(payload) = e.payload else {
                    return Ok(None);
                };
                event(payload.get())?
            } else {
                e
            };
            if envelope.kind != "token_count" || envelope.info["last_token_usage"].is_null() {
                return Ok(None);
            }
            if self.duplicate("rollout", &envelope.info["total_token_usage"], false)? {
                return Ok(None);
            }
            if model.is_null() {
                model = self.current_model.clone();
            }
            usage = RoundUsage::from_compatible(&envelope.info["last_token_usage"]);
            window = envelope.info["model_context_window"].as_u64();
        } else if e.method == "thread/tokenUsage/updated"
            || !e.token_usage.is_null()
            || (e.method.is_null() && e.params.is_some())
        {
            let details = if let Some(params) = e.params.filter(|p| p.get().starts_with('{')) {
                event(params.get())?
            } else {
                e
            };
            if details.token_usage["last"].is_null() {
                return Ok(None);
            }
            let id = details.thread.as_str().unwrap_or_default();
            ensure!(id.len() <= 252, "執行緒識別碼過長");
            if self.duplicate(&format!("app/{id}"), &details.token_usage["total"], true)? {
                return Ok(None);
            }
            (usage, window) = super::app_usage(&details.token_usage);
        } else if matches!(kind, "response.completed" | "response.incomplete")
            || (kind.is_empty() && e.response.is_some())
        {
            let Some(response) = e.response.filter(|p| p.get().starts_with('{')) else {
                return Ok(None);
            };
            let data = event(response.get())?;
            let Some(raw) = data.usage else {
                return Ok(None);
            };
            if model.is_null() {
                model = data.model;
            }
            usage = read_usage(raw.get())?;
        } else if !e.method.is_null() || !kind.is_empty() {
            // turn.completed 僅在指定整回合統計時讀取。
            return Ok(None);
        } else if let Some(raw) = e.usage {
            usage = read_usage(raw.get())?;
        } else if !e.input_tokens.is_null() || !e.prompt_tokens.is_null() {
            usage = read_usage(text)?;
        } else {
            return Ok(None);
        }
        Ok(Some(Record {
            usage,
            window,
            estimate,
            model,
        }))
    }
}

pub(super) fn scan(
    reader: &mut dyn BufRead,
    format: Format,
    mut record: impl FnMut(&super::Record) -> Result<()>,
) -> Result<Value> {
    let mut log = Log {
        format,
        ..Log::default()
    };
    let mut line = Vec::new();
    for n in 1usize.. {
        line.clear();
        if (&mut *reader)
            .take(MAX_LINE as u64 + 2)
            .read_until(b'\n', &mut line)?
            == 0
        {
            break;
        }
        if line.last() == Some(&b'\n') {
            line.pop();
        }
        if line.last() == Some(&b'\r') {
            line.pop();
        }
        ensure!(line.len() <= MAX_LINE, "第 {n} 行超過 8 MiB");
        let text = std::str::from_utf8(&line).with_context(|| format!("第 {n} 行不是 UTF-8"))?;
        // 多個檔案或 gzip 區段接在同一管線時，新的檔案也可能帶有 BOM。
        let text = text.trim_start_matches('\u{feff}').trim();
        if text.is_empty()
            || [":", "event:", "id:", "retry:"]
                .iter()
                .any(|p| text.starts_with(p))
        {
            continue;
        }
        let text = text.strip_prefix("data:").unwrap_or(text).trim();
        if text.is_empty() || text == "[DONE]" {
            continue;
        }
        let location = || format!("第 {n} 行");
        if let Some(row) = log.extract(text).with_context(location)? {
            ensure!(log.records < MAX_RECORDS, "最多統計一百萬筆用量");
            record(&row).with_context(location)?;
            log.records += 1;
        }
    }
    ensure!(log.records > 0, "沒有可統計的逐次用量");
    let mut stats = json!({"events":log.events,"duplicates":log.duplicates,
        "skipped":log.events-log.records-log.duplicates});
    if format != Format::Mixed {
        stats["event_format"] = json!(format);
    }
    if log.failed > 0 {
        stats["failed_turns"] = json!(log.failed);
    }
    Ok(stats)
}
