//! 僅允許無副作用的資料轉換。每一步只接收前一步的資料，不解譯為命令。
use crate::{store::Observation, tool_outcome::ToolOutcome, tool_result::validate_pointer};
use anyhow::{Context, Result, bail, ensure};
use serde::{
    Deserialize, Deserializer,
    de::{MapAccess, SeqAccess, Visitor},
};
use serde_json::{Value, json, value::RawValue};
use sha2::{Digest, Sha256};
use std::{
    borrow::Cow,
    fmt,
    io::{Read, Write},
};

const LIMIT: usize = 256 * 1024;
const HELP: &str = r#"agenticos --transform '步驟 JSON 陣列' [檔案|-]
依序執行 1 到 8 步本機文字轉換。預設讀取標準輸入，輸入和各步結果最多 256 KiB。
project 從 JSON 陣列逐筆取欄，輸出物件陣列。from 可選 array（預設）或 jsonl，fields 指定 1 到 16 個不重名的欄位，各含 name 和相對每筆的 JSON Pointer。
rows_pointer 可指定陣列的 JSON Pointer，例如 /data/items。JSONL 逐行展開陣列並依序合併。
例  agenticos --transform '[{"op":"project","fields":[{"name":"名稱","pointer":"/user/name"}]}]' rows.json
lines 以 start、end 指定含首尾的行號（從 1 開始），contains 搜尋單行字面文字，before、after 各最多 100 行，ignore_case 忽略大小寫，numbered 加上行號。
table_query 以 from、to 與 query 物件查詢，詳見 --table --help。
table 以 from 和 to 指定 csv、tsv、json、records（JSON 物件陣列），action 可用 convert、transpose、unique。
支援 select（pointer）、codec（from、to）、json（mode 為 compact、pretty、sort、validate、validate-jsonl、from-jsonl、to-jsonl）、sha256。
例  agenticos --transform '[{"op":"select","pointer":"/stdout"},{"op":"sha256"}]' result.json"#;

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Step {
    Select {
        pointer: String,
    },
    Lines(Lines),
    Project {
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        fields: Vec<Field>,
    },
    TableQuery {
        from: String,
        to: String,
        query: crate::table_tools::Query,
    },
    Table {
        from: String,
        to: String,
        action: String,
    },
    Codec {
        from: String,
        to: String,
    },
    Json {
        mode: String,
    },
    Sha256 {},
}

#[derive(Deserialize, Default)]
#[serde(default, deny_unknown_fields)]
struct Lines {
    start: Option<usize>,
    end: Option<usize>,
    contains: Option<String>,
    ignore_case: bool,
    before: usize,
    after: usize,
    numbered: bool,
}

impl Lines {
    fn extract(&self, input: &str) -> Result<String> {
        use std::collections::VecDeque;
        use std::fmt::Write as _;

        let start = self.start.unwrap_or(1);
        let end = self.end.unwrap_or(usize::MAX);
        ensure!(
            start > 0 && end >= start,
            "行號從 1 開始，結束行不可早於起始行"
        );
        ensure!(
            self.before <= 100 && self.after <= 100,
            "前後文各最多 100 行"
        );
        let needle = match &self.contains {
            Some(value) => {
                ensure!(
                    !value.is_empty() && !value.contains(['\r', '\n']),
                    "請提供非空的單行搜尋文字"
                );
                Some(if self.ignore_case {
                    value.to_lowercase()
                } else {
                    value.clone()
                })
            }
            None => {
                ensure!(
                    !self.ignore_case && self.before == 0 && self.after == 0,
                    "大小寫與前後文選項需要 contains"
                );
                None
            }
        };

        let mut output = String::new();
        let mut emit = |number: usize, line: &str| -> Result<()> {
            if self.numbered {
                write!(output, "{number}\t")?;
            }
            ensure!(output.len() + line.len() <= LIMIT, "行擷取結果超過 256 KiB");
            output.push_str(line);
            Ok(())
        };
        // 只緩存尚未輸出的前文，連續命中時不會重複輸出同一行。
        let mut pending = VecDeque::with_capacity(self.before);
        let mut through = 0;
        for (index, line) in input
            .split_inclusive('\n')
            .take(end)
            .enumerate()
            .skip(start - 1)
        {
            let number = index + 1;
            let matched = match &needle {
                None => true,
                Some(value) if self.ignore_case => line.to_lowercase().contains(value),
                Some(value) => line.contains(value),
            };
            if matched {
                for (n, text) in pending.drain(..) {
                    emit(n, text)?;
                }
                through = number + self.after;
            }
            if number <= through {
                emit(number, line)?;
            } else if self.before > 0 {
                if pending.len() == self.before {
                    pending.pop_front();
                }
                pending.push_back((number, line));
            }
        }
        Ok(output)
    }
}

