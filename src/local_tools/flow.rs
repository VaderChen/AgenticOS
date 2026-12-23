//! 只串接已授權的純計算。資料不進入派送器，也不做字串樣板替換。
use super::{Execution, Service, catalog, expect, preflight::MAX_CHECKS};
use crate::json_tools::schema::{self, Schema};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::borrow::Cow;
use std::time::{Duration, Instant};

#[path = "flow/batch.rs"]
mod batch;

const MAX_TIMEOUT_MS: u64 = 600_000;
const MAX_BYTES: usize = 64 * 1024;
const MAX_BINDINGS: usize = 16;
const MAX_OUTPUTS: usize = 16;
const MAX_NAME_BYTES: usize = 64;
const TOTAL_BYTES: usize = 256 * 1024;
const MAX_OTHERWISE: usize = 4096;
pub(super) fn capabilities() -> Value {
    json!({"maxCalls":MAX_CHECKS,"maxStepBytes":MAX_BYTES,"maxTotalResultBytes":TOTAL_BYTES,
           "condition":{"field":"when","from":["inputs","previous_step_index","shared"],"all":"expect",
                        "maxChecks":expect::LIMIT,"otherwise":"optional_literal","maxOtherwiseBytes":MAX_OTHERWISE,
                        "defaultOtherwise":null,"skipped":"zero_based_indices","reserveAllCalls":true},
           "references":{"from":"zero_based_index","pointer":"JSON Pointer","formats":["text","json"]},
           "embeddedJson":{"field":"json_pointer","targets":["references","jsonArguments","outputs"],
                           "maxBytes":MAX_BYTES,"beforeEach":true,"preserveTypes":true},
           "batch":{"field":"batch","pointer":"JSON Pointer","id":"optional_unique_string_pointer",
                    "format":{"default":"json","options":["json","csv","tsv"],"table":{"header":true,
                        "maxColumns":batch::MAX_COLUMNS,"maxHeaderBytes":MAX_NAME_BYTES,"cellType":"string"}},
                    "maxRows":MAX_CHECKS,"maxTotalCalls":MAX_CHECKS,"maxResultBytes":MAX_BYTES,
                    "preflightAll":true,"preserveOrder":true,"rowBase":0,
                    "shared":{"field":"shared","from":"shared","pointer":"JSON Pointer","type":"object",
                              "schemaField":"shared_schema","disjointFromRows":true,"readOnly":true,
                              "targets":["references","bindings","when"]},
                    "rowSelection":{"field":"row_indices","indexBase":0,"unique":true,
                                    "order":"input","preserveIndices":true,"validateAllIds":true},
                    "failuresOnly":{"field":"failures_only","default":false,"omitted":"batch.omitted",
                                    "skippedCounts":"batch.skipped_by_step","changesErrorPolicy":false},
                    "continueOnError":{"field":"continue_on_error","default":false,"phase":"execute",
                        "error":"batch_rows_failed","failedRowFields":["index","error","failed_index","stopped"]}},
           "jsonArguments":{"template":"json","targets":"bindings","maxBindings":MAX_BINDINGS,
                            "target":"existing_null","preserveTypes":true},
           "outputSchema":{"field":"output_schema","schema":schema::capabilities()},
           "failureContext":{"field":"failure_context","default":false,"report":"stopped","pageBase":1,
                             "stages":["preflight","input_schema","condition","resolve","call","collect","select","output_schema"]},
           "planning":{"field":"plan_only","default":false,"executes":false,"indexBase":0,"report":"plan"},
           "timeout":{"field":"timeout_ms","min":1,"max":MAX_TIMEOUT_MS,"scope":"flow",
                      "includesBatchPreflight":true,"includesPagination":true,"appliesToPlanOnly":false,
                      "cooperative":true,"error":"flow_timeout"},
           "profiling":{"field":"profile","default":false,"unit":"us","includesPagination":true},
           "inputs":{"from":"inputs","pointer":"JSON Pointer","maxBytes":MAX_BYTES,
                     "schemaField":"input_schema","schema":schema::capabilities()},
           "outputs":{"maxFields":MAX_OUTPUTS,"maxNameBytes":MAX_NAME_BYTES,"maxBytes":MAX_BYTES,
                      "from":"zero_based_index","pointer":"JSON Pointer","preserveTypes":true},
           "arrayProjection":{"field":"each","pointer":"JSON Pointer","targets":["references","jsonArguments","outputs","collect"],"preserveTypes":true,
                              "orderedFields":{"maxFields":MAX_OUTPUTS,"items":"JSON Pointer","preserveOrder":true},
                              "namedFields":{"maxFields":MAX_OUTPUTS,"maxNameBytes":MAX_NAME_BYTES,"values":"JSON Pointer"}},
           "pagination":{"field":"collect","request":"request","offset":"offset","next":"next_offset",
                         "metadata":{"field":"metadata","maxFields":MAX_OUTPUTS,"maxNameBytes":MAX_NAME_BYTES,
                                     "values":"JSON Pointer","requireEqual":true},
                         "maxPages":MAX_CHECKS,"maxTotalCalls":MAX_CHECKS,"requiresComplete":true},
           "pureOnly":true,"stopOnFailure":true,"supportsSteps":true,"supportsExpect":true})
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Reference {
    from: Origin,
    pointer: String,
    #[serde(default, deserialize_with = "projection")]
    each: Option<Projection>,
    #[serde(default, deserialize_with = "nested_pointer")]
    json_pointer: Option<String>,
    #[serde(default)]
    format: Format,
}
#[derive(Default, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Format {
    #[default]
    Text,
    Json,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Output<'a, Source = usize> {
    from: Source,
    pointer: &'a str,
    #[serde(default, deserialize_with = "projection")]
    each: Option<Projection>,
    #[serde(default, deserialize_with = "nested_pointer")]
    json_pointer: Option<String>,
}

enum Projection {
    Pointer(String),
    Fields(Fields),
}

fn valid_name(name: &str) -> bool {
    !name.trim().is_empty() && name.len() <= MAX_NAME_BYTES && !name.chars().any(char::is_control)
}

struct Fields {
    paths: Paths,
    overhead: usize,
}

enum Paths {
    Named(Vec<(String, String)>),
    Ordered(Vec<String>),
}

