use super::{FieldSource, SizeLimit, field_document, json_kind, validate_pointer};
use crate::{store::Observation, tool_outcome::ToolOutcome};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use serde_json::Value;
use std::collections::HashMap;
use std::fmt::{self, Write};

pub(crate) const COMPARISON_ROWS: usize = 4;
const PREVIEW_BYTES: usize = 128;

#[derive(Serialize)]
pub(crate) struct Comparison<'a> {
    pub(crate) before: Endpoint<'a>,
    pub(crate) after: Endpoint<'a>,
    source: FieldSource,
    pointer: &'a str,
    #[serde(skip_serializing_if = "Option::is_none")]
    key: Option<&'a str>,
    offset: usize,
    pub(crate) next_offset: Option<usize>,
    pub(crate) equal: bool,
    changes: Vec<Change>,
}

#[derive(Serialize)]
pub(crate) struct Endpoint<'a> {
    reference: &'a str,
    tool: &'a str,
    namespace: Option<&'a str>,
    status: &'static str,
    found: bool,
}

#[derive(Serialize)]
struct Change {
    #[serde(skip_serializing_if = "Option::is_none")]
    row: Option<Row>,
    pointer: String,
    kind: &'static str,
    before: Option<Preview>,
    after: Option<Preview>,
    #[serde(skip_serializing_if = "Option::is_none")]
    integer_delta: Option<String>,
}

#[derive(Serialize)]
struct Row {
    key: Value,
    before_index: Option<usize>,
    after_index: Option<usize>,
}

#[derive(Serialize)]
struct Preview {
    #[serde(rename = "type")]
    kind: &'static str,
    #[serde(skip_serializing_if = "Option::is_none")]
    value: Option<Value>,
}

impl Preview {
    fn new(value: &Value) -> Self {
        Self {
            kind: json_kind(value),
            value: serde_json::to_writer(SizeLimit(PREVIEW_BYTES), value)
                .is_ok()
                .then(|| value.clone()),
        }
    }

    fn write(&self, out: &mut impl Write) -> fmt::Result {
        match &self.value {
            Some(value) => write!(out, "{value}"),
            None => write!(out, "<{} …>", self.kind),
        }
    }
}

impl Comparison<'_> {
    pub(crate) fn both_missing(&self) -> bool {
        !self.before.found && !self.after.found
    }

    pub(crate) fn write_text(&self, out: &mut impl Write) -> fmt::Result {
        for change in &self.changes {
            if let Some(row) = &change.row {
                let index = |n: Option<usize>| n.map_or_else(|| "—".into(), |i| i.to_string());
                writeln!(
                    out,
                    "鍵 {} [{} → {}]",
                    row.key,
                    index(row.before_index),
                    index(row.after_index)
                )?;
            }
            if change.pointer.is_empty() {
                writeln!(out, "@ $")?;
            } else {
                let pointer = serde_json::to_string(&change.pointer).map_err(|_| fmt::Error)?;
                writeln!(out, "@ {pointer}")?;
            }
            if let Some(before) = &change.before {
                write!(out, "  - ")?;
                before.write(out)?;
                writeln!(out)?;
            }
            if let Some(after) = &change.after {
                write!(out, "  + ")?;
                after.write(out)?;
                if let Some(delta) = &change.integer_delta {
                    write!(out, "  Δ {delta}")?;
                }
                writeln!(out)?;
            }
        }
        Ok(())
    }
}

struct Scanner {
    offset: usize,
    seen: usize,
    changes: Vec<Change>,
}

fn append_segment(path: &mut String, key: &str) {
    path.push('/');
    for ch in key.chars() {
        match ch {
            '~' => path.push_str("~0"),
            '/' => path.push_str("~1"),
            _ => path.push(ch),
        }
    }
}

fn segment_bytes(key: &str) -> usize {
    1 + key.len() + key.bytes().filter(|ch| matches!(ch, b'~' | b'/')).count()
}

impl Scanner {
    fn complete(&self) -> bool {
        self.seen.saturating_sub(self.offset) > COMPARISON_ROWS
    }