// 只保留命中的原始 JSON 片段，避免重排物件、合併重複鍵或改變大數值。
struct Lookup<'a>(&'a str);
impl<'de> Visitor<'de> for Lookup<'_> {
    type Value = &'de RawValue;
    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str("JSON 物件或陣列")
    }
    fn visit_map<M: MapAccess<'de>>(self, mut map: M) -> Result<Self::Value, M::Error> {
        use serde::de::Error;
        let mut found = None;
        while let Some(key) = map.next_key::<String>()? {
            let value = map.next_value::<&RawValue>()?;
            if key == self.0 && found.replace(value).is_some() {
                return Err(M::Error::custom("指定的 JSON 欄位重複，無法唯一判定"));
            }
        }
        found.ok_or_else(|| M::Error::custom("找不到指定的 JSON 欄位"))
    }
    fn visit_seq<S: SeqAccess<'de>>(self, mut seq: S) -> Result<Self::Value, S::Error> {
        use serde::de::Error;
        let index = self
            .0
            .parse::<usize>()
            .ok()
            .filter(|i| i.to_string() == self.0)
            .ok_or_else(|| S::Error::custom("陣列索引必須是從 0 開始的十進位整數"))?;
        let mut found = None;
        let mut pos = 0;
        while let Some(value) = seq.next_element::<&RawValue>()? {
            if pos == index {
                found = Some(value)
            }
            pos += 1;
        }
        found.ok_or_else(|| S::Error::custom("陣列索引超出範圍"))
    }
}
pub(crate) fn select_raw<'a>(input: &'a str, pointer: &str) -> Result<&'a str> {
    let path = pointer_path(pointer)?;
    lookup(serde_json::from_str(input)?, &path)
}

fn pointer_path(pointer: &str) -> Result<Vec<String>> {
    validate_pointer(pointer)?;
    ensure!(pointer.matches('/').count() <= 32, "JSON 路徑最多 32 層");
    Ok(pointer
        .split('/')
        .skip(1)
        .map(|token| token.replace("~1", "/").replace("~0", "~"))
        .collect())
}

fn lookup<'a>(row: &'a RawValue, path: &[String]) -> Result<&'a str> {
    let mut current = row.get();
    for key in path {
        ensure!(current.starts_with(['{', '[']), "JSON 路徑經過非容器值");
        current = serde_json::Deserializer::from_str(current)
            .deserialize_any(Lookup(key))?
            .get();
    }
    Ok(current)
}

#[derive(Deserialize, Default)]
#[serde(rename_all = "lowercase")]
enum RowSource {
    #[default]
    Array,
    Jsonl,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Field {
    name: String,
    pointer: String,
}

// 欄名只編碼一次，逐筆借用原文，避免展開整份結果或改寫數字。
struct Projection {
    fields: Vec<(String, Vec<String>)>,
    out: String,
}

impl Projection {
    fn append(&mut self, row: &RawValue, index: usize) -> Result<()> {
        if self.out.len() > 1 {
            self.out.push(',');
        }
        self.out.push('{');
        for (i, (name, path)) in self.fields.iter().enumerate() {
            let value = lookup(row, path)
                .map_err(|e| anyhow::anyhow!("第 {index} 列第 {} 欄，{e}", i + 1))?;
            ensure!(
                self.out.len() + name.len() + value.len() + 3 + usize::from(i > 0) <= LIMIT,
                "擷取結果超過 256 KiB"
            );
            if i > 0 {
                self.out.push(',');
            }
            self.out.push_str(name);
            self.out.push(':');
            self.out.push_str(value);
        }
        self.out.push('}');
        Ok(())
    }

    fn append_array(&mut self, array: &str) -> Result<()> {
        let mut decoder = serde_json::Deserializer::from_str(array);
        decoder.deserialize_seq(self)?;
        decoder.end()?;
        Ok(())
    }

