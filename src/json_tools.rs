//! 在本機驗證 JSON。排版僅替換字串外空白，避免數值轉型、重排或合併欄位。
mod sort;
use anyhow::{Result, bail, ensure};
use serde_json::{json, value::RawValue};
use std::io::{Read, Write};

pub(crate) const ID: &str = "development.json";
pub(crate) const MODES: [&str; 7] = [
    "validate",
    "pretty",
    "sort",
    "compact",
    "validate-jsonl",
    "from-jsonl",
    "to-jsonl",
];

pub(crate) fn validation(mode: &str) -> bool {
    matches!(mode, "validate" | "validate-jsonl")
}

const LIMIT: usize = 1024 * 1024;
const OUTPUT_LIMIT: usize = LIMIT * 4;
const HELP: &str = "agenticos --json-tools validate|pretty|compact|sort [檔案|-]
agenticos --json-tools validate-jsonl|from-jsonl|to-jsonl [檔案|-]
agenticos --json-tools select|keys JSON指標 [檔案|-]
JSONL 驗證與匯入會略過空白行。from-jsonl 合併為陣列，to-jsonl 將陣列拆成每行一筆。
驗證、縮排、壓縮 UTF-8 JSON、取出指定值或列出鍵名與索引。省略路徑時從標準輸入讀取。輸入上限 1 MiB，輸出上限 4 MiB。";

pub(crate) fn manifest() -> Result<crate::apps::Manifest> {
    crate::apps::parse(
        &json!({
            "format":1,"revision":6,"id":ID,"category":"development",
            "name":{"en":"JSON Tools","zh-TW":"JSON 工具","ja":"JSON ツール","ko":"JSON 도구"},
            "fields":[],"actions":[],
            "view":{"type":"web","html":include_str!("../apps/json-tools/index.html"),
                    "script":include_str!("../apps/json-tools/tools.js")}
        })
        .to_string(),
    )
}

pub(crate) fn transform(text: &str, mode: &str) -> Result<String> {
    ensure!(MODES.contains(&mode), "{HELP}");
    ensure!(text.len() <= LIMIT, "JSON 輸入超過 1 MiB");
    let mut out = String::new();
    if mode == "sort" {
        let mut compact = String::with_capacity(text.len());
        append_document(text, "compact", &mut compact, 0)?;
        append_document(&sort::sorted(&compact)?, "pretty", &mut out, 0)?;
    } else if matches!(mode, "from-jsonl" | "validate-jsonl") {
        let merge = mode == "from-jsonl";
        if merge {
            out.push('[');
        }
        for (i, line) in text.lines().enumerate() {
            if line.trim_matches([' ', '\t', '\r']).is_empty() {
                continue;
            }
            if out.len() > 1 {
                out.push(',');
            }
            // 合併時需為外層陣列預留一層。全部驗證完畢才交付結果。
            append_document(
                line,
                if merge { "compact" } else { "validate" },
                &mut out,
                usize::from(merge),
            )
            .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
        }
        if merge {
            out.push(']');
        }
    } else {
        append_document(text, mode, &mut out, 0)?;
    }
    Ok(out)
}

