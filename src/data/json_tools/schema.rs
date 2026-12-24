//! 純本機的 JSON Schema 結構檢查。先逐層檢查規格，拒絕未知條件，不解析外部引用。
pub(crate) mod migration;
use super::{scalar_order, sort, transform};
use anyhow::{Result, bail, ensure};
use serde_json::{Number, Value, json};
use std::{cmp::Ordering, collections::HashSet};

pub(crate) const ID: &str = "development.output-check";
pub(crate) const HELP: &str = r#"核對結構化輸出。request 是 JSON 字串，含 value 及 schema 或 examples_jsonl（二選一）。examples_jsonl 為每行一份獨立參考輸出的字串，推導單筆規格後檢查 value，另回傳 inferred_schema 和 example_count。規格會保留欄名。指定 schema 時，例如 {"schema":{"type":"object","required":["id"],"properties":{"id":{"type":"integer","minimum":1}}},"value":{"id":2}}。支援 JSON Schema 2020-12 的型別、欄位、陣列、長度、數值界限、enum、const 與組合條件子集，不讀取引用或路徑。回傳 valid、問題總數 count 和前 32 筆問題的 JSON Pointer 與規則。未知規格拒絕執行，請求上限 64 KiB。"#;
const DEPTH: usize = 20;
const LIMIT: usize = 32;
const KEYWORDS: &[&str] = &[
    "type",
    "required",
    "properties",
    "additionalProperties",
    "items",
    "minItems",
    "maxItems",
    "minLength",
    "maxLength",
    "minProperties",
    "maxProperties",
    "minimum",
    "maximum",
    "exclusiveMinimum",
    "exclusiveMaximum",
    "enum",
    "const",
    "allOf",
    "anyOf",
    "oneOf",
    "not",
    "title",
    "description",
    "$schema",
];

pub(crate) fn capabilities() -> Value {
    json!({"keywords":KEYWORDS,"maxDepth":DEPTH,"externalReferences":false})
}

// 兩個整數直接比較。混合型別只截取浮點數的整數部分，再比較小數，
// 避免將大於 2^53 的相鄰整數轉成相同的浮點數。
pub(crate) fn numeric_order(a: &Number, b: &Number) -> Ordering {
    fn int_float(i: i128, f: f64) -> Ordering {
        i.cmp(&(f as i128))
            .then_with(|| 0.0_f64.partial_cmp(&f.fract()).unwrap())
    }
    match (a.as_i128(), b.as_i128()) {
        (Some(x), Some(y)) => x.cmp(&y),
        (Some(x), None) => int_float(x, b.as_f64().unwrap()),
        (None, Some(y)) => int_float(y, a.as_f64().unwrap()).reverse(),
        (None, None) => a
            .as_f64()
            .unwrap()
            .partial_cmp(&b.as_f64().unwrap())
            .unwrap(),
    }
}

fn correct_type(v: &Value, name: &str) -> bool {
    match name {
        "number" => v.is_number(),
        "string" => v.is_string(),
        "null" => v.is_null(),
        "boolean" => v.is_boolean(),
        "object" => v.is_object(),
        "array" => v.is_array(),
        "integer" => v.as_number().is_some_and(|n| {
            n.is_i64() || n.is_u64() || n.as_f64().is_some_and(|x| x.fract() == 0.0)
        }),
        _ => false,
    }
}

