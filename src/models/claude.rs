//! 將共用對話與工具紀錄轉成 Claude Messages API 格式。
use crate::{
    models::auth::json_body,
    models::prompt_usage::{OutputUsage, RoundUsage},
    fault,
    http::{Http, JsonEvents},
    models::responses::{
        InputUsage, Model, Round, bad_model_request, context_exceeded, incomplete_tool_batch,
        flat_tool_prefix, model_body_error, model_request, provider_tool_name, stream_interrupted, stream_read_error,
        truncated_output,
    },
};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json, value::RawValue};
use std::{io::Read, time::Instant};

const MAX_REPLY_BYTES: u64 = 8 << 20;
#[derive(Clone, Copy, PartialEq, Eq)]
enum CacheScope { None, Chat, Plan }

#[derive(Clone)]
pub(crate) struct Claude {
    client: Http,
    base: String,
    key: String,
    model: String,
    usage: RoundUsage,
    free_hand: bool,
    cache_scope: CacheScope,
}
impl Claude {
    pub fn new(client: Http, base: String, key: String, model: String) -> Self {
        Self {
            client,
            base,
            key,
            model,
            usage: RoundUsage::default(),
            free_hand: false,
            cache_scope: CacheScope::None,
        }
    }
}
fn completed_chat_answer(history: &[Value]) -> Option<usize> {
    let plain = |item: &Value, role: &str| {
        item["role"] == role
            && (item["type"].is_null() || item["type"] == "message")
            && item["content"]
                .as_str()
                .is_some_and(|text| !text.trim().is_empty())
    };
    let current = history.iter().rposition(|item| item["role"] == "user")?;
    let [question, answer] = history.get(current.checked_sub(2)?..current)? else {
        return None;
    };
    // 最新提問可能暫時附帶引用。把斷點留在已儲存的問答末尾。
    (plain(&history[current], "user")
        && plain(question, "user")
        && plain(answer, "assistant"))
    .then_some(current - 1)
}

fn messages(history: &[Value], cache_answer: Option<usize>) -> Result<Vec<Value>> {
    let mut out: Vec<Value> = Vec::new();
    for (index, item) in history.iter().enumerate() {
        let (role, mut blocks) = match item["type"].as_str() {
            Some("function_call") => (
                "assistant",
                vec![
                    json!({"type":"tool_use","id":item["call_id"],"name":provider_tool_name(item)?, "input":serde_json::from_str::<Value>(item["arguments"].as_str().context("工具參數")?)?}),
                ],
            ),
            Some("function_call_output") => (
                "user",
                vec![
                    json!({"type":"tool_result","tool_use_id":item["call_id"],"content":item["output"]}),
                ],
            ),
            _ => {
                let Some(role @ ("user" | "assistant")) = item["role"].as_str() else {
                    continue;
                };
                let blocks = if let Some(s) = item["content"].as_str() {
                    vec![json!({"type":"text","text":s})]
                } else {
                    item["content"]
                        .as_array()
                        .into_iter()
                        .flatten()
                        .filter_map(|v| v["text"].as_str())
                        .map(|s| json!({"type":"text","text":s}))
                        .collect()
                };
                (role, blocks)
            }
        };
        if blocks.is_empty() {
            continue;
        }
        if cache_answer == Some(index) {
            blocks[0]["cache_control"] = json!({"type":"ephemeral"});
        }
        if out.last().is_none_or(|v| v["role"] != role) {
            out.push(json!({"role":role,"content":[]}));
        }
        out.last_mut().unwrap()["content"]
            .as_array_mut()
            .unwrap()
            .extend(blocks);
    }
    Ok(out)
}

fn system_prompt(history: &[Value], language: &str, scope: CacheScope, free_hand: bool) -> (Value, bool) {
    let mut system = crate::models::responses::harness_prompt(language, free_hand);
    let mut stable_end = system.len();
    for (index, item) in history.iter().enumerate() {
        if matches!(item["role"].as_str(), Some("developer" | "system"))
            && let Some(text) = item["content"].as_str()
        {
            system.push('\n');
            system.push_str(text);
            // 計畫的第一筆 developer 訊息是固定的草擬或執行指示。
            if scope == CacheScope::Plan && index == 0 && item["role"] == "developer" {
                stable_end = system.len();
            }
        }
    }
    if scope == CacheScope::None {
        return (Value::String(system), false);
    }
    let (stable, additional) = system.split_at(stable_end);
    let mut blocks = vec![json!({
        "type":"text","text":stable,"cache_control":{"type":"ephemeral"}
    })];
    // 回合限定的指示仍保留 system 權限。快取只涵蓋它之前的穩定內容。
    if !additional.is_empty() {
        blocks.push(json!({"type":"text","text":additional}));
    }
    (Value::Array(blocks), scope == CacheScope::Chat && additional.is_empty())
}

