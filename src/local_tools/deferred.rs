//! 只在明確指定允許清單時提供按需調用。兩個入口都沿用連線的工具篩選與參數檢查。
use super::super::retrieval;
use super::{ArgumentFailure, Service, catalog, failed_result};
use crate::transform::Pipeline;
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};

// 預檢與正式按需工具的轉換結果必須使用相同格式。
pub(super) fn transformed(text: String) -> Value {
    let bytes = text.len();
    let mut output = serde_json::Map::new();
    output.insert("text".into(), Value::String(text));
    output.insert("bytes".into(), Value::from(bytes));
    Value::Object(output)
}

pub(super) fn tool_pipeline(id: &str, steps: &Value) -> Result<Pipeline> {
    ensure!(catalog::plan_diagnostic(id), "此工具不支援 steps");
    Pipeline::parse(&serde_json::to_string(steps)?)
}

// 只有明確要求說明時才建立長字串的 JSON 回覆。
const SEARCH_HELP: &str = r#"搜尋此連線允許的工具。前加 options: 取得必填字串參數與列舉值，空陣列表示沒有列舉。可用 options: 搭配 names。前加 schema: 取得完整 inputSchema 並省略工具說明，亦可用 query 為 schema: 搭配 names。前加 ids: 只回傳完整 ID 字串，選定後以 names 查規格。查詢前加 brief: 只列 id、調用名稱 name 和參數名 params。選定後可用空字串 query 搭配 names 陣列按名稱查完整規格，indexes 對應本頁每項在 tools 的位置，無權使用或未知為 null，next_offset 按輸入位置續查。query 可用 app:套件ID、app:完整顯示名稱或 app:前綴*，如 app:development.*（可接參數條件及用途，例如 app:development.json param:mode=sort，單一套件也可用操作簡稱如 app:development.json list keys）、用途、完整名稱或 cli:、desktop:、system:，空字串列出全部。用 multi:文字統計 | 計算機 同查最多六個用途，結果交錯去重。將 multi: 換成 first: 可只取各項首選，重複的工具只列一次。task_offsets 依序列出每項首個候選從 0 起算的全域位置，無符合項為 null。用 is:checkable 篩選支援數值預檢的工具，is:transformable 篩選支援結果轉換的工具，is:core 篩選 Agent 核心工具。用 name:json_*,table_query 比對任一短名稱，逗號分隔最多 16 項，每項最多一個星號。用 exclude:json_tools,table_* 依相同規則排除工具。用 inputs:text,mode=sort 找出只需其中部分或全部欄位的工具（至少一欄）。用 args:text,mode=sort 精確指定全部參數，args:() 查無參數工具。可在用途前加 param:參數、param:參數=選項 或 param:*=選項（任一參數），例如 cli:param:mode=sort。用 next_offset 續查。transformable 列出本頁支援 steps 的名稱。將 name 和依 inputSchema 填寫的 arguments 交給 agenticos.call。"#;
const STEPS_HELP: &str = r#"同 --transform，合計最多 4096 UTF-8 位元組。每步的輸入及結果最多 256 KiB。text_diff 用 right 指定新版，ignore_case 為 true 時忽略大小寫，output 可選 patch、added、removed、merged（合併後全文）、ranges（行號）、spans（行內範圍）或 segments（分段欄位），可用 hunks 選區塊、context 預設 3，可選 whitespace 為 exact、leading、trailing、edges、tabs2、tabs4、tabs8、collapse 或 all（leading 忽略行首空白，tabs2/4/8 以定位點欄數比較縮排）。text_patch 用 patch 指定差異，可設 reverse 為 true 從新版還原原文。table_join 用 lookup 指定對照表，另填 from、to、lookup_format、join 物件。coalesce 依 pointers（1 至 16 個 JSON Pointer）選首個存在且非 null 的值，保留 JSON 型別。skip_empty=true 也跳過空字串、空陣列和空物件。全缺時預設失敗，可用 default_json 字串指定 JSON 預設值。省略 from 處理整份輸入，指定 array 或 jsonl 則逐列選值，可用 rows_pointer。collect 的 items 指定 1 至 16 項，各用 pointer 取值，依序組成陣列。每項都加不同的 name 則組成物件。從 JSON 字串內再取值可加 json_pointer。collect 的 items 及 project、group_count、dedup 的 fields 每欄可改用 pointers 陣列依序取首個非 null 值，支援 skip_empty 和 default_json，不能與 pointer 混用。json_set 用 mode 選 union、intersection、difference 或 symmetric-difference，right 指定第二份陣列。json_zip 用 right 逐項配對等長陣列。json_concat 用 right 串接兩份陣列，保留順序和重複值。json_patch 用 right 指定目標。json_apply 和 json_merge 用 patch 指定操作清單或部分設定。雙輸入步驟可用 pointer 指定原文，第二份資料可傳字串或含 pointer 的物件，皆取自本步輸入。regex_values 和 regex_unique 以 pattern、group 字串擷取群組值陣列，後者依首次出現順序去重。regex_frequency 用 pattern、group 字串（0、群組編號或名稱）統計出現次數，回傳 value、count 陣列。regex_csv 依 pattern 群組順序輸出含欄名的 CSV，regex_records 用 pattern 擷取捕獲群組為物件陣列，regex_split 切分為字串陣列，regex_format 用 pattern 和 template 擷取符合內容並以換行串接，regex_replace 以 replacement 取代，可加 only 字串指定全文比對筆次（從 1 起算，例如 2,4-6）。regex_lines 逐行篩選文字，lines 必填 keep 或 exclude，keep 可加 context（前後各 0 至 20 行），before_context 和 after_context 分別覆寫前文與後文行數（各 0 至 20）。兩種篩行皆可用 line_numbers=true 加上原文行號，選取行用冒號，前後文用連字號。四者都需 pattern，可選 flags（imsl，l 以純文字搜尋和取代）。pluck 以 pointer 從每筆取出單一值為 JSON 陣列，可選 from（array 或 jsonl）與 rows_pointer。lines=true 改為每行一個純量，拒絕內含換行的字串。text_lines 用 mode 指定 asc、desc、unique、duplicates、reverse、trim 或 nonblank。dedup 用 fields（各含 name 與 pointer）依純量欄位組合去重，keep 選 first（預設）或 last，依保留列的原順序輸出完整紀錄，支援 from 與 rows_pointer。group_count 用 fields（各含 name 與 pointer）依純量欄位組合計數，輸出欄位與 count，stats_pointer 指定數值路徑，另回傳 stats（count、non_numeric、min、max、mean，非數值不轉型，缺欄報錯），distinct_pointer 指定組內純量路徑，另回傳 distinct_count（null 算一種），include_rows 為 true 時另以 rows 陣列保留每組完整原列，支援 from 與 rows_pointer。rank 依 pointer 取數值最高的 limit 筆（1 至 4096），選填 group_pointer 按純量分組各取 limit 筆，依組別首次出現順序平鋪，合計最多 4096 筆，ascending 為 true 改取最低，text 為 true 按文字排序。同分保留原順序，支援 from 與 rows_pointer。filter 以 pointer 指定每列欄位，value 一律填字串。test 選文字 eq、ne、contains、starts_with、ends_with 或十進位 num_eq、num_ne、gt、gte、lt、lte。支援 from（array 或 jsonl）與 rows_pointer，缺欄失敗。slice 指定 limit 筆數，offset 從 0 起算，負數從尾端算。from 選 array（預設，可加 pointer）、jsonl、lines 或 text（Unicode 碼點）。前兩者輸出 JSON 陣列。"#;

