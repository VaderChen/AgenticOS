//! 將共用對話與工具紀錄轉成 Claude Messages API 格式。
use crate::{
    auth::json_body,
    fault,
    http::Http,
    responses::{
        Model, Round, bad_model_request, incomplete_tool_batch, instructions, model_body_error,
        model_request, provider_tool_name, truncated_output,
    },
};
use anyhow::{Context, Result};
use serde_json::{Value, json};
use std::time::Instant;
#[derive(Clone)]
pub(crate) struct Claude {
    client: Http,
    base: String,
    key: String,
    model: String,
}
impl Claude {
    pub fn new(client: Http, base: String, key: String, model: String) -> Self {
        Self {
            client,
            base,
            key,
            model,
        }
    }
}
fn messages(history: &[Value]) -> Result<Vec<Value>> {
    let mut out: Vec<Value> = Vec::new();
    for item in history {
        let (role, blocks) = match item["type"].as_str() {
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
impl Model for Claude {
    fn set_deadline(&mut self, d: Option<Instant>) {
        self.client.deadline = d;
    }
    fn set_cancel(&mut self, stop: std::sync::Arc<std::sync::atomic::AtomicBool>) {
        self.client.operation_stop = Some(stop);
    }
    fn clear_cancel(&mut self) {
        self.client.operation_stop = None;
    }
    fn background(&self) -> Option<Box<dyn Model>> {
        Some(Box::new(self.clone()))
    }
    fn round(
        &mut self,
        history: &[Value],
        groups: &[Value],
        language: &str,
        delta: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        let mut tools = Vec::new();
        for group in groups {
            let ns = group["name"].as_str().context("工具分類")?;
            for t in group["tools"].as_array().context("工具列表")? {
                tools.push(json!({"name":format!("{ns}__{}",t["name"].as_str().context("工具名稱")?),"description":t["description"],"input_schema":t["parameters"]}));
            }
        }
        let mut system = instructions(language);
        for msg in history
            .iter()
            .filter(|item| matches!(item["role"].as_str(), Some("developer" | "system")))
        {
            if let Some(text) = msg["content"].as_str() {
                system.push('\n');
                system.push_str(text);
            }
        }
        let mut body = json!({"model":self.model,"max_tokens":4096,"system":system,"messages":messages(history)?});
        if !tools.is_empty() {
            body["tools"] = Value::Array(tools);
        }
        let value: Value = model_request(
            &self.client,
            |c| {
                c.post(format!("{}/messages", self.base.trim_end_matches('/')))
                    .header("anthropic-version", "2023-06-01")
                    .header("x-api-key", &self.key)
                    .json(&body)
            },
            |r| match r.status().as_u16() {
                200 => json_body(r, 8 << 20).map_err(model_body_error),
                400 => Err(bad_model_request(r)),
                401 | 403 => Err(fault("auth_error")),
                _ => Err(fault("api_error")),
            },
        )?;
        finished_round(&value, delta)
    }
}

fn finished_round(value: &Value, delta: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
    let stop = match value["stop_reason"].as_str() {
        Some("max_tokens" | "model_context_window_exceeded") => return Err(truncated_output()),
        Some(reason @ ("end_turn" | "tool_use" | "stop_sequence" | "refusal")) => reason,
        _ => return Err(fault("interrupted").context("Claude 回覆尚未完成")),
    };
    let blocks = value["content"].as_array().context("Claude 回覆缺少內容")?;
    let has_calls = blocks.iter().any(|part| part["type"] == "tool_use");
    if stop != "refusal" && (stop == "tool_use") != has_calls {
        return Err(incomplete_tool_batch());
    }
    let mut round = Round {
        text: String::new(),
        items: Vec::new(),
    };
    for part in blocks {
        match part["type"].as_str() {
            Some("text") => {
                let s = part["text"].as_str().context("回覆文字")?;
                delta(s)?;
                round.text.push_str(s);
                round.items.push(json!({"type":"message","role":"assistant","content":[{"type":"output_text","text":s}]}));
            }
            Some("tool_use") if stop == "tool_use" => {
                let name = part["name"].as_str().context("工具名稱格式不符")?;
                let (ns, name) = name.split_once("__").unwrap_or(("", name));
                round.items.push(json!({"type":"function_call","namespace":ns,"name":name,"arguments":part["input"].to_string(),"call_id":part["id"]}));
            }
            _ => {}
        }
    }
    Ok(round)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        sync::{Arc, atomic::AtomicBool},
        thread,
        time::Duration,
    };
    use tiny_http::{Response, Server};
    #[test]
    fn only_a_tool_use_stop_releases_a_claude_tool_batch() -> Result<()> {
        let tool =
            json!({"type":"tool_use","id":"pending","name":"desktop__local_time","input":{}});
        let text = json!({"type":"text","text":"尚未處理"});
        for reason in ["end_turn", "pause_turn", "max_tokens"] {
            let reply = json!({"stop_reason":reason,"content":[text,tool]});
            let result = finished_round(&reply, &mut |_| panic!("發布了不完整的 Claude 回覆"));
            assert!(result.is_err(), "{reason}");
        }
        let refusal = json!({"stop_reason":"refusal","content":[text,tool]});
        let round = finished_round(&refusal, &mut |_| Ok(()))?;
        assert_eq!(round.text, "尚未處理");
        assert!(
            round
                .items
                .iter()
                .all(|item| item["type"] != "function_call")
        );
        let tool_batch = json!({"stop_reason":"tool_use","content":[tool]});
        let round = finished_round(&tool_batch, &mut |_| Ok(()))?;
        assert_eq!(round.items[0]["call_id"], "pending");
        Ok(())
    }

    #[test]
    fn chat_and_tools_follow_the_selected_provider() -> Result<()> {
        let server = Server::http("127.0.0.1:0").unwrap();
        let base = format!("http://{}/v1", server.server_addr());
        let worker = thread::spawn(move || {
            for (attempt, index) in [0, 0, 1].into_iter().enumerate() {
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
                assert!(body["system"].as_str().unwrap().contains("產生計畫"));
                assert_eq!(body["tools"][0]["name"], "desktop__local_time");
                if attempt == 0 {
                    request.respond(Response::empty(529)).unwrap();
                    continue;
                }
                let reply = if index == 0 {
                    json!({"stop_reason":"tool_use","content":[
                        {"type":"tool_use","id":"operation","name":"desktop__local_time","input":{}},
                        {"type":"tool_use","id":"bare","name":"unknown_tool","input":{}}
                    ]})
                } else {
                    assert_eq!(body["messages"][1]["content"][0]["type"], "tool_use");
                    assert_eq!(body["messages"][1]["content"][1]["name"], "unknown_tool");
                    assert_eq!(
                        body["messages"][2]["content"][0]["tool_use_id"],
                        "operation"
                    );
                    assert_eq!(body["messages"][2]["content"][1]["tool_use_id"], "bare");
                    json!({"stop_reason":"end_turn","content":[{"type":"text","text":"完成"}]})
                };
                request
                    .respond(Response::from_string(reply.to_string()))
                    .unwrap();
            }
        });
        let mut claude = Claude::new(
            Http::new(Arc::new(AtomicBool::new(false)))?,
            base,
            "fixture".into(),
            "fixture-model".into(),
        );
        let mut history = vec![
            json!({"role":"developer","content":"產生計畫"}),
            json!({"role":"user","content":"現在幾點？"}),
        ];
        let tools = [
            json!({"name":"desktop","tools":[{"name":"local_time","description":"時間","parameters":{"type":"object","properties":{}}}]}),
        ];
        let result = claude.round(&history, &tools, "zh-TW", &mut |_| Ok(()))?;
        assert_eq!(result.items[0]["namespace"], "desktop");
        assert_eq!(result.items[1]["namespace"], "");
        history.extend(result.items);
        history.push(json!({"type":"function_call_output","call_id":"operation","output":"10:00"}));
        history.push(json!({"type":"function_call_output","call_id":"bare","output":"{\"dispatched\":false}"}));
        assert_eq!(
            claude
                .round(&history, &tools, "zh-TW", &mut |_| Ok(()))?
                .text,
            "完成"
        );
        worker.join().unwrap();
        Ok(())
    }
}