fn append_document(text: &str, mode: &str, out: &mut String, base: usize) -> Result<()> {
    let raw = serde_json::from_str::<&RawValue>(text)?;
    let lines = mode == "to-jsonl";
    ensure!(!lines || raw.get().starts_with('['), "請輸入 JSON 陣列");
    let pretty = mode == "pretty";
    let mut quoted = false;
    let mut escaped = false;
    let mut previous = ' ';
    let mut depth = base + usize::from(lines);
    let value = raw.get();
    let body = if lines {
        &value[1..value.len() - 1]
    } else {
        value
    };
    for c in body.chars() {
        if quoted {
            if !escaped && c == '"' {
                quoted = false;
            }
            escaped = !escaped && c == '\\';
        } else {
            if c.is_ascii_whitespace() {
                continue;
            }
            // 只替換最外層的分隔符，字串和子陣列中的逗號保持原樣。
            if lines && depth == 1 && c == ',' {
                out.push('\n');
                continue;
            }
            let closing = matches!(c, ']' | '}');
            let opening = matches!(previous, '[' | '{');
            if closing {
                depth -= 1;
            }
            if pretty {
                if previous == ':' {
                    out.push(' ');
                } else if previous == ',' || opening != closing {
                    out.push('\n');
                    out.extend(std::iter::repeat_n(' ', depth * 2));
                }
            }
            if matches!(c, '[' | '{') {
                depth += 1;
                ensure!(depth <= 128, "JSON 巢狀超過 128 層");
            }
            quoted = c == '"';
        }
        if mode != "validate" {
            out.push(c);
        }
        ensure!(out.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        previous = c;
    }
    Ok(())
}

pub(crate) fn select(text: &str, pointer: &str) -> Result<String> {
    // 整份文件也必須符合工具的深度和大小限制。
    transform(text, "validate")?;
    Ok(crate::transform::select_raw(text, pointer)?.to_owned())
}

// 逐項略過值，不建立整棵 JSON 樹，也不讓映射表合併或重排鍵名。
struct Keys;

impl<'de> serde::de::Visitor<'de> for Keys {
    type Value = String;

    fn expecting(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str("JSON 物件或陣列")
    }

    fn visit_map<M: serde::de::MapAccess<'de>>(self, mut map: M) -> Result<String, M::Error> {
        use serde::de::Error;
        let mut output = vec![b'['];
        while let Some(key) = map.next_key::<String>()? {
            map.next_value::<&RawValue>()?;
            if output.len() > 1 {
                output.push(b',');
            }
            serde_json::to_writer(&mut output, &key).map_err(M::Error::custom)?;
        }
        output.push(b']');
        String::from_utf8(output).map_err(M::Error::custom)
    }

    fn visit_seq<S: serde::de::SeqAccess<'de>>(self, mut seq: S) -> Result<String, S::Error> {
        use std::fmt::Write;
        let mut output = String::from("[");
        let mut index = 0usize;
        while seq.next_element::<&RawValue>()?.is_some() {
            if index > 0 {
                output.push(',');
            }
            write!(output, "{index}").unwrap();
            index += 1;
        }
        output.push(']');
        Ok(output)
    }
}

