//! 本機工具共用 Agent 目錄與參數驗證。桌面操作經由已解鎖的工作階段處理。
#[path = "local_tools/deferred.rs"]
mod deferred;
#[path = "local_tools/frequency.rs"]
pub(super) mod frequency;
#[path = "local_tools/transport.rs"]
mod transport;
use std::sync::atomic::{AtomicBool, Ordering};
use super::{Tool, cli as catalog};
use anyhow::{Context, Result, bail, ensure};
use chrono::{DateTime, Datelike, SecondsFormat, Utc};
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const APPS: [&str; 13] = [
    crate::regex_lab::ID,
    "development.checksums",
    "development.uuid",
    "development.text-diff",
    "office.text-stats",
    "development.timestamp",
    "utilities.units",
    crate::bill_split::ID,
    crate::timesheet::ID,
    crate::workdays::ID,
    crate::subnet::ID,
    crate::permission_mode::ID,
    crate::color_contrast::ID,
];
pub(crate) fn manifest(id: &str) -> Result<crate::apps::Manifest> {
    if id == crate::regex_lab::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"development",
            "name":{"en":"Regex Lab","zh-TW":"正規表示式測試","ja":"正規表現テスト","ko":"정규식 테스트"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/regex/index.html"),
            "script":include_str!("../apps/regex/app.js")}
        }).to_string());
    }
    if id == "development.checksums" {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"Checksums","zh-TW":"校驗碼工具","ja":"チェックサム","ko":"체크섬"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/checksums/index.html"),
            "script":concat!(include_str!("../apps/codec/base32.js"), "\n", include_str!("../apps/checksums/app.js"))}
        }).to_string());
    }
    if id == crate::bill_split::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"utilities",
            "name":{"en":"Bill Splitter","zh-TW":"分帳計算機","ja":"割り勘計算","ko":"더치페이 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/bill-split/index.html"),
            "script":include_str!("../apps/bill-split/app.js")}
        }).to_string());
    }
    if id == crate::workdays::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"productivity",
            "name":{"en":"Workday Calculator","zh-TW":"工作日計算機","ja":"営業日計算","ko":"영업일 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/workdays/index.html"),
            "script":include_str!("../apps/workdays/app.js")}
        }).to_string());
    }
    if id == crate::timesheet::ID {
        return crate::apps::parse(&json!({"format":1,"revision":3,"id":id,"category":"productivity",
            "name":{"en":"Timesheet","zh-TW":"工時計算機","ja":"勤務時間計算","ko":"근무 시간 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/timesheet/index.html"),
            "script":include_str!("../apps/timesheet/app.js")}
        }).to_string());
    }
    if id == crate::subnet::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"utilities",
            "name":{"en":"Subnet Calculator","zh-TW":"子網計算器","ja":"サブネット計算機","ko":"서브넷 계산기"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/subnet/index.html"),
            "script":include_str!("../apps/subnet/app.js")}
        }).to_string());
    }
    if id == crate::permission_mode::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"development",
            "name":{"en":"File Permissions","zh-TW":"檔案權限計算器","ja":"ファイル権限","ko":"파일 권한"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/permissions/index.html"),
            "script":include_str!("../apps/permissions/app.js")}
        }).to_string());
    }
    if id == crate::color_contrast::ID {
        return crate::apps::parse(&json!({"format":1,"revision":1,"id":id,"category":"development",
            "name":{"en":"Color Contrast","zh-TW":"色彩對比","ja":"色のコントラスト","ko":"색상 대비"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/color-contrast/index.html"),
            "script":include_str!("../apps/color-contrast/app.js")}
        }).to_string());
    }
    if id == "development.uuid" {
        return crate::apps::parse(&json!({"format":1,"revision":2,"id":id,"category":"development",
            "name":{"en":"UUID Tools","zh-TW":"UUID 工具","ja":"UUID ツール","ko":"UUID 도구"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/uuid/index.html"),
            "script":include_str!("../apps/uuid/app.js")}
        }).to_string());
    }
    if id == "development.text-diff" {
        return crate::apps::parse(&json!({"format":1,"revision":4,"id":id,"category":"development",
            "name":{"en":"Text Diff","zh-TW":"文字比對","ja":"テキスト比較","ko":"텍스트 비교"},
            "fields":[],"actions":[],"view":{"type":"web",
            "html":include_str!("../apps/text-diff/index.html"),
            "script":include_str!("../apps/text-diff/app.js")}
        }).to_string());
    }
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
    crate::apps::parse(&json!({"format":1,"revision":if id == "utilities.units" { 6 } else { 5 },"id":id,"category":category,
        "name":{"en":names[0],"zh-TW":names[1],"ja":names[2],"ko":names[3]},
        "fields":[],"actions":[],"view":{"type":"web","html":html,"script":include_str!("../apps/local-tools/tools.js")}
    }).to_string())
}

pub(super) fn stats(input: &str) -> Value {
    let mut paragraphs = 0;
    let mut lines = 0;
    let mut inside = false;
    let (mut lf, mut crlf, mut cr) = (0, 0, 0);
    for (line, ending) in crate::codec::lines_with_endings(input) {
        match ending {
            "\n" => lf += 1,
            "\r\n" => crlf += 1,
            "\r" => cr += 1,
            _ => {}
        }
        lines += 1;
        let nonempty = !line.trim().is_empty();
        if nonempty && !inside {
            paragraphs += 1
        }
        inside = nonempty;
    }
    json!({"bytes":input.len(),"characters":input.chars().count(),"non_space":input.chars().filter(|c|!c.is_whitespace()).count(),"words":input.split_whitespace().count(),"lines":lines,"paragraphs":paragraphs,"line_endings":{"lf":lf,"crlf":crlf,"cr":cr}})
}

