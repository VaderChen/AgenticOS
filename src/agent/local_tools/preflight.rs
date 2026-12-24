//! 預設只檢查規格。選用的數值預檢只做記憶體內試算，絕不派送工具。
use super::super::{ToolCatalog, retrieval::Detail};
use super::expect;
use super::{ArgumentFailure, Execution, Service, name};
use crate::data::transform::Pipeline;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::sync::atomic::Ordering;

pub(super) const MAX_CHECKS: usize = 16;

pub(super) fn capabilities() -> Value {
    json!({"maxCalls":MAX_CHECKS,"includeErrorSchemas":true,"checkValues":true,"expect":expect::capabilities(),"valueSummary":true,"maxSteps":Pipeline::MAX_STEPS,
           "maxStepBytes":Pipeline::MAX_STEP_BYTES})
}

// 不轉送解析器訊息、未知欄名或使用者提供的操作名稱。
fn diagnostic(index: usize, error: &anyhow::Error) -> Value {
    if let Some(setting) = error.downcast_ref::<crate::data::transform::InvalidSetting>() {
        return json!({"index":index,"reason":"invalid_setting","field":setting.0});
    }
    if let Some(parse) = error.downcast_ref::<serde_json::Error>() {
        let message = parse.to_string();
        // 只允許回傳已知的結構欄位。若解析器格式有變，仍會標示結構錯誤。
        if let Some((key, _)) = message
            .strip_prefix("missing field `")
            .and_then(|s| s.split_once('`'))
        {
            if matches!(
                key,
                "op" | "pointer"
                    | "limit"
                    | "test"
                    | "value"
                    | "fields"
                    | "name"
                    | "items"
                    | "mode"
                    | "from"
                    | "to"
                    | "action"
                    | "pattern"
                    | "template"
                    | "replacement"
                    | "query"
                    | "lookup"
                    | "right"
                    | "patch"
                    | "key"
                    | "lookup_format"
                    | "join"
                    | "output"
            ) {
                return json!({"index":index,"reason":"missing_field","field":key});
            }
        }
        return json!({"index":index,"reason":"invalid_structure"});
    }
    json!({"index":index,"reason":"invalid_setting"})
}

// 各步設定不依賴前一步的輸出。逐步共用正式解析器，失敗時不用重新編譯整批正規表示式。
fn check_steps(steps: &Value) -> Result<Vec<Pipeline>, Value> {
    let Some(list) = steps.as_array() else {
        return Err(json!({"reason":"expected_array"}));
    };
    if !(1..=Pipeline::MAX_STEPS).contains(&list.len()) {
        return Err(json!({"reason":"step_count","min":1,"max":Pipeline::MAX_STEPS}));
    }
    if steps.to_string().len() > Pipeline::MAX_STEP_BYTES {
        return Err(json!({"reason":"too_large","max_bytes":Pipeline::MAX_STEP_BYTES}));
    }
    let mut compiled = Vec::with_capacity(list.len());
    let mut indexes = Vec::new();
    let mut details = Vec::new();
    for (index, step) in list.iter().enumerate() {
        let single = format!("[{step}]");
        match Pipeline::parse(&single) {
            Ok(step) => compiled.push(step),
            Err(error) => {
                indexes.push(index);
                details.push(diagnostic(index, &error));
            }
        }
    }
    if indexes.is_empty() {
        Ok(compiled)
    } else {
        Err(json!({"reason":"invalid_steps","indexes":indexes,"details":details}))
    }
}