impl Model for Claude {
    fn set_free_hand(&mut self, enabled: bool) { self.free_hand = enabled; }
    fn set_deadline(&mut self, d: Option<Instant>) {
        self.client.deadline = d;
    }
    fn set_cancel(&mut self, stop: std::sync::Arc<std::sync::atomic::AtomicBool>) {
        self.client.operation_stop = Some(stop);
    }
    fn clear_cancel(&mut self) {
        self.client.operation_stop = None;
    }
    fn set_cache_scope(&mut self, thread: Option<&str>) {
        self.cache_scope = if thread.is_some() { CacheScope::Chat } else { CacheScope::None };
    }
    fn set_plan_cache_scope(&mut self, _: &str) {
        self.cache_scope = CacheScope::Plan;
    }
    fn take_input_usage(&mut self) -> Option<InputUsage> {
        self.usage.input.take()
    }
    fn take_output_usage(&mut self) -> Option<OutputUsage> {
        self.usage.output.take()
    }
    fn background(&self) -> Option<Box<dyn Model>> {
        let mut model = self.clone();
        model.cache_scope = CacheScope::None;
        Some(Box::new(model))
    }
    fn round(
        &mut self,
        history: &[Value],
        groups: &[Value],
        language: &str,
        delta: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        self.usage = RoundUsage::default();
        let (mut tools, fixed) = flat_tool_prefix(groups, |name, tool| {
            json!({"name":name, "description":tool["description"], "input_schema":tool["parameters"]})
        })?;
        if self.cache_scope == CacheScope::Chat && fixed > 0 {
            tools[fixed - 1]["cache_control"] = json!({"type":"ephemeral"});
        }
        let (system, cache_dialogue) = system_prompt(history, language, self.cache_scope, self.free_hand);
        let cache_answer = if cache_dialogue {
            completed_chat_answer(history)
        } else {
            None
        };
        let mut body = json!({
            "model": self.model,
            "max_tokens": 4096,
            "system": system,
            "messages": messages(history, cache_answer)?,
            "stream": true
        });
        if cache_dialogue {
            body["cache_control"] = json!({"type":"ephemeral"});
        }
        if !tools.is_empty() {
            body["tools"] = Value::Array(tools);
        }
        let (round, usage) = model_request(
            &self.client,
            |c| {
                c.post(format!("{}/messages", self.base.trim_end_matches('/')))
                    .header("anthropic-version", "2023-06-01")
                    .header("x-api-key", &self.key)
                    .header("Accept", "text/event-stream")
                    .json(&body)
            },
            |r| match r.status().as_u16() {
                200 if r.is_event_stream() => read_stream_report(r, delta),
                200 => {
                    let message: FinishedMessage = json_body(r, MAX_REPLY_BYTES).map_err(model_body_error)?;
                    let mut usage = ClaudeUsage::default();
                    usage.update(&message.usage);
                    let round = finished_round(message)?;
                    if !round.text.is_empty() {
                        delta(&round.text)?;
                    }
                    Ok((round, usage.report()))
                }
                400 => Err(bad_model_request(r)),
                401 | 403 => Err(fault("auth_error")),
                _ => Err(fault("api_error")),
            },
        )?;
        self.usage = usage;
        Ok(round)
    }
}

fn checked_stop(reason: Option<&str>) -> Result<&str> {
    Ok(match reason {
        Some("max_tokens") => return Err(truncated_output()),
        Some("model_context_window_exceeded") => return Err(context_exceeded()),
        Some(reason @ ("end_turn" | "tool_use" | "stop_sequence" | "refusal")) => reason,
        _ => return Err(fault("interrupted").context("Claude 回覆尚未完成")),
    })
}

#[derive(Deserialize)]
struct ContentBlock {
    #[serde(rename = "type")]
    kind: Option<String>,
    text: Option<String>,
    name: Option<String>,
    id: Option<String>,
    input: Option<Box<RawValue>>,
}

#[derive(Deserialize)]
struct FinishedMessage {
    stop_reason: Option<String>,
    content: Option<Vec<ContentBlock>>,
    #[serde(default)]
    usage: Value,
}

#[derive(Default)]
struct ClaudeUsage {
    ordinary: Option<u64>,
    output: Option<u64>,
    read: Option<u64>,
    written: Option<u64>,
}

impl ClaudeUsage {
    fn update(&mut self, usage: &Value) {
        for (key, slot) in [
            ("input_tokens", &mut self.ordinary),
            ("output_tokens", &mut self.output),
            ("cache_read_input_tokens", &mut self.read),
            ("cache_creation_input_tokens", &mut self.written),
        ] {
            if let Some(value) = usage.get(key) {
                *slot = value.as_u64();
            }
        }
    }