fn validate(s: &Value, depth: usize) -> Result<()> {
    ensure!(depth <= DEPTH, "規格最多 {DEPTH} 層");
    if s.is_boolean() {
        return Ok(());
    }
    let Some(obj) = s.as_object() else {
        bail!("規格須為物件或布林值")
    };
    for (key, arg) in obj {
        let ok = match key.as_str() {
            "type" | "required" => {
                let types = key == "type";
                let list = match arg {
                    Value::String(_) if types => std::slice::from_ref(arg),
                    Value::Array(list) => list.as_slice(),
                    _ => bail!("type 需型別名稱或陣列，required 需欄名陣列"),
                };
                let mut seen = HashSet::new();
                (!types || !list.is_empty())
                    && list.iter().all(|v| {
                        v.as_str().is_some_and(|name| {
                            seen.insert(name)
                                && (!types
                                    || matches!(
                                        name,
                                        "null"
                                            | "boolean"
                                            | "integer"
                                            | "number"
                                            | "string"
                                            | "object"
                                            | "array"
                                    ))
                        })
                    })
            }
            "properties" => {
                let Some(fields) = arg.as_object() else {
                    bail!("properties 須為物件")
                };
                for sub in fields.values() {
                    validate(sub, depth + 1)?
                }
                true
            }
            "items" | "additionalProperties" | "not" => {
                validate(arg, depth + 1)?;
                true
            }
            "allOf" | "anyOf" | "oneOf" => {
                let Some(parts) = arg.as_array() else {
                    bail!("組合條件須為規格陣列")
                };
                for sub in parts {
                    validate(sub, depth + 1)?
                }
                !parts.is_empty()
            }
            "minItems" | "maxItems" | "minLength" | "maxLength" | "minProperties"
            | "maxProperties" => arg.is_u64(),
            "minimum" | "maximum" | "exclusiveMinimum" | "exclusiveMaximum" => arg.is_number(),
            "enum" => arg.as_array().is_some_and(|a| !a.is_empty()),
            "const" => true,
            "title" | "description" => arg.is_string(),
            "$schema" => depth == 1 && arg == "https://json-schema.org/draft/2020-12/schema",
            _ => bail!("規格含未支援的關鍵字，請檢查欄名或移除引用"),
        };
        ensure!(ok, "請核對 {key} 的格式")
    }
    Ok(())
}

pub(crate) struct Schema<'a>(&'a Value);
impl<'a> Schema<'a> {
    pub(crate) fn new(s: &'a Value) -> Result<Self> {
        validate(s, 1)?;
        Ok(Self(s))
    }
    pub(crate) fn matches(&self, value: &Value) -> Result<bool> {
        MatchBudget::default().matches(self, value)
    }
}

// 同批案例、基準與 each 陣列使用同一份工作量額度，不反覆重設上限。
#[derive(Default)]
pub(crate) struct MatchBudget(Audit);

impl MatchBudget {
    pub(crate) fn matches(&mut self, schema: &Schema<'_>, value: &Value) -> Result<bool> {
        self.0.visit(schema.0, value, false)
    }
}

#[derive(Default)]
struct Audit {
    work: usize,
    count: usize,
    issues: Vec<Value>,
    first_only: bool,
    path: String,
}

impl Audit {
    fn spend(&mut self, n: usize) -> Result<()> {
        self.work += n;
        ensure!(
            self.work <= 262144,
            "規格與資料的組合過大，請簡化條件或分批處理"
        );
        Ok(())
    }
    // JSON 數字按值比較，物件不受欄位順序影響。
    fn equal(&mut self, a: &Value, b: &Value) -> Result<bool> {
        self.spend(1)?;
        match (a, b) {
            (Value::Number(a), Value::Number(b)) => Ok(numeric_order(a, b) == Ordering::Equal),
            (Value::Array(a), Value::Array(b)) if a.len() == b.len() => {
                for (x, y) in a.iter().zip(b) {
                    if !self.equal(x, y)? {
                        return Ok(false);
                    }
                }
                Ok(true)
            }
            (Value::Object(a), Value::Object(b)) if a.len() == b.len() => {
                for (key, x) in a {
                    let Some(y) = b.get(key) else {
                        return Ok(false);
                    };
                    if !self.equal(x, y)? {
                        return Ok(false);
                    }
                }
                Ok(true)
            }
            _ => Ok(a == b),
        }
    }
    fn issue(&mut self, keyword: &str) {
        self.count += 1;
        if self.issues.len() < LIMIT && (!self.first_only || self.issues.is_empty()) {
            self.issues.push(
                json!({"pointer":(self.path.len()<=256).then_some(&self.path),"keyword":keyword}),
            )
        }
    }
    fn push(&mut self, key: &str) {
        self.path.push('/');
        for c in key.chars() {
            match c {
                '~' => self.path.push_str("~0"),
                '/' => self.path.push_str("~1"),
                _ => self.path.push(c),
            }
        }
    }