fn projection<'de, D: serde::Deserializer<'de>>(
    deserializer: D,
) -> std::result::Result<Option<Projection>, D::Error> {
    use serde::de::Error;
    #[derive(Deserialize)]
    #[serde(untagged)]
    enum Spec {
        Single(String),
        Ordered(Vec<String>),
        Named(std::collections::BTreeMap<String, String>),
    }
    match Spec::deserialize(deserializer)? {
        Spec::Single(path) if valid_pointer(&path) => Ok(Some(Projection::Pointer(path))),
        Spec::Ordered(paths)
            if (1..=MAX_OUTPUTS).contains(&paths.len())
                && paths.iter().all(|path| valid_pointer(path)) =>
        {
            // 方括號及欄間逗號。依請求順序保留重複指標，每一格均計入容量。
            Ok(Some(Projection::Fields(Fields {
                overhead: paths.len() + 1,
                paths: Paths::Ordered(paths),
            })))
        }
        Spec::Named(map)
            if (1..=MAX_OUTPUTS).contains(&map.len())
                && map
                    .iter()
                    .all(|(name, path)| valid_name(name) && valid_pointer(path)) =>
        {
            // 每列固定開銷包含大括號、冒號、逗號及轉義後的欄名。
            let mut overhead = 2 + map.len() - 1;
            for name in map.keys() {
                overhead += serde_json::to_vec(name).map_err(D::Error::custom)?.len() + 1;
            }
            Ok(Some(Projection::Fields(Fields {
                paths: Paths::Named(map.into_iter().collect()),
                overhead,
            })))
        }
        _ => Err(D::Error::custom(
            "each 須為 JSON Pointer 或含 1 至 16 個指標的物件或陣列",
        )),
    }
}

impl Fields {
    // 每個欄位可能重複指向同一份資料或整列。先扣除容量再複製，不能移走後續引用的值。
    fn record(
        &self,
        row: &Value,
        room: &mut usize,
        missing: &'static str,
        large: &'static str,
    ) -> Result<Value, &'static str> {
        *room = room.checked_sub(self.overhead).ok_or(large)?;
        let mut cell = |path: &str| {
            let value = row.pointer(path).ok_or(missing)?;
            *room -= crate::tool_result::bounded_json_size(value, *room).ok_or(large)?;
            Ok::<_, &'static str>(value.clone())
        };
        Ok(match &self.paths {
            Paths::Named(paths) => {
                let mut record = serde_json::Map::new();
                for (name, path) in paths {
                    record.insert(name.clone(), cell(path)?);
                }
                Value::Object(record)
            }
            Paths::Ordered(paths) => {
                let mut cells = Vec::with_capacity(paths.len());
                for path in paths {
                    cells.push(cell(path)?);
                }
                Value::Array(cells)
            }
        })
    }

    fn append(
        &self,
        rows: &[Value],
        items: &mut Vec<Value>,
        room: &mut usize,
        missing: &'static str,
        large: &'static str,
    ) -> std::result::Result<(), &'static str> {
        for row in rows {
            *room = room
                .checked_sub(usize::from(!items.is_empty()))
                .ok_or(large)?;
            items.push(self.record(row, room, missing, large)?);
        }
        Ok(())
    }
}

// 僅在明確指定 json_pointer 時解開一層字串。空指標取完整文件，null 及非法轉義在預檢時拒絕。
fn nested_pointer<'de, D: serde::Deserializer<'de>>(de: D) -> Result<Option<String>, D::Error> {
    let path = String::deserialize(de)?;
    if !valid_pointer(&path) {
        return Err(serde::de::Error::custom("內層 JSON Pointer 無效"));
    }
    Ok(Some(path))
}

fn select<'a>(
    root: &'a Value,
    pointer: &str,
    json_pointer: Option<&str>,
    each: Option<&Projection>,
    missing: &'static str,
    budget: usize,
    large: &'static str,
) -> std::result::Result<Cow<'a, Value>, &'static str> {
    let value = root.pointer(pointer).ok_or(missing)?;
    if let Some(path) = json_pointer {
        let raw = value.as_str().ok_or("embedded_json_type")?;
        if raw.len() > MAX_BYTES {
            return Err(large);
        }
        // 共用規格檢查的嚴格解析，拒絕重複鍵、精度損失及過深的容器。
        let mut decoded = schema::parse(raw).map_err(|_| "invalid_embedded_json")?;
        let item = decoded.pointer_mut(path).ok_or(missing)?;
        if each.is_none() {
            return Ok(Cow::Owned(item.take()));
        }
        return project(item, each, missing, budget, large).map(|v| Cow::Owned(v.into_owned()));
    }
    project(value, each, missing, budget, large)
}