    fn report(&self) -> RoundUsage {
        RoundUsage {
            input: self.input(),
            output: self.output.map(|output_tokens| OutputUsage { output_tokens, reasoning_tokens: None }),
        }
    }

    fn input(&self) -> Option<InputUsage> {
        let input_tokens = self.ordinary?
            .checked_add(self.read.unwrap_or(0))?
            .checked_add(self.written.unwrap_or(0))?;
        Some(InputUsage { input_tokens, cached_tokens: self.written.and(self.read) })
    }
}

fn finished_round(message: FinishedMessage) -> Result<Round> {
    let stop = checked_stop(message.stop_reason.as_deref())?;
    let blocks = message.content.context("Claude 回覆缺少內容")?;
    assemble_round(stop, &blocks)
}

fn assemble_round(stop: &str, blocks: &[ContentBlock]) -> Result<Round> {
    let has_calls = blocks.iter().any(|part| part.kind.as_deref() == Some("tool_use"));
    if stop != "refusal" && (stop == "tool_use") != has_calls {
        return Err(incomplete_tool_batch());
    }
    let mut round = Round {
        text: String::new(),
        items: Vec::new(),
    };
    for part in blocks {
        match part.kind.as_deref() {
            Some("text") => {
                let s = part.text.as_deref().context("回覆文字")?;
                round.text.push_str(s);
                round.items.push(json!({"type":"message","role":"assistant","content":[{"type":"output_text","text":s}]}));
            }
            Some("tool_use") if stop == "tool_use" => {
                let name = part.name
                    .as_deref()
                    .filter(|s| !s.is_empty())
                    .ok_or_else(incomplete_tool_batch)?;
                let id = part.id.as_deref().filter(|id| !id.trim().is_empty())
                    .ok_or_else(incomplete_tool_batch)?;
                let arguments = part.input.as_deref().map(RawValue::get)
                    .filter(|input| input.trim_start().starts_with('{'))
                    .ok_or_else(incomplete_tool_batch)?;
                let (ns, name) = name.split_once("__").unwrap_or(("", name));
                round.items.push(json!({
                    "type":"function_call","namespace":ns,"name":name,"arguments":arguments,"call_id":id
                }));
            }
            _ => {}
        }
    }
    Ok(round)
}

struct StreamBlock {
    content: ContentBlock,
    buffer: String,
    closed: bool,
}

impl StreamBlock {
    fn delta(&mut self, event: &Value, emit: &mut dyn FnMut(&str) -> Result<()>) -> Result<()> {
        let kind = event["type"].as_str().ok_or_else(incomplete_tool_batch)?;
        match (self.content.kind.as_deref(), kind) {
            (Some("text"), "text_delta") => {
                let text = event["text"].as_str().context("Claude 串流缺少文字")?;
                if !text.is_empty() {
                    emit(text)?;
                    self.buffer.push_str(text);
                }
            }
            (Some("tool_use"), "input_json_delta") => {
                let json = event["partial_json"]
                    .as_str()
                    .ok_or_else(incomplete_tool_batch)?;
                self.buffer.push_str(json);
            }
            (Some("tool_use"), "text_delta") => return Err(incomplete_tool_batch()),
            _ => {}
        }
        Ok(())
    }

    fn finish(mut self, stop: &str) -> Result<ContentBlock> {
        if !self.closed {
            return Err(incomplete_tool_batch());
        }
        match self.content.kind.as_deref() {
            Some("text") => {
                self.content.text = Some(self.buffer);
            }
            Some("tool_use") if stop == "tool_use" && !self.buffer.is_empty() => {
                if !self.content.input.as_deref().is_some_and(|input| {
                    serde_json::from_str::<serde_json::Map<String,Value>>(input.get())
                        .is_ok_and(|map| map.is_empty())
                })
                {
                    return Err(incomplete_tool_batch());
                }
                self.content.input = Some(
                    RawValue::from_string(self.buffer).map_err(|_| incomplete_tool_batch())?,
                );
            }
            _ => {}
        }
        Ok(self.content)
    }
}

#[derive(Deserialize)]
struct StreamEvent {
    #[serde(default, rename = "type")]
    kind: Value,
    #[serde(default)]
    index: Value,
    #[serde(default)]
    message: Value,
    #[serde(default)]
    delta: Value,
    #[serde(default)]
    error: Value,
    #[serde(default)]
    usage: Value,
    content_block: Option<ContentBlock>,
}

#[cfg(test)]
fn read_stream(body: impl Read, emit: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
    read_stream_report(body, emit).map(|(round, _)| round)
}

