//! 只調用已安裝模型的資訊、對話模板和分詞器。外部 API 與桌面工具共用驗證和回覆限制。
use super::*;
use serde::{Deserialize, Serialize};
use std::sync::atomic::{AtomicBool, Ordering};

const LIMIT: usize = 256 * 1024;
const TEXT: usize = 32 * 1024;
const PAGE: usize = 128;
const DEADLINE: Duration = Duration::from_secs(30);

#[derive(Deserialize, Clone, Copy)]
#[serde(untagged)]
enum Window {
    Fixed(u32),
    Engine(Auto),
}

#[derive(Deserialize, Clone, Copy)]
enum Auto {
    #[serde(rename = "auto")]
    Current,
}

// 只轉送文字對話與函式描述，不接受附件、遠端媒體、模板覆寫或生成參數。
#[derive(Deserialize, Serialize)]
#[serde(tag = "role", rename_all = "lowercase", deny_unknown_fields)]
enum Message {
    System {
        content: String,
    },
    User {
        content: String,
    },
    Assistant {
        #[serde(skip_serializing_if = "Option::is_none")]
        content: Option<String>,
        #[serde(skip_serializing_if = "Option::is_none")]
        tool_calls: Option<Vec<Call>>,
    },
    Tool {
        tool_call_id: String,
        content: String,
    },
}

