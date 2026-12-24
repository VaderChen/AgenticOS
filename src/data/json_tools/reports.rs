//! 依來源順序掃描已驗證的文件，產生重複鍵座標或完整的路徑和值清單。
use super::{OUTPUT_LIMIT, sort::token};
use anyhow::{Result, ensure};
use std::collections::HashMap;

#[derive(Clone, Copy, PartialEq)]
enum Report<'a> {
    Duplicates,
    Flatten,
    Find(&'a str),
}

struct Scanner<'a, 'out> {
    rest: &'a str,
    report: Report<'a>,
    line: usize,
    column: usize,
    path: String,
    out: &'out mut String,
    jsonl: bool,
}

impl Scanner<'_, '_> {
    fn advance(&mut self, n: usize) {
        if self.report != Report::Duplicates {
            self.rest = &self.rest[n..];
            return;
        }
        for c in self.rest[..n].chars() {
            if c == '\n' {
                self.line += 1;
                self.column = 1;
            } else {
                self.column += 1;
            }
        }
        self.rest = &self.rest[n..];
    }

    fn skip(&mut self) {
        self.advance(self.rest.len() - self.rest.trim_start_matches([' ', '\t', '\r', '\n']).len());
    }

    fn row(&mut self, fields: &str) -> Result<()> {
        if self.out.len() > 1 {
            self.out.push(',');
        }
        self.out.push_str("\n{");
        if self.jsonl && self.report == Report::Flatten {
            self.out.push_str(&format!(r#""line":{},"#, self.line));
        }
        self.out.push_str("\"pointer\":");
        self.out.push_str(&serde_json::to_string(&self.path)?);
        self.out.push(',');
        self.out.push_str(fields);
        self.out.push('}');
        ensure!(self.out.len() + 2 <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        Ok(())
    }

    fn value(&mut self) -> Result<()> {
        self.skip();
        let end = match self.rest.as_bytes().first() {
            Some(b'{') => '}',
            Some(b'[') => ']',
            _ => {
                let raw = token(&mut &*self.rest)?;
                if self.report == Report::Flatten {
                    self.row(&format!(r#""value":{raw}"#))?;
                }
                self.advance(raw.len());
                return Ok(());
            }
        };
        self.advance(1);
        self.skip();
        if self.report == Report::Flatten && self.rest.starts_with(end) {
            self.row(if end == '}' {
                r#""value":{}"#
            } else {
                r#""value":[]"#
            })?;
        }
        let mut seen = HashMap::new();
        let mut index = 0usize;
        let base = self.path.len();
        while !self.rest.starts_with(end) {
            self.path.push('/');
            if end == '}' {
                let key = token(&mut &*self.rest)?;
                let name = serde_json::from_str::<String>(key)?;
                self.path
                    .push_str(&name.replace('~', "~0").replace('/', "~1"));
                let matched = self.report == Report::Find(&name);
                if self.report == Report::Duplicates {
                    let here = (self.line, self.column);
                    let first = *seen.entry(name).or_insert(here);
                    if first != here {
                        self.row(&format!(
                            r#""first_line":{},"first_column":{},"line":{},"column":{}"#,
                            first.0, first.1, here.0, here.1
                        ))?;
                    }
                }
                self.advance(key.len());
                self.skip();
                self.advance(1); // 冒號
                if matched {
                    self.skip();
                    // 只在命中時讀取整個值，先列父節點，再繼續搜尋子節點。
                    let raw = token(&mut &*self.rest)?;
                    self.row(&format!(r#""value":{raw}"#))?;
                }
            } else {
                self.path.push_str(&index.to_string());
                index += 1;
            }
            self.value()?;
            self.path.truncate(base);
            self.skip();
            if self.rest.starts_with(',') {
                self.advance(1);
                self.skip();
            }
        }
        self.advance(1);
        Ok(())
    }
}

// JSONL 每筆重建鍵名與路徑，只共用輸出緩衝區和整份報告的上限。
pub(super) fn append(
    text: &str,
    flatten: bool,
    line: Option<usize>,
    out: &mut String,
) -> Result<()> {
    let report = if flatten { Report::Flatten } else { Report::Duplicates };
    scan(text, report, line, out)
}

pub(super) fn find(text: &str, key: &str) -> Result<String> {
    let mut out = String::from("[");
    scan(text, Report::Find(key), None, &mut out)?;
    Ok(finish(out))
}

fn scan(text: &str, report: Report<'_>, line: Option<usize>, out: &mut String) -> Result<()> {
    Scanner {
        rest: text,
        report,
        line: line.unwrap_or(1),
        column: 1,
        path: String::new(),
        out,
        jsonl: line.is_some(),
    }
    .value()
}

pub(super) fn finish(mut out: String) -> String {
    if out.len() > 1 {
        out.push('\n');
    }
    out.push(']');
    out
}