pub(crate) fn keys(text: &str, pointer: &str) -> Result<String> {
    use serde::Deserializer;
    transform(text, "validate")?;
    let value = crate::transform::select_raw(text, pointer)?;
    ensure!(value.starts_with(['{', '[']), "請指定 JSON 物件或陣列");
    let output = serde_json::Deserializer::from_str(value).deserialize_any(Keys)?;
    ensure!(output.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
    Ok(output)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args, [flag] if flag=="--help" || flag=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    let [mode, rest @ ..] = args else {
        bail!("{HELP}")
    };
    let (pointer, rest) = match (mode.as_str(), rest) {
        ("select" | "keys", [pointer, tail @ ..]) if tail.len() <= 1 => (Some(pointer), tail),
        (mode, tail) if MODES.contains(&mode) && tail.len() <= 1 => (None, tail),
        _ => bail!("{HELP}"),
    };
    let reader: Box<dyn Read> = match rest.first().map(String::as_str) {
        None | Some("-") => Box::new(std::io::stdin().lock()),
        Some(path) => Box::new(std::fs::File::open(path)?),
    };
    let mut text = String::new();
    reader.take(LIMIT as u64 + 1).read_to_string(&mut text)?;
    let output = match pointer {
        Some(path) if mode == "keys" => keys(&text, path)?,
        Some(path) => select(&text, path)?,
        None => transform(&text, mode)?,
    };
    if mode != "to-jsonl" || !output.is_empty() {
        writeln!(
            std::io::stdout().lock(),
            "{}",
            if validation(mode) { "true" } else { &output }
        )?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn json_tools_install_once_without_document_privileges() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let source = std::path::Path::new(".");
        let mut store = crate::store::Store::open(dir.path())?;
        store.seed(source)?;
        let package = &store.desktop.apps[ID];
        assert!(package.installed);
        assert!(!crate::workbench_apps::trusted(package));
        store.update(|desktop| {
            desktop.apps.get_mut(ID).unwrap().manifest.revision = 5;
            desktop.install(ID, false)
        })?;
        drop(store);
        let mut store = crate::store::Store::open(dir.path())?;
        store.seed(source)?;
        assert!(!store.desktop.apps[ID].installed);
        assert!(store.desktop.apps[ID].manifest == manifest()?);
        Ok(())
    }

    #[test]
    fn json_lines_preserve_tokens_and_physical_lines() -> Result<()> {
        let array = r#"[{"x":1e9999,"x":9007199254740993},"a,]\n[",[1,2],null,true]"#;
        let lines = transform(array, "to-jsonl")?;
        assert_eq!(lines.lines().count(), 5);
        assert_eq!(
            transform(&lines.replace('\n', "\r\n \t\n"), "from-jsonl")?,
            array
        );
        assert_eq!(transform(" \r\n\t", "from-jsonl")?, "[]");
        assert_eq!(transform(" [] ", "to-jsonl")?, "");
        assert!(transform("{}", "to-jsonl").is_err());
        for mode in ["from-jsonl", "validate-jsonl"] {
            let err = transform("true\r\n\t\nnull\n[1,]", mode).unwrap_err();
            assert!(err.to_string().contains("第 4 行"));
        }
        let deep = format!("{}{}", "[".repeat(128), "]".repeat(128));
        assert!(transform(&deep, "validate-jsonl").is_ok());
        assert!(transform(&deep, "from-jsonl").is_err());
        Ok(())
    }

    #[test]
    fn json_tools_keys_keep_order_and_duplicates() -> Result<()> {
        let doc = r#"{"9":1e9999,"0":null,"":{},"a/b":[[],true],"9":2,"\u0039":3}"#;
        assert_eq!(keys(doc, "")?, r#"["9","0","","a/b","9","9"]"#);
        assert_eq!(keys(doc, "/a~1b")?, "[0,1]");
        assert_eq!(keys(doc, "/a~1b/0")?, "[]");
        assert_eq!(keys(doc, "/")?, "[]");
        for path in ["/9", "/0", "/a~1b/1", "/a~1b/01", "/missing"] {
            assert!(keys(doc, path).is_err());
        }
        assert!(keys("[{}] false", "/0").is_err());
        Ok(())
    }

    #[test]
    fn json_tools_pointer_keeps_json_values() -> Result<()> {
        let text = r#" {"a/b":{"~":[1.00e+99, "a\u002fb", null]},"":true,"b":1,"b":2} "#;
        assert_eq!(select(text, "")?, text.trim());
        assert_eq!(select(text, "/")?, "true");
        assert_eq!(select(text, "/a~1b/~0/0")?, "1.00e+99");
        assert_eq!(select(text, "/a~1b/~0/1")?, r#""a\u002fb""#);
        assert_eq!(select(text, "/a~1b/~0/2")?, "null");
        for bad in ["/b", "/a~1b/~0/01", "/a~1b/~0/3", "/~2", "a", "/missing"] {
            assert!(select(text, bad).is_err(), "{bad}");
        }
        assert!(select(r#"{"a":1,"\u0061":2}"#, "/a").is_err());
        assert!(select(r#"{"a":1} x"#, "/a").is_err());
        Ok(())
    }

    #[test]
    fn json_tools_stable_key_sort() -> Result<()> {
        let input = r#"{"z":[{"b":1e9999,"a":-0},null,{}],"a":9007199254740993,"\u0061":1.00,"":0,"😀":2}"#;
        let sorted = transform(input, "sort")?;
        assert_eq!(transform(&sorted, "compact")?, r#"{"a":9007199254740993,"\u0061":1.00,"z":[{"a":-0,"b":1e9999},null,{}],"😀":2,"":0}"#);
        assert_eq!(transform(&sorted, "sort")?, sorted);
        assert_eq!(transform("true", "sort")?, "true");
        assert!(transform("[1,]", "sort").is_err());
        for depth in [128,129] {
            let text = format!("{}0{}", r#"{"x":"#.repeat(depth), "}".repeat(depth));
            assert_eq!(transform(&text, "sort").is_ok(), depth == 128);
        }
        Ok(())
    }

    #[test]
    fn json_tools_preserve_tokens() -> Result<()> {
        let raw = r#"{"a":9007199254740993,"a":[1.00e+30,{},[],"中文\\\",:[]"]}"#;
        let formatted = transform(raw, "pretty")?;
        assert!(formatted.contains("\n  \"a\": [\n    1.00e+30,\n    {},\n    [],"));
        assert_eq!(transform(&formatted, "compact")?, raw);
        assert_eq!(transform(&formatted, "pretty")?, formatted);
        assert_eq!(transform(" 1e9999 ", "compact")?, "1e9999");
        for invalid in ["", "1 2", "[1,]", "{", "true false", "[01]", "/*x*/1"] {
            assert!(transform(invalid, "validate").is_err(), "{invalid}");
        }
        assert!(
            transform(
                &format!("{}{}", "[".repeat(129), "]".repeat(129)),
                "validate"
            )
            .is_err()
        );
        assert!(transform(&" ".repeat(LIMIT + 1), "compact").is_err());
        assert!(
            transform(
                &format!(
                    "{}{}0{}",
                    "[".repeat(128),
                    "0,".repeat(17000),
                    "]".repeat(128)
                ),
                "pretty"
            )
            .is_err()
        );
        assert_eq!(manifest()?.id, ID);
        Ok(())
    }
}
