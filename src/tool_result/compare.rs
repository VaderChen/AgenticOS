use super::{FieldSource, SizeLimit, field_document, json_kind, validate_pointer};
use crate::{store::Observation, tool_outcome::ToolOutcome};
use anyhow::{Result, ensure};
use serde::Serialize;
use serde_json::Value;
use std::fmt::{self, Write};

pub(crate) const COMPARISON_ROWS: usize = 4;
const PREVIEW_BYTES: usize = 128;

#[derive(Serialize)]
pub(crate) struct Comparison<'a> {
    pub(crate) before: Endpoint<'a>,
    pub(crate) after: Endpoint<'a>,
    source: FieldSource,
    pointer: &'a str,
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
    pointer: String,
    kind: &'static str,
    before: Option<Preview>,
    after: Option<Preview>,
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
        self.changes.push(Change {
            pointer: path.to_owned(),
            kind,
            before: before.map(Preview::new),
            after: after.map(Preview::new),
        });
    }
}

pub(crate) fn compare<'a>(
    before: (&'a str, &'a Observation),
    after: (&'a str, &'a Observation),
    source: FieldSource,
    pointer: &'a str,
    offset: usize,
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
    scanner.visit(left, right, &mut pointer.to_owned());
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
        offset,
        next_offset: scanner
            .complete()
            .then_some(offset.saturating_add(COMPARISON_ROWS)),
        equal: scanner.seen == 0,
        changes: scanner.changes,
    })
}