pub(super) fn timestamp(input: &str, from: &str) -> Result<Value> {
    let text = input.trim();
    let ms = match from {
        "ms" => text.parse::<i64>()?,
        "s" => text
            .parse::<i64>()?
            .checked_mul(1000)
            .context("秒數超出範圍")?,
        "iso_week" | "ordinal" => {
            let pattern = if from == "iso_week" { "%G-W%V-%u" } else { "%Y-%j" };
            let date = chrono::NaiveDate::parse_from_str(text, pattern)?;
            ensure!(date.format(pattern).to_string() == text, "日期格式錯誤");
            date.and_time(chrono::NaiveTime::MIN).and_utc().timestamp_millis()
        }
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
        json!({"utc":t.to_rfc3339_opts(SecondsFormat::Millis,true),"milliseconds":ms, "seconds":ms as f64/1000.0,
            "iso_week":t.format("%G-W%V-%u").to_string(), "ordinal":t.format("%Y-%j").to_string()}),
    )
}

#[test]
fn timestamp_calendar_roundtrip() {
    for (utc, week, ordinal) in [
        ("0001-01-01", "0001-W01-1", "0001-001"),
        ("2019-12-30", "2020-W01-1", "2019-364"),
        ("2021-01-01", "2020-W53-5", "2021-001"),
        ("2024-12-31", "2025-W01-2", "2024-366"),
        ("9999-12-31", "9999-W52-5", "9999-365"),
    ] {
        let value = timestamp(week, "iso_week").unwrap();
        assert_eq!(value, timestamp(ordinal, "ordinal").unwrap());
        assert_eq!(value["utc"], format!("{utc}T00:00:00.000Z"));
        assert_eq!(value["iso_week"], week);
        assert_eq!(value["ordinal"], ordinal);
    }
    for input in ["2021-W53-1", "2020-W01-0", "2024-W1-1", "9999-W52-6"] {
        assert!(timestamp(input, "iso_week").is_err());
    }
    for input in ["2023-366", "0000-001", "2024-1", "2024-000"] {
        assert!(timestamp(input, "ordinal").is_err());
    }
    assert_eq!(timestamp("2021-01-01T01:00:00+08:00", "rfc3339").unwrap()["ordinal"], "2020-366");
}

// CLI 保留原工具名。桌面和客體有獨立名稱空間，避免同名工具互相遮蔽。
fn name(t: &Tool) -> String {
    if t.namespace == "cli" {
        t.name.clone()
    } else {
        format!("{}.{}", t.namespace, t.name())
    }
}
fn mcp_schema(tool: &Tool) -> Value {
    let mut schema = tool.schema();
    json!({
        "name":name(tool), "description":tool.description,
        "inputSchema":schema["parameters"].take()
    })
}

// 僅在工具已獲授權且可用時提供修正資訊，不回傳輸入值或未知欄名。
#[derive(Debug)]
struct ArgumentFailure(Value);

impl std::fmt::Display for ArgumentFailure {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        self.0.fmt(f)
    }
}

impl std::error::Error for ArgumentFailure {}

fn checked_arguments(tool: &Tool, input: Value) -> Result<std::collections::BTreeMap<String, String>> {
    let mut args = std::collections::BTreeMap::new();
    let mut non_string = Vec::new();
    let mut unexpected = 0;
    let object = input.is_object();
    if let Value::Object(fields) = input {
        for (key, value) in fields {
            if !tool.params.contains_key(&key) {
                unexpected += 1;
            } else if let Value::String(text) = value {
                args.insert(key, text);
            } else {
                non_string.push(key);
            }
        }
    }
    if object && unexpected == 0 && non_string.is_empty() && tool.accepts(&args) {
        return Ok(args);
    }
    let mut issues = tool.argument_issues(&args);
    issues.missing.retain(|key| !non_string.contains(key));
    issues.unexpected_count = unexpected;
    let mut details = json!(issues);
    details["non_string"] = json!(non_string);
    details["expected_object"] = json!(!object);
    Err(ArgumentFailure(json!({
        "error":"invalid_tool_arguments", "execution_state":"not_dispatched", "dispatched":false,
        "tool":name(tool), "inputSchema":tool.schema()["parameters"].take(),
        "argument_issues":details,
        "hint":"請依 inputSchema 提供字串物件，補齊缺少的欄位、移除多餘欄位並修正型別或選項，再用新請求送出。"
    })).into())
}

// 一般通道只接收客體讀值與純資料運算。背景桌面另用受限的工具清單。
#[cfg(target_os = "linux")]
pub(crate) const APPLE_TOOL_FRAME: u8 = 0x8a;

