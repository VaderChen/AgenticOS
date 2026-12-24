//! 先核對整批的欄位、識別碼與呼叫上限，再依輸入順序執行同一範本。
use super::{Budget, Execution, MAX_BYTES, MAX_CHECKS, Row, valid_name, valid_pointer};
use crate::data::json_tools::schema::Schema;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::borrow::Cow;
use std::collections::BTreeSet;

pub(super) const MAX_COLUMNS: usize = 64;

// 表頭只作為欄位名稱，內容一律是文字。沒有表格的請求直接借用原本的陣列。
fn records<'a>(source: &'a Value, format: &str) -> Result<Cow<'a, [Value]>> {
    let separator = match format {
        "json" => {
            return Ok(Cow::Borrowed(
                source
                    .as_array()
                    .context("batch.pointer 須指向 inputs 內的陣列")?,
            ));
        }
        "csv" => ',',
        "tsv" => '\t',
        _ => anyhow::bail!("batch.format 只接受 json、csv 或 tsv"),
    };
    let text = source
        .as_str()
        .context("batch.pointer 須指向含表頭的表格文字")?;
    let mut table = crate::data::table_tools::delimited_limited(
        text.strip_prefix('\u{feff}').unwrap_or(text),
        separator,
        MAX_CHECKS + 1,
        MAX_COLUMNS,
    )?
    .into_iter();
    let header = table.next().context("請提供表頭與至少一筆資料")?;
    ensure!(table.len() > 0, "表頭下方須有至少一筆資料");
    let mut seen = BTreeSet::new();
    for (i, key) in header.iter().enumerate() {
        ensure!(
            valid_name(key),
            "第 {} 欄的欄名無效，請填寫不含控制字元的 1 至 64 位元組文字",
            i + 1
        );
        ensure!(seen.insert(key), "第 {} 欄的欄名重複", i + 1);
    }
    let mut rows = Vec::with_capacity(table.len());
    for (i, cells) in table.enumerate() {
        ensure!(
            cells.len() == header.len(),
            "第 {} 筆資料有 {} 欄，表頭有 {} 欄",
            i + 1,
            cells.len(),
            header.len()
        );
        rows.push(Value::Object(
            header
                .iter()
                .cloned()
                .zip(cells.into_iter().map(Value::String))
                .collect(),
        ));
    }
    Ok(Cow::Owned(rows))
}

// 只容許資料相依的錯誤。未知狀態、預檢、權限、取消、時間與容量限制一律停止整批。
fn recoverable(reason: &Value) -> bool {
    matches!(
        reason["error"].as_str(),
        Some(
            "invalid_input"
                | "invalid_step_input"
                | "invalid_tool_arguments"
                | "expectation_failed"
                | "missing_reference"
                | "reference_type"
                | "embedded_json_type"
                | "invalid_embedded_json"
                | "missing_output"
                | "metadata_mismatch"
                | "output_schema_mismatch"
        )
    )
}

// 指標經過嚴格的跳脫檢查，只有未跳脫的斜線會分隔欄位。
// 允許同一父物件下的兩個欄位，例如 /訂單/品項 和 /訂單/設定。
fn contains_path(parent: &str, child: &str) -> bool {
    child
        .strip_prefix(parent)
        .is_some_and(|suffix| suffix.is_empty() || suffix.starts_with('/'))
}