    fn visit(&mut self, before: Option<&Value>, after: Option<&Value>, path: &mut String) {
        if self.complete() {
            return;
        }
        let parent = path.len();
        match (before, after) {
            (Some(Value::Object(left)), Some(Value::Object(right)))
                if !left
                    .keys()
                    .chain(right.keys())
                    .any(|key| parent + segment_bytes(key) > super::FIELD_POINTER_BYTES) =>
            {
                for (key, value) in left {
                    append_segment(path, key);
                    self.visit(Some(value), right.get(key), path);
                    path.truncate(parent);
                    if self.complete() {
                        return;
                    }
                }
                for (key, value) in right.iter().filter(|(key, _)| !left.contains_key(*key)) {
                    append_segment(path, key);
                    self.visit(None, Some(value), path);
                    path.truncate(parent);
                    if self.complete() {
                        return;
                    }
                }
            }
            (Some(Value::Array(left)), Some(Value::Array(right))) => {
                let count = left.len().max(right.len());
                if parent + count.to_string().len() + 1 > super::FIELD_POINTER_BYTES {
                    self.record(before, after, path);
                    return;
                }
                for i in 0..count {
                    write!(path, "/{i}").expect("String 寫入不會失敗");
                    self.visit(left.get(i), right.get(i), path);
                    path.truncate(parent);
                    if self.complete() {
                        return;
                    }
                }
            }
            _ => self.record(before, after, path),
        }
    }

    fn record(&mut self, before: Option<&Value>, after: Option<&Value>, path: &str) {
        if before == after {
            return;
        }
        let position = self.seen;
        self.seen += 1;
        if position < self.offset || self.changes.len() == COMPARISON_ROWS {
            return;
        }
        let kind = match (before, after) {
            (None, _) => "added",
            (_, None) => "removed",
            _ => "changed",
        };
        // 以 i128 容納 u64 與 i64 兩端的差，十進位字串避免 JS 遺失低位。
        let integer = |v: &Value| {
            v.as_u64()
                .map(i128::from)
                .or_else(|| v.as_i64().map(i128::from))
        };
        let integer_delta = before
            .and_then(integer)
            .zip(after.and_then(integer))
            .map(|(a, b)| (b - a).to_string());
        self.changes.push(Change {
            integer_delta,
            row: None,
            pointer: path.to_owned(),
            kind,
            before: before.map(Preview::new),
            after: after.map(Preview::new),
        });
    }
}

const KEY_PARTS: usize = 4;

pub(crate) fn record_keys(key: &str) -> Result<Vec<String>> {
    if !key.starts_with('[') {
        validate_pointer(key)?;
        return Ok(vec![key.to_owned()]);
    }
    ensure!(key.len() <= super::FIELD_POINTER_BYTES, "複合鍵過長");
    let keys: Vec<String> = serde_json::from_str(key).context("複合鍵須為 JSON 路徑陣列")?;
    ensure!(
        (2..=KEY_PARTS).contains(&keys.len()),
        "複合鍵須有 2 至 {KEY_PARTS} 個欄位"
    );
    for (i, path) in keys.iter().enumerate() {
        validate_pointer(path)?;
        ensure!(
            !path.is_empty() && !keys[..i].contains(path),
            "複合鍵欄位不可為空或重複"
        );
    }
    Ok(keys)
}

// 以借用的值組成識別鍵，保留型別和欄位邊界，避免字串串接造成碰撞。
#[derive(Hash, PartialEq, Eq)]
struct RowKey<'a> {
    parts: [&'a Value; KEY_PARTS],
    len: usize,
}

impl<'a> RowKey<'a> {
    fn read(row: &'a Value, keys: &[String]) -> Option<Self> {
        let mut parts = [&Value::Null; KEY_PARTS];
        for (i, key) in keys.iter().enumerate() {
            parts[i] = row.pointer(key)?;
        }
        Some(Self {
            parts,
            len: keys.len(),
        })
    }

    fn values(&self) -> &[&Value] {
        &self.parts[..self.len]
    }

    fn output(&self) -> Value {
        if self.len == 1 {
            self.parts[0].clone()
        } else {
            Value::Array(self.values().iter().map(|v| (*v).clone()).collect())
        }
    }
}

fn index_rows<'a>(
    rows: &'a [Value],
    keys: &[String],
    side: &str,
) -> Result<HashMap<RowKey<'a>, usize>> {
    let mut index = HashMap::with_capacity(rows.len());
    for (i, row) in rows.iter().enumerate() {
        let id = RowKey::read(row, keys)
            .with_context(|| format!("{side}第 {} 筆缺少識別欄位", i + 1))?;
        ensure!(
            id.values()
                .iter()
                .all(|v| v.is_string() || v.is_u64() || v.is_i64()),
            "{side}第 {} 筆識別值須為字串或整數",
            i + 1
        );
        let limit = SizeLimit(PREVIEW_BYTES);
        let fits = if id.len == 1 {
            serde_json::to_writer(limit, id.parts[0])
        } else {
            serde_json::to_writer(limit, id.values())
        };
        ensure!(
            fits.is_ok(),
            "{side}第 {} 筆識別值超過 {PREVIEW_BYTES} 位元組",
            i + 1
        );
        ensure!(
            index.insert(id, i).is_none(),
            "{side}第 {} 筆識別值重複",
            i + 1
        );
    }
    Ok(index)
}