#[cfg(any(target_os = "linux", test))]
pub(crate) fn apple_tool_reply(request: &str) -> Option<String> {
    let (id, payload) = request.split_once('\t')?;
    uuid::Uuid::parse_str(id).ok()?;
    // 固定順序，讓只讀第一頁的舊版 Apple App 優先取得原有工具。
    const NAMES: &[&str] = &[
        "system_pressure", "memory_status", "calculate", "calculate_integer",
        "text_stats", "text_diff", "text_patch", "text_patch_reverse", "data_codec",
        "data_checksums", "timestamp_convert", "convert_world_time", "json_pointer",
        "json_tools", "table_query", "uuid_inspect", "regex_test",
        "table_tools", "table_join", "json_keys", "json_merge", "json_patch",
        "json_apply", "json_compare_records", "text_frequency", "color_contrast", "json_find_key", "data_pipeline", "text_diff_select", "text_diff_whitespace", "text_lines", "json_concat",
        "split_bill",
        "board_replay", "board_variation", "mines_hint", "starlight_hint", "starlight_play", "timesheet_total", "subnet_calc", "permission_mode", "permission_umask", "workday_calc", "json_rank", "json_pointer_page",
    ];
    const LIMIT: usize = 16384;
    let (payload, names) = match payload.strip_prefix("workspace\t") {
        // 舊版 Apple App 僅接受兩項工具，保留原目錄。
        Some("list") => ("list", &["desktop_workspaces", "desktop_open_background"][..]),
        Some(request) => (if request == "list-v2" { "list" } else { request },
            &["desktop_workspaces", "desktop_open_background", "desktop_open_group"][..]),
        None => (payload, NAMES),
    };
    let policy = Policy {
        allow: names.iter().copied().map(str::to_owned).collect(),
        ..Policy::default()
    };
    let result = if payload == "list" || payload.starts_with("list\t") {
        let page = || -> Option<Value> {
            let offset = match payload.strip_prefix("list\t") {
                Some(raw) => raw.parse::<usize>().ok()?,
                None => 0,
            };
            let catalog = catalog::tools();
            let available: Vec<_> = names.iter().filter_map(|&name| {
                catalog.iter().find(|tool| tool.name == name && policy.permits(tool) && catalog::available(tool))
            }).collect();
            let mut tools = Vec::new();
            // 預留識別碼、分隔符號、JSON 外框及最大續頁位置的空間。
            let mut bytes = id.len() + 1 + json!({"tools":[],"next_offset":available.len()}).to_string().len();
            for tool in available.get(offset..)? {
                let schema = tool.schema();
                bytes += schema.to_string().len() + usize::from(!tools.is_empty());
                if bytes > LIMIT { break; }
                tools.push(schema);
            }
            if tools.is_empty() { return None; }
            let next = offset + tools.len();
            let mut result = json!({"tools":tools});
            if next < available.len() { result["next_offset"] = json!(next); }
            Some(result)
        };
        page().unwrap_or_else(|| json!({"error":"工具清單位置無效或單項超過通道上限"}))
    } else {
        let (name, args) = payload.split_once('\t')?;
        let service = Service::new(Bridge {
            manifest: || None,
            dispatch: |_| bail!("客體工具不可派送桌面操作"),
        }, policy);
        let invoke = || -> Result<Value> {
            ensure!(service.policy.allow.contains(name), "未開放此工具");
            service.invoke(name, serde_json::from_str(args)?)
        };
        invoke().unwrap_or_else(|_| json!({"error":"工具不可用或參數錯誤，請檢查工具定義。"}))
    };
    let reply = format!("{id}\t{result}");
    Some(if reply.len() > LIMIT {
        format!("{id}\t{}", json!({"error":"工具結果超過 16 KiB，請縮小範圍。"}))
    } else {
        reply
    })
}