pub(super) fn execute(
    params: &Value,
    input: Option<&Value>,
    budget: &mut Budget,
    planning: bool,
    keep_going: bool,
    run: Execution<'_>,
    mut row: impl FnMut(Row<'_>, bool, Execution<'_>) -> Result<Value>,
) -> Result<Value> {
    let failures_only = match params.get("failures_only") {
        None => false,
        Some(flag) => flag.as_bool().context("failures_only 須為布林值")?,
    };
    let spec = &params["batch"];
    let config = spec.as_object().context("batch 須為物件")?;
    ensure!(
        config.keys().all(|k| matches!(
            k.as_str(),
            "pointer" | "id" | "shared" | "shared_schema" | "format"
        )),
        "batch 只接受 pointer、id、shared、shared_schema 和 format"
    );
    let pointer = |v: &Value| {
        v.as_str()
            .is_some_and(|s| !s.is_empty() && valid_pointer(s))
    };
    ensure!(
        pointer(&spec["pointer"])
            && config.get("id").is_none_or(pointer)
            && config.get("shared").is_none_or(pointer),
        "batch.pointer 和選填的 batch.id、batch.shared 須為非空白 JSON Pointer"
    );
    let rows_path = spec["pointer"].as_str().unwrap();
    let shared_path = spec["shared"].as_str();
    ensure!(
        shared_path
            .is_none_or(|path| !contains_path(rows_path, path) && !contains_path(path, rows_path)),
        "batch.shared 與 batch.pointer 不可相同或互相包含"
    );
    ensure!(
        shared_path.is_some() || !config.contains_key("shared_schema"),
        "batch.shared_schema 需要 batch.shared"
    );
    let source = input
        .and_then(|v| v.pointer(rows_path))
        .context("找不到 batch.pointer 指定的輸入")?;
    let format = config
        .get("format")
        .map(|v| v.as_str().context("batch.format 須為字串"))
        .transpose()?
        .unwrap_or("json");
    let rows = records(source, format)?;
    ensure!(
        (1..=MAX_CHECKS).contains(&rows.len()),
        "批次限 1 至 {MAX_CHECKS} 筆"
    );
    // 選取是這次請求的範圍，不接受先前的結果或授權。原始索引與本次執行順序分開記錄。
    let selection = params.get("row_indices");
    let indices = if let Some(value) = selection {
        let list = value.as_array().context("row_indices 須為陣列")?;
        ensure!(
            !list.is_empty() && list.len() <= rows.len(),
            "row_indices 筆數不符"
        );
        let mut chosen = BTreeSet::new();
        for item in list {
            let index = item
                .as_u64()
                .filter(|&i| i < rows.len() as u64)
                .context("row_indices 須為範圍內從零起算的整數")?;
            ensure!(chosen.insert(index as usize), "row_indices 不得重複");
        }
        chosen.into_iter().collect::<Vec<_>>()
    } else {
        (0..rows.len()).collect()
    };
    let count = indices.len();
    let summary = |completed: usize| {
        let mut batch = json!({"rows":count,"completed":completed});
        if failures_only {
            batch["failures_only"] = json!(true);
        }
        if format != "json" {
            batch["format"] = json!(format);
            batch["columns"] = json!(rows[0].as_object().unwrap().len());
        }
        if shared_path.is_some() {
            batch["shared"] = json!(true);
        }
        if selection.is_some() {
            batch["total_rows"] = json!(rows.len());
            batch["row_indices"] = json!(indices);
        }
        batch
    };
    // 整批只核對一次。共用輸入借用原始值，不併入各列，也不讓任一列取得整份 inputs。
    let shared = if let Some(path) = shared_path {
        let invalid = |error: &str| {
            let mut report =
                json!({"ok":false,"dispatched":false,"error":error,"batch":summary(0)});
            report["batch"]["phase"] = json!("preflight");
            if planning {
                report["plan_only"] = json!(true);
            }
            report
        };
        let Some(data) = input
            .and_then(|v| v.pointer(path))
            .filter(|v| v.is_object())
        else {
            return Ok(invalid("invalid_shared_input"));
        };
        if let Some(raw) = config.get("shared_schema") {
            let schema = Schema::new(raw).context("batch.shared_schema 規格無效")?;
            match schema.matches(data) {
                Ok(true) => {}
                Ok(false) => return Ok(invalid("shared_schema_mismatch")),
                Err(_) => return Ok(invalid("shared_schema_limit")),
            }
        }
        Some(data)
    } else {
        None
    };
    let stop = |mut reason: Value, index: usize, check: bool, completed: usize| {
        // 不回傳識別碼、輸入、前幾列的結果或計時。
        reason["ok"] = json!(false);
        reason["dispatched"] = json!(false);
        reason["failed_row"] = json!(index);
        reason["batch"] = summary(completed);
        reason["batch"]["phase"] = json!(if check { "preflight" } else { "execute" });
        if planning {
            reason["plan_only"] = json!(true);
        } else {
            reason.as_object_mut().unwrap().remove("plan_only");
        }
        reason
    };
    // 所有識別碼在原陣列內仍須唯一，避免修正後與未選取列混淆。
    let id_path = spec["id"].as_str();
    let id_of = |index: usize| {
        id_path
            .and_then(|path| rows[index].pointer(path))
            .and_then(Value::as_str)
    };
    let mut ids = BTreeSet::new();
    for (index, data) in rows.iter().enumerate() {
        let invalid = |error: &str| stop(json!({"error":error}), index, true, 0);
        if !data.is_object() {
            return Ok(invalid("invalid_row"));
        }
        if id_path.is_some() {
            let Some(key) = id_of(index).filter(|key| valid_name(key)) else {
                return Ok(invalid("invalid_row_id"));
            };
            if !ids.insert(key) {
                return Ok(invalid("duplicate_row_id"));
            }
        }
    }
    let steps = params["calls"].as_array().unwrap().len();
    let units = count * steps;
    let total = if planning { units } else { 2 * units };
    let progress = Execution {
        steps: total - 1,
        ..run
    };
    let mut results = Vec::with_capacity(if failures_only { 0 } else { count });
    let mut skipped = [0_u64; MAX_CHECKS];
    let mut failed = 0usize;
    let mut sizes = vec![0_u64; steps];
    let mut times = vec![(0_u64, 0_u64); steps];
    let mut profile = false;
    let mut deferred = [0_u64; MAX_CHECKS];
    let mut room = MAX_BYTES - 2; // 最終結果陣列的中括號
    for check in [true, false] {
        for (position, &index) in indices.iter().enumerate() {
            let stop = |reason| {
                stop(
                    reason,
                    index,
                    check,
                    if check { 0 } else { position - failed },
                )
            };
            // 進度以整批累計，單步的續頁進度仍保留小數。最後一筆在輸出大小核對後才完成。
            let offset = if check { 0 } else { units } + position * steps;
            let notify = |at: f64, n: usize, message: &str| {
                if at < n as f64 {
                    progress.report(
                        offset as f64 + at,
                        &format!("第 {} / {count} 筆，{message}", position + 1),
                    )?;
                }
                Ok(())
            };
            let exec = Execution {
                notify: Some(&notify),
                ..run
            };
            let mut report = row(
                Row {
                    external: Some(&rows[index]),
                    shared,
                    count,
                    budget,
                },
                check,
                exec,
            )?;
            let succeeded = report["ok"] == true;
            if !succeeded && (check || !keep_going || !recoverable(&report)) {
                return Ok(stop(report));
            }
            if check {
                // 條件可能隨每筆輸入不同。共用一份相依圖，逐步保留待驗參數上限。
                if planning {
                    for (i, step) in report["plan"]
                        .as_array_mut()
                        .unwrap()
                        .iter_mut()
                        .enumerate()
                    {
                        deferred[i] = deferred[i].max(step["deferred"].as_u64().unwrap());
                        if position + 1 == count {
                            step["deferred"] = json!(deferred[i]);
                        }
                    }
                }
                if planning && position + 1 == count {
                    report["planned"] = json!(units);
                    report["max_calls"] =
                        json!(report["max_calls"].as_u64().unwrap() * count as u64);
                    report["batch"] = summary(0);
                    if keep_going {
                        report["batch"]["continue_on_error"] = json!(true);
                    }
                    progress.report(total as f64, "整批預檢完成")?;
                    return Ok(report);
                }
                continue;
            }
            // 單筆已通過工具、輸出規格與共用用量檢查。成功列只累計統計，不存入回傳陣列。
            if succeeded && failures_only {
                if let Some(indices) = report["skipped"].as_array() {
                    for i in indices {
                        skipped[i.as_u64().unwrap() as usize] += 1;
                    }
                }
                drop(report["result"].take());
            } else {
                let mut item = json!({"index":index});
                if succeeded {
                    if let Some(key) = id_of(index) {
                        item["id"] = json!(key);
                    }
                    item["result"] = report["result"].take();
                    if let Some(indices) = report.get_mut("skipped") {
                        item["skipped"] = indices.take();
                    }
                } else {
                    // 錯誤列不帶識別碼、參數、診斷、計時或部分輸出。索引可對回原始資料。
                    item["error"] = report["error"].take();
                    item["failed_index"] = report["failed_index"].take();
                    if let Some(position) = report.get_mut("stopped") {
                        item["stopped"] = position.take();
                    }
                }
                // 精簡輸出無法預知下一筆是否要保留，只在加入第二筆以後計入分隔逗號。
                let separator = usize::from(if failures_only {
                    !results.is_empty()
                } else {
                    position + 1 < count
                });
                let Some(bytes) = room
                    .checked_sub(separator)
                    .and_then(|limit| crate::tool_result::bounded_json_size(&item, limit))
                else {
                    return Ok(stop(json!({"error":"batch_output_too_large"})));
                };
                room -= bytes + separator;
                results.push(item);
            }
            // 單筆可復原的錯誤仍須服從整批時限，最後一筆也不能例外。
            if budget.expired() {
                let mut timeout = json!({"error":"flow_timeout","failed_index":steps-1});
                if params["failure_context"] == true {
                    timeout["stopped"] = super::Stage::Select.context(steps - 1);
                }
                return Ok(stop(timeout));
            }
            if !succeeded {
                failed += 1;
                continue;
            }
            for i in 0..steps {
                sizes[i] += report["result_bytes"][i].as_u64().unwrap();
                if let Some(stats) = report.get("profile") {
                    profile = true;
                    times[i].0 = times[i]
                        .0
                        .saturating_add(stats[i]["elapsed_us"].as_u64().unwrap());
                    times[i].1 += stats[i]["calls"].as_u64().unwrap();
                }
            }
        }
    }
    let completed = count - failed;
    progress.report(
        total as f64,
        if failed == 0 {
            "整批本機計算完成"
        } else {
            "逐筆計算結束，有資料未通過"
        },
    )?;
    let mut report = json!({"ok":failed==0,"dispatched":false,"completed":completed*steps,
        "batch":summary(completed),"result_bytes":sizes});
    if keep_going {
        report["batch"]["continue_on_error"] = json!(true);
        report["batch"]["failed"] = json!(failed);
    }
    if failures_only {
        report["batch"]["omitted"] = json!(completed);
        report["batch"]["failed"] = json!(failed);
        if skipped[..steps].iter().any(|&n| n > 0) {
            report["batch"]["skipped_by_step"] = json!(&skipped[..steps]);
        }
    }
    if failed > 0 {
        report["error"] = json!("batch_rows_failed");
    }
    report["result"] = Value::Array(results);
    if profile {
        report["profile"] = Value::Array(
            times
                .into_iter()
                .map(|(elapsed_us, calls)| json!({"elapsed_us":elapsed_us,"calls":calls}))
                .collect(),
        );
    }
    Ok(report)
}
