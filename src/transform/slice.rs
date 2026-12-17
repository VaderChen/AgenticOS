//! 在本機截取一段資料，負偏移由尾端起算。避免為整份輸入建立物件樹。
use super::{LIMIT, select_raw};
use anyhow::{Context, Result, ensure};
use serde::{
    Deserialize, Deserializer,
    de::{SeqAccess, Visitor},
};
use serde_json::value::RawValue;
use std::fmt;

#[derive(Default, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Source {
    #[default]
    Array,
    Jsonl,
    Lines,
    Text,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Slice {
    #[serde(default)]
    from: Source,
    #[serde(default)]
    pointer: String,
    #[serde(default)]
    offset: isize,
    limit: usize,
}

impl Slice {
    fn start(&self, count: impl FnOnce() -> Result<usize>) -> Result<usize> {
        if self.offset < 0 {
            Ok(count()?.saturating_sub(self.offset.unsigned_abs()))
        } else {
            Ok(self.offset as usize)
        }
    }

    pub(super) fn validate(&self) -> Result<()> {
        ensure!(
            self.pointer.is_empty() || matches!(self.from, Source::Array),
            super::InvalidSetting("pointer", "只有陣列可指定 pointer".into())
        );
        super::setting("pointer", super::check_path(&self.pointer))
    }

    pub(super) fn extract(&self, input: &str) -> Result<String> {
        match self.from {
            Source::Text => {
                let start = self.start(|| Ok(input.chars().count()))?;
                Ok(input.chars().skip(start).take(self.limit).collect())
            }
            Source::Lines => {
                let lines = input.split_inclusive('\n');
                let start = self.start(|| Ok(lines.clone().count()))?;
                Ok(lines.skip(start).take(self.limit).collect())
            }
            Source::Array | Source::Jsonl => {
                let array = if self.pointer.is_empty() {
                    input
                } else {
                    select_raw(input, &self.pointer)?
                };
                let mut window = Window {
                    start: 0,
                    limit: 0,
                    output: String::from("["),
                };
                let start = self.start(|| window.scan(array, &self.from))?;
                window.start = start;
                window.limit = self.limit;
                window.scan(array, &self.from)?;
                window.output.push(']');
                Ok(window.output)
            }
        }
    }
}

struct Window {
    start: usize,
    limit: usize,
    output: String,
}

impl Window {
    fn push(&mut self, index: usize, value: &RawValue) {
        if index >= self.start && index - self.start < self.limit {
            if self.output.len() > 1 {
                self.output.push(',');
            }
            self.output.push_str(value.get());
        }
    }

    // 即使已取足筆數，仍需驗證剩下的原始資料。負偏移先以零筆上限計數。
    fn scan(&mut self, input: &str, source: &Source) -> Result<usize> {
        if matches!(source, Source::Jsonl) {
            let mut n = 0;
            for (i, line) in input.lines().enumerate() {
                if line.trim_matches([' ', '\t', '\r']).is_empty() {
                    continue;
                }
                let value = serde_json::from_str::<&RawValue>(line)
                    .with_context(|| format!("第 {} 行須為一筆 JSON", i + 1))?;
                self.push(n, value);
                ensure!(self.output.len() < LIMIT, "截取結果超過 256 KiB");
                n += 1;
            }
            return Ok(n);
        }
        let mut decoder = serde_json::Deserializer::from_str(input);
        let n = decoder.deserialize_seq(self)?;
        decoder.end()?;
        Ok(n)
    }
}

impl<'de> Visitor<'de> for &mut Window {
    type Value = usize;

    fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("JSON 陣列")
    }

    fn visit_seq<S: SeqAccess<'de>>(self, mut seq: S) -> Result<usize, S::Error> {
        let mut n = 0;
        while let Some(value) = seq.next_element::<&RawValue>()? {
            self.push(n, value);
            n += 1;
        }
        Ok(n)
    }
}

#[cfg(test)]
mod tests {
    use super::super::run;
    use serde_json::json;

    #[test]
    fn slices_match_clamped_ranges_and_keep_values() {
        let data = [
            "null",
            "1.20e+4",
            "9007199254740993123456789",
            r#""中""#,
            "{}",
            "[]",
            "true",
        ];
        let doc = format!(r#"{{"a/b":[{}]}}"#, data.join(", "));
        let lines = data.join("\r\n \t\n");
        for offset in -10_isize..=10 {
            for limit in [0, 1, 4, 20] {
                let start = if offset < 0 {
                    data.len().saturating_sub(offset.unsigned_abs())
                } else {
                    offset as usize
                };
                let expected = data
                    .iter()
                    .skip(start)
                    .take(limit)
                    .copied()
                    .collect::<Vec<_>>()
                    .join(",");
                for (source, input, path) in [("array", &doc, "/a~1b"), ("jsonl", &lines, "")] {
                    let steps = json!([{"op":"slice","from":source,"pointer":path,"offset":offset,"limit":limit}]);
                    assert_eq!(
                        run(input, &steps.to_string()).unwrap(),
                        format!("[{expected}]")
                    );
                }
            }
        }
    }

    #[test]
    fn text_and_lines_keep_unicode_and_line_endings() {
        let input = "中🎵\r\n\n末行";
        assert_eq!(
            run(
                input,
                r#"[{"op":"slice","from":"text","offset":1,"limit":1}]"#
            )
            .unwrap(),
            "🎵"
        );
        assert_eq!(
            run(
                input,
                r#"[{"op":"slice","from":"lines","offset":-3,"limit":2}]"#
            )
            .unwrap(),
            "中🎵\r\n\n"
        );
        assert_eq!(
            run(
                input,
                r#"[{"op":"slice","from":"lines","offset":-1,"limit":1}]"#
            )
            .unwrap(),
            "末行"
        );
        assert_eq!(
            run(
                "a\nb\n",
                r#"[{"op":"slice","from":"lines","offset":-1,"limit":1}]"#
            )
            .unwrap(),
            "b\n"
        );
    }

    #[test]
    fn rejects_malformed_skipped_rows_and_invalid_options() {
        for input in ["[1,2,]", "[1] false", "{}", "[1,x]"] {
            assert!(run(input, r#"[{"op":"slice","limit":1}]"#).is_err());
        }
        assert!(run("1\n2\n{", r#"[{"op":"slice","from":"jsonl","limit":1}]"#).is_err());
        for step in [
            r#"{"op":"slice"}"#,
            r#"{"op":"slice","limit":-1}"#,
            r#"{"op":"slice","limit":1,"from":"lines","pointer":"/x"}"#,
            r#"{"op":"slice","limit":1,"unknown":true}"#,
        ] {
            assert!(run("[]", &format!("[{step}]")).is_err());
        }
    }
}