#[test]
fn apple_guest_tools_are_scoped_and_share_mcp_schemas() -> Result<()> {
    let id = uuid::Uuid::new_v4();
    let invoke = |payload: &str| -> Result<Value> {
        let reply = apple_tool_reply(&format!("{id}\t{payload}")).unwrap();
        let (tag, body) = reply.split_once('\t').unwrap();
        assert_eq!(tag, id.to_string());
        Ok(serde_json::from_str(body)?)
    };
    let mut entries = Vec::new();
    let mut request = "list".to_owned();
    loop {
        let page = invoke(&request)?;
        assert!(page.to_string().len() + 37 <= 16384);
        let tools = page["tools"].as_array().unwrap();
        assert!(!tools.is_empty());
        entries.extend_from_slice(tools);
        let Some(offset) = page["next_offset"].as_u64() else { break };
        assert_eq!(offset as usize, entries.len());
        request = format!("list\t{offset}");
    }
    let names: std::collections::HashSet<_> = entries.iter().map(|t| t["name"].as_str().unwrap()).collect();
    assert_eq!(names.len(), entries.len());
    assert!(names.contains("json_compare_records") && names.contains("table_join"));
    assert!(names.contains("json_pointer_page"));
    let paged=json!({"text":"[9007199254740993]","pointer":"/0","page":"1"});
    assert_eq!(invoke(&format!("json_pointer_page\t{paged}"))?["chunk"],"9007199254740993");
    assert!(names.contains("json_rank"));
    let rank = json!({"text":"[2,3,1]","from":"array","rows_pointer":"","pointer":"","order":"asc","limit":"2"});
    assert_eq!(invoke(&format!("json_rank\t{rank}"))?["text"], "[1,2]");
    assert!(names.contains("workday_calc"));
    let work = json!({"request":r#"{"start":"2024-02-28","offset":2,"holidays":["2024-02-29"]}"#});
    assert_eq!(invoke(&format!("workday_calc\t{work}"))?["end"], "2024-03-04");
    assert!(names.contains("split_bill"));
    let bill = json!({"request":r#"{"decimals":0,"people":[{"name":"甲","paid":"101"},{"name":"乙","paid":"0"}]}"#});
    assert_eq!(invoke(&format!("split_bill\t{bill}"))?["transfers"][0]["amount"], "50");
    assert!(names.contains("permission_mode") && names.contains("permission_umask"));
    assert_eq!(invoke("permission_mode\t{\"mode\":\"rwsr-x--T\"}")?["octal"], "5750");
    assert_eq!(invoke("permission_umask\t{\"mask\":\"027\"}")?["file"]["octal"], "0640");
    assert!(names.contains("text_diff_whitespace"));
    let args = json!({"left":" a\t\r\n","right":"a\n","context":"3","whitespace":"edges"});
    assert_eq!(invoke(&format!("text_diff_whitespace\t{args}"))?["equal"], true);
    assert!(names.contains("text_diff_select"));
    let args = json!({"left":"a\nb\n","right":"x\na\nc\n","context":"0","hunks":"2"});
    let selected = invoke(&format!("text_diff_select\t{args}"))?;
    assert_eq!(crate::text_diff::apply("a\nb\n",selected["text"].as_str().unwrap(),false)?["text"],"a\nc\n");
    assert!(names.contains("data_pipeline"));
    let pipeline = |steps: Value| invoke(&format!("data_pipeline\t{}", json!({
        "text":"{\"rows\":[{\"id\":\"001\",\"n\":3},{\"id\":\"002\",\"n\":12}]}",
        "steps":steps.to_string()
    })));
    let result = pipeline(json!([
        {"op":"select","pointer":"/rows"},
        {"op":"filter","pointer":"/n","test":"gt","value":"5"},
        {"op":"table","from":"records","to":"csv","action":"convert"}
    ]))?;
    assert_eq!(result, json!({"text":"id,n\n002,12","bytes":11,"steps":3}));
    for bad in [json!([]), json!([{"op":"shell"}]),
                json!([{"op":"json_merge","patch":{"pointer":"","call_id":"other"}}])] {
        assert!(pipeline(bad)?["error"].is_string());
    }
    assert!(!names.contains("desktop_workspaces") && !names.contains("desktop_open_background"));
    for denied in ["desktop_open_background\t{}", "workspace\tdesktop_switch_workspace\t{}",
                   "workspace\tcalculate\t{}", "workspace\tdesktop_move_window\t{}"] {
        assert!(invoke(denied)?["error"].is_string());
    }
    #[cfg(target_os = "linux")]
    {
        assert_eq!(invoke("workspace\tlist")?["tools"].as_array().unwrap().len(), 2);
        let page = invoke("workspace\tlist-v2")?;
        let entries = page["tools"].as_array().unwrap();
        assert_eq!(entries.iter().map(|t| t["name"].as_str().unwrap()).collect::<Vec<_>>(),
                   ["desktop_workspaces", "desktop_open_background", "desktop_open_group"]);
        assert!(entries[1]["parameters"]["properties"]["id"]["enum"].as_array().unwrap().contains(&json!("calculator")));
    }
    for bad in ["list\t-1", "list\t{}", "list\t99999", "list\t1\t2"] {
        assert!(invoke(bad)?["error"].is_string());
    }
    assert!(entries.iter().any(|t| t["name"] == "calculate"));
    assert!(entries.iter().all(|t| t["strict"] == true));
    let delta = crate::text_diff::compare("舊文", "新版", 0)?;
    for (tool, text, expected) in [("text_patch", "舊文", "新版"), ("text_patch_reverse", "新版", "舊文")] {
        assert!(entries.iter().any(|t| t["name"] == tool));
        let args = json!({"text":text, "patch":delta["text"]});
        assert_eq!(invoke(&format!("{tool}\t{args}"))?["text"], expected);
    }
    assert!(invoke("calculate\t{\"expression\":\"6*7\"}")?.to_string().contains("42"));
    for invalid in ["desktop.open_app\t{}", "host_file_open\t{}", "calculate\t{}", "text_stats\t[]"] {
        assert!(invoke(invalid)?["error"].is_string());
    }
    assert!(apple_tool_reply("wrong-id\tlist").is_none());
    Ok(())
}

pub struct Bridge {
    pub manifest: fn() -> Option<String>,
    pub dispatch: fn(&str) -> Result<Value>,
}
// 開啟視窗需要前景 Session，背景 Agent 不應收到此工具。
static OPEN: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "open_app",
        "Open an installed app by ID on the unlocked desktop when requested. Use search_apps first. Confirmation means the view was sent, not that loading finished.",
        &["id"],
    )
});
static FIND: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "find_tools",
        "搜尋此連線可用的工具及參數。可用 app:套件ID、app:完整顯示名稱或 app:前綴*，如 app:development.*（可接參數條件及用途，例如 app:development.json param:mode=sort）、完整工具名稱、用途或 cli:、desktop:、system: 前綴。用 is:transformable 篩選支援結果轉換的工具，is:core 篩選 Agent 核心工具。用 name:json_* 篩選工具短名稱，最多一個星號。用 args:text,mode=sort 精確指定全部參數，args:() 查無參數工具。可在用途前加 param:參數、param:參數=選項 或 param:*=選項（任一參數）。呼叫時使用 mcp_name。",
        &["query"],
    )
});
static LIST: std::sync::LazyLock<Tool> = std::sync::LazyLock::new(|| {
    Tool::new(
        "desktop",
        "list_tools",
        "依 app:套件ID、app:完整顯示名稱或 app:前綴*，如 app:development.*（可接參數條件及用途，例如 app:development.json param:mode=sort）、關鍵字或命名空間列出此連線可用的工具。用 is:transformable 篩選支援結果轉換的工具，is:core 篩選 Agent 核心工具。用 name:json_* 篩選工具短名稱，最多一個星號。用 args:text,mode=sort 精確指定全部參數，args:() 查無參數工具。可用 param:參數、param:參數=選項 或 param:*=選項（任一參數）篩選。query 可留空，offset 從 0 開始。用 next_offset 續查，mcp_names 可直接用於 tools/call。",
        &["query", "offset"],
    )
});

fn local_catalog(kernel: &[Tool]) -> super::ToolCatalog<'_> {
    let mut tools = super::tool_catalog(kernel, !kernel.is_empty(), false);
    // 探索留在本機，和派送共用同一份篩選規則，無需建立對話紀錄。
    tools.desktop.retain(|t| {
        !matches!(t.name(), "find_tools" | "list_tools")
            && (!kernel.is_empty() || t.name() == "local_time")
    });
    tools.desktop.extend([&*FIND, &*LIST]);
    if !kernel.is_empty() {
        tools.desktop.push(&OPEN);
    }
    tools.desktop.sort_unstable_by_key(|t| t.name());
    tools
}
impl Bridge {
    fn kernel(&self) -> Result<Vec<Tool>> {
        Ok((self.manifest)()
            .as_deref()
            .map(super::kernel_tools)
            .transpose()?
            .unwrap_or_default())
    }
}