fn project<'a>(
    value: &'a Value,
    each: Option<&Projection>,
    missing: &'static str,
    budget: usize,
    large: &'static str,
) -> std::result::Result<Cow<'a, Value>, &'static str> {
    let Some(projection) = each else {
        return Ok(Cow::Borrowed(value));
    };
    let rows = value.as_array().ok_or("projection_type")?;
    let mut column = Vec::new();
    match projection {
        Projection::Pointer(path) => {
            if path.is_empty() {
                return Ok(Cow::Borrowed(value));
            }
            // 對話原文可能大於單步參數上限。先扣除括號和逗號，再逐項檢查。
            let mut room = budget
                .checked_sub(2 + rows.len().saturating_sub(1))
                .ok_or(large)?;
            column.reserve(rows.len());
            for row in rows {
                let value = row.pointer(path).ok_or(missing)?;
                room -= crate::tool_result::bounded_json_size(value, room).ok_or(large)?;
                column.push(value.clone());
            }
        }
        Projection::Fields(fields) => {
            let mut room = budget.checked_sub(2).ok_or(large)?;
            fields.append(rows, &mut column, &mut room, missing, large)?;
        }
    }
    Ok(Cow::Owned(Value::Array(column)))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Collect {
    pointer: String,
    #[serde(default, deserialize_with = "projection")]
    each: Option<Projection>,
    max_pages: usize,
    #[serde(default, deserialize_with = "metadata_fields")]
    metadata: Option<Fields>,
}

fn metadata_fields<'de, D: serde::Deserializer<'de>>(
    deserializer: D,
) -> std::result::Result<Option<Fields>, D::Error> {
    match projection(deserializer)? {
        Some(Projection::Fields(
            fields @ Fields {
                paths: Paths::Named(_),
                ..
            },
        )) => Ok(Some(fields)),
        _ => Err(serde::de::Error::custom("metadata 須為具名指標物件")),
    }
}

impl Collect {
    // 在移走明細前讀取共用欄位。只保留第一頁的副本，續頁直接借用原值核對。
    fn check_metadata(
        &self,
        page: &Value,
        saved: &mut Option<Value>,
        room: &mut usize,
    ) -> Result<(), &'static str> {
        let Some(fields) = &self.metadata else {
            return Ok(());
        };
        if let Some(first) = saved {
            let Paths::Named(paths) = &fields.paths else {
                return Err("invalid_collect");
            };
            for (name, path) in paths {
                let value = page.pointer(path).ok_or("missing_reference")?;
                if first.get(name) != Some(value) {
                    return Err("metadata_mismatch");
                }
            }
        } else {
            *saved = Some(fields.record(page, room, "missing_reference", "result_too_large")?);
        }
        Ok(())
    }

    // 逐頁移走所需欄位。缺欄或超出預算時整批捨棄，不能讓後續步驟誤用部分結果。
    fn append(
        &self,
        page: &mut Value,
        items: &mut Vec<Value>,
        remaining: &mut usize,
    ) -> std::result::Result<(), &'static str> {
        let rows = page
            .pointer_mut(&self.pointer)
            .and_then(Value::as_array_mut)
            .ok_or("projection_type")?;
        let path = match &self.each {
            Some(Projection::Fields(fields)) => {
                return fields.append(
                    rows,
                    items,
                    remaining,
                    "missing_reference",
                    "result_too_large",
                );
            }
            Some(Projection::Pointer(path)) => Some(path),
            None => None,
        };
        for row in rows {
            let item = match path {
                Some(path) => row.pointer_mut(path).ok_or("missing_reference")?,
                None => row,
            };
            let room = remaining
                .checked_sub(usize::from(!items.is_empty()))
                .ok_or("result_too_large")?;
            *remaining = room
                - crate::tool_result::bounded_json_size(item, room).ok_or("result_too_large")?;
            items.push(item.take());
        }
        Ok(())
    }
}

// 只改動原請求頂層的數字 offset，不接受工具回覆指定的新工具或新參數。
fn advance(request: &mut Value, next: &Value) -> bool {
    let Some(offset) = next.as_u64() else {
        return false;
    };
    let Some(mut body) = request
        .as_str()
        .and_then(|s| serde_json::from_str::<Value>(s).ok())
    else {
        return false;
    };
    let Some(fields) = body.as_object_mut() else {
        return false;
    };
    let current = fields
        .get("offset")
        .filter(|v| !v.is_null())
        .map_or(Some(0), Value::as_u64);
    if !current.is_some_and(|v| v < offset) {
        return false;
    }
    fields.insert("offset".to_owned(), next.clone());
    *request = Value::String(body.to_string());
    true
}

// 數字指向先前步驟，字串指向本次輸入或明確宣告的批次共用物件。對話紀錄限原生對話。
#[derive(Deserialize)]
#[serde(untagged)]
enum Origin {
    Step(usize),
    Named(String),
    Record(RecordKey),
}

#[derive(Deserialize, Clone, Eq, PartialEq)]
#[serde(deny_unknown_fields)]
struct RecordKey {
    call_id: String,
    source: crate::tool_result::FieldSource,
}

type Lookup<'f, 'r> = &'f dyn Fn(&str) -> Option<&'r crate::store::Observation>;

struct Document {
    key: RecordKey,
    used_by: [bool; MAX_CHECKS],
    last: usize,
    value: Option<Value>,
}

#[derive(Default)]
struct Inputs<'a> {
    external: Option<&'a Value>,
    shared: Option<&'a Value>,
    reads_shared: [bool; MAX_CHECKS],
    last_use: [usize; MAX_CHECKS],
    records: Vec<Document>,
    read_bytes: usize,
}

impl Inputs<'_> {
    fn track(&mut self, origin: &Origin, index: usize, history: bool) -> Option<()> {
        match origin {
            Origin::Step(step) if *step < index => self.last_use[*step] = index,
            Origin::Named(name) if name == "inputs" && self.external.is_some() => {}
            Origin::Named(name) if name == "shared" && self.shared.is_some() => {
                self.reads_shared[index] = true;
            }
            Origin::Record(key) if history && !key.call_id.trim().is_empty() => {
                if let Some(doc) = self.records.iter_mut().find(|doc| doc.key == *key) {
                    doc.last = index;
                    doc.used_by[index] = true;
                } else {
                    if self.records.len() >= MAX_CHECKS {
                        return None;
                    }
                    let mut used_by = [false; MAX_CHECKS];
                    used_by[index] = true;
                    self.records.push(Document {
                        key: key.clone(),
                        used_by,
                        last: index,
                        value: None,
                    });
                }
            }
            _ => return None,
        }
        Some(())
    }

    // 所有步驟的授權和引用方向通過後才解析。每個來源只讀一次，最後引用後立即釋放。
    fn load(&mut self, index: usize, lookup: Option<Lookup<'_, '_>>) -> Result<(), &'static str> {
        // 引用所在的第一步可能因條件略過，到真正需要時才讀。
        for doc in self
            .records
            .iter_mut()
            .filter(|doc| doc.used_by[index] && doc.value.is_none())
        {
            let unavailable = "unavailable_result";
            let record = lookup
                .and_then(|read| read(&doc.key.call_id))
                .ok_or(unavailable)?;
            let text = crate::transform::verified_input(record).map_err(|_| unavailable)?;
            self.read_bytes += text.len();
            if self.read_bytes > TOTAL_BYTES {
                return Err("input_too_large");
            }
            doc.value = Some(
                crate::tool_result::field_document(text, doc.key.source)
                    .map_err(|_| "invalid_result_json")?,
            );
        }
        Ok(())
    }

    fn get<'a>(&'a self, origin: &Origin, results: &'a [Value]) -> Result<&'a Value, &'static str> {
        match origin {
            Origin::Step(step) => results.get(*step),
            Origin::Named(name) => match name.as_str() {
                "inputs" => self.external,
                "shared" => self.shared,
                _ => None,
            },
            Origin::Record(key) => self
                .records
                .iter()
                .find(|doc| doc.key == *key)
                .and_then(|doc| doc.value.as_ref()),
        }
        .ok_or("missing_reference")
    }

    fn release(&mut self, index: usize, results: &mut [Value]) {
        for (value, last) in results.iter_mut().zip(&self.last_use) {
            if *last == index {
                *value = Value::Null;
            }
        }
        for doc in &mut self.records {
            if doc.last == index {
                doc.value = None;
            }
        }
    }
}