// 僅使用既有純函式清單。錯誤可能含有私人資料，回覆只提供狀態及步驟索引。
fn check_values(
    tool: &str,
    args: &std::collections::BTreeMap<String, String>,
    steps: Vec<Pipeline>,
    checks: &[expect::Expect<'_>],
    run: Execution<'_>,
    capture: Option<&mut Value>,
) -> Value {
    let value = match super::catalog::pure_calculation(tool, args) {
        Ok(Some(value)) => value,
        Ok(None) => return json!({"status":"unsupported"}),
        Err(_) => return json!({"status":"invalid_input"}),
    };
    let value = if steps.is_empty() {
        value
    } else {
        let mut text = value.to_string();
        drop(value);
        for (index, step) in steps.into_iter().enumerate() {
            match step.apply_observed(&text, run.stop, |_| Ok(())) {
                Ok(next) => text = next,
                Err(_) => return json!({"status":"invalid_step_input","index":index}),
            }
        }
        if checks.is_empty() && capture.is_none() {
            return json!({"status":"valid"});
        }
        super::deferred::transformed(text)
    };
    let report = expect::verify(&value, checks);
    if let Some(output) = capture
        && report["status"] == "valid"
    {
        *output = value;
    }
    report
}

impl Service {
    pub(super) fn check_batch(&self, params: &Value, run: Execution<'_>) -> Result<Value> {
        let fields = params.as_object().context("請提供 calls 陣列")?;
        ensure!(
            fields.keys().all(|k| matches!(
                k.as_str(),
                "calls" | "_meta" | "include_error_schemas" | "check_values"
            )),
            "批次預檢僅接受 calls、check_values、include_error_schemas 與 _meta"
        );
        let values = fields
            .get("check_values")
            .map(|v| v.as_bool().context("check_values 必須是布林值"))
            .transpose()?
            .unwrap_or(false);
        let include = fields
            .get("include_error_schemas")
            .map(|v| v.as_bool().context("include_error_schemas 必須是布林值"))
            .transpose()?
            .unwrap_or(false);
        let mut schemas = include.then(serde_json::Map::new);
        let calls = params["calls"].as_array().context("請提供 calls 陣列")?;
        ensure!(
            (1..=MAX_CHECKS).contains(&calls.len()),
            "批次預檢限 1 至 {MAX_CHECKS} 筆"
        );
        let kernel = self.batch_kernel(calls.iter().filter_map(|call| call["name"].as_str()));
        let catalog = self.catalog(&kernel);
        let mut results = Vec::with_capacity(calls.len());
        let mut valid = 0;
        for (index, call) in calls.iter().enumerate() {
            ensure!(
                !run.stop.is_some_and(|flag| flag.load(Ordering::Acquire)),
                "預檢已取消"
            );
            let mut result = self.check_with_schemas(
                call,
                &catalog,
                schemas.as_mut(),
                values.then_some(run),
                None,
            );
            ensure!(
                !run.stop.is_some_and(|flag| flag.load(Ordering::Acquire)),
                "預檢已取消"
            );
            if result["schema_valid"] == true {
                valid += 1;
            }
            result["index"] = json!(index);
            results.push(result);
        }
        // 各組互斥，索引對應原始 calls。未支援的試算不能當作通過。
        let summary = values.then(|| {
            let mut invalid = Vec::new();
            let mut unsupported = Vec::new();
            let mut skipped = Vec::new();
            let mut passed = 0;
            for (index, row) in results.iter().enumerate() {
                match row["value_check"]["status"].as_str() {
                    Some("valid") => passed += 1,
                    Some("unsupported") => unsupported.push(index),
                    Some(_) => invalid.push(index),
                    None => skipped.push(index),
                }
            }
            json!({
                "all_valid":passed == calls.len(), "valid_count":passed,
                "invalid_indexes":invalid, "unsupported_indexes":unsupported,
                "skipped_indexes":skipped
            })
        });
        let mut report = json!({
            "schema_valid": valid == calls.len(), "valid_count":valid,
            "execution_state":"not_dispatched", "dispatched":false, "results":results
        });
        if let Some(summary) = summary {
            report["value_summary"] = summary;
        }
        if let Some(schemas) = schemas {
            report["error_schemas"] = Value::Object(schemas);
        }
        Ok(report)
    }

    // 批次查詢與預檢共用當次目錄。不為已排除的工具連線桌面。
    fn batch_kernel<'a>(&self, mut names: impl Iterator<Item = &'a str>) -> Vec<super::Tool> {
        let desktop = names.any(|key| {
            self.batch_permits(key)
                && (key.starts_with("system.") || key.starts_with("desktop."))
                && !super::local_definition(key)
        });
        if desktop {
            self.kernel().unwrap_or_default()
        } else {
            Vec::new()
        }
    }

    pub(super) fn describe_batch(&self, params: &Value, run: Execution<'_>) -> Result<Value> {
        let fields = params.as_object().context("請提供 names 陣列")?;
        ensure!(
            fields
                .keys()
                .all(|k| matches!(k.as_str(), "names" | "detail" | "_meta")),
            "批次查詢僅接受 names、detail 與 _meta"
        );
        let detail = match fields.get("detail").map(Value::as_str) {
            None | Some(Some("full")) => Detail::Full,
            Some(Some("schema")) => Detail::Schema,
            Some(Some("options")) => Detail::Options,
            _ => anyhow::bail!("detail 須為 full、schema 或 options"),
        };
        self.describe_page(&params["names"], 0, MAX_CHECKS, detail, run)
    }

    pub(super) fn describe_page(
        &self,
        input: &Value,
        offset: usize,
        limit: usize,
        detail: Detail,
        run: Execution<'_>,
    ) -> Result<Value> {
        let input = input.as_array().context("請提供 names 陣列")?;
        ensure!(
            (1..=MAX_CHECKS).contains(&input.len()),
            "批次查詢限 1 至 {MAX_CHECKS} 筆"
        );
        let names: Vec<_> = input
            .iter()
            .map(|v| {
                v.as_str()
                    .filter(|key| !key.is_empty() && key.len() <= 64)
                    .context("工具名稱須為 1 至 64 位元組的字串")
            })
            .collect::<Result<_>>()?;
        // 先驗證整批，再依原始位置分頁，跳過未授權項目也不會改變下一頁位置。
        let end = offset.saturating_add(limit).min(names.len());
        let names = &names[offset.min(end)..end];
        let kernel = self.batch_kernel(names.iter().copied());
        let catalog = self.catalog(&kernel);
        let mut tools = Vec::new();
        let mut indexes = Vec::with_capacity(names.len());
        let mut transformable = Vec::new();
        let mut seen = std::collections::BTreeMap::new();
        for &key in names {
            ensure!(
                !run.stop.is_some_and(|flag| flag.load(Ordering::Acquire)),
                "查詢已取消"
            );
            let (ns, id) = key.split_once('.').unwrap_or(("cli", key));
            // 完整名稱與 CLI 短名稱共用一個索引。未知或無權使用時不回傳輸入。
            let index = seen.entry((ns, id)).or_insert_with(|| {
                if !matches!(ns, "cli" | "desktop" | "system") || !self.batch_permits(key) {
                    return None;
                }
                let tool = self.permitted_tool(&catalog, ns, id).ok()?;
                if super::super::retrieval::transformable(tool) {
                    transformable.push(name(tool));
                }
                tools.push(self.search_item(tool, detail));
                Some(tools.len() - 1)
            });
            indexes.push(*index);
        }
        Ok(
            json!({"tools":tools, "indexes":indexes, "transformable":transformable, "next_offset":(end<input.len()).then_some(end)}),
        )
    }

    fn batch_permits(&self, key: &str) -> bool {
        let id = key.strip_prefix("cli.").unwrap_or(key);
        !self.policy.deny.contains(id)
            && (self.policy.allow.is_empty() || self.policy.allow.contains(id))
    }

    pub(super) fn check_one(&self, call: &Value, catalog: &ToolCatalog<'_>) -> Value {
        self.check_with_schemas(call, catalog, None, None, None)
    }

    pub(super) fn check_with_schemas(
        &self,
        call: &Value,
        catalog: &ToolCatalog<'_>,
        schemas: Option<&mut serde_json::Map<String, Value>>,
        values: Option<Execution<'_>>,
        capture: Option<&mut Value>,
    ) -> Value {
        self.inspect_call(call, catalog, schemas, values, capture, false)
    }

    // 僅供已核對引用方向的純計算流程使用。null 由流程規劃器標記，並非合法的外部參數。
    pub(super) fn check_planned_call(&self, call: &Value, catalog: &ToolCatalog<'_>) -> Value {
        self.inspect_call(call, catalog, None, None, None, true)
    }

    fn inspect_call(
        &self,
        call: &Value,
        catalog: &ToolCatalog<'_>,
        schemas: Option<&mut serde_json::Map<String, Value>>,
        values: Option<Execution<'_>>,
        capture: Option<&mut Value>,
        planning: bool,
    ) -> Value {
        let invalid = || json!({"schema_valid":false,"error":"invalid_call"});
        let Some(key) = call["name"].as_str() else {
            return invalid();
        };
        if call.as_object().is_none_or(|o| {
            !o.contains_key("arguments")
                || o.keys()
                    .any(|k| !matches!(k.as_str(), "name" | "arguments" | "steps" | "expect"))
        }) {
            return invalid();
        }
        let unavailable = || json!({"schema_valid":false,"error":"unavailable"});
        let (ns, tool) = key.split_once('.').unwrap_or(("cli", key));
        if !self.batch_permits(key) || !matches!(ns, "cli" | "desktop" | "system") {
            return unavailable();
        }
        let Ok(definition) = self.permitted_tool(catalog, ns, tool) else {
            return unavailable();
        };
        let mut result = json!({"schema_valid":true,"tool":name(definition)});
        let args = if planning {
            let Some(fields) = call["arguments"].as_object() else {
                return invalid();
            };
            let known = fields
                .iter()
                .filter_map(|(key, value)| value.as_str().map(|s| (key.clone(), s.to_owned())))
                .collect();
            let mut issues = definition.argument_issues(&known);
            issues
                .missing
                .retain(|key| !fields.get(key).is_some_and(Value::is_null));
            issues.unexpected_count = fields
                .keys()
                .filter(|k| !definition.params.contains_key(*k))
                .count();
            if issues.missing.is_empty()
                && issues.unexpected_count == 0
                && issues.invalid_choices.is_empty()
                && issues.invalid_json.is_empty()
            {
                Ok(known)
            } else {
                Err(ArgumentFailure(json!({"argument_issues":issues})).into())
            }
        } else {
            self.validate_arguments(definition, call["arguments"].clone())
        };
        let mut compiled = Vec::new();
        if let Err(err) = &args {
            let Some(ArgumentFailure(details)) = err.downcast_ref::<ArgumentFailure>() else {
                return unavailable();
            };
            result["schema_valid"] = json!(false);
            result["error"] = json!("invalid_tool_arguments");
            result["argument_issues"] = details["argument_issues"].clone();
            // 只取已授權的正式規格，短名稱和完整名稱共用同一筆。
            if let Some(schemas) = schemas {
                schemas
                    .entry(name(definition))
                    .or_insert_with(|| self.schema(definition)["inputSchema"].take());
            }
        }
        // 轉換規格與輸入值無關。保留參數錯誤為主錯誤，讓舊用戶端仍能辨識。
        if let Some(steps) = call.get("steps") {
            let supported = super::super::retrieval::transformable(definition);
            let checked = if supported {
                check_steps(steps)
            } else {
                Err(json!({"reason":"unsupported_steps"}))
            };
            match checked {
                Ok(steps) => {
                    result["steps_checked"] = json!(steps.len());
                    compiled = steps;
                }
                Err(issues) => {
                    result["schema_valid"] = json!(false);
                    if result.get("error").is_none() {
                        result["error"] = json!(if supported {
                            "invalid_steps"
                        } else {
                            "unsupported_steps"
                        });
                    }
                    result["step_issues"] = issues;
                }
            }
        }
        let mut checks = Vec::new();
        if let Some(spec) = call.get("expect") {
            let parsed = if planning || values.is_some() {
                expect::parse(spec)
            } else {
                Err(json!({"reason":"requires_check_values"}))
            };
            match parsed {
                Ok(list) => checks = list,
                Err(issues) => {
                    result["schema_valid"] = json!(false);
                    if result.get("error").is_none() {
                        result["error"] = json!("invalid_expectations");
                    }
                    result["expect_issues"] = issues;
                }
            }
        }
        if let (Some(run), Ok(args)) = (values, args)
            && result["schema_valid"] == true
        {
            result["value_check"] = if ns == "cli" {
                check_values(tool, &args, compiled, &checks, run, capture)
            } else {
                json!({"status":"unsupported"})
            };
        }
        result
    }
}