#[derive(Default)]
struct Policy {
    allow: std::collections::BTreeSet<String>,
    deny: std::collections::BTreeSet<String>,
    page_size: Option<usize>,
    deferred: bool,
    parallel_queries: bool,
}

impl Policy {
    fn parse(args: &[String], server: bool) -> Result<Self> {
        let mut policy = Self::default();
        let known = std::cell::OnceCell::new();
        let mut args = args.iter();
        while let Some(flag) = args.next() {
            if flag == "--parallel-queries" {
                ensure!(server && !policy.parallel_queries, "--parallel-queries 限 MCP 服務指定一次");
                policy.parallel_queries = true;
                continue;
            }
            if flag == "--defer-tools" {
                ensure!(!policy.deferred, "重複的 --defer-tools");
                policy.deferred = true;
                continue;
            }
            let value = args.next().context("工具選項缺少值")?;
            let set = match flag.as_str() {
                "--allow" => &mut policy.allow,
                "--deny" => &mut policy.deny,
                "--page-size" if server && policy.page_size.is_none() => {
                    let n = super::retrieval::catalog_offset(value)
                        .filter(|n| (1..=128).contains(n))
                        .context("每頁工具數須為 1 至 128")?;
                    policy.page_size = Some(n);
                    continue;
                }
                _ => bail!("未知或重複的工具選項 {flag}"),
            };
            for raw in value.split(',') {
                let id = raw.trim();
                let (namespace, tool) = id.split_once('.').unwrap_or(("cli", id));
                ensure!(
                    crate::apps::valid_id(tool)
                        && matches!(namespace, "cli" | "desktop" | "system")
                        && (namespace == "system" || !tool.contains('.')),
                    "無效的工具識別碼 {id}"
                );
                // 核心工具會隨登入狀態改變。其他工具可在啟動時先檢查拼字。
                if namespace != "system" {
                    ensure!(
                        (namespace, tool) == OPEN.id()
                            || known
                                .get_or_init(|| super::tool_catalog(&[], true, false))
                                .get(namespace, tool)
                                .is_some(),
                        "未知的本機工具 {id}"
                    );
                }
                set.insert(if namespace == "cli" {
                    tool.to_owned()
                } else {
                    id.to_owned()
                });
            }
        }
        if policy.deferred {
            ensure!(policy.allow.iter().any(|id| !policy.deny.contains(id)),
                "按需模式須用 --allow 明列至少一個未排除的工具");
            ensure!(!policy.allow.contains("desktop.find_tools") && !policy.allow.contains("desktop.list_tools"),
                "按需模式已提供 agenticos.search，請移除允許清單中的 desktop.find_tools 和 desktop.list_tools");
        }
        Ok(policy)
    }
    fn needs_desktop(&self) -> bool {
        self.allow.is_empty()
            || self.allow.iter().any(|id| {
                id.contains('.')
                    && !self.deny.contains(id)
                    && !matches!(
                        id.as_str(),
                        "desktop.local_time" | "desktop.find_tools" | "desktop.list_tools"
                    )
            })
    }
    fn permits(&self, t: &Tool) -> bool {
        if self.allow.is_empty() && self.deny.is_empty() {
            return true;
        }
        let id = name(t);
        (self.allow.is_empty() || self.allow.contains(&id)) && !self.deny.contains(&id)
    }
}

#[derive(Clone, Copy, Default)]
struct Execution<'a> {
    preview: Option<&'a std::cell::OnceCell<String>>,
    stop: Option<&'a AtomicBool>,
    notify: Option<&'a dyn Fn(f64, usize, &str) -> Result<()>>,
    steps: usize,
}

impl Execution<'_> {
    fn report(&self, completed: f64, message: &str) -> Result<()> {
        ensure!(!self.stop.is_some_and(|flag| flag.load(Ordering::Acquire)), "工具要求已取消");
        if let Some(notify) = self.notify {
            notify(completed, self.steps + 1, message)?;
        }
        Ok(())
    }
}

struct Service {
    bridge: Bridge,
    policy: Policy,
    session: uuid::Uuid,
}
impl Service {
    fn new(bridge: Bridge, policy: Policy) -> Self {
        Self {
            bridge,
            policy,
            session: uuid::Uuid::new_v4(),
        }
    }