// 條件只可查本次輸入或先前結果，不能藉判斷式讀取原生對話紀錄。
struct Condition<'a> {
    from: Origin,
    checks: Vec<expect::Expect<'a>>,
    otherwise: &'a Value,
}

impl<'a> Condition<'a> {
    fn parse(raw: &'a Value, index: usize, sources: &mut Inputs<'_>) -> Option<Self> {
        let spec = raw.as_object()?;
        if spec
            .keys()
            .any(|k| !matches!(k.as_str(), "from" | "expect" | "otherwise"))
        {
            return None;
        }
        let from = Origin::deserialize(spec.get("from")?).ok()?;
        sources.track(&from, index, false)?;
        let checks = expect::parse(spec.get("expect")?).ok()?;
        let otherwise = spec.get("otherwise").unwrap_or(&Value::Null);
        crate::tool_result::bounded_json_size(otherwise, MAX_OTHERWISE)?;
        Some(Self {
            from,
            checks,
            otherwise,
        })
    }

    fn matches(&self, value: &Value) -> Result<bool, &'static str> {
        let mut budget = schema::MatchBudget::default();
        for (index, check) in self.checks.iter().enumerate() {
            if let Some(issue) = check.check(index, value, Some(&mut budget)) {
                // 超出能驗證的範圍時不能把未知當作條件不成立。
                return match issue["reason"].as_str() {
                    Some("schema_limit" | "too_many_items") => Err("condition_limit"),
                    _ => Ok(false),
                };
            }
        }
        Ok(true)
    }
}

// 常量步驟直接借用。流程控制欄位不交給工具，未知欄位仍交給參數檢查拒絕。
fn tool_call(call: &Value, skip: bool) -> Cow<'_, Value> {
    if call.get("when").is_none() && call.get("collect").is_none() {
        return Cow::Borrowed(call);
    }
    let mut fields = serde_json::Map::new();
    for (key, value) in call.as_object().unwrap() {
        match (key.as_str(), value) {
            ("when" | "collect", _) => continue,
            ("arguments", Value::Object(args)) if skip => {
                // 不複製略過的 JSON 範本，僅保留欄名和靜態值供結構檢查。
                let known = args
                    .iter()
                    .map(|(name, arg)| {
                        (
                            name.clone(),
                            if arg.is_string() {
                                arg.clone()
                            } else {
                                Value::Null
                            },
                        )
                    })
                    .collect();
                fields.insert(key.clone(), Value::Object(known));
            }
            _ => {
                fields.insert(key.clone(), value.clone());
            }
        }
    }
    Cow::Owned(Value::Object(fields))
}

enum Input<'a> {
    Direct(Reference),
    Json(Vec<(&'a str, Output<'a, Origin>)>),
}

// 僅允許原始範本內的 null 作為插入點。引用值永遠是資料，不能再指定引用。
fn input<'a>(
    value: &'a Value,
    index: usize,
    sources: &mut Inputs,
    history: bool,
) -> Option<Input<'a>> {
    if let Some(template) = value.get("json") {
        let bindings = value.get("bindings")?.as_object()?;
        if value.as_object()?.len() != 2
            || !(template.is_object() || template.is_array())
            || !(1..=MAX_BINDINGS).contains(&bindings.len())
        {
            return None;
        }
        let mut slots = Vec::with_capacity(bindings.len());
        for (target, source) in bindings {
            if source.get("from")?.is_array() {
                return None;
            }
            let field = Output::<Origin>::deserialize(source).ok()?;
            if !valid_pointer(target)
                || !template.pointer(target)?.is_null()
                || !valid_pointer(field.pointer)
            {
                return None;
            }
            sources.track(&field.from, index, history)?;
            slots.push((target.as_str(), field));
        }
        return Some(Input::Json(slots));
    }
    if value.get("from")?.is_array() {
        return None;
    }
    let reference = Reference::deserialize(value).ok()?;
    if !valid_pointer(&reference.pointer) {
        return None;
    }
    sources.track(&reference.from, index, history)?;
    Some(Input::Direct(reference))
}

fn resolve_json(
    argument: &mut Value,
    slots: Vec<(&str, Output<'_, Origin>)>,
    sources: &Inputs,
    results: &[Value],
    budget: usize,
) -> std::result::Result<String, &'static str> {
    let template = &mut argument["json"];
    // 先扣除固定文字，替換時不必同時保留原佔位符的四個位元組。
    let placeholders = 4 * slots.len();
    let size = crate::tool_result::bounded_json_size(template, budget + placeholders)
        .ok_or("input_too_large")?;
    let mut remaining = budget + placeholders - size;
    for (target, field) in slots {
        let value = select(
            sources.get(&field.from, results)?,
            field.pointer,
            field.json_pointer.as_deref(),
            field.each.as_ref(),
            "missing_reference",
            remaining,
            "input_too_large",
        )?;
        remaining -=
            crate::tool_result::bounded_json_size(&value, remaining).ok_or("input_too_large")?;
        *template.pointer_mut(target).ok_or("invalid_reference")? = value.into_owned();
    }
    Ok(template.to_string())
}

fn valid_pointer(pointer: &str) -> bool {
    crate::tool_result::validate_pointer(pointer).is_ok() && pointer.matches('/').count() <= 32
}

fn selections(params: &Value, steps: usize) -> Result<Vec<(&str, Output<'_>)>> {
    let Some(raw) = params.get("outputs") else {
        return Ok(Vec::new());
    };
    let fields = raw.as_object().context("outputs 須為物件")?;
    ensure!(
        (1..=MAX_OUTPUTS).contains(&fields.len()),
        "outputs 限 1 至 {MAX_OUTPUTS} 個欄位"
    );
    let mut outputs = Vec::with_capacity(fields.len());
    for (name, value) in fields {
        ensure!(
            valid_name(name),
            "輸出欄名不可空白、含控制字元或超過 {MAX_NAME_BYTES} 位元組"
        );
        let output = Output::deserialize(value).map_err(|_| {
            anyhow::anyhow!("請確認輸出欄位的 from、pointer 和選填的 json_pointer、each")
        })?;
        ensure!(
            output.from < steps && valid_pointer(output.pointer),
            "輸出步驟或 JSON Pointer 無效"
        );
        outputs.push((name.as_str(), output));
    }
    Ok(outputs)
}

