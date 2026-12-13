//! 本機工具共用 Agent 目錄與參數驗證。只公開明列的純運算，不接收任意命令。
use super::{Tool, cli as catalog};
use anyhow::{Context, Result, bail, ensure};
use chrono::{DateTime, Datelike, SecondsFormat, Utc};
use serde_json::{Value, json};
use std::io::{self, BufRead, Read, Write};

pub(crate) const APPS: [&str; 3] = [
    "office.text-stats",
    "development.timestamp",
    "utilities.units",
];
pub(crate) fn manifest(id: &str) -> Result<crate::apps::Manifest> {
    let (category, names) = match id {
        "office.text-stats" => (
            "productivity",
            ["Text Statistics", "文字統計", "文字数カウント", "글자 수"],
        ),
        "development.timestamp" => (
            "development",
            [
                "Timestamp Converter",
                "時間戳轉換",
                "タイムスタンプ変換",
                "타임스탬프 변환",
            ],
        ),
        "utilities.units" => (
            "utilities",
            ["Unit Converter", "單位換算", "単位換算", "단위 변환"],
        ),
        _ => bail!("未知的本機工具"),
    };
    let mut html = include_str!("../apps/local-tools/index.html")
        .replace("@APP@", id)
        .replace("@NAMES@", &serde_json::to_string(&names)?);
    if id == "utilities.units" {
        html = html.replace(
            "@GROUPS@",
            &serde_json::to_string(crate::calculator::GROUPS)?,
        );
    }
    crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":category,
        "name":{"en":names[0],"zh-TW":names[1],"ja":names[2],"ko":names[3]},
        "fields":[],"actions":[],"view":{"type":"web","html":html,"script":include_str!("../apps/local-tools/tools.js")}
    }).to_string())
}

pub(super) fn stats(input: &str) -> Value {
    let mut paragraphs = 0;
    let mut lines = 0;
    let mut inside = false;
    for line in input.split_terminator('\n') {
        lines += 1;
        let nonempty = !line.trim().is_empty();
        if nonempty && !inside {
            paragraphs += 1
        }
        inside = nonempty;
    }
    json!({"bytes":input.len(),"characters":input.chars().count(),"non_space":input.chars().filter(|c|!c.is_whitespace()).count(),"words":input.split_whitespace().count(),"lines":lines,"paragraphs":paragraphs})
}

pub(super) fn timestamp(input: &str, from: &str) -> Result<Value> {
    let text = input.trim();
    let ms = match from {
        "ms" => text.parse::<i64>()?,
        "s" => text
            .parse::<i64>()?
            .checked_mul(1000)
            .context("秒數超出範圍")?,
        "rfc3339" => {
            let t = DateTime::parse_from_rfc3339(text)?;
            ensure!(
                t.timestamp_subsec_nanos() < 1_000_000_000
                    && t.timestamp_subsec_nanos() % 1_000_000 == 0,
                "不支援閏秒或小於毫秒的精度"
            );
            t.timestamp_millis()
        }
        _ => bail!("時間格式錯誤"),
    };
    let t = DateTime::<Utc>::from_timestamp_millis(ms).context("時間超出範圍")?;
    ensure!(
        (1..=9999).contains(&t.year()),
        "UTC 年份須在 1 至 9999 年之間"
    );
    Ok(
        json!({"utc":t.to_rfc3339_opts(SecondsFormat::Millis,true),"milliseconds":ms,"seconds":ms as f64/1000.0}),
    )
}