    fn kernel(&self) -> Result<Vec<Tool>> {
        if self.policy.needs_desktop() {
            self.bridge.kernel()
        } else {
            Ok(vec![])
        }
    }
    // 不保存舊目錄。登入狀態、可用執行檔或工具定義改變時要求重新列舉。
    fn cursor(&self, tools: &[&Tool], offset: usize) -> String {
        use sha2::{Digest, Sha256};
        let mut digest = Sha256::new();
        digest.update(self.session.as_bytes());
        digest.update(offset.to_le_bytes());
        for t in tools {
            // CLI 和桌面參數在行程內固定，核心可在連線中重新公告欄位。
            digest.update(t.params.len().to_le_bytes());
            for field in [t.namespace, t.name(), &t.description]
                .into_iter()
                .chain(t.params.keys().map(String::as_str))
            {
                digest.update(field.len().to_le_bytes());
                digest.update(field.as_bytes());
            }
        }
        format!("{offset}.{:x}", digest.finalize())
    }
    fn list(&self, cursor: Option<&str>) -> Result<Option<Value>> {
        if self.policy.deferred {
            return Ok(cursor.is_none().then(deferred::listing));
        }
        let kernel = self.kernel()?;
        let catalog = local_catalog(&kernel);
        let mut available = catalog::Availability::default();
        let tools: Vec<_> = catalog
            .iter(None)
            .filter(|t| self.policy.permits(t) && available.includes(t))
            .collect();
        let size = self.policy.page_size.unwrap_or(usize::MAX);
        let offset = if let Some(token) = cursor {
            let Some(start) = token
                .split_once('.')
                .and_then(|(s, _)| super::retrieval::catalog_offset(s))
                .filter(|&i| i > 0 && i < tools.len() && i % size == 0)
            else {
                return Ok(None);
            };
            if token != self.cursor(&tools, start) {
                return Ok(None);
            }
            start
        } else {
            0
        };
        let end = offset.saturating_add(size).min(tools.len());
        let page = tools[offset..end]
            .iter()
            .map(|t| mcp_schema(t))
            .collect::<Vec<_>>();
        let mut result = json!({});
        result["tools"] = Value::Array(page);
        if end < tools.len() {
            result["nextCursor"] = Value::String(self.cursor(&tools, end));
        }
        Ok(Some(result))
    }
    fn page<'a>(
        &self,
        catalog: &super::ToolCatalog<'a>,
        query: &str,
        start: usize,
        limit: usize,
    ) -> (Vec<&'a Tool>, Option<usize>) {
        let mut available = catalog::Availability::default();
        let (scope, text) = super::retrieval::scope(query);
        let mut visible = |t: &Tool| self.policy.permits(t) && available.includes(t);
        let mut page: Vec<_> = if text.is_empty() {
            catalog
                .iter(scope)
                .filter(|t| visible(t))
                .skip(start)
                .take(limit + 1)
                .collect()
        } else if !self.policy.allow.is_empty() && super::retrieval::qualified(text).is_none()
            && super::retrieval::app_query(text).is_none()
            && !super::retrieval::filter_query(text) {
            // 只為連線允許的工具算關鍵字分數。可用性仍按排名查詢。
            let allowed = self.policy.allow.difference(&self.policy.deny).filter_map(|id| {
                let (ns, key) = id.split_once('.').unwrap_or(("cli", id));
                catalog.get(ns, key)
            });
            super::retrieval::search(allowed, query, start.saturating_add(limit + 1),
                |t| available.includes(t))
                .into_iter()
                .skip(start)
                .collect()
        } else {
            super::retrieval::search_catalog(
                catalog,
                query,
                start.saturating_add(limit + 1),
                visible,
            )
            .into_iter()
            .skip(start)
            .collect()
        };
        let more = page.len() > limit;
        page.truncate(limit);
        let next = more.then(|| start + limit);
        (page, next)
    }
    fn discover(
        &self,
        catalog: &super::ToolCatalog<'_>,
        query: &str,
        offset: Option<&str>,
    ) -> Result<Value> {
        let browse = offset.is_some();
        let start = super::retrieval::catalog_offset(offset.unwrap_or("0"))
            .context("無效的工具清單位置")?;
        let limit = if browse { 16 } else { 6 };
        let (page, next) = self.page(catalog, query, start, limit);
        if browse {
            return Ok(json!({"query":query,"next_offset":next,
                "tools":page.iter().map(|t|format!("{}.{}",t.namespace,t.name())).collect::<Vec<_>>(),
                "mcp_names":page.iter().map(|t|name(t)).collect::<Vec<_>>() }));
        }
        let matches = page
            .iter()
            .map(|t| {
                let mut item = t.lookup_schema();
                item["mcp_name"] = Value::String(name(t));
                item
            })
            .collect::<Vec<_>>();
        Ok(json!({"matches":matches,"next_offset":next}))
    }
    fn invoke(&self, key: &str, args: Value) -> Result<Value> {
        self.invoke_observed(key, args, Execution::default())
    }
    fn invoke_observed(&self, key: &str, args: Value, run: Execution<'_>) -> Result<Value> {
        if self.policy.deferred {
            self.deferred(key, args, run)
        } else {
            self.dispatch_tool(key, args, run)
        }
    }
    fn dispatch_tool(&self, key: &str, args: Value, run: Execution<'_>) -> Result<Value> {
        self.resolve_tool(key, args, Some(run))
    }
    // 預檢與正式呼叫共用工具篩選及參數驗證。沒有執行環境時，到此為止。
    fn resolve_tool(&self, key: &str, args: Value, execution: Option<Execution<'_>>) -> Result<Value> {
        let (ns, tool) = key.split_once('.').unwrap_or(("cli", key));
        let kernel = if ns == "cli" || key == "desktop.local_time" {
            vec![]
        } else {
            self.kernel()?
        };
        let catalog = local_catalog(&kernel);
        let definition = catalog
            .get(ns, tool)
            .filter(|t| self.policy.permits(t) && catalog::available(t))
            .context("未知或無法使用的工具")?;
        let args = checked_arguments(definition, args)?;
        let Some(run) = execution else {
            return Ok(json!({
                "tool":name(definition), "schema_valid":true,
                "execution_state":"not_dispatched", "dispatched":false
            }));
        };
        run.report(0.0, "開始執行工具")?;
        let value = match ns {
            "cli" => {
                let report = |fraction| run.report(fraction, "正在校驗檔案");
                catalog::run_observed(tool, &args, None, run.stop, run.notify.map(|_| &report as _), run.preview)
            }
            "desktop" if tool == "find_tools" => self.discover(&catalog, &args["query"], None),
            "desktop" if tool == "list_tools" => {
                self.discover(&catalog, &args["query"], Some(&args["offset"]))
            }
            "desktop" if tool == "local_time" => {
                Ok(json!({"time":chrono::Local::now().to_rfc3339_opts(SecondsFormat::Secs,false)}))
            }
            _ => {
                ensure!(!kernel.is_empty(), "請先登入並解鎖 AgenticOS 桌面");
                (self.bridge.dispatch)(
                    &json!({"namespace":ns,"name":tool,"arguments":args}).to_string(),
                )
            }
        }?;
        if !failed_result(&value) {
            run.report(1.0, "工具已回傳結果")?;
        }
        Ok(value)
    }
}