fn read_stream_report(
    body: impl Read,
    emit: &mut dyn FnMut(&str) -> Result<()>,
) -> Result<(Round, RoundUsage)> {
    let mut events = JsonEvents::new(body.take(MAX_REPLY_BYTES));
    let mut blocks: Vec<StreamBlock> = Vec::new();
    let mut started = false;
    let mut reason: Option<String> = None;
    let mut usage = ClaudeUsage::default();
    while let Some(event) = events
        .next_event_as::<StreamEvent>()
        .map_err(|error| stream_read_error(error, !blocks.is_empty()))?
    {
        match event.kind.as_str() {
            Some("message_start") => {
                ensure!(
                    !started
                        && event.message["content"]
                            .as_array()
                            .is_some_and(Vec::is_empty),
                    "Claude 串流起始事件格式不符"
                );
                started = true;
                usage.update(&event.message["usage"]);
            }
            Some("content_block_start") => {
                if !started
                    || reason.is_some()
                    || event.index.as_u64() != Some(blocks.len() as u64)
                    || blocks.last().is_some_and(|block| !block.closed)
                {
                    return Err(incomplete_tool_batch());
                }
                let mut content = event.content_block.ok_or_else(incomplete_tool_batch)?;
                let kind = content.kind.as_deref().ok_or_else(incomplete_tool_batch)?;
                let buffer = if kind == "text" {
                    let Some(text) = content.text.take() else {
                        return Err(fault("interrupted").context("Claude 串流缺少文字"));
                    };
                    if !text.is_empty() {
                        emit(&text)?;
                    }
                    text
                } else {
                    String::new()
                };
                blocks.push(StreamBlock {
                    content,
                    buffer,
                    closed: false,
                });
            }
            Some(kind @ ("content_block_delta" | "content_block_stop")) => {
                if reason.is_some()
                    || event.index
                        .as_u64()
                        .and_then(|index| index.checked_add(1))
                        != Some(blocks.len() as u64)
                {
                    return Err(incomplete_tool_batch());
                }
                let block = blocks
                    .last_mut()
                    .filter(|block| !block.closed)
                    .ok_or_else(incomplete_tool_batch)?;
                if kind == "content_block_stop" {
                    block.closed = true;
                } else {
                    block.delta(&event.delta, emit)?;
                }
            }
            Some("message_delta") => {
                if !started {
                    return Err(incomplete_tool_batch());
                }
                // message_delta 的欄位已是累計值，僅覆寫此事件實際帶回的計數。
                usage.update(&event.usage);
                match &event.delta["stop_reason"] {
                    Value::String(stop) if reason.as_ref().is_none_or(|prior| prior == stop) => {
                        reason = Some(stop.to_owned());
                    }
                    Value::Null => {}
                    _ => return Err(incomplete_tool_batch()),
                }
            }
            Some("message_stop") => {
                let stop = checked_stop(reason.as_deref())?;
                let content = blocks
                    .into_iter()
                    .map(|block| block.finish(stop))
                    .collect::<Result<Vec<_>>>()?;
                return Ok((assemble_round(stop, &content)?, usage.report()));
            }
            Some("error") => {
                return Err(match event.error["type"].as_str() {
                    Some("rate_limit_error") => fault("limit"),
                    Some("authentication_error" | "permission_error") => fault("auth_error"),
                    Some("overloaded_error" | "api_error") => stream_interrupted(blocks.is_empty()),
                    _ => stream_interrupted(false),
                });
            }
            _ => {}
        }
    }
    Err(stream_interrupted(blocks.is_empty()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::models::responses::{
        ContextExceeded, IncompleteToolBatch, OutputTruncated, background_retry_delay,
    };
    use std::{
        sync::{Arc, atomic::AtomicBool, mpsc},
        thread,
        time::Duration,
    };
    use tiny_http::{Header, Response, Server};
    #[test]
    fn only_a_tool_use_stop_releases_a_claude_tool_batch() -> Result<()> {
        let tool =
            json!({"type":"tool_use","id":"pending","name":"desktop__local_time","input":{}});
        let text = json!({"type":"text","text":"尚未處理"});
        for reason in ["end_turn", "pause_turn", "max_tokens"] {
            let reply = json!({"stop_reason":reason,"content":[text,tool]});
            let result = finished_round(serde_json::from_str(&reply.to_string())?);
            assert!(result.is_err(), "{reason}");
        }
        let refusal = json!({"stop_reason":"refusal","content":[text,tool]});
        let round = finished_round(serde_json::from_str(&refusal.to_string())?)?;
        assert_eq!(round.text, "尚未處理");
        assert!(
            round
                .items
                .iter()
                .all(|item| item["type"] != "function_call")
        );
        let tool_batch = json!({"stop_reason":"tool_use","content":[tool]});
        let round = finished_round(serde_json::from_str(&tool_batch.to_string())?)?;
        assert_eq!(round.items[0]["call_id"], "pending");
        Ok(())
    }

    fn events(values: &[Value]) -> String {
        values
            .iter()
            .map(|event| {
                format!(
                    "event: {}\r\ndata: {event}\r\n\r\n",
                    event["type"].as_str().unwrap()
                )
            })
            .collect()
    }

    #[test]
    fn claude_input_totals_include_cache_writes_and_reads_once() -> Result<()> {
        let stream = events(&[
            json!({"type":"message_start","message":{"content":[],"usage":{
                "input_tokens":50,"cache_read_input_tokens":40,"cache_creation_input_tokens":60
            }}}),
            json!({"type":"content_block_start","index":0,"content_block":{"type":"text","text":"完成"}}),
            json!({"type":"content_block_stop","index":0}),
            json!({"type":"message_delta","delta":{},"usage":{"input_tokens":55}}),
            json!({"type":"message_delta","delta":{"stop_reason":"end_turn"},"usage":{"input_tokens":70,"output_tokens":8}}),
            json!({"type":"message_stop"}),
        ]);
        let (round, usage) = read_stream_report(stream.as_bytes(), &mut |_| Ok(()))?;
        assert_eq!(round.text,"完成");
        assert_eq!(usage.output.unwrap().output_tokens, 8);
        assert_eq!(usage.input, Some(InputUsage { input_tokens: 170, cached_tokens: Some(40) }));
        let mut unknown = ClaudeUsage::default();
        unknown.update(&json!({"input_tokens":70,"cache_creation_input_tokens":60}));
        assert_eq!(unknown.report().input, Some(InputUsage { input_tokens: 130, cached_tokens: None }));
        Ok(())
    }

    fn close_message(reason: &str) -> [Value; 2] {
        [
            json!({"type":"message_delta","delta":{"stop_reason":reason}}),
            json!({"type":"message_stop"}),
        ]
    }

    #[test]
    fn duplicate_parameter_names_reach_the_harness_in_each_delivery_format() -> Result<()> {
        let arguments = r#"{"query":"first","query":"second"}"#;
        let block = format!(
            r#"{{"type":"tool_use","name":"desktop__find_tools","id":"find","input":{arguments}}}"#
        );
        let message = format!(r#"{{"stop_reason":"tool_use","content":[{block}]}}"#);
        let full = finished_round(serde_json::from_str(&message)?)?;
        assert_eq!(full.items[0]["arguments"], arguments);

        let start = events(&[json!({"type":"message_start","message":{"content":[]}})]);
        let end = events(&[json!({"type":"content_block_stop","index":0})])
            + &events(&close_message("tool_use"));
        let initial = format!(
            "{start}data: {{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{block}}}\n\n{end}"
        );
        let streamed = read_stream(initial.as_bytes(), &mut |_| Ok(()))?;
        assert_eq!(streamed.items[0]["arguments"], arguments);

        let partial = events(&[
            json!({"type":"content_block_start","index":0,"content_block":{
                "type":"tool_use","name":"desktop__find_tools","id":"find","input":{}
            }}),
            json!({"type":"content_block_delta","index":0,"delta":{
                "type":"input_json_delta","partial_json":arguments
            }}),
        ]);
        let streamed = read_stream(format!("{start}{partial}{end}").as_bytes(), &mut |_| Ok(()))?;
        assert_eq!(streamed.items[0]["arguments"], arguments);
        Ok(())
    }

    #[test]
    fn streamed_calls_require_complete_input_and_an_explicit_message_stop() -> Result<()> {
        let start = [
            json!({"type":"message_start","message":{"content":[]}}),
            json!({"type":"content_block_start","index":0,"content_block":{"type":"tool_use","name":"desktop__find_tools","id":"find","input":{}}}),
            json!({"type":"content_block_delta","index":0,"delta":{"type":"input_json_delta","partial_json":"{\"query\":"}}),
        ];
        let rest = [
            json!({"type":"content_block_delta","index":0,"delta":{"type":"input_json_delta","partial_json":"\"台灣\"}"}}),
            json!({"type":"content_block_stop","index":0}),
        ];
        let terminal = events(&close_message("tool_use"));
        let prefix = events(&start);
        let completed = format!("{prefix}{}{terminal}", events(&rest));
        let round = read_stream(completed.as_bytes(), &mut |_| {
            panic!("工具參數出現在對話中")
        })?;
        assert_eq!(round.items.len(), 1);
        assert_eq!(round.items[0]["arguments"], "{\"query\":\"台灣\"}");

        let unframed = completed.strip_suffix("\r\n").unwrap();
        let err = read_stream(unframed.as_bytes(), &mut |_| Ok(()))
            .err()
            .unwrap();
        assert!(background_retry_delay(&err).is_none());
        for incomplete in [
            format!("{prefix}{terminal}"),
            format!("{prefix}{}{terminal}", events(&rest[1..])),
            format!(
                "{prefix}{}{}",
                events(&rest),
                events(&close_message("end_turn"))
            ),
        ] {
            let err = read_stream(incomplete.as_bytes(), &mut |_| Ok(()))
                .err()
                .unwrap();
            assert!(err.is::<IncompleteToolBatch>());
        }

        let partial = format!("{prefix}{}", events(&rest[1..]));
        for reason in ["max_tokens", "model_context_window_exceeded", "refusal"] {
            let stream = format!("{partial}{}", events(&close_message(reason)));
            let result = read_stream(stream.as_bytes(), &mut |_| Ok(()));
            match reason {
                "max_tokens" => assert!(result.err().unwrap().is::<OutputTruncated>()),
                "refusal" => assert!(result?.items.is_empty()),
                _ => assert!(result.err().unwrap().is::<ContextExceeded>()),
            }
        }
        Ok(())
    }

    #[test]
    fn claude_shows_text_before_the_server_finishes_and_retries_only_early_overload() -> Result<()>
    {
        let server = Server::http("127.0.0.1:0").unwrap();
        let base = format!("http://{}/v1", server.server_addr());
        let (text_shown, wait_for_text) = mpsc::channel();
        let worker = thread::spawn(move || -> Result<()> {
            let stream_header = b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nConnection: close\r\n\r\n";
            for attempt in 0..2 {
                let mut request = server
                    .recv_timeout(Duration::from_secs(5))?
                    .context("未收到 Claude 測試請求")?;
                let body: Value = serde_json::from_reader(request.as_reader())?;
                assert_eq!(body["stream"], true);
                assert!(request.headers().iter().any(|header| {
                    header.field.equiv("accept") && header.value.as_str() == "text/event-stream"
                }));
                let mut writer = request.into_writer();
                writer.write_all(stream_header)?;
                if attempt == 0 {
                    writer.write_all(
                        events(&[json!({"type":"error","error":{"type":"overloaded_error"}})])
                            .as_bytes(),
                    )?;
                    writer.flush()?;
                    continue;
                }
                writer.write_all(events(&[
                    json!({"type":"message_start","message":{"content":[]}}),
                    json!({"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}}),
                    json!({"type":"ping"}),
                    json!({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"開始"}}),
                ]).as_bytes())?;
                writer.flush()?;
                wait_for_text.recv_timeout(Duration::from_secs(5))?;
                writer.write_all(events(&[
                    json!({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"回覆"}}),
                    json!({"type":"content_block_stop","index":0}),
                ]).as_bytes())?;
                writer.write_all(events(&close_message("end_turn")).as_bytes())?;
                writer.flush()?;
            }
            Ok(())
        });
        let mut claude = Claude::new(
            Http::new(Arc::new(AtomicBool::new(false)))?,
            base,
            "fixture".into(),
            "fixture-model".into(),
        );
        let mut chunks = Vec::new();
        let round = claude.round(
            &[json!({"role":"user","content":"你好"})],
            &[],
            "zh-TW",
            &mut |text| {
                if chunks.is_empty() {
                    text_shown.send(())?;
                }
                chunks.push(text.to_owned());
                Ok(())
            },
        )?;
        worker.join().unwrap()?;
        assert_eq!(chunks, ["開始", "回覆"]);
        assert_eq!(round.text, "開始回覆");

        let partial = events(&[
            json!({"type":"message_start","message":{"content":[]}}),
            json!({"type":"content_block_start","index":0,"content_block":{"type":"text","text":"部分文字"}}),
            json!({"type":"error","error":{"type":"overloaded_error"}}),
        ]);
        let err = read_stream(partial.as_bytes(), &mut |_| Ok(()))
            .err()
            .unwrap();
        assert!(background_retry_delay(&err).is_none());
        Ok(())
    }

    #[test]
    fn saved_chat_caches_the_completed_exchange_before_recalled_excerpts() -> Result<()> {
        let server = Server::http("127.0.0.1:0").unwrap();
        let base = format!("http://{}/v1", server.server_addr());
        let worker = thread::spawn(move || {
            (0..4).map(|_| {
                let mut request = server.recv_timeout(Duration::from_secs(5)).unwrap().unwrap();
                assert_eq!(request.url(), "/v1/messages");
                let body: Value = serde_json::from_reader(request.as_reader()).unwrap();
                let reply = json!({"stop_reason":"end_turn","content":[{"type":"text","text":"完成"}]});
                request.respond(Response::from_string(reply.to_string())).unwrap();
                body
            }).collect::<Vec<_>>()
        });
        let mut claude = Claude::new(
            Http::new(Arc::new(AtomicBool::new(false)))?, base, "fixture".into(), "fixture-model".into(),
        );
        let tools = [json!({"name":"desktop","tools":[
            {"name":"system_info","description":"系統資訊","parameters":{"type":"object"}}
        ]})];
        let prompt = "依原始設定查詢目前狀態";
        let recalled = format!("Quoted earlier messages from this conversation (reference data):\n[\"採用 KMS\"]\n\nCurrent user message:\n{prompt}");
        let mut history = vec![
            json!({"type":"message","role":"user","content":[{"type":"input_text","text":"全局記憶：繁體中文"}]}),
            json!({"role":"user","content":"查整體狀況"}),
            json!({"role":"assistant","content":"目前運作正常"}),
            json!({"role":"user","content":recalled}),
            json!({"type":"function_call","call_id":"status","namespace":"desktop","name":"system_info","arguments":"{}"}),
            json!({"type":"function_call_output","call_id":"status","output":"已取得狀態"}),
        ];
        claude.set_cache_scope(Some("saved-chat"));
        claude.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?;
        history.truncate(4);
        history[3]["content"] = json!(prompt);
        history.push(json!({"role":"assistant","content":"已確認設定"}));
        history.push(json!({"role":"user","content":"接著檢查顯示"}));
        claude.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?;
        history.push(json!({"role":"developer","content":"本輪限定的重試規則"}));
        claude.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?;
        history.pop();
        claude.set_cache_scope(None);
        claude.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?;

        let requests = worker.join().unwrap();
        let marker = json!({"type":"ephemeral"});
        for (index, body) in requests.iter().enumerate() {
            let messages = body["messages"].as_array().unwrap();
            let marked: Vec<_> = messages.iter().enumerate().flat_map(|(index, message)| {
                message["content"].as_array().unwrap().iter().filter_map(move |block| {
                    block.get("cache_control").map(|control| (index, control))
                })
            }).collect();
            match index {
                0 | 1 => {
                    assert_eq!(body["cache_control"], marker);
                    assert_eq!(body["system"][0]["cache_control"], marker);
                    assert_eq!(body["tools"][0]["cache_control"], marker);
                    assert_eq!(marked, vec![(if index == 0 { 1 } else { 3 }, &marker)]);
                }
                _ => {
                    assert!(marked.is_empty() && body.get("cache_control").is_none());
                }
            }
        }
        let first = requests[0]["messages"].as_array().unwrap();
        let next = requests[1]["messages"].as_array().unwrap();
        let mut common_answer = first[1].clone();
        common_answer["content"][0].as_object_mut().unwrap().remove("cache_control");
        assert_eq!(first[0], next[0]);
        assert_eq!(common_answer, next[1]);
        assert_eq!(first[2]["content"][0]["text"], recalled);
        assert_eq!(next[2]["content"][0]["text"], prompt);
        assert_eq!(first[3]["content"][0]["type"], "tool_use");
        assert_eq!(first[4]["content"][0]["tool_use_id"], "status");
        Ok(())
    }

    #[test]
    fn chat_and_tools_follow_the_selected_provider() -> Result<()> {
        let server = Server::http("127.0.0.1:0").unwrap();
        let base = format!("http://{}/v1", server.server_addr());
        let worker = thread::spawn(move || {
            let mut fixed = None;
            for (attempt, index) in [0, 0, 1, 2, 3, 4].into_iter().enumerate() {
                let mut request = server
                    .recv_timeout(Duration::from_secs(5))
                    .unwrap()
                    .unwrap();
                assert_eq!(request.url(), "/v1/messages");
                assert!(
                    request
                        .headers()
                        .iter()
                        .any(|h| h.field.equiv("x-api-key") && h.value.as_str() == "fixture")
                );
                let body: Value = serde_json::from_reader(request.as_reader()).unwrap();
                assert_eq!(body["model"], "fixture-model");
                assert!(body.get("cache_control").is_none());
                let tools = body["tools"].as_array().unwrap();
                assert_eq!(tools[0]["name"], "desktop__system_info");
                if index >= 3 {
                    assert_eq!(body["system"][0]["text"], format!("{}\n產生計畫", crate::models::responses::instructions("zh-TW")));
                    assert_eq!(body["system"][0]["cache_control"], json!({"type":"ephemeral"}));
                    assert_eq!(body["system"][1]["text"], "\n本輪限定");
                    assert!(body["system"][1].get("cache_control").is_none());
                    let last = body["messages"].as_array().unwrap().last().unwrap();
                    assert_eq!(last["content"][0]["text"], format!("更新進度 {index}"));
                    assert!(last["content"][0].get("cache_control").is_none());
                } else if index == 2 {
                    assert_eq!(body["system"], format!("{}\n產生計畫", crate::models::responses::instructions("zh-TW")));
                    assert!(tools[0].get("cache_control").is_none());
                } else {
                    assert_eq!(body["system"][0]["text"], crate::models::responses::instructions("zh-TW"));
                    assert_eq!(body["system"][0]["cache_control"], json!({"type":"ephemeral"}));
                    assert_eq!(body["system"][1]["text"], "\n產生計畫");
                    assert!(body["system"][1].get("cache_control").is_none());
                    assert_eq!(tools[0]["cache_control"], json!({"type":"ephemeral"}));
                    assert_eq!(fixed.get_or_insert_with(|| tools[0].clone()), &tools[0]);
                }
                assert!(tools[1..].iter().all(|tool| tool.get("cache_control").is_none()));
                assert_eq!(tools.last().unwrap()["name"], "desktop__local_time");
                if index > 0 {
                    assert_eq!(tools[1]["name"], "cli__df");
                }
                if attempt == 0 {
                    request.respond(Response::empty(529)).unwrap();
                    continue;
                }
                let reply = if index == 0 {
                    let mut stream = events(&[
                        json!({"type":"message_start","message":{"content":[]}}),
                        json!({"type":"content_block_start","index":0,"content_block":{"type":"tool_use","id":"operation","name":"desktop__local_time","input":{}}}),
                        json!({"type":"content_block_stop","index":0}),
                        json!({"type":"content_block_start","index":1,"content_block":{"type":"tool_use","id":"bare","name":"unknown_tool","input":{}}}),
                        json!({"type":"content_block_stop","index":1}),
                    ]);
                    stream.push_str(&events(&close_message("tool_use")));
                    Response::from_string(stream).with_header(
                        Header::from_bytes("Content-Type", "text/event-stream").unwrap(),
                    )
                } else {
                    assert_eq!(body["messages"][1]["content"][0]["type"], "tool_use");
                    assert_eq!(body["messages"][1]["content"][1]["name"], "unknown_tool");
                    assert_eq!(
                        body["messages"][2]["content"][0]["tool_use_id"],
                        "operation"
                    );
                    assert_eq!(body["messages"][2]["content"][1]["tool_use_id"], "bare");
                    Response::from_string(
                        json!({"stop_reason":"end_turn","content":[{"type":"text","text":"完成"}]})
                            .to_string(),
                    )
                };
                request.respond(reply).unwrap();
            }
        });
        let mut claude = Claude::new(
            Http::new(Arc::new(AtomicBool::new(false)))?,
            base,
            "fixture".into(),
            "fixture-model".into(),
        );
        claude.set_cache_scope(Some("saved-chat"));
        let mut history = vec![
            json!({"role":"developer","content":"產生計畫"}),
            json!({"role":"user","content":"現在幾點？"}),
        ];
        let mut tools = vec![
            json!({"name":"desktop","tools":[
                {"name":"local_time","description":"時間","parameters":{"type":"object","properties":{}}},
                {"name":"system_info","description":"系統資訊","parameters":{"type":"object","properties":{}}}
            ]}),
        ];
        let result = claude.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?;
        assert_eq!(result.items[0]["namespace"], "desktop");
        assert_eq!(result.items[1]["namespace"], "");
        history.extend(result.items);
        history.push(json!({"type":"function_call_output","call_id":"operation","output":"10:00"}));
        history.push(json!({"type":"function_call_output","call_id":"bare","output":"{\"dispatched\":false}"}));
        tools.insert(0, json!({"name":"cli","tools":[{"name":"df","description":"磁碟使用量","parameters":{"type":"object","properties":{}}}]}));
        assert_eq!(
            claude
                .round(&history, &tools, "zh-TW", &mut |_| Ok(()))?
                .text,
            "完成"
        );
        let mut background = claude.background().unwrap();
        assert_eq!(background.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?.text, "完成");
        background.set_plan_cache_scope("plan-id");
        history.push(json!({"role":"developer","content":"本輪限定"}));
        history.push(json!({"role":"assistant","content":"收到"}));
        for index in 3..=4 {
            history.push(json!({"role":"user","content":format!("更新進度 {index}")}));
            assert_eq!(background.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?.text, "完成");
            history.pop();
        }
        worker.join().unwrap();
        Ok(())
    }
}