// CLI 保留原工具名。桌面和客體有獨立名稱空間，避免同名工具互相遮蔽。
fn name(t: &Tool) -> String {
    if t.namespace == "cli" {
        t.name.clone()
    } else {
        format!("{}.{}", t.namespace, t.name())
    }
}
pub struct Bridge {
    pub manifest: fn() -> Option<String>,
    pub dispatch: fn(&str) -> Result<Value>,
}
impl Bridge {
    fn kernel(&self) -> Result<Vec<Tool>> {
        Ok((self.manifest)()
            .as_deref()
            .map(super::kernel_tools)
            .transpose()?
            .unwrap_or_default())
    }
    fn list(&self) -> Result<Value> {
        let kernel = self.kernel()?;
        let catalog = super::tool_catalog(&kernel, !kernel.is_empty(), false);
        let mut available = catalog::Availability::default();
        let tools=catalog.iter(None)
            .filter(|t| t.namespace!="desktop" || !kernel.is_empty() || t.name()=="local_time")
            .filter(|t|available.includes(t))
            .map(|t|json!({"name":name(t),"description":t.description,"inputSchema":t.schema()["parameters"]}))
            .collect::<Vec<_>>();
        Ok(json!({"tools":tools}))
    }
    fn invoke(&self, key: &str, args: Value) -> Result<Value> {
        let (ns, tool) = key.split_once('.').unwrap_or(("cli", key));
        let kernel = if ns == "cli" || key == "desktop.local_time" {
            vec![]
        } else {
            self.kernel()?
        };
        let catalog = super::tool_catalog(&kernel, !kernel.is_empty(), false);
        let definition = catalog
            .get(ns, tool)
            .filter(|t| catalog::available(t))
            .context("未知或無法使用的工具")?;
        let args = serde_json::from_value(args).context("參數須為字串物件")?;
        ensure!(definition.accepts(&args), "參數名稱、數量或選項不符");
        match ns {
            "cli" => catalog::run_with_stop(tool, &args, None, None),
            "desktop" if tool == "local_time" => {
                Ok(json!({"time":chrono::Local::now().to_rfc3339_opts(SecondsFormat::Secs,false)}))
            }
            _ => {
                ensure!(!kernel.is_empty(), "請先登入並解鎖 AgenticOS 桌面");
                (self.dispatch)(&json!({"namespace":ns,"name":tool,"arguments":args}).to_string())
            }
        }
    }
}

// 只允許由桌面已驗證的使用者通道進入，絕不代理 CLI 的主機權限。
#[cfg(any(target_os = "linux", test))]
pub(crate) fn desktop(agent: &mut super::Agent<'_>, raw: &str) -> Result<Value> {
    #[derive(serde::Deserialize)]
    #[serde(deny_unknown_fields)]
    struct Request {
        namespace: String,
        name: String,
        arguments: std::collections::BTreeMap<String, String>,
    }
    let request: Request = serde_json::from_str(raw)?;
    ensure!(
        matches!(request.namespace.as_str(), "desktop" | "system") && request.name != "ask_user",
        "此工具需要對話工作階段或本機 CLI"
    );
    let call = super::Call {
        namespace: request.namespace,
        name: request.name,
        arguments: request.arguments,
        call_id: uuid::Uuid::new_v4().to_string(),
    };
    ensure!(agent.tool_available(&call), "工具不可用或參數無效");
    // 預留 JSON 跳脫、來源資訊和桌面回覆標頭的空間。
    agent.tool_result_page_bytes = 2048;
    let output = agent.execute(&call, &mut crate::hardware::Pages::default())?;
    agent.flush_observations()?;
    let value: Value = serde_json::from_str(output["output"].as_str().context("工具未提供結果")?)?;
    if value.to_string().len() > 8000 {
        return Ok(
            json!({"call_id":call.call_id,"read_with":"desktop.read_tool_result","offset":"0"}),
        );
    }
    Ok(value)
}