    fn project(input: &str, from: RowSource, rows_pointer: &str, fields: Vec<Field>) -> Result<String> {
        let path = pointer_path(rows_pointer)?;
        ensure!((1..=16).contains(&fields.len()), "請指定 1 到 16 個欄位");
        let mut plan = Self {
            fields: Vec::new(),
            out: String::from("["),
        };
        for field in fields {
            ensure!(!field.name.trim().is_empty(), "輸出欄名不可空白");
            let name = serde_json::to_string(&field.name)?;
            ensure!(
                !plan.fields.iter().any(|(key, _)| *key == name),
                "輸出欄名不可重複"
            );
            plan.fields.push((name, pointer_path(&field.pointer)?));
        }
        match from {
            RowSource::Array => {
                let array = if path.is_empty() {
                    input
                } else {
                    lookup(serde_json::from_str(input)?, &path)?
                };
                plan.append_array(array)?;
            }
            RowSource::Jsonl => {
                for (i, line) in input.lines().enumerate() {
                    if line.trim_matches([' ', '\t', '\r']).is_empty() {
                        continue;
                    }
                    let row = serde_json::from_str(line)
                        .map_err(|_| anyhow::anyhow!("第 {} 列 JSON 格式錯誤", i + 1))?;
                    if path.is_empty() {
                        plan.append(row, i + 1)?;
                    } else {
                        lookup(row, &path)
                            .and_then(|array| plan.append_array(array))
                            .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
                    }
                }
            }
        }
        plan.out.push(']');
        Ok(plan.out)
    }
}

impl<'de> Visitor<'de> for &mut Projection {
    type Value = ();
    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str("JSON 陣列")
    }
    fn visit_seq<S: SeqAccess<'de>>(self, mut seq: S) -> Result<(), S::Error> {
        let mut n = 0;
        while let Some(row) = seq.next_element::<&RawValue>()? {
            n += 1;
            self.append(row, n).map_err(serde::de::Error::custom)?;
        }
        Ok(())
    }
}