// 只允許由桌面已驗證的使用者通道進入，絕不代理 CLI 的主機權限。
#[cfg(any(target_os = "linux", test))]
#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Request {
    namespace: String,
    name: String,
    arguments: std::collections::BTreeMap<String, String>,
}
#[cfg(any(target_os = "linux", test))]
impl Request {
    pub(crate) fn open_id(&self) -> Result<Option<&str>> {
        if (self.namespace.as_str(), self.name.as_str()) != OPEN.id() {
            return Ok(None);
        }
        ensure!(OPEN.accepts(&self.arguments), "invalid_tool_arguments");
        Ok(Some(&self.arguments["id"]))
    }
}
#[cfg(any(target_os = "linux", test))]
pub(crate) fn desktop(agent: &mut super::Agent<'_>, request: Request) -> Result<Value> {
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

fn failed_result(value: &Value) -> bool {
    value.get("error").is_some_and(|e| !e.is_null())
        || value.get("exit_code").and_then(Value::as_i64).is_some_and(|n| n != 0)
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
const QUEUE_URI: &str = "agenticos://mcp/queue";

fn respond(
    bridge: &Service,
    state: &mut State,
    request: Value,
    run: Execution<'_>,
    snapshot: Option<&dyn Fn() -> Value>,
) -> Option<Value> {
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
            json!({"protocolVersion":version,"capabilities":{"tools":{},"resources":{}},"serverInfo":{"name":"agenticos","version":env!("CARGO_PKG_VERSION")}})
        }
        _ if *state != State::Ready => return Some(error(id, -32002, "尚未完成初始化")),
        "resources/list" | "resources/templates/list" => {
            if !(params.is_object() || params.is_null()) || params.get("cursor").is_some() {
                return Some(error(id, -32602, "資源清單不接受游標"));
            }
            if method == Some("resources/templates/list") {
                json!({"resourceTemplates":[]})
            } else {
                json!({"resources":[{"uri":QUEUE_URI,"name":"MCP 工作佇列",
                    "description":"此連線的執行數、排隊量、容量與最近調度預算",
                    "mimeType":"application/json"}]})
            }
        }
        "resources/read" => {
            let Some(uri) = params["uri"].as_str() else {
                return Some(error(id, -32602, "缺少資源 URI"));
            };
            if uri != QUEUE_URI {
                return Some(error(id, -32002, "找不到資源"));
            }
            let Some(read) = snapshot else {
                return Some(error(id, -32603, "無法讀取連線狀態"));
            };
            json!({"contents":[{"uri":QUEUE_URI,"mimeType":"application/json","text":read().to_string()}]})
        }
        "tools/list" => {
            let cursor = match params.get("cursor") {
                None if params.is_object() || params.is_null() => None,
                Some(Value::String(token)) => Some(token.as_str()),
                _ => return Some(error(id, -32602, "工具清單參數無效")),
            };
            match bridge.list(cursor) {
                Ok(Some(v)) => v,
                Ok(None) => {
                    return Some(error(
                        id,
                        -32602,
                        "工具清單游標無效或已過期，請從第一頁重新查詢",
                    ));
                }
                Err(e) => return Some(error(id, -32603, &e.to_string())),
            }
        }
        "tools/call" => {
            let Some(tool) = params["name"].as_str() else {
                return Some(error(id, -32602, "未知的本機工具"));
            };
            let preview = std::cell::OnceCell::new();
            let run = Execution { preview: Some(&preview), ..run };
            match bridge.invoke_observed(
                tool,
                params
                    .get("arguments")
                    .cloned()
                    .unwrap_or_else(|| json!({})),
                run,
            ) {
                Ok(value) => {
                    let failed = failed_result(&value);
                    let structured = if value.is_object() {
                        value
                    } else {
                        json!({"result":value})
                    };
                    let mut content = vec![json!({"type":"text","text":structured.to_string()})];
                    if !failed && let Some(data) = preview.into_inner() {
                        content.push(json!({"type":"image","mimeType":"image/png","data":data}));
                    }
                    json!({"content":content,"structuredContent":structured,"isError":failed})
                }
                Err(e) => {
                    let mut result = json!({"content":[{"type":"text","text":e.to_string()}],"isError":true});
                    if let Ok(ArgumentFailure(details)) = e.downcast::<ArgumentFailure>() {
                        result["structuredContent"] = details;
                    }
                    result
                }
            }
        }
        _ => return Some(error(id, -32601, "不支援此方法")),
    };
    Some(json!({"jsonrpc":"2.0","id":id,"result":result}))
}
pub fn cli(bridge: Bridge, mode: &str, args: &[String]) -> Result<()> {
    let help = "agenticos --mcp [--parallel-queries] [--defer-tools] [--allow 工具清單] [--deny 工具清單] [--page-size 1..128]\nagenticos --local-tool --list [--defer-tools] [--allow 工具清單] [--deny 工具清單]\n--parallel-queries 依負載與積壓量同時執行最多四筆，額外名額限小型純計算，請按 id 配對回覆。\n以 resources/read 讀取 agenticos://mcp/queue 可查看此連線的排隊量與調度預算。\n按需模式 --defer-tools 須明列 --allow，只列出 agenticos.search 和 agenticos.call，--page-size 控制搜尋筆數（預設 3）。\n工具名稱以逗號分隔，排除優先。省略清單時使用全部可用工具。\nagenticos --local-tool [--check] 工具名稱 [參數JSON|-]\n--check 只檢查工具可用性、欄位、字串型別與列舉選項，不執行工具。\n省略參數或指定 - 時從標準輸入讀取 JSON 物件。";
    if args == ["--help"] {
        println!("{help}");
        return Ok(());
    }
    if mode == "--mcp" {
        return transport::serve(
            &Service::new(bridge, Policy::parse(args, true)?),
            io::stdin().lock(),
            io::BufWriter::new(io::stdout()),
        );
    }
    if args.first().is_some_and(|a| a == "--list") {
        let service = Service::new(bridge, Policy::parse(&args[1..], false)?);
        println!("{}", service.list(None)?.context("無法讀取工具清單")?);
        return Ok(());
    }
    let bridge = Service::new(bridge, Policy::default());
    let check = args.first().is_some_and(|arg| arg == "--check");
    let args = if check { &args[1..] } else { args };
    ensure!((1..=2).contains(&args.len()), "{help}");
    let mut raw = String::new();
    if let Some(value) = args.get(1).filter(|s| *s != "-") {
        raw.push_str(value)
    } else {
        io::stdin().take(LIMIT + 1).read_to_string(&mut raw)?;
    }
    ensure!(raw.len() as u64 <= LIMIT, "參數超過 256 KiB");
    let input = serde_json::from_str(&raw)?;
    let result = if check {
        bridge.resolve_tool(&args[0], input, None)?
    } else {
        bridge.invoke(&args[0], input)?
    };
    println!("{result}");
    Ok(())
}