    // 預檢和組合條件只需要布林結果，遇到第一項錯誤便停止，不建立路徑或錯誤清單。
    fn visit(&mut self, s: &Value, v: &Value, report: bool) -> Result<bool> {
        self.spend(1)?;
        if let Some(allow) = s.as_bool() {
            if !allow && report {
                self.issue("false")
            }
            return Ok(allow);
        }
        let mut pass = true;
        let base = self.path.len();
        for (key, arg) in s.as_object().unwrap() {
            self.spend(1)?;
            let ok = match key.as_str() {
                "type" => {
                    if let Some(name) = arg.as_str() {
                        correct_type(v, name)
                    } else {
                        arg.as_array()
                            .unwrap()
                            .iter()
                            .any(|name| correct_type(v, name.as_str().unwrap()))
                    }
                }
                "required" if v.is_object() => {
                    for name in arg.as_array().unwrap() {
                        self.spend(1)?;
                        let name = name.as_str().unwrap();
                        if v.get(name).is_none() {
                            if !report {
                                return Ok(false);
                            }
                            self.push(name);
                            self.issue("required");
                            self.path.truncate(base);
                            pass = false;
                        }
                    }
                    true
                }
                "properties" if v.is_object() => {
                    for (name, sub) in arg.as_object().unwrap() {
                        self.spend(1)?;
                        if let Some(val) = v.get(name) {
                            if report {
                                self.push(name)
                            }
                            pass &= self.visit(sub, val, report)?;
                            self.path.truncate(base);
                            if !pass && !report {
                                return Ok(false);
                            }
                        }
                    }
                    true
                }
                "additionalProperties" if v.is_object() && arg != true => {
                    // 未宣告的欄名可能來自敏感資料，只標示所在物件。
                    let mut allowed = true;
                    for (name, val) in v.as_object().unwrap() {
                        self.spend(1)?;
                        if s["properties"].get(name).is_none() && !self.visit(arg, val, false)? {
                            allowed = false;
                            break;
                        }
                    }
                    allowed
                }
                "items" if v.is_array() => {
                    for (index, val) in v.as_array().unwrap().iter().enumerate() {
                        if report {
                            self.push(&index.to_string())
                        }
                        pass &= self.visit(arg, val, report)?;
                        self.path.truncate(base);
                        if !pass && !report {
                            return Ok(false);
                        }
                    }
                    true
                }
                "minLength" | "maxLength" if v.is_string() => {
                    let text = v.as_str().unwrap();
                    self.spend(text.len())?;
                    bound(key, text.chars().count(), arg)
                }
                "minItems" | "maxItems" if v.is_array() => {
                    bound(key, v.as_array().unwrap().len(), arg)
                }
                "minProperties" | "maxProperties" if v.is_object() => {
                    bound(key, v.as_object().unwrap().len(), arg)
                }
                "minimum" | "maximum" | "exclusiveMinimum" | "exclusiveMaximum"
                    if v.is_number() =>
                {
                    let order = numeric_order(v.as_number().unwrap(), arg.as_number().unwrap());
                    match key.as_str() {
                        "minimum" => !order.is_lt(),
                        "maximum" => !order.is_gt(),
                        "exclusiveMinimum" => order.is_gt(),
                        _ => order.is_lt(),
                    }
                }
                "enum" => {
                    let mut found = false;
                    for candidate in arg.as_array().unwrap() {
                        if self.equal(v, candidate)? {
                            found = true;
                            break;
                        }
                    }
                    found
                }
                "const" => self.equal(v, arg)?,
                "not" => !self.visit(arg, v, false)?,
                "anyOf" | "oneOf" | "allOf" => {
                    let mut count = 0;
                    let parts = arg.as_array().unwrap();
                    for sub in parts {
                        if self.visit(sub, v, false)? {
                            count += 1
                        } else if key == "allOf" {
                            break;
                        }
                        if (key == "anyOf" && count > 0) || (key == "oneOf" && count > 1) {
                            break;
                        }
                    }
                    match key.as_str() {
                        "anyOf" => count > 0,
                        "oneOf" => count == 1,
                        _ => count == parts.len(),
                    }
                }
                _ => true,
            };
            if !ok {
                if !report {
                    return Ok(false);
                }
                self.issue(key);
                pass = false;
            }
        }
        Ok(pass)
    }
}
fn bound(key: &str, n: usize, limit: &Value) -> bool {
    let max = limit.as_u64().unwrap();
    if key.starts_with("min") {
        n as u64 >= max
    } else {
        n as u64 <= max
    }
}