fn select(input: &str, pointer: &str) -> Result<String> {
    let current = select_raw(input, pointer)?;
    if current.starts_with('"') {
        Ok(serde_json::from_str(current)?)
    } else {
        Ok(current.to_owned())
    }
}
fn run(input: &str, steps: &str) -> Result<String> {
    ensure!(input.len() <= LIMIT, "輸入超過 256 KiB");
    ensure!(steps.len() <= 4096, "步驟說明超過 4096 位元組");
    let steps: Vec<Step> = serde_json::from_str(steps).context("步驟須為 JSON 陣列")?;
    ensure!((1..=8).contains(&steps.len()), "請提供 1 到 8 個轉換步驟");
    let mut text = Cow::Borrowed(input);
    for (index, step) in steps.into_iter().enumerate() {
        let result = match step {
            Step::Select { pointer } => select(&text, &pointer),
            Step::Project { from, rows_pointer, fields } => {
                Projection::project(&text, from, &rows_pointer, fields)
            }
            Step::Lines(options) => options.extract(&text),
            Step::TableQuery { from, to, query } => {
                crate::table_tools::query(&text, &from, &to, &query).map(|out| out.text)
            }
            Step::Table { from, to, action } => {
                crate::table_tools::convert(&text, &from, &to, &action).map(|out| out.text)
            }
            Step::Codec { from, to } => crate::codec::text(&text, &from, &to),
            Step::Json { mode } => crate::json_tools::transform(&text, &mode).map(|out| {
                if crate::json_tools::validation(&mode) {
                    "true".to_owned()
                } else {
                    out
                }
            }),
            Step::Sha256 {} => Ok(format!("{:x}", Sha256::digest(text.as_bytes()))),
        }
        .map_err(|e| anyhow::anyhow!("第 {} 步失敗，{e}", index + 1))?;
        ensure!(result.len() <= LIMIT, "第 {} 步輸出超過 256 KiB", index + 1);
        text = Cow::Owned(result);
    }
    Ok(text.into_owned())
}
pub(crate) fn observation(record: &Observation, reference: &str, steps: &str) -> Result<Value> {
    ensure!(!record.result_is_private(), "無法轉換憑證金庫紀錄");
    ensure!(
        matches!(
            ToolOutcome::of(record),
            ToolOutcome::Returned | ToolOutcome::Verified
        ),
        "只能轉換已成功回傳的工具結果"
    );
    let output = run(&record.result, steps)?;
    Ok(json!({"result_ref":reference,"bytes":output.len(),"text":output}))
}
pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[flag] if flag=="--help" || flag=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    let [steps, tail @ ..] = args else {
        bail!("{HELP}")
    };
    ensure!(tail.len() <= 1, "{HELP}");
    let reader: Box<dyn Read> = match tail.first().map(String::as_str) {
        None | Some("-") => Box::new(std::io::stdin().lock()),
        Some(path) => Box::new(std::fs::File::open(path)?),
    };
    let mut input = String::new();
    reader.take(LIMIT as u64 + 1).read_to_string(&mut input)?;
    std::io::stdout()
        .lock()
        .write_all(run(&input, steps)?.as_bytes())?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn codec_form_and_json_string_pipeline() -> Result<()> {
        let steps = r#"[{"op":"codec","from":"form","to":"json-string"},{"op":"codec","from":"json-string","to":"url"}]"#;
        assert_eq!(run("a+b%2B%0A", steps)?, "a%20b%2B%0A");
        Ok(())
    }

    #[test]
    fn transform_lines_bounds_context_and_raw_endings() -> Result<()> {
        let text = "第一行\r\n前文\nERR 甲\r\nerr 乙\n\n最後";
        let wrapped = json!({"stdout":text}).to_string();
        let steps = r#"[{"op":"select","pointer":"/stdout"},{"op":"lines","contains":"err","ignore_case":true,"before":1,"after":1,"numbered":true}]"#;
        assert_eq!(
            run(&wrapped, steps)?,
            "2\t前文\n3\tERR 甲\r\n4\terr 乙\n5\t\n"
        );
        assert_eq!(
            run(
                text,
                r#"[{"op":"lines","start":3,"end":4,"contains":"ERR","before":9,"after":9}]"#
            )?,
            "ERR 甲\r\nerr 乙\n"
        );
        assert_eq!(run(text, r#"[{"op":"lines","start":6}]"#)?, "最後");
        assert_eq!(run(text, r#"[{"op":"lines","start":7}]"#)?, "");
        assert_eq!(run(text, r#"[{"op":"lines","contains":".*"}]"#)?, "");
        assert_eq!(
            run("甲\n\n", r#"[{"op":"lines","numbered":true}]"#)?,
            "1\t甲\n2\t\n"
        );
        assert_eq!(
            run(
                "CAFÉ\nx\ny\ncafé",
                r#"[{"op":"lines","contains":"café","ignore_case":true,"numbered":true}]"#
            )?,
            "1\tCAFÉ\n4\tcafé"
        );
        assert_eq!(run("", r#"[{"op":"lines","numbered":true}]"#)?, "");
        Ok(())
    }

    #[test]
    fn transform_lines_reject_invalid_options_and_expansion() {
        for invalid in [
            json!({"start":0}),
            json!({"end":0}),
            json!({"start":2,"end":1}),
            json!({"contains":""}),
            json!({"contains":"x\n"}),
            json!({"contains":"x","before":101}),
            json!({"after":1}),
            json!({"ignore_case":true}),
            json!({"unknown":1}),
        ] {
            let mut step = invalid;
            step["op"] = json!("lines");
            assert!(run("x", &json!([step]).to_string()).is_err());
        }
        assert!(run(&"\n".repeat(LIMIT), r#"[{"op":"lines","numbered":true}]"#).is_err());
    }

    #[test]
    fn transform_preserves_lexical_values() -> Result<()> {
        let raw =
            r#"{"a/b":{"~name":[1.00e+20,90071992547409931234,{"a":1,"a":2},"中\n文",null]}}"#;
        let path = "/a~1b/~0name/";
        for (i, value) in [
            "1.00e+20",
            "90071992547409931234",
            r#"{"a":1,"a":2}"#,
            "中\n文",
            "null",
        ]
        .iter()
        .enumerate()
        {
            assert_eq!(select(raw, &format!("{path}{i}"))?, *value);
        }
        for bad in ["01", "+1", "-", "6", "~2"] {
            assert!(select(raw, &format!("{path}{bad}")).is_err())
        }
        assert!(select(r#"{"a":1,"\u0061":2}"#, "/a").is_err());
        assert!(select("[] trailing", "").is_err());
        Ok(())
    }
    #[test]
    fn transform_project_preserves_original_values() -> Result<()> {
        let steps = r#"[{"op":"project","fields":[{"name":"id","pointer":"/a~1b/~0/0"},{"name":"說明","pointer":"/note"}]}]"#;
        assert_eq!(
            run(
                r#"[{"note":"\u7532","a/b":{"~":[9007199254740993]}},{"a/b":{"~":[1.230e+21]},"note":null}]"#,
                steps
            )?,
            r#"[{"id":9007199254740993,"說明":"\u7532"},{"id":1.230e+21,"說明":null}]"#
        );
        let lines = r#"[{"op":"project","from":"jsonl","fields":[{"name":"值","pointer":""}]}]"#;
        assert_eq!(
            run("true\r\n\n[1, 2]\n", lines)?,
            r#"[{"值":true},{"值":[1, 2]}]"#
        );
        assert!(
            run("true\n\nfalse null", lines)
                .unwrap_err()
                .to_string()
                .contains("第 3 列")
        );
        assert!(run(&"0\n".repeat(40000), lines).is_err());
        Ok(())
    }

    #[test]
    fn transform_project_nested_arrays() -> Result<()> {
        let steps = r#"[{"op":"project","rows_pointer":"/a~1b/0/~0","fields":[{"name":"k","pointer":"/id"}]}]"#;
        let input = r#"{"a/b":[{"~":[{"id":9007199254740993},{"id":1.20e+50}]}]}"#;
        assert_eq!(run(input, steps)?, r#"[{"k":9007199254740993},{"k":1.20e+50}]"#);
        for invalid in [
            r#"{"a/b":[{"~":"[]"}]}"#,
            r#"{"a/b":[{"~":[],"\u007e":[]}]}"#,
            r#"{"a/b":[]}"#,
            r#"{"a/b":[{"~":[]}]} 0"#,
        ] {
            assert!(run(invalid, steps).is_err());
        }
        let lines = r#"[{"op":"project","from":"jsonl","rows_pointer":"/items","fields":[{"name":"v","pointer":""}]}]"#;
        let data = "{\"items\":[null,1]}\n\n{\"items\":[]}\n{\"items\":[true]}";
        assert_eq!(run(data, lines)?, r#"[{"v":null},{"v":1},{"v":true}]"#);
        let err = run(&format!("{data}\n{{}}"), lines).unwrap_err();
        assert!(format!("{err:#}").contains("JSONL 第 5 行"));
        assert!(run("", &lines.replace("/items", "/~2")).is_err());
        Ok(())
    }

    #[test]
    fn transform_project_rejects_ambiguous_rows() {
        let steps = r#"[{"op":"project","fields":[{"name":"a","pointer":"/a"}]}]"#;
        for input in [r#"[{"a":0},{"a":1,"a":2}]"#, r#"[{"a":0},{}]"#] {
            assert!(
                run(input, steps)
                    .unwrap_err()
                    .to_string()
                    .contains("第 2 列第 1 欄")
            );
        }
        for input in ["{}", "[] true", "[null]"] {
            assert!(run(input, steps).is_err());
        }
        for invalid in [
            r#"[]"#,
            r#"[{"name":"x","pointer":"/~2"}]"#,
            r#"[{"name":" ","pointer":""}]"#,
            r#"[{"name":"x","pointer":""},{"name":"x","pointer":"/b"}]"#,
        ] {
            assert!(run("[]", &format!(r#"[{{"op":"project","fields":{invalid}}}]"#)).is_err());
        }
    }

    #[test]
    fn transform_limits_and_failures() -> Result<()> {
        for steps in [
            "[]",
            r#"[{"op":"execute"}]"#,
            r#"[{"op":"codec","from":"raw","to":"hex"}]"#,
            r#"[{"op":"select","pointer":"/absent"}]"#,
        ] {
            assert!(run("{}", steps).is_err());
        }
        assert!(run("ok", r#"[{"op":"sha256","extra":true}]"#).is_err());
        assert!(run("ok", &json!(vec![json!({"op":"sha256"}); 9]).to_string()).is_err());
        assert!(run(&"x".repeat(LIMIT + 1), r#"[{"op":"sha256"}]"#).is_err());
        assert!(
            run(
                &"x".repeat(LIMIT),
                r#"[{"op":"codec","from":"utf8","to":"hex"}]"#
            )
            .is_err()
        );
        assert_eq!(
            run("abc", r#"[{"op":"sha256"}]"#)?,
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
        Ok(())
    }
}