impl Scanner {
    fn keyed(&mut self, left: Option<&Value>, right: Option<&Value>, key: &str) -> Result<()> {
        let keys = record_keys(key)?;
        let a = left
            .and_then(Value::as_array)
            .context("基準資料的指定路徑須為陣列")?;
        let b = right
            .and_then(Value::as_array)
            .context("目前資料的指定路徑須為陣列")?;
        // 先驗證整批，不能在第一頁交付之後才發現有重複鍵。
        let old = index_rows(a, &keys, "基準資料")?;
        let new = index_rows(b, &keys, "目前資料")?;
        let mut path = String::new();
        for (i, record) in a.iter().enumerate() {
            let id = RowKey::read(record, &keys).unwrap();
            let j = new.get(&id).copied();
            let start = self.changes.len();
            self.visit(Some(record), j.map(|n| &b[n]), &mut path);
            for change in &mut self.changes[start..] {
                change.row = Some(Row {
                    key: id.output(),
                    before_index: Some(i),
                    after_index: j,
                });
            }
            if self.complete() {
                return Ok(());
            }
        }
        for (j, record) in b.iter().enumerate() {
            let id = RowKey::read(record, &keys).unwrap();
            if old.contains_key(&id) {
                continue;
            }
            let start = self.changes.len();
            self.record(None, Some(record), "");
            if let Some(change) = self.changes.get_mut(start) {
                change.row = Some(Row {
                    key: id.output(),
                    before_index: None,
                    after_index: Some(j),
                });
            }
            if self.complete() {
                break;
            }
        }
        Ok(())
    }
}

// 從候選欄位最少的紀錄開始，避免第一筆很寬時為其他稀疏紀錄反覆建立索引。
pub(crate) fn suggest_record_keys(groups: &[Vec<Value>], prefix: &str) -> Vec<String> {
    fn visit(value: &Value, path: &mut String, groups: &[Vec<Value>], prefix: &str, out: &mut Vec<String>) {
        let Some(fields) = value.as_object() else { return };
        for (key, child) in fields {
            let start = path.len();
            if start + segment_bytes(key) > super::FIELD_POINTER_BYTES || key.chars().any(char::is_control) {
                continue;
            }
            append_segment(path, key);
            if child.is_object() {
                if path.starts_with(prefix) || prefix.starts_with(path.as_str()) {
                    visit(child, path, groups, prefix, out);
                }
            } else if path.starts_with(prefix) && (child.is_string() || child.is_i64() || child.is_u64())
                && groups.iter().all(|rows| index_rows(rows, std::slice::from_ref(path), "").is_ok())
            {
                out.push(path.clone());
            }
            path.truncate(start);
        }
    }
    let mut out = Vec::new();
    fn candidates(value: &Value) -> usize {
        match value {
            Value::Object(fields) => fields.values().map(candidates).sum(),
            _ => usize::from(value.is_string() || value.is_i64() || value.is_u64()),
        }
    }
    if let Some(first) = groups.iter().flatten().min_by_key(|row| candidates(row)) {
        visit(first, &mut String::new(), groups, prefix, &mut out);
    }
    out
}

pub(crate) fn compare_records(
    before: &str,
    after: &str,
    pointer: &str,
    key: &str,
    offset: usize,
) -> Result<Value> {
    validate_pointer(pointer)?;
    let a = field_document(before, FieldSource::Result)?;
    let b = field_document(after, FieldSource::Result)?;
    let mut scanner = Scanner {
        offset,
        seen: 0,
        changes: Vec::with_capacity(COMPARISON_ROWS),
    };
    scanner.keyed(a.pointer(pointer), b.pointer(pointer), key)?;
    ensure!(offset == 0 || offset < scanner.seen, "比對頁面超出範圍");
    Ok(
        serde_json::json!({"pointer":pointer,"key":key,"offset":offset,"equal":scanner.seen==0,
        "next_offset":scanner.complete().then(||offset+COMPARISON_ROWS),"changes":scanner.changes}),
    )
}