const LIMIT: u64 = 256 * 1024;
const VERSION: &str = "2025-11-25";
#[derive(Default, PartialEq)]
enum State {
    #[default]
    New,
    Starting,
    Ready,
}
fn error(id: &Value, code: i32, message: &str) -> Value {
    json!({"jsonrpc":"2.0","id":id,"error":{"code":code,"message":message}})
}
fn respond(bridge: &Bridge, state: &mut State, request: Value) -> Option<Value> {
    let id = &request["id"];
    let method = request["method"].as_str();
    if request["jsonrpc"] != "2.0"
        || method.is_none()
        || (request.get("id").is_some() && !id.is_string() && !id.is_i64() && !id.is_u64())
    {
        return Some(error(&Value::Null, -32600, "無效的 JSON-RPC 請求"));
    }
    if request.get("id").is_none() {
        if method == Some("notifications/initialized") && *state == State::Starting {
            *state = State::Ready
        }
        return None;
    }
    let params = &request["params"];
    let result = match method? {
        "ping" => json!({}),
        "initialize" if *state == State::New => {
            let Some(version) = params["protocolVersion"].as_str() else {
                return Some(error(id, -32602, "缺少協定版本"));
            };
            let version = match version {
                "2025-06-18" | "2025-03-26" | "2024-11-05" => version,
                _ => VERSION,
            };
            *state = State::Starting;
            json!({"protocolVersion":version,"capabilities":{"tools":{}},"serverInfo":{"name":"agenticos","version":env!("CARGO_PKG_VERSION")}})
        }
        _ if *state != State::Ready => return Some(error(id, -32002, "尚未完成初始化")),
        "tools/list" => match bridge.list() {
            Ok(v) => v,
            Err(e) => return Some(error(id, -32603, &e.to_string())),
        },
        "tools/call" => {
            let Some(tool) = params["name"].as_str() else {
                return Some(error(id, -32602, "未知的本機工具"));
            };
            match bridge.invoke(
                tool,
                params
                    .get("arguments")
                    .cloned()
                    .unwrap_or_else(|| json!({})),
            ) {
                Ok(value) => {
                    let failed = value.get("error").is_some_and(|e| !e.is_null())
                        || value
                            .get("exit_code")
                            .and_then(Value::as_i64)
                            .is_some_and(|n| n != 0);
                    let structured = if value.is_object() {
                        value
                    } else {
                        json!({"result":value})
                    };
                    json!({"content":[{"type":"text","text":structured.to_string()}],"structuredContent":structured,"isError":failed})
                }
                Err(e) => json!({"content":[{"type":"text","text":e.to_string()}],"isError":true}),
            }
        }
        _ => return Some(error(id, -32601, "不支援此方法")),
    };
    Some(json!({"jsonrpc":"2.0","id":id,"result":result}))
}
fn serve(bridge: &Bridge, mut input: impl BufRead, mut output: impl Write) -> Result<()> {
    let mut state = State::New;
    let mut line = Vec::new();
    loop {
        line.clear();
        if input
            .by_ref()
            .take(LIMIT + 1)
            .read_until(b'\n', &mut line)?
            == 0
        {
            return Ok(());
        }
        let reply = if line.len() as u64 > LIMIT {
            if !line.ends_with(b"\n") {
                input.skip_until(b'\n')?;
            }
            error(&Value::Null, -32600, "請求超過 256 KiB")
        } else {
            match serde_json::from_slice(&line) {
                Err(_) => error(&Value::Null, -32700, "JSON 格式錯誤"),
                Ok(request) => match respond(bridge, &mut state, request) {
                    Some(reply) => reply,
                    None => continue,
                },
            }
        };
        serde_json::to_writer(&mut output, &reply)?;
        output.write_all(b"\n")?;
        output.flush()?;
    }
}
pub fn cli(bridge: Bridge, mode: &str, args: &[String]) -> Result<()> {
    let help = "agenticos --mcp\nagenticos --local-tool --list\nagenticos --local-tool 工具名稱 [參數JSON|-]\n省略參數或指定 - 時從標準輸入讀取 JSON 物件。";
    if args == ["--help"] {
        println!("{help}");
        return Ok(());
    }
    if mode == "--mcp" {
        ensure!(args.is_empty(), "{help}");
        return serve(
            &bridge,
            io::stdin().lock(),
            io::BufWriter::new(io::stdout().lock()),
        );
    }
    if args == ["--list"] {
        println!("{}", bridge.list()?);
        return Ok(());
    }
    ensure!((1..=2).contains(&args.len()), "{help}");
    let mut raw = String::new();
    if let Some(value) = args.get(1).filter(|s| *s != "-") {
        raw.push_str(value)
    } else {
        io::stdin().take(LIMIT + 1).read_to_string(&mut raw)?;
    }
    ensure!(raw.len() as u64 <= LIMIT, "參數超過 256 KiB");
    println!("{}", bridge.invoke(&args[0], serde_json::from_str(&raw)?)?);
    Ok(())
}