#[test]
fn mcp_app_tools_follow_desktop_availability() -> Result<()> {
    let mut bridge = Service::new(
        Bridge {
            manifest: || None,
            dispatch: |s| Ok(serde_json::from_str(s)?),
        },
        Policy::default(),
    );
    let names = [
        "desktop.open_app",
        "desktop.describe_app",
        "desktop.read_app_field",
        "desktop.invoke_app_action",
    ];
    for unlocked in [false, true] {
        if unlocked {
            bridge.bridge.manifest = || Some("uname\t\t核心版本".into());
        }
        let list = bridge.list(None)?.unwrap();
        for name in names {
            assert_eq!(
                list["tools"]
                    .as_array()
                    .unwrap()
                    .iter()
                    .filter(|t| t["name"] == name)
                    .count(),
                usize::from(unlocked)
            );
        }
        let found = bridge.invoke("desktop.list_tools", json!({"query":"app:studio.notebook","offset":"0"}))?;
        let expected = if unlocked {
            json!(["desktop.describe_app","desktop.open_app","desktop.read_app_field","desktop.invoke_app_action"])
        } else { json!([]) };
        assert_eq!(found["mcp_names"], expected);
        let open = bridge.invoke(names[0], json!({"id":"studio.notebook"}));
        assert_eq!(open.is_ok(), unlocked);
        if unlocked {
            assert_eq!(open?["name"], "open_app");
        }
        assert!(
            bridge
                .invoke(names[0], json!({"id":"a","extra":"b"}))
                .is_err()
        );
    }
    Ok(())
}

#[test]
fn mcp_filtered_catalog_matches_calls_and_ignores_unneeded_desktop() -> Result<()> {
    let options = [
        "--allow",
        "desktop.find_tools,desktop.list_tools,text_stats,calculate",
        "--deny",
        "cli.calculate",
    ];
    let service = Service::new(
        Bridge {
            manifest: || panic!("純本機工具不需探測桌面"),
            dispatch: |_| panic!("不可派送到桌面"),
        },
        Policy::parse(&options.map(String::from), true)?,
    );
    let listed = service.list(None)?.unwrap();
    let names = listed["tools"]
        .as_array()
        .unwrap()
        .iter()
        .map(|t| t["name"].as_str().unwrap())
        .collect::<Vec<_>>();
    assert_eq!(
        names,
        ["text_stats", "desktop.find_tools", "desktop.list_tools"]
    );
    for id in ["calculate", "cli.calculate"] {
        assert!(service.invoke(id, json!({"expression":"1+2"})).is_err());
    }
    assert!(service.invoke("system.uname", json!({})).is_err());
    let found = service.invoke("desktop.find_tools", json!({"query":"cli.text_stats"}))?;
    assert_eq!(found["matches"][0]["mcp_name"], "text_stats");
    assert_eq!(
        found["matches"][0]["tool"]["parameters"],
        listed["tools"][0]["inputSchema"]
    );
    assert_eq!(
        service.invoke("desktop.find_tools", json!({"query":"cli.calculate"}))?["matches"],
        json!([])
    );
    let page = service.invoke("desktop.list_tools", json!({"query":"","offset":"0"}))?;
    assert_eq!(page["mcp_names"], json!(names));
    Ok(())
}

#[test]
fn mcp_cursor_tracks_connection_and_current_kernel() -> Result<()> {
    fn connected() -> Result<Service> {
        Ok(Service::new(
            Bridge {
                manifest: || Some("uname\t\t版本".into()),
                dispatch: |s| Ok(serde_json::from_str(s)?),
            },
            Policy::parse(
                &[
                    "--allow",
                    "text_stats,system.uname,desktop.open_app,desktop.find_tools",
                    "--page-size",
                    "2",
                ]
                .map(String::from),
                true,
            )?,
        ))
    }
    let mut service = connected()?;
    let first = service.list(None)?.unwrap();
    let token = first["nextCursor"].as_str().unwrap();
    let second = service.list(Some(token))?.unwrap();
    assert_eq!(second["tools"][1]["name"], "system.uname");
    assert!(second.get("nextCursor").is_none());
    assert!(connected()?.list(Some(token))?.is_none());
    assert!(service.list(Some("1.invalid"))?.is_none());
    assert_eq!(
        service.invoke("desktop.find_tools", json!({"query":"desktop.open_app"}))?["matches"][0]["mcp_name"],
        "desktop.open_app"
    );
    assert_eq!(
        service.invoke("system.uname", json!({}))?["namespace"],
        "system"
    );
    service.bridge.manifest = || Some("uname\tpath\t版本".into());
    assert!(service.list(Some(token))?.is_none());
    service.bridge.manifest = || None;
    assert!(service.list(Some(token))?.is_none());
    assert!(service.invoke("system.uname", json!({})).is_err());
    assert!(
        service
            .invoke("desktop.open_app", json!({"id":"studio.notebook"}))
            .is_err()
    );
    Ok(())
}