pub(super) fn listing() -> Value {
    json!({"tools":[
        {"name":"agenticos.search",
         "description":"搜尋允許的工具。query 填用途、完整名稱、app:套件ID 或空字串列出全部，前加 ids: 只列完整 ID，brief: 查摘要，options: 查必填字串參數與選項（[] 無列舉），schema: 查輸入規格。搭配 names 陣列時，query 留空取完整規格或填 schema:、options:，依 next_offset 續查。空 query 搭配 help=search 查進階搜尋，help=steps 查轉換語法。",
         "inputSchema":{"type":"object","required":["query"],"additionalProperties":false,
            "properties":{"query":{"type":"string","maxLength":4096},
                "help":{"type":"string","enum":["search","steps"]},
                "names":{"type":"array","items":{"type":"string","minLength":1,"maxLength":64},
                         "minItems":1,"maxItems":super::preflight::MAX_CHECKS},
                "offset":{"type":"integer","minimum":0},
                "limit":{"type":"integer","minimum":1,"maximum":128,"description":"本次筆數。ids: 和 brief: 可一次取 128 筆，完整規格預設上限 3 筆。均受 --page-size 限制，依 next_offset 續查。"}}}},
        {"name":"agenticos.call",
         "description":"以目前帳號執行一個允許的工具，可能修改檔案或系統。先用 agenticos.search 確認用途和參數。check_only=true 只預檢規格，加 expect 則在本機試算純計算工具，核對 value_check.status 是否為 valid，不派送。省略或設為 false 才執行。若未派送，請一併檢查 argument_issues 和 step_issues，步驟索引從 0 起算。僅對搜尋結果 transformable 中的工具可選填 steps 陣列，在本機處理成功結果後回傳 text 和 bytes。例 [{\"op\":\"select\",\"pointer\":\"/stdout\"},{\"op\":\"lines\",\"contains\":\"WARN\"}]。",
         "inputSchema":{"type":"object","required":["name","arguments"],"additionalProperties":false,
            "properties":{"check_only":{"type":"boolean","default":false},"name":{"type":"string"},"arguments":{"type":"object","additionalProperties":{"type":"string"}},
                "expect":{"type":"array","minItems":1,"maxItems":super::expect::LIMIT,"items":{"type":"object","required":["pointer"]},
                    "description":"限 check_only=true。每項填 JSON Pointer 欄位 pointer 和一個條件 equals、contains、type、exists、length、lt、lte、gt 或 gte。可加 each 相對指標逐筆檢查非空陣列。"},
                "steps":{"type":"array","minItems":1,"maxItems":Pipeline::MAX_STEPS,"description":"僅支援 transformable 列出的工具。向 agenticos.search 傳空 query 與 help=steps 查完整語法。",
                    "items":{"type":"object","required":["op"],"properties":{"op":{"type":"string","enum":["select","lines","slice","filter","rank","group_count","dedup","pluck","text_lines","regex_records","regex_csv","regex_frequency","regex_values","regex_unique","regex_split","regex_lines","regex_format","regex_replace","json_find_key","project","text_diff","text_patch","coalesce","collect","json_concat","json_zip","json_set","json_patch","json_apply","json_merge","table_join","table_query","table","codec","json","sha256"]}}}}}}}
    ]})
}