// 保留原始 JSON 直到檢查完重複鍵和數字。若重新編碼會改變數值就拒絕試算。
pub(crate) fn parse(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= 65536, "請求上限為 64 KiB");
    let compact =
        transform(raw, "compact").map_err(|_| anyhow::anyhow!("請核對 JSON 語法和深度"))?;
    let sorted = sort::sorted(&compact, true)?;
    exact_numbers(&sorted)?;
    serde_json::from_str(&sorted).map_err(|_| anyhow::anyhow!("JSON 數值或深度超出可用範圍"))
}

// 已核對語法的原文可直接掃描，略過字串內容，無須重新產生一份 JSON。
pub(crate) fn exact_numbers(mut rest: &str) -> Result<()> {
    while !rest.is_empty() {
        match rest.as_bytes()[0] {
            b'"' => {
                sort::token(&mut rest)?;
            }
            b'-' | b'0'..=b'9' => {
                let raw = sort::token(&mut rest)?;
                let n: Number =
                    serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("數值超過可表示範圍"))?;
                ensure!(
                    !n.is_f64() || raw == "-0" || raw.contains(['.', 'e', 'E']),
                    "整數超過可表示範圍，請用字串傳遞長編號"
                );
                ensure!(
                    scalar_order::Number::new(raw) == scalar_order::Number::new(&n.to_string()),
                    "數值轉換會失去精度，請用字串傳遞長編號"
                );
            }
            b'[' | b']' | b'{' | b'}' | b':' | b',' | b' ' | b'\n' | b'\r' | b'\t' => {
                rest = &rest[1..];
            }
            _ => {
                sort::token(&mut rest)?;
            }
        }
    }
    Ok(())
}
pub(crate) fn check(raw: &str) -> Result<Value> {
    let req = parse(raw)?;
    ensure!(
        req.as_object()
            .is_some_and(|m| m.len() == 2 && m.contains_key("value")),
        "需要 value 及 schema 或 examples_jsonl，兩種規格來源只能擇一"
    );
    // 只從明確提供的獨立樣本推導。沿用驗證器的深度和工作量限制。
    let inferred = if let Some(examples) = req.get("examples_jsonl") {
        let text = examples
            .as_str()
            .ok_or_else(|| anyhow::anyhow!("examples_jsonl 須為字串"))?;
        let (draft, count) = super::infer::derive(text, true)?;
        ensure!(
            crate::tool_result::bounded_json_size(&draft, 32768).is_some(),
            "推導規格超過 32 KiB，請縮小樣本欄位範圍"
        );
        Some((draft, count))
    } else {
        ensure!(req.get("schema").is_some(), "需要 schema 或 examples_jsonl");
        None
    };
    let schema = Schema::new(inferred.as_ref().map_or(&req["schema"], |(draft, _)| draft))?;
    let mut audit = Audit::default();
    let valid = audit.visit(schema.0, &req["value"], true)?;
    let mut report = json!({"valid":valid,"count":audit.count,"truncated":audit.count>LIMIT,"issues":audit.issues});
    if let Some((draft, count)) = inferred {
        report["inferred_schema"] = draft;
        report["example_count"] = json!(count);
    }
    Ok(report)
}