pub(crate) fn compare<'a>(
    before: (&'a str, &'a Observation),
    after: (&'a str, &'a Observation),
    source: FieldSource,
    pointer: &'a str,
    offset: usize,
    key: Option<&'a str>,
) -> Result<Comparison<'a>> {
    ensure!(
        before.1.thread == after.1.thread,
        "請選擇同一個對話的工具結果"
    );
    ensure!(
        !before.1.result_is_private() && !after.1.result_is_private(),
        "憑證金庫紀錄只顯示工具狀態與耗時"
    );
    validate_pointer(pointer)?;
    let left = field_document(&before.1.result, source)?;
    let right = field_document(&after.1.result, source)?;
    let left = left.pointer(pointer);
    let right = right.pointer(pointer);
    let mut scanner = Scanner {
        offset,
        seen: 0,
        changes: Vec::with_capacity(COMPARISON_ROWS),
    };
    if let Some(key) = key {
        scanner.keyed(left, right, key)?;
    } else {
        scanner.visit(left, right, &mut pointer.to_owned());
    }
    ensure!(offset == 0 || offset < scanner.seen, "比對頁面超出範圍");
    let endpoint = |(reference, record): (&'a str, &'a Observation), found| Endpoint {
        reference,
        tool: &record.name,
        namespace: record.namespace(),
        status: ToolOutcome::of(record).status(),
        found,
    };
    Ok(Comparison {
        before: endpoint(before, left.is_some()),
        after: endpoint(after, right.is_some()),
        source,
        pointer,
        key,
        offset,
        next_offset: scanner
            .complete()
            .then_some(offset.saturating_add(COMPARISON_ROWS)),
        equal: scanner.seen == 0,
        changes: scanner.changes,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn keyed_changes_match_types_and_page_after_reordering() -> Result<()> {
        let before = json!([{"id":"1","a/b~":null},{"id":1,"n":2},{"id":"gone"}]);
        let after = json!([{"id":1,"n":2},{"id":"1","a/b~":true,"b":3,"c":4,"d":5},{"id":"new"}]);
        let check = |n| compare_records(&before.to_string(), &after.to_string(), "", "/id", n);
        let first = check(0)?;
        assert_eq!(first["next_offset"], 4);
        let change = &first["changes"][0];
        assert_eq!(
            change["row"],
            json!({"key":"1","before_index":0,"after_index":1})
        );
        assert_eq!(change["pointer"], "/a~1b~0");
        assert_eq!(change["before"]["type"], "null");
        let second = check(4)?;
        assert!(second["next_offset"].is_null());
        assert_eq!(second["changes"][0]["kind"], "removed");
        assert_eq!(second["changes"][0]["row"]["key"], "gone");
        assert_eq!(second["changes"][1]["kind"], "added");
        assert_eq!(second["changes"][1]["row"]["key"], "new");
        assert!(check(6).is_err());
        assert_eq!(compare_records("[1,2]", "[2,1]", "", "", 0)?["equal"], true);
        Ok(())
    }

    #[test]
    fn keyed_checks_both_sides_before_returning_first_page() {
        for bad in [
            json!([{}]),
            json!([{"id":false}]),
            json!([{"id":null}]),
            json!([{"id":1.5}]),
            json!([{"id":"a".repeat(129)}]),
            json!([{"id":0},{"id":1},{"id":2},{"id":3},{"id":4},{"id":5},{"id":0}]),
        ] {
            let raw = bad.to_string();
            assert!(compare_records(&raw, "[]", "", "/id", 0).is_err());
            assert!(compare_records("[]", &raw, "", "/id", 0).is_err());
        }
        assert!(compare_records("[]", "[]", "", "/~2", 0).is_err());
        assert!(compare_records("{}", "{}", "/missing", "/id", 0).is_err());
    }

    #[test]
    fn composite_keys_validate_all_rows_and_exact_integer_differences() -> Result<()> {
        let keys = r#"["/id","/a~1b"]"#;
        let before = json!([{"id":"1","a/b":3,"v":u64::MAX},{"id":1,"a/b":3,"v":1.5}]);
        let after = json!([{"id":1,"a/b":3,"v":2.5},{"id":"1","a/b":3,"v":i64::MIN}]);
        let diff = compare_records(&before.to_string(), &after.to_string(), "", keys, 0)?;
        assert_eq!(diff["changes"][0]["integer_delta"], "-27670116110564327423");
        assert_eq!(diff["changes"][0]["row"]["after_index"], 1);
        assert!(diff["changes"][1].get("integer_delta").is_none());
        for key in [
            r#"[]"#,
            r#"["/a"]"#,
            r#"["/a","/a"]"#,
            r#"["/a","/b","/c","/d","/e"]"#,
            r#"["/a","/~3"]"#,
            r#"["/a",1]"#,
        ] {
            assert!(compare_records("[]", "[]", "", key, 0).is_err());
        }
        for bad in [
            json!([{"id":1}]),
            json!([{"id":1,"a/b":null}]),
            json!([{"id":1,"a/b":"x".repeat(125)}]),
            json!([before[0], before[0]]),
        ] {
            assert!(compare_records("[]", &bad.to_string(), "", keys, 0).is_err());
        }
        Ok(())
    }
}