#[derive(Deserialize, Serialize)]
enum FunctionType {
    #[serde(rename = "function")]
    Function,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Call {
    r#type: FunctionType,
    id: String,
    function: Invocation,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Invocation {
    name: String,
    arguments: String,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Definition {
    r#type: FunctionType,
    function: Schema,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Schema {
    name: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    description: Option<String>,
    parameters: serde_json::Map<String, Value>,
    #[serde(skip_serializing_if = "Option::is_none")]
    strict: Option<bool>,
}

fn chat_body(messages: Vec<Message>, tools: Option<Vec<Definition>>) -> Result<Value> {
    ensure!(
        (1..=128).contains(&messages.len()),
        "請提供 1 至 128 則文字訊息"
    );
    for message in &messages {
        if let Message::Assistant {
            content,
            tool_calls,
        } = message
        {
            ensure!(
                content.is_some() || tool_calls.is_some(),
                "助理訊息缺少文字或工具呼叫"
            );
            if let Some(calls) = tool_calls {
                ensure!(
                    (1..=64).contains(&calls.len()),
                    "助理訊息須有 1 至 64 筆工具呼叫"
                );
            }
        }
    }
    let mut body = json!({"messages":messages});
    if let Some(tools) = tools {
        ensure!(tools.len() <= 64, "最多可提供 64 個工具");
        body["tools"] = json!(tools);
    }
    ensure!(body.to_string().len() <= TEXT, "對話與工具規格超過 32 KiB");
    Ok(body)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Input {
    model: Option<String>,
    content: Option<String>,
    tokens: Option<Vec<i32>>,
    messages: Option<Vec<Message>>,
    tools: Option<Vec<Definition>>,
    add_special: Option<bool>,
    parse_special: Option<bool>,
    context_window: Option<Window>,
    reserve_output: Option<u32>,
    offset: Option<usize>,
}

struct Job {
    model: &'static str,
    path: &'static str,
    body: Value,
    window: Option<Window>,
    chat: bool,
    reserve: u32,
    offset: Option<usize>,
}

impl Job {
    fn prepare(bytes: &[u8], endpoint: Option<&str>, model: &'static str) -> Result<Self> {
        ensure!(bytes.len() <= LIMIT, "分詞請求過大");
        let input: Input =
            serde_json::from_slice(bytes).map_err(|_| anyhow::anyhow!("分詞請求格式錯誤"))?;
        ensure!(
            input.model.as_deref().is_none_or(|m| m == model),
            "指定模型與本機已安裝模型不同"
        );
        let reserve = input.reserve_output.unwrap_or(0);
        ensure!(
            input.context_window.map_or(
                input.reserve_output.is_none(),
                |w| !matches!(w, Window::Fixed(n) if n <= reserve)
            ),
            "請指定大於預留輸出的上下文視窗"
        );
        let chat = input.messages.is_some();
        ensure!(chat || input.tools.is_none(), "工具規格須搭配 messages");
        let (path, body) = match (input.content, input.tokens, input.messages) {
            (None, None, Some(messages)) => {
                ensure!(
                    input.add_special.is_none() && input.parse_special.is_none(),
                    "對話模板自動處理特殊符號"
                );
                ("/tokenize", chat_body(messages, input.tools)?)
            }
            (Some(text), None, None) => {
                ensure!(text.len() <= TEXT, "文字超過 32 KiB");
                (
                    "/tokenize",
                    json!({"content":text,"add_special":input.add_special.unwrap_or(false),"parse_special":input.parse_special.unwrap_or(false)}),
                )
            }
            (None, Some(tokens), None) => {
                ensure!(
                    !tokens.is_empty() && tokens.len() <= 1024 && tokens.iter().all(|&n| n >= 0),
                    "請提供 1 至 1024 個非負 token ID"
                );
                ensure!(
                    !input.add_special.unwrap_or(false)
                        && !input.parse_special.unwrap_or(false)
                        && input.context_window.is_none()
                        && input.offset.is_none(),
                    "還原文字不接受分詞或視窗參數"
                );
                ("/detokenize", json!({"tokens":tokens}))
            }
            _ => bail!("請擇一提供 content、messages 或 tokens"),
        };
        ensure!(
            endpoint.is_none_or(|e| e == path && input.offset.is_none()),
            "端點與分詞參數不符"
        );
        Ok(Self {
            model,
            path,
            body,
            window: input.context_window,
            chat,
            reserve,
            offset: input.offset,
        })
    }

    fn output(&self, bytes: &[u8], external: bool, window: Option<u32>) -> Result<Value> {
        ensure!(bytes.len() <= LIMIT, "分詞回覆過大");
        let bad = || anyhow::anyhow!("分詞引擎回覆格式錯誤");
        let mut result = json!({"model":self.model});
        if self.path == "/detokenize" {
            #[derive(Deserialize)]
            struct Decoded {
                content: String,
            }
            let reply: Decoded = serde_json::from_slice(bytes).map_err(|_| bad())?;
            ensure!(reply.content.len() <= TEXT, "還原文字超過 32 KiB");
            result["content"] = Value::String(reply.content);
        } else {
            #[derive(Deserialize)]
            struct Encoded {
                tokens: Vec<i32>,
            }
            let reply: Encoded = serde_json::from_slice(bytes).map_err(|_| bad())?;
            let n = reply.tokens.len();
            ensure!(
                n <= TEXT + 16 && reply.tokens.iter().all(|&v| v >= 0),
                "分詞引擎回覆無效"
            );
            result["count"] = json!(n);
            if external {
                result["tokens"] = json!(reply.tokens);
            } else if let Some(offset) = self.offset {
                ensure!(offset <= n, "offset 超出分詞範圍");
                let end = (offset + PAGE).min(n);
                result["tokens"] = json!(&reply.tokens[offset..end]);
                result["next_offset"] = json!((end < n).then_some(end));
            }
            let scope = if self.chat { "messages" } else { "content" };
            if self.chat {
                result["scope"] = json!(scope);
            }
            if let Some(window) = window {
                let required = n as i64 + i64::from(self.reserve);
                let remaining = i64::from(window) - required;
                result["context"] = json!({"scope":scope,"window":window,"reserve_output":self.reserve,
                    "required":required,"remaining":remaining,"fits":remaining>=0});
            }
        }
        Ok(result)
    }

    async fn execute(
        &self,
        client: &reqwest::Client,
        base: &str,
        key: &str,
        external: bool,
    ) -> Result<Value> {
        timeout(DEADLINE, async {
            let base = base.trim_end_matches("/v1");
            let window = match self.window {
                Some(Window::Fixed(n)) => Some(n),
                Some(Window::Engine(_)) => {
                    #[derive(Deserialize)]
                    struct Props {
                        default_generation_settings: Settings,
                    }
                    #[derive(Deserialize)]
                    struct Settings {
                        n_ctx: u32,
                    }
                    let bytes = read_engine(client.get(format!("{base}/props")), key).await?;
                    let props: Props =
                        serde_json::from_slice(&bytes).context("本機模型未回報目前上下文視窗")?;
                    let n = props.default_generation_settings.n_ctx;
                    ensure!(n > self.reserve, "本機上下文視窗須大於預留輸出");
                    Some(n)
                }
                None => None,
            };
            let post = |path: &str, body: &Value| client.post(format!("{base}{path}")).json(body);
            let formatted;
            let body = if self.chat {
                #[derive(Deserialize)]
                struct Template {
                    prompt: String,
                }
                let bytes = read_engine(post("/apply-template", &self.body), key).await?;
                let template: Template =
                    serde_json::from_slice(&bytes).context("本機模型未回傳對話模板結果")?;
                ensure!(
                    !template.prompt.is_empty() && template.prompt.len() <= TEXT,
                    "套用模板後的文字為空或超過 32 KiB"
                );
                formatted =
                    json!({"content":template.prompt, "add_special":true, "parse_special":true});
                &formatted
            } else {
                &self.body
            };
            let bytes = read_engine(post(self.path, body), key).await?;
            ensure!(
                crate::models::local_ai::installed_alias() == Some(self.model),
                "分詞期間模型已切換"
            );
            self.output(&bytes, external, window)
        })
        .await
        .context("分詞工作逾時")?
    }
}

async fn read_engine(request: reqwest::RequestBuilder, key: &str) -> Result<Vec<u8>> {
    let mut response = request.bearer_auth(key).send().await?;
    ensure!(
        response.status().is_success(),
        "本機模型無法完成分詞，HTTP {}",
        response.status()
    );
    let mut bytes = Vec::new();
    while let Some(chunk) = response.chunk().await? {
        ensure!(chunk.len() <= LIMIT - bytes.len(), "分詞回覆過大");
        bytes.extend_from_slice(&chunk);
    }
    Ok(bytes)
}

pub(crate) fn run(input: &str, stop: Option<&AtomicBool>, until: Option<Instant>) -> Result<Value> {
    ensure!(
        crate::models::local_ai::Feature::Chat.enabled(),
        "本地對話已停用"
    );
    let model = crate::models::local_ai::installed_alias().context("尚未安裝本地模型")?;
    let job = Job::prepare(input.as_bytes(), None, model)?;
    let key = engine_key().context("無法讀取本機模型憑證")?;
    tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()?
        .block_on(async {
            let client = engine_client()?;
            let mut request = std::pin::pin!(job.execute(&client, LOCAL_BASE, &key, false));
            loop {
                ensure!(
                    !stop.is_some_and(|s| s.load(Ordering::Acquire)),
                    crate::fault("interrupted")
                );
                ensure!(until.is_none_or(|t| Instant::now() < t), "工具執行逾時");
                if let Ok(result) = timeout(Duration::from_millis(50), request.as_mut()).await {
                    return result;
                }
            }
        })
}

pub fn cli(args: Vec<String>, bridge: crate::agent::local_tools::Bridge) -> Result<()> {
    if args == ["--help"] {
        println!(
            r#"用法  agenticos --local-ai-tokens  從標準輸入讀取 JSON。用 {{"content":"文字","offset":0}} 分詞、{{"messages":[{{"role":"user","content":"你好"}}],"context_window":"auto","reserve_output":128}} 檢查含模板的對話預算（可加 tools），或 {{"tokens":[1,2]}} 還原文字。省略 offset 僅回傳數量。"#
        );
        return Ok(());
    }
    ensure!(args.is_empty(), "分詞請使用標準輸入");
    let mut input = String::new();
    std::io::stdin()
        .take((LIMIT + 1) as u64)
        .read_to_string(&mut input)?;
    ensure!(input.len() <= LIMIT, "分詞請求過大");
    println!("{}", bridge.local_tokens(&input, None)?);
    Ok(())
}

pub(super) async fn handle(
    req: Request<Incoming>,
    gateway: &Gateway,
    path: &str,
) -> Response<Body> {
    if !crate::models::local_ai::Feature::Chat.enabled() {
        return error(
            StatusCode::SERVICE_UNAVAILABLE,
            "Local chat is disabled.",
            "server_error",
        );
    }
    let Ok(_slot) = gateway.tokenizer.try_acquire() else {
        return error(
            StatusCode::TOO_MANY_REQUESTS,
            "Tokenizer is busy.",
            "rate_limit_error",
        );
    };
    let body = match timeout(
        Duration::from_secs(10),
        Limited::new(req.into_body(), LIMIT).collect(),
    )
    .await
    {
        Ok(Ok(body)) => body.to_bytes(),
        Ok(Err(e)) if e.is::<http_body_util::LengthLimitError>() => {
            return error(
                StatusCode::PAYLOAD_TOO_LARGE,
                "Tokenizer request too large.",
                "invalid_request_error",
            );
        }
        _ => {
            return error(
                StatusCode::BAD_REQUEST,
                "Could not read tokenizer request.",
                "invalid_request_error",
            );
        }
    };
    let (Some(model), Ok(key)) = (
        crate::models::local_ai::installed_alias(),
        read_key(gateway.engine_key),
    ) else {
        return error(
            StatusCode::SERVICE_UNAVAILABLE,
            "Local model unavailable.",
            "server_error",
        );
    };
    let Ok(job) = Job::prepare(&body, Some(path), model) else {
        return error(
            StatusCode::BAD_REQUEST,
            "Invalid tokenizer input or model.",
            "invalid_request_error",
        );
    };
    match job
        .execute(&gateway.client, gateway.upstream, &key, true)
        .await
    {
        Ok(result) => json_response(StatusCode::OK, result),
        Err(_) => error(
            StatusCode::BAD_GATEWAY,
            "Local tokenizer unavailable or invalid response.",
            "server_error",
        ),
    }
}