// 失敗時只回報控制流程位置。預檢尚未執行任何步驟，最終規格檢查則已完成全部步驟。
enum Stage {
    Preflight,
    InputSchema,
    Condition,
    Resolve,
    Call(Option<usize>),
    Collect(usize),
    Select,
    OutputSchema,
}

impl Stage {
    fn context(self, index: usize) -> Value {
        let (stage, completed, page) = match self {
            Self::Preflight => ("preflight", 0, None),
            Self::InputSchema => ("input_schema", 0, None),
            Self::Condition => ("condition", index, None),
            Self::Resolve => ("resolve", index, None),
            Self::Call(page) => ("call", index, page),
            Self::Collect(page) => ("collect", index, Some(page)),
            Self::Select => ("select", index, None),
            Self::OutputSchema => ("output_schema", index + 1, None),
        };
        let mut position = json!({"stage":stage,"completed":completed});
        if let Some(page) = page {
            position["page"] = json!(page);
        }
        position
    }
}

// 只有 CLI 從明確指定的檔案讀取範本。標準輸入永遠只會寫入資料欄，
// 不能替換工具、步驟、規格或權限。兩份文件均先檢查重複鍵和數值精度。
pub(super) fn load_template(path: &str, raw: &str, table: bool) -> Result<Value> {
    use std::io::Read;
    ensure!(
        std::fs::metadata(path)?.is_file(),
        "請指定一般檔案作為流程範本"
    );
    let mut source = String::new();
    std::fs::File::open(path)?
        .take((MAX_BYTES + 1) as u64)
        .read_to_string(&mut source)?;
    let mut template = schema::parse(&source)
        .map_err(|_| anyhow::anyhow!("請檢查流程範本的 JSON、重複欄位、數字及 64 KiB 容量限制"))?;
    ensure!(
        template.is_object() && template.get("inputs").is_none(),
        "範本須為不含 inputs 的流程物件"
    );
    template["inputs"] = if table {
        // 只有範本能指定資料位置和分隔格式。標準輸入即使長得像 JSON 也視為原始文字。
        ensure!(raw.len() <= MAX_BYTES, "表格超過 64 KiB");
        let batch = &template["batch"];
        ensure!(
            matches!(batch["format"].as_str(), Some("csv" | "tsv"))
                && batch.get("shared").is_none(),
            "--table 需要 csv 或 tsv 範本，若有共用設定請改用 inputs 物件"
        );
        let key = batch["pointer"]
            .as_str()
            .filter(|p| valid_pointer(p))
            .and_then(|p| p.strip_prefix('/'))
            .filter(|p| !p.is_empty() && !p.contains('/'))
            .context("--table 的 batch.pointer 須指定 inputs 的單一頂層欄位")?
            .replace("~1", "/")
            .replace("~0", "~");
        json!({ (key): raw })
    } else {
        schema::parse(raw).map_err(|_| {
            anyhow::anyhow!("請檢查輸入資料的 JSON、重複欄位、數字及 64 KiB 容量限制")
        })?
    };
    Ok(template)
}

// 所有列與續頁共用容量和時限。單獨預檢驗證時限格式，不啟動執行計時。
struct Budget {
    remaining: usize,
    read_bytes: usize,
    deadline: Option<Instant>,
}

impl Budget {
    fn new(timeout_ms: Option<u64>) -> Self {
        Self {
            remaining: TOTAL_BYTES,
            read_bytes: 0,
            deadline: timeout_ms.map(|ms| Instant::now() + Duration::from_millis(ms)),
        }
    }

    fn expired(&self) -> bool {
        self.deadline.is_some_and(|end| Instant::now() >= end)
    }
}

struct Row<'a> {
    external: Option<&'a Value>,
    shared: Option<&'a Value>,
    count: usize,
    budget: &'a mut Budget,
}

impl Service {
    pub(super) fn calculate_flow(
        &self,
        params: &Value,
        run: Execution<'_>,
        force_plan: bool,
    ) -> Result<Value> {
        self.run_flow(params, run, force_plan, &self.catalog(&[]), None)
    }

    pub(super) fn run_flow(
        &self,
        params: &Value,
        run: Execution<'_>,
        force_plan: bool,
        catalog: &super::super::ToolCatalog<'_>,
        lookup: Option<Lookup<'_, '_>>,
    ) -> Result<Value> {
        let fields = params.as_object().context("請提供 calls 陣列")?;
        ensure!(
            fields.keys().all(|k| matches!(
                k.as_str(),
                "calls"
                    | "inputs"
                    | "batch"
                    | "input_schema"
                    | "outputs"
                    | "output_schema"
                    | "failure_context"
                    | "continue_on_error"
                    | "failures_only"
                    | "row_indices"
                    | "plan_only"
                    | "profile"
                    | "timeout_ms"
                    | "_meta"
            )),
            "純計算流程只接受 calls、inputs、batch、input_schema、outputs、output_schema、failure_context、continue_on_error、failures_only、row_indices、plan_only、profile、timeout_ms 和 _meta"
        );
        let calls = params["calls"].as_array().context("請提供 calls 陣列")?;
        ensure!(
            (1..=MAX_CHECKS).contains(&calls.len()),
            "純計算流程限 1 至 {MAX_CHECKS} 筆"
        );
        // 預檢入口只讀取範本，不能由範本內的 false 改成執行。
        let planning = match params.get("plan_only") {
            None => force_plan,
            Some(v) => v.as_bool().context("plan_only 須為布林值")? || force_plan,
        };
        let timeout = params
            .get("timeout_ms")
            .map(|v| {
                v.as_u64()
                    .filter(|n| (1..=MAX_TIMEOUT_MS).contains(n))
                    .context("timeout_ms 須為 1 至 600000 的整數")
            })
            .transpose()?;
        let mut budget = Budget::new(timeout.filter(|_| !planning));
        let external = params.get("inputs");
        if let Some(data) = external {
            ensure!(data.is_object(), "inputs 須為 JSON 物件");
            ensure!(
                crate::tool_result::bounded_json_size(data, MAX_BYTES).is_some(),
                "inputs 超過 64 KiB"
            );
        }
        let keep_going = match params.get("continue_on_error") {
            None => false,
            Some(flag) => flag.as_bool().context("continue_on_error 須為布林值")?,
        };
        ensure!(
            !keep_going || params.get("batch").is_some(),
            "逐筆回報需要 batch"
        );
        let mut report = if params.get("batch").is_some() {
            batch::execute(
                params,
                external,
                &mut budget,
                planning,
                keep_going,
                run,
                |row, plan, exec| self.run_row(params, exec, plan, catalog, lookup, row),
            )?
        } else {
            ensure!(
                params.get("failures_only").is_none(),
                "failures_only 需要 batch"
            );
            ensure!(
                params.get("row_indices").is_none(),
                "row_indices 需要 batch"
            );
            self.run_row(
                params,
                run,
                planning,
                catalog,
                lookup,
                Row {
                    external,
                    shared: None,
                    count: 1,
                    budget: &mut budget,
                },
            )?
        };
        if let Some(ms) = timeout {
            report["timeout_ms"] = json!(ms);
        }
        Ok(report)
    }