impl Service {
    pub(super) fn deferred(
        &self,
        key: &str,
        mut args: Value,
        run: super::Execution<'_>,
    ) -> Result<Value> {
        let fields = args.as_object_mut().context("參數須為物件")?;
        match key {
            "agenticos.search" => {
                if let Some(topic) = fields.remove("help") {
                    ensure!(fields.len() == 1 && fields.get("query").and_then(Value::as_str) == Some(""),
                        "help 必須搭配空 query，不可與搜尋條件合用");
                    let text = match topic.as_str() {
                        Some("search") => SEARCH_HELP,
                        Some("steps") => STEPS_HELP,
                        _ => bail!("help 須為 search 或 steps"),
                    };
                    return Ok(json!({"help":topic,"description":text}));
                }
                let offset = match fields.remove("offset") {
                    None => 0,
                    Some(v) => v
                        .as_u64()
                        .and_then(|n| usize::try_from(n).ok())
                        .context("offset 須為非負整數")?,
                };
                let requested = fields.remove("limit").map(|v| {
                    v.as_u64()
                        .filter(|n| (1..=128).contains(n))
                        .map(|n| n as usize)
                        .context("limit 須為 1 至 128 的整數")
                }).transpose()?;
                let names = fields.remove("names");
                ensure!(fields.len() == 1, "搜尋只接受 query、names、offset 和 limit");
                let query = fields
                    .get("query")
                    .and_then(Value::as_str)
                    .context("query 須為字串")?;
                ensure!(query.chars().count() <= 4096, "查詢超過 4096 字元");
                run.report(0.0, "正在搜尋工具")?;
                let normalized = retrieval::query_width(query);
                let (detail, text) = retrieval::detail_query(&normalized);
                let ids = detail == retrieval::Detail::Ids;
                let named_preview = matches!(detail, retrieval::Detail::Schema | retrieval::Detail::Options);
                if let Some(names) = names {
                    ensure!(query.is_empty() || (named_preview && text.is_empty()), "指定 names 時 query 須留空或填 schema:、options:");
                    let limit = requested.unwrap_or(usize::MAX).min(self.policy.page_size.unwrap_or(3));
                    let result = self.describe_page(&names, offset, limit, detail, run)?;
                    run.report(1.0, "查詢完成")?;
                    return Ok(result);
                }
                let query = text;
                let (scope, text) = retrieval::scope(query);
                let kernel =
                    if scope.or_else(|| retrieval::qualified(text).map(|p| p.0)) == Some("cli") {
                        vec![]
                    } else {
                        self.kernel()?
                    };
                let catalog = self.catalog(&kernel);
                // 未指定筆數時沿用連線的分頁方式。摘要可放大，仍遵守明示的上限。
                let default_size = self.policy.page_size.unwrap_or(3);
                let cap = self.policy.page_size.unwrap_or(if detail == retrieval::Detail::Brief || ids { 128 } else { 3 });
                let limit = requested.unwrap_or(default_size).min(cap);
                let (page, next, tasks) = self.page(&catalog, query, offset, limit);
                if ids {
                    let tools = Value::Array(page.into_iter().map(|tool| detail.describe(tool)).collect());
                    run.report(1.0, "搜尋完成")?;
                    return Ok(tasks.attach(json!({"tools":tools,"next_offset":next})));
                }
                let transformable = page
                    .iter()
                    .filter(|t| retrieval::transformable(t))
                    .map(|t| t.name())
                    .collect::<Vec<_>>();
                let tools = page.into_iter().map(|tool| self.search_item(tool, detail)).collect::<Vec<_>>();
                run.report(1.0, "搜尋完成")?;
                Ok(tasks.attach(json!({"tools":tools,"next_offset":next,"transformable":transformable})))
            }
            "agenticos.call" => {
                let check_only = match fields.remove("check_only") {
                    None => false,
                    Some(Value::Bool(flag)) => flag,
                    Some(_) => bail!("check_only 須為布林值"),
                };
                let expect = fields.remove("expect");
                ensure!(expect.is_none() || check_only, "expect 須搭配 check_only=true");
                let steps = fields.remove("steps");
                ensure!(
                    fields.len() == 2,
                    "調用只接受 name、arguments 及選填的 check_only、steps、expect"
                );
                let arguments = fields
                    .remove("arguments")
                    .context("缺少 arguments")?;
                let target = fields
                    .get("name")
                    .and_then(Value::as_str)
                    .context("name 須為字串")?;
                // 不遞迴進入轉接工具，也不在拒絕請求時探測桌面。
                let id = target.strip_prefix("cli.").unwrap_or(target);
                ensure!(
                    self.policy.allow.contains(id) && !self.policy.deny.contains(id),
                    "未知或無法使用的工具"
                );
                if let Some(expect) = expect {
                    // 只建立本機計算目錄，不探測桌面，不經過正式派送器。
                    let mut call = json!({"name":target});
                    call["expect"] = expect;
                    call["arguments"] = arguments;
                    if let Some(steps) = steps {
                        call["steps"] = steps;
                    }
                    let mut details = self.check_with_schemas(
                        &call, &self.catalog(&[]), None, Some(run), None,
                    );
                    details["execution_state"] = json!("not_dispatched");
                    details["dispatched"] = json!(false);
                    if details["schema_valid"] != true {
                        return Err(ArgumentFailure(details).into());
                    }
                    return Ok(details);
                }
                // 預檢與正式調用共用資格和語法檢查，不以預檢結果取代派送時的驗證。
                let pipeline = match steps {
                    None => None,
                    Some(value) => match tool_pipeline(id, &value) {
                        Ok(plan) => Some(plan),
                        Err(_) => {
                            // 只有失敗才逐步診斷。沿用批次預檢的權限與欄位過濾，不轉傳解析器原文。
                            // 不為不支援轉換的桌面與核心工具探測工作階段。
                            let call = json!({"name":target, "arguments":arguments, "steps":value});
                            let mut details = self.check_one(&call, &self.catalog(&[]));
                            ensure!(details.get("step_issues").is_some(), "未知或無法使用的工具");
                            details["execution_state"] = json!("not_dispatched");
                            details["dispatched"] = json!(false);
                            details["hint"] = json!("請修正 argument_issues 和 step_issues 指出的項目，步驟索引從 0 起算。可先用 check_only 預檢。");
                            return Err(ArgumentFailure(details).into());
                        }
                    },
                };
                if check_only {
                    let mut result = self.resolve_tool(target, arguments, None)?;
                    if let Some(steps) = pipeline {
                        result["steps_checked"] = json!(steps.len());
                    }
                    return Ok(result);
                }
                let Some(pipeline) = pipeline else {
                    return self.dispatch_tool(target, arguments, run);
                };
                let run = super::Execution {
                    steps: pipeline.len(),
                    ..run
                };
                let value = self.dispatch_tool(target, arguments, run)?;
                ensure!(!failed_result(&value), "工具執行失敗，未轉換結果");
                let text =
                    pipeline.apply_observed(&serde_json::to_string(&value)?, run.stop, |step| {
                        if run.notify.is_some() {
                            run.report((step + 1) as f64, &format!("已完成第 {step} 步轉換"))?;
                        }
                        Ok(())
                    })?;
                Ok(transformed(text))
            }
            _ => bail!("按需模式請使用 agenticos.search 或 agenticos.call"),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::super::{Bridge, Policy};
    use super::*;

    fn service(allowed: &str) -> Result<Service> {
        let policy = Policy::parse(
            &[
                "--defer-tools",
                "--allow",
                allowed,
                "--deny",
                "cli.calculate",
                "--page-size",
                "1",
            ]
            .map(String::from),
            true,
        )?;
        Ok(Service::new(
            Bridge {
                manifest: || panic!("不應查詢桌面"),
                dispatch: |s| Ok(serde_json::from_str(s)?),
            },
            policy,
        ))
    }

    #[test]
    fn filtered_tools_recheck_permissions_and_schema() -> Result<()> {
        for bad in [
            "calculate",
            "",
            "desktop.list_tools",
            "desktop.find_tools",
            "agenticos.call",
        ] {
            assert!(service(bad).is_err());
        }
        assert!(Policy::parse(&["--defer-tools".into()], true).is_err());
        let service = service("json_tools,calculate,cli.text_stats")?;
        let tools = service.list(None)?.unwrap();
        assert_eq!(tools["tools"].as_array().unwrap().len(), 2);
        assert!(service.list(Some("1"))?.is_none());
        let search = |args| service.invoke("agenticos.search", args);
        let first = search(json!({"query":""}))?;
        assert_eq!(search(json!({"query":"","limit":128}))?, first);
        assert_eq!(search(json!({"query":"brief:","limit":128}))?["next_offset"], 1);
        for limit in [json!(0), json!(129), json!("3"), json!(1.5), Value::Null] {
            assert!(search(json!({"query":"brief:","limit":limit})).is_err());
        }
        assert_eq!(first["next_offset"], 1);
        assert_eq!(first["tools"][0]["name"], "json_tools");
        assert!(
            first["tools"][0]["inputSchema"]["properties"]["mode"]["enum"]
                .as_array()
                .unwrap()
                .contains(&json!("sort"))
        );
        let next = search(json!({"query":"","offset":1}))?;
        assert_eq!(next["tools"][0]["name"], "text_stats");
        assert!(next["next_offset"].is_null());
        assert_eq!(
            search(json!({"query":"cli.calculate"}))?["tools"],
            json!([])
        );
        assert!(search(json!({"query":"","offset":"0"})).is_err());
        assert!(search(json!({"query":"","unknown":true})).is_err());
        assert!(service.invoke("text_stats", json!({"text":"x"})).is_err());
        let call = |name: &str, args: Value| {
            service.invoke("agenticos.call", json!({"name":name,"arguments":args}))
        };
        for id in [
            "cli.calculate",
            "calculate",
            "agenticos.call",
            "desktop.local_time",
            "system.uname",
        ] {
            assert!(call(id, json!({"expression":"1+2"})).is_err());
        }
        assert!(call("json_tools", json!({"text":"1","mode":"invalid"})).is_err());
        assert!(call("json_tools", json!({"text":1,"mode":"validate"})).is_err());
        assert_eq!(
            call("json_tools", json!({"text":"1","mode":"validate"}))?,
            json!({"valid":true})
        );
        Ok(())
    }

    #[test]
    fn pipeline_rejects_ineligible_targets_before_dispatch() -> Result<()> {
        let service = service("desktop.open_app,system.uname,json_tools,calculate")?;
        for name in [
            "desktop.open_app",
            "system.uname",
            "cli.calculate",
            "calculate",
        ] {
            let args = json!({"name":name,"arguments":{},"steps":[{"op":"sha256"}]});
            assert!(service.invoke("agenticos.call", args).is_err());
        }
        assert!(failed_result(&json!({"exit_code":1,"stdout":"partial"})));
        assert!(failed_result(&json!({"error":"failed"})));
        assert!(!failed_result(&json!({"exit_code":0,"error":null})));
        let query = service.invoke("agenticos.search", json!({"query":"cli.json_tools"}))?;
        assert_eq!(query["transformable"], json!(["json_tools"]));
        Ok(())
    }

    #[test]
    fn desktop_is_checked_again_after_search() -> Result<()> {
        let mut s = service("text_stats,desktop.open_app,system.uname")?;
        assert_eq!(s.list(None)?, Some(listing()));
        assert_eq!(
            s.invoke("agenticos.search", json!({"query":"cli.text_stats"}))?["tools"][0]["name"],
            "text_stats"
        );
        s.bridge.manifest = || Some("uname\t\t版本".into());
        for (name, args) in [
            ("system.uname", json!({})),
            ("desktop.open_app", json!({"id":"development.json"})),
        ] {
            let query = json!({"query":name});
            let call = json!({"name":name,"arguments":args});
            let unlocked = s.bridge.manifest;
            assert_eq!(
                s.invoke("agenticos.search", query.clone())?["tools"][0]["name"],
                name
            );
            assert_eq!(s.invoke("agenticos.call", call.clone())?["arguments"], args);
            s.bridge.manifest = || None;
            assert!(s.invoke("agenticos.call", call).is_err());
            assert_eq!(s.invoke("agenticos.search", query)?["tools"], json!([]));
            s.bridge.manifest = unlocked;
        }
        Ok(())
    }
}