#[cfg(test)]
mod tests {
    use super::super::{Bridge, Policy};
    use super::*;

    #[test]
    fn one_desktop_snapshot() -> Result<()> {
        use std::sync::atomic::AtomicUsize;
        static READS: AtomicUsize = AtomicUsize::new(0);
        let service = Service::new(
            Bridge {
                manifest: || {
                    READS.fetch_add(1, Ordering::Relaxed);
                    Some("uname\t\t核心版本".into())
                },
                dispatch: |_| panic!("不應呼叫工具"),
            },
            Policy::default(),
        );
        let calls = vec![json!({"name":"system.uname","arguments":{}}); MAX_CHECKS];
        let result = service.check_batch(&json!({"calls":calls}), Execution::default())?;
        assert_eq!(READS.load(Ordering::Relaxed), 1);
        assert_eq!(result["valid_count"], MAX_CHECKS);
        Ok(())
    }

    #[test]
    fn checks_never_dispatch() -> Result<()> {
        let service = Service::new(
            Bridge {
                manifest: || panic!("不應查詢桌面"),
                dispatch: |_| panic!("不應呼叫工具"),
            },
            Policy::parse(&["--allow".into(), "uuid_generate".into()], true)?,
        );
        let result = service.check_batch(&json!({"calls":[
            {"name":"desktop.open_app","arguments":{}},
            {"name":"uuid_generate","arguments":{"count":"1","version":"v4","format":"standard"}}
        ]}), Execution::default())?;
        assert_eq!(result["valid_count"], 1);
        assert_eq!(result["results"][0]["error"], "unavailable");
        assert_eq!(result["dispatched"], false);
        Ok(())
    }
}