    fn run_row(
        &self,
        params: &Value,
        run: Execution<'_>,
        planning: bool,
        catalog: &super::super::ToolCatalog<'_>,
        lookup: Option<Lookup<'_, '_>>,
        row: Row<'_>,
    ) -> Result<Value> {
        let calls = params["calls"].as_array().context("請提供 calls 陣列")?;
        let external = row.external;
        let context = match params.get("failure_context") {
            None => false,
            Some(v) => v.as_bool().context("failure_context 須為布林值")?,
        };
        let failure = |index: usize, reason: &str, stage: Stage| {
            let mut report =
                json!({"ok":false,"failed_index":index,"error":reason,"dispatched":false});
            if planning {
                report["plan_only"] = json!(true);
            }
            if context {
                report["stopped"] = stage.context(index);
            }
            report
        };
        let mut profile = match params.get("profile") {
            None | Some(Value::Bool(false)) => None,
            Some(Value::Bool(true)) => Some(Vec::with_capacity(calls.len())),
            _ => anyhow::bail!("profile 須為布林值"),
        };
        let mut refs = Vec::with_capacity(calls.len());
        let mut reserved = calls.len();
        if reserved * row.count > MAX_CHECKS {
            return Ok(failure(
                MAX_CHECKS / row.count,
                "call_limit",
                Stage::Preflight,
            ));
        }
        let mut sources = Inputs {
            external,
            shared: row.shared,
            read_bytes: row.budget.read_bytes,
            ..Inputs::default()
        };
        // 先檢查所有工具與引用方向。無權使用的工具不會觸發桌面查詢或公開其參數。
        for (index, call) in calls.iter().enumerate() {
            if row.budget.expired() {
                return Ok(failure(index, "flow_timeout", Stage::Preflight));
            }
            let Some(key) = call["name"].as_str() else {
                return Ok(failure(index, "invalid_call", Stage::Preflight));
            };
            let id = key.strip_prefix("cli.").unwrap_or(key);
            if self.permitted_tool(catalog, "cli", id).is_err() {
                return Ok(failure(index, "unavailable", Stage::Preflight));
            }
            if catalog::calculation(id).is_none() {
                return Ok(failure(index, "not_calculable", Stage::Preflight));
            }
            let Some(args) = call["arguments"].as_object() else {
                return Ok(failure(index, "invalid_call", Stage::Preflight));
            };
            let mut inputs = Vec::new();
            for (field, value) in args {
                if value.is_string() {
                    continue;
                }
                let Some(reference) = input(value, index, &mut sources, lookup.is_some()) else {
                    return Ok(failure(index, "invalid_reference", Stage::Preflight));
                };
                inputs.push((field, reference));
            }
            let collect = if let Some(raw) = call.get("collect") {
                let Ok(spec) = Collect::deserialize(raw) else {
                    return Ok(failure(index, "invalid_collect", Stage::Preflight));
                };
                if !valid_pointer(&spec.pointer)
                    || !(1..=MAX_CHECKS).contains(&spec.max_pages)
                    || !args.contains_key("request")
                    || call.get("steps").is_some()
                {
                    return Ok(failure(index, "invalid_collect", Stage::Preflight));
                }
                reserved += spec.max_pages - 1;
                if reserved * row.count > MAX_CHECKS {
                    return Ok(failure(index, "call_limit", Stage::Preflight));
                }
                Some(spec)
            } else {
                None
            };
            let condition = if let Some(spec) = call.get("when") {
                let Some(guard) = Condition::parse(spec, index, &mut sources) else {
                    return Ok(failure(index, "invalid_condition", Stage::Preflight));
                };
                Some(guard)
            } else {
                None
            };
            refs.push((inputs, collect, condition));
        }
        let outputs = selections(params, calls.len())?;
        // 規格不合法時不進入計算，也不載入對話中的資料。
        if let Some(spec) = params.get("input_schema") {
            let data = external.context("使用 input_schema 時須提供 inputs")?;
            let schema = Schema::new(spec).map_err(|_| anyhow::anyhow!("input_schema 規格無效"))?;
            match schema.matches(data) {
                Ok(true) => {}
                Ok(false) => return Ok(failure(0, "input_schema_mismatch", Stage::InputSchema)),
                Err(_) => return Ok(failure(0, "input_schema_limit", Stage::InputSchema)),
            }
        }
        let schema = params
            .get("output_schema")
            .map(Schema::new)
            .transpose()
            .context("output_schema 規格無效")?;
        let mut selected = serde_json::Map::new();
        // 精算緊湊 JSON 的括號、逗號、欄名和冒號，複製前先檢查剩餘空間。
        let mut remaining = MAX_BYTES - 2;
        let run = Execution {
            steps: calls.len() - 1,
            ..run
        };
        let mut plan = Vec::new();
        let mut results = Vec::<Value>::with_capacity(calls.len());
        let mut sizes = Vec::with_capacity(calls.len());
        let mut skipped = Vec::new();
        for (index, (call, (inputs, collect, condition))) in calls.iter().zip(refs).enumerate() {
            run.report(
                index as f64,
                if planning {
                    "正在檢查流程"
                } else {
                    "正在執行本機純計算"
                },
            )?;
            if row.budget.expired() {
                let stage = if planning {
                    Stage::Preflight
                } else if condition.is_some() {
                    Stage::Condition
                } else {
                    Stage::Resolve
                };
                return Ok(failure(index, "flow_timeout", stage));
            }
            let start = profile.as_ref().map(|_| Instant::now());
            let mut dependencies = std::collections::BTreeSet::new();
            let mut fallback = None;
            let mut pending_condition = false;
            if let Some(guard) = &condition {
                if let Origin::Step(i) = &guard.from {
                    dependencies.insert(*i);
                    pending_condition = planning;
                }
                if !pending_condition {
                    match sources
                        .get(&guard.from, &results)
                        .and_then(|v| guard.matches(v))
                    {
                        Ok(true) => {}
                        Ok(false) => fallback = Some(guard.otherwise),
                        Err(reason) => {
                            let stage = if planning {
                                Stage::Preflight
                            } else {
                                Stage::Condition
                            };
                            return Ok(failure(index, reason, stage));
                        }
                    }
                }
            }
            if !planning && fallback.is_none() {
                let loaded = sources.load(index, lookup);
                // 即使本筆稍後未通過，實際讀過的歷史資料仍須計入整批額度。
                row.budget.read_bytes = sources.read_bytes;
                if let Err(reason) = loaded {
                    return Ok(failure(index, reason, Stage::Resolve));
                }
            }
            let mut resolved = tool_call(call, fallback.is_some());
            let mut bytes = 0;
            let mut deferred = 0;
            let resolve_stage = || {
                if planning {
                    Stage::Preflight
                } else {
                    Stage::Resolve
                }
            };
            for (field, mut reference) in inputs {
                // 略過時僅檢查參數欄名和靜態值。引用目標在此分支可以不存在。
                if !planning && fallback.is_some() {
                    continue;
                }
                if planning {
                    // 確定會用的共用輸入立即核對。先前輸出與對話紀錄只記相依關係。
                    let mut dynamic = |origin: &Origin| match origin {
                        Origin::Step(i) => {
                            dependencies.insert(*i);
                            true
                        }
                        Origin::Record(_) => true,
                        Origin::Named(_) => pending_condition || fallback.is_some(),
                    };
                    let pending = match &mut reference {
                        Input::Direct(r) => dynamic(&r.from),
                        Input::Json(slots) => {
                            let before = slots.len();
                            slots.retain(|(_, r)| !dynamic(&r.from));
                            let pending = before != slots.len();
                            if pending && !slots.is_empty() {
                                // 混合來源仍須核對已知欄位，包括每列投影。
                                if let Err(reason) = resolve_json(
                                    &mut resolved.to_mut()["arguments"][field],
                                    std::mem::take(slots),
                                    &sources,
                                    &[],
                                    MAX_BYTES - bytes,
                                ) {
                                    return Ok(failure(index, reason, Stage::Preflight));
                                }
                            }
                            pending
                        }
                    };
                    if pending {
                        resolved.to_mut()["arguments"][field] = Value::Null;
                        deferred += 1;
                        continue;
                    }
                }
                let s = match reference {
                    Input::Direct(reference) => {
                        let root = match sources.get(&reference.from, &results) {
                            Ok(root) => root,
                            Err(reason) => return Ok(failure(index, reason, resolve_stage())),
                        };
                        let v = match select(
                            root,
                            &reference.pointer,
                            reference.json_pointer.as_deref(),
                            reference.each.as_ref(),
                            "missing_reference",
                            MAX_BYTES - bytes,
                            "input_too_large",
                        ) {
                            Ok(value) => value,
                            Err(reason) => return Ok(failure(index, reason, resolve_stage())),
                        };
                        match (&reference.format, v.as_ref()) {
                            (Format::Text, Value::String(s)) => {
                                if s.len() > MAX_BYTES - bytes {
                                    return Ok(failure(index, "input_too_large", resolve_stage()));
                                }
                                s.clone()
                            }
                            (Format::Json, _) | (_, Value::Number(_) | Value::Bool(_)) => {
                                if !matches!(reference.from, Origin::Step(_))
                                    && crate::tool_result::bounded_json_size(&v, MAX_BYTES - bytes)
                                        .is_none()
                                {
                                    return Ok(failure(index, "input_too_large", resolve_stage()));
                                }
                                v.to_string()
                            }
                            _ => return Ok(failure(index, "reference_type", resolve_stage())),
                        }
                    }
                    Input::Json(slots) => match resolve_json(
                        &mut resolved.to_mut()["arguments"][field],
                        slots,
                        &sources,
                        &results,
                        MAX_BYTES - bytes,
                    ) {
                        Ok(s) => s,
                        Err(reason) => return Ok(failure(index, reason, resolve_stage())),
                    },
                };
                bytes += s.len();
                if bytes > MAX_BYTES {
                    return Ok(failure(index, "input_too_large", resolve_stage()));
                }
                resolved.to_mut()["arguments"][field] = Value::String(s);
            }
            if crate::tool_result::bounded_json_size(&resolved["arguments"], MAX_BYTES).is_none() {
                return Ok(failure(index, "input_too_large", resolve_stage()));
            }
            if planning || fallback.is_some() {
                let diagnostic = self.check_planned_call(&resolved, catalog);
                if row.budget.expired() {
                    return Ok(failure(index, "flow_timeout", Stage::Preflight));
                }
                if diagnostic["schema_valid"] != true {
                    let reason = diagnostic["error"].as_str().unwrap_or("invalid_call");
                    let mut report = failure(index, reason, Stage::Preflight);
                    report["diagnostic"] = diagnostic;
                    return Ok(report);
                }
                if planning {
                    let mut step = json!({"index":index,"tool":diagnostic["tool"],
                        "depends_on":dependencies,"deferred":deferred,
                        "max_calls":collect.as_ref().map_or(1, |spec| spec.max_pages)});
                    if let Some(guard) = &condition {
                        // 整批共用同一份計畫，不以最後一筆的條件值代表其他筆。
                        step["when"] =
                            json!({"from":call["when"]["from"],"checks":guard.checks.len()});
                    }
                    if sources.reads_shared[index] {
                        step["shared"] = json!(true);
                    }
                    plan.push(step);
                    continue;
                }
                skipped.push(index);
            }
            sources.release(index, &mut results);
            let mut items = Vec::new();
            let mut room = MAX_BYTES - 2;
            let mut metadata = None;
            let mut pages = 0;
            let mut raw_bytes = 0;
            let output = loop {
                let call_stage = Stage::Call(collect.as_ref().map(|_| pages + 1));
                // 同步工具在呼叫前後各檢查一次。即使最後一頁超時也不交付結果。
                if row.budget.expired() {
                    return Ok(failure(index, "flow_timeout", call_stage));
                }
                let mut page = if let Some(value) = fallback {
                    // 替代值只當成資料，仍受同一份結果容量及最終輸出規格約束。
                    value.clone()
                } else {
                    let mut page = Value::Null;
                    let diagnostic = self.check_with_schemas(
                        &resolved,
                        catalog,
                        None,
                        Some(run),
                        Some(&mut page),
                    );
                    if row.budget.expired() {
                        return Ok(failure(index, "flow_timeout", call_stage));
                    }
                    if diagnostic["value_check"]["status"] != "valid" {
                        let reason = diagnostic["error"]
                            .as_str()
                            .or_else(|| diagnostic["value_check"]["status"].as_str())
                            .unwrap_or("invalid_call");
                        let mut report = failure(index, reason, call_stage);
                        report["diagnostic"] = diagnostic;
                        return Ok(report);
                    }
                    page
                };
                let Some(bytes) = crate::tool_result::bounded_json_size(
                    &page,
                    MAX_BYTES.min(row.budget.remaining),
                ) else {
                    return Ok(failure(index, "result_too_large", call_stage));
                };
                // 每頁立即扣帳，避免後續欄位或跨頁核對失敗時重用已消耗的額度。
                row.budget.remaining -= bytes;
                raw_bytes += bytes;
                let Some(spec) = collect.as_ref().filter(|_| fallback.is_none()) else {
                    break page;
                };
                pages += 1;
                let Some(next) = page.get("next_offset").cloned() else {
                    return Ok(failure(index, "invalid_pagination", Stage::Collect(pages)));
                };
                if let Err(reason) = spec.check_metadata(&page, &mut metadata, &mut room) {
                    return Ok(failure(index, reason, Stage::Collect(pages)));
                }
                if let Err(reason) = spec.append(&mut page, &mut items, &mut room) {
                    return Ok(failure(index, reason, Stage::Collect(pages)));
                }
                if row.budget.expired() {
                    return Ok(failure(index, "flow_timeout", Stage::Collect(pages)));
                }
                if next.is_null() {
                    let mut result = json!({"pages":pages,"count":items.len(),"next_offset":null});
                    result["items"] = Value::Array(items);
                    if let Some(shared) = metadata {
                        result["metadata"] = shared;
                    }
                    break result;
                }
                if pages >= spec.max_pages {
                    return Ok(failure(index, "page_limit", Stage::Collect(pages)));
                }
                if !advance(&mut resolved.to_mut()["arguments"]["request"], &next) {
                    return Ok(failure(index, "invalid_pagination", Stage::Collect(pages)));
                }
                if crate::tool_result::bounded_json_size(&resolved["arguments"], MAX_BYTES)
                    .is_none()
                {
                    return Ok(failure(index, "input_too_large", Stage::Collect(pages)));
                }
                run.report(
                    index as f64 + pages as f64 / spec.max_pages as f64,
                    "正在接續本機計算的下一頁",
                )?;
            };
            let size = if pages > 0 {
                let Some(size) = crate::tool_result::bounded_json_size(
                    &output,
                    MAX_BYTES.min(row.budget.remaining + raw_bytes),
                ) else {
                    return Ok(failure(index, "result_too_large", Stage::Collect(pages)));
                };
                size
            } else {
                raw_bytes
            };
            row.budget.remaining -= size.saturating_sub(raw_bytes);
            sizes.push(size);
            // 步驟通過條件才擷取，後續未再引用時就能釋放整份中間資料。
            for &(name, ref field) in &outputs {
                if field.from != index {
                    continue;
                }
                let overhead =
                    serde_json::to_vec(name)?.len() + 1 + usize::from(!selected.is_empty());
                let Some(available) = remaining.checked_sub(overhead) else {
                    return Ok(failure(index, "output_too_large", Stage::Select));
                };
                let value = match select(
                    &output,
                    field.pointer,
                    field.json_pointer.as_deref(),
                    field.each.as_ref(),
                    "missing_output",
                    available,
                    "output_too_large",
                ) {
                    Ok(value) => value,
                    Err(reason) => return Ok(failure(index, reason, Stage::Select)),
                };
                let Some(used) = crate::tool_result::bounded_json_size(&value, available) else {
                    return Ok(failure(index, "output_too_large", Stage::Select));
                };
                remaining = available - used;
                selected.insert(name.to_owned(), value.into_owned());
            }
            if row.budget.expired() {
                return Ok(failure(index, "flow_timeout", Stage::Select));
            }
            results.push(
                if sources.last_use[index] > index
                    || (outputs.is_empty() && index + 1 == calls.len())
                {
                    output
                } else {
                    Value::Null
                },
            );
            // 僅在整個流程通過驗證後傳回統計，不保留參數或中間結果。
            if let (Some(stats), Some(start)) = (&mut profile, start) {
                let elapsed_us = start.elapsed().as_micros().min(u64::MAX as u128) as u64;
                let calls = if fallback.is_some() { 0 } else { pages.max(1) };
                stats.push(json!({"elapsed_us":elapsed_us,"calls":calls}));
            }
        }
        if planning {
            run.report(calls.len() as f64, "流程檢查完成")?;
            return Ok(
                json!({"ok":true,"plan_only":true,"completed":0,"dispatched":false,
                "planned":plan.len(),"max_calls":reserved,"plan":plan}),
            );
        }
        let result = if outputs.is_empty() {
            results.pop().unwrap()
        } else {
            Value::Object(selected)
        };
        // 只核對使用者將收到的結果，失敗時不洩漏欄名、中間資料或命名輸出。
        if let Some(schema) = schema {
            match schema.matches(&result) {
                Ok(true) => {}
                Ok(false) => {
                    return Ok(failure(
                        calls.len() - 1,
                        "output_schema_mismatch",
                        Stage::OutputSchema,
                    ));
                }
                Err(_) => {
                    return Ok(failure(
                        calls.len() - 1,
                        "output_schema_limit",
                        Stage::OutputSchema,
                    ));
                }
            }
            if row.budget.expired() {
                return Ok(failure(
                    calls.len() - 1,
                    "flow_timeout",
                    Stage::OutputSchema,
                ));
            }
        }
        run.report(calls.len() as f64, "本機純計算完成")?;
        let mut report =
            json!({"ok":true,"dispatched":false,"completed":calls.len(),"result_bytes":sizes});
        report["result"] = result;
        if !skipped.is_empty() {
            report["skipped"] = json!(skipped);
        }
        if let Some(stats) = profile {
            report["profile"] = Value::Array(stats);
        }
        Ok(report)
    }
}
