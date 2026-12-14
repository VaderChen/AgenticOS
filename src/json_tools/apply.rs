//! 套用 JSON Patch。只修改暫存樹，全部成功才輸出。
use super::{LIMIT, OUTPUT_LIMIT, append_document, sort::token};
use anyhow::{Context, Result, bail, ensure};
use std::collections::BTreeMap;

enum Node<'a> {
    Scalar(&'a str),
    Array(Vec<Node<'a>>),
    Object(BTreeMap<String, Node<'a>>),
}

impl<'a> Node<'a> {
    // 輸入已通過語法、深度檢查，且移除了字串外的空白。
    fn parse(text: &mut &'a str) -> Result<Self> {
        let object = text.starts_with('{');
        if !object && !text.starts_with('[') {
            let raw = token(text)?;
            if raw.starts_with('"') {
                serde_json::from_str::<String>(raw)?;
            }
            return Ok(Self::Scalar(raw));
        }
        *text = &text[1..];
        let mut fields = BTreeMap::new();
        let mut items = Vec::new();
        while !text.starts_with([']', '}']) {
            if object {
                let name = serde_json::from_str::<String>(token(text)?)?;
                *text = &text[1..];
                ensure!(
                    fields.insert(name, Self::parse(text)?).is_none(),
                    "JSON 物件有重複鍵"
                );
            } else {
                items.push(Self::parse(text)?);
            }
            if let Some(rest) = text.strip_prefix(',') {
                *text = rest;
            }
        }
        *text = &text[1..];
        Ok(if object {
            Self::Object(fields)
        } else {
            Self::Array(items)
        })
    }
    // 合併修補只在物件成員位置解讀 null。陣列與純量直接移入結果。
    fn merge(&mut self, patch: Self) {
        let Self::Object(changes) = patch else {
            *self = patch;
            return;
        };
        if !matches!(self, Self::Object(_)) {
            *self = Self::Object(BTreeMap::new());
        }
        let Self::Object(fields) = self else {
            unreachable!()
        };
        for (name, value) in changes {
            if matches!(value, Self::Scalar("null")) {
                fields.remove(&name);
            } else {
                fields
                    .entry(name)
                    .or_insert(Self::Scalar("null"))
                    .merge(value);
            }
        }
    }

    fn string(&self) -> Result<String> {
        let Self::Scalar(raw) = self else {
            bail!("需要字串")
        };
        Ok(serde_json::from_str(raw)?)
    }
    fn write(&self, out: &mut String) -> Result<()> {
        match self {
            Self::Scalar(raw) => out.push_str(raw),
            Self::Array(items) => {
                out.push('[');
                for (i, item) in items.iter().enumerate() {
                    if i != 0 {
                        out.push(',');
                    }
                    item.write(out)?;
                }
                out.push(']');
            }
            Self::Object(fields) => {
                let mut entries: Vec<_> = fields.iter().collect();
                entries.sort_unstable_by(|a, b| a.0.encode_utf16().cmp(b.0.encode_utf16()));
                out.push('{');
                for (i, (key, item)) in entries.into_iter().enumerate() {
                    if i != 0 {
                        out.push(',');
                    }
                    out.push_str(&serde_json::to_string(key)?);
                    out.push(':');
                    item.write(out)?;
                }
                out.push('}');
            }
        }
        ensure!(out.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        Ok(())
    }
    fn fits(&self, depth: usize) -> bool {
        match self {
            Self::Scalar(_) => true,
            Self::Array(items) => depth < 128 && items.iter().all(|v| v.fits(depth + 1)),
            Self::Object(fields) => depth < 128 && fields.values().all(|v| v.fits(depth + 1)),
        }
    }
    // 同一份差異可能反覆複製包含先前副本的子樹，按整批累計配置成本。
    fn duplicate(&self, budget: &mut usize) -> Result<Self> {
        fn charge(budget: &mut usize, cost: usize) -> Result<()> {
            *budget = budget.checked_sub(cost).context("複製資料量過大")?;
            Ok(())
        }
        charge(budget, 64)?;
        Ok(match self {
            Self::Scalar(raw) => {
                charge(budget, raw.len())?;
                Self::Scalar(raw)
            }
            Self::Array(items) => {
                let mut copy = Vec::new();
                for item in items {
                    copy.push(item.duplicate(budget)?);
                }
                Self::Array(copy)
            }
            Self::Object(fields) => {
                let mut copy = BTreeMap::new();
                for (key, value) in fields {
                    charge(budget, key.len())?;
                    copy.insert(key.clone(), value.duplicate(budget)?);
                }
                Self::Object(copy)
            }
        })
    }

    fn at(&mut self, parts: &[String]) -> Result<&mut Self> {
        let mut node = self;
        for key in parts {
            node = match node {
                Self::Object(fields) => fields.get_mut(key).context("找不到欄位")?,
                Self::Array(items) => items.get_mut(index(key)?).context("陣列索引超出範圍")?,
                _ => bail!("上層須為物件或陣列"),
            };
        }
        Ok(node)
    }

    fn remove(&mut self, parts: &[String]) -> Result<Self> {
        let (key, parents) = parts.split_last().context("無法移除整份文件")?;
        match self.at(parents)? {
            Self::Object(fields) => fields.remove(key).context("找不到欄位"),
            Self::Array(items) => {
                let i = index(key)?;
                ensure!(i < items.len(), "陣列索引超出範圍");
                Ok(items.remove(i))
            }
            _ => bail!("上層須為物件或陣列"),
        }
    }

    fn equal(&self, other: &Self) -> Result<bool> {
        match (self, other) {
            (Self::Array(a), Self::Array(b)) if a.len() == b.len() => {
                for (left, right) in a.iter().zip(b) {
                    if !left.equal(right)? {
                        return Ok(false);
                    }
                }
                Ok(true)
            }
            (Self::Object(a), Self::Object(b)) if a.len() == b.len() => {
                for ((ka, left), (kb, right)) in a.iter().zip(b) {
                    if ka != kb || !left.equal(right)? {
                        return Ok(false);
                    }
                }
                Ok(true)
            }
            (Self::Scalar(a), Self::Scalar(b)) => {
                if a == b {
                    return Ok(true);
                }
                if a.starts_with('"') && b.starts_with('"') {
                    return Ok(self.string()? == other.string()?);
                }
                let numeric = |v: &str| matches!(v.as_bytes()[0], b'-' | b'0'..=b'9');
                Ok(numeric(a) && numeric(b) && equal_numbers(a, b))
            }
            _ => Ok(false),
        }
    }

    fn edit(&mut self, step: Self, budget: &mut usize) -> Result<()> {
        let Self::Object(mut fields) = step else {
            bail!("操作須為物件")
        };
        let op = fields.get("op").context("缺少 op")?.string()?;
        let path = parts(&fields.get("path").context("缺少 path")?.string()?)?;
        let value = match op.as_str() {
            "add" | "replace" => fields.remove("value").context("缺少 value")?,
            "test" => {
                let expected = fields.get("value").context("缺少 value")?;
                ensure!(self.at(&path)?.equal(expected)?, "指定值與目前值不符");
                return Ok(());
            }
            "remove" => return self.remove(&path).map(drop),
            "copy" | "move" => {
                let from = parts(&fields.get("from").context("缺少 from")?.string()?)?;
                if op == "copy" {
                    self.at(&from)?.duplicate(budget)?
                } else {
                    if from == path {
                        self.at(&from)?;
                        return Ok(());
                    }
                    ensure!(!path.starts_with(&from), "無法移到自身的子路徑");
                    // 陣列移除來源後才解析目的索引。
                    self.remove(&from)?
                }
            }
            _ => bail!("只支援 add、replace、remove、move、copy、test"),
        };
        ensure!(value.fits(path.len()), "結果超過 128 層");
        if op == "replace" || path.is_empty() {
            *self.at(&path)? = value;
            return Ok(());
        }
        let (key, parents) = path.split_last().context("缺少目的路徑")?;
        match self.at(parents)? {
            Self::Object(fields) => {
                fields.insert(key.clone(), value);
            }
            Self::Array(items) => {
                let i = if key == "-" { items.len() } else { index(key)? };
                ensure!(i <= items.len(), "陣列索引超出範圍");
                items.insert(i, value);
            }
            _ => bail!("上層須為物件或陣列"),
        }
        Ok(())
    }
}

// 只對已驗證的十進位詞元做比較。指數逐位相減，不轉浮點數或展開巨大次方。
fn equal_numbers(a: &str, b: &str) -> bool {
    fn split(raw: &str) -> (String, i64, &str) {
        let (base, exp) = raw.split_once(['e', 'E']).unwrap_or((raw, ""));
        let fraction = base.split_once('.').map_or(0, |(_, digits)| digits.len());
        let digits = base.trim_start_matches('-').replace('.', "");
        let trimmed = digits.trim_end_matches('0');
        let shift = (digits.len() - trimmed.len()) as i64 - fraction as i64;
        (trimmed.trim_start_matches('0').to_owned(), shift, exp)
    }
    fn digits(exp: &str) -> impl Iterator<Item = i64> + '_ {
        let sign = if exp.starts_with('-') { -1 } else { 1 };
        exp.trim_start_matches(['-', '+'])
            .bytes()
            .rev()
            .map(move |d| sign * i64::from(d - b'0'))
    }
    let (left, x, e) = split(a);
    let (right, y, f) = split(b);
    if left != right {
        return false;
    }
    if left.is_empty() {
        return true;
    }
    if a.starts_with('-') != b.starts_with('-') {
        return false;
    }
    let mut carry = x - y;
    let mut first = digits(e);
    let mut second = digits(f);
    for _ in 0..e.len().max(f.len()) {
        carry += first.next().unwrap_or(0) - second.next().unwrap_or(0);
        if carry % 10 != 0 {
            return false;
        }
        carry /= 10;
    }
    carry == 0
}

fn parts(path: &str) -> Result<Vec<String>> {
    let mut result = Vec::new();
    if !path.is_empty() {
        for part in path
            .strip_prefix('/')
            .context("JSON Pointer 格式錯誤")?
            .split('/')
        {
            ensure!(result.len() < 128, "路徑超過 128 層");
            ensure!(
                part.split('~').skip(1).all(|s| s.starts_with(['0', '1'])),
                "路徑跳脫錯誤"
            );
            result.push(part.replace("~1", "/").replace("~0", "~"));
        }
    }
    Ok(result)
}

fn index(key: &str) -> Result<usize> {
    ensure!(
        key == "0" || (!key.starts_with('0') && key.bytes().all(|b| b.is_ascii_digit())),
        "陣列索引格式錯誤"
    );
    Ok(key.parse()?)
}

pub(crate) fn merge(text: &str, patch: &str) -> Result<String> {
    let source = super::transform(text, "compact").context("原始 JSON")?;
    let changes = super::transform(patch, "compact").context("合併內容")?;
    let mut root = Node::parse(&mut source.as_str()).context("原始 JSON")?;
    root.merge(Node::parse(&mut changes.as_str()).context("合併內容")?);
    let mut result = String::new();
    root.write(&mut result)?;
    Ok(result)
}

pub(crate) fn apply(text: &str, patch: &str) -> Result<(String, usize)> {
    ensure!(
        text.len() <= LIMIT && patch.len() <= OUTPUT_LIMIT,
        "原文限 1 MiB，差異限 4 MiB"
    );
    let mut source = String::new();
    let mut changes = String::new();
    append_document(text, "compact", &mut source, 0)?;
    super::append_with_limit(patch, "compact", &mut changes, 0, 130)?;
    let mut root = Node::parse(&mut source.as_str())?;
    let mut remaining = changes.strip_prefix('[').context("差異須為陣列")?;
    let mut count = 0;
    let mut budget = 16 * LIMIT;
    while !remaining.starts_with(']') {
        count += 1;
        ensure!(count <= 4096, "差異超過 4096 筆");
        Node::parse(&mut remaining)
            .and_then(|op| root.edit(op, &mut budget))
            .map_err(|error| anyhow::anyhow!("第 {count} 筆操作，{error}"))?;
        if let Some(rest) = remaining.strip_prefix(',') {
            remaining = rest;
        }
    }
    let mut result = String::new();
    root.write(&mut result)?;
    Ok((result, count))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::json_tools::patch;

    #[test]
    fn merge_handles_nulls_and_replacement_without_rounding() -> Result<()> {
        for (base, patch, expected) in [
            (
                r#"{"a":{"b":2,"c":3}}"#,
                r#"{"a":{"b":null}}"#,
                r#"{"a":{"c":3}}"#,
            ),
            ("null", r#"{"nested":{"gone":null}}"#, r#"{"nested":{}}"#),
            ("[0]", "[null,1e9999,-0]", "[null,1e9999,-0]"),
            (r#"{"x":false}"#, "null", "null"),
            ("false", "9007199254740993", "9007199254740993"),
        ] {
            let result = merge(base, patch)?;
            assert_eq!(result, expected);
            assert_eq!(merge(&result, patch)?, result);
        }
        assert!(merge(r#"{"k":0,"k":1}"#, "true").is_err());
        assert!(merge("{}", r#"{"a":{"k":null,"k":1}}"#).is_err());
        assert!(merge("null", &format!("{}{}", "[".repeat(129), "]".repeat(129))).is_err());
        Ok(())
    }

    #[test]
    fn generated_patch_roundtrip() -> Result<()> {
        for (a, b) in [
            ("null", r#"{"a":[null,1e9999,9007199254740993]}"#),
            (r#"{"~1":{"a/b":[1,2,3]}}"#, r#"{"~1":{"a/b":[false]}}"#),
            ("[]", r#"[0,-0,"\u0034"]"#),
            (r#"{"":true}"#, "{}"),
        ] {
            let (ops, count) = patch(a, b)?;
            assert_eq!(apply(a, &ops)?, (b.to_owned(), count));
        }
        let deep = format!("{}0{}", "[".repeat(128), "]".repeat(128));
        let (ops, _) = patch("null", &deep)?;
        assert_eq!(apply("null", &ops)?.0, deep);
        assert!(
            apply(
                "[]",
                &format!(r#"[{{"op":"add","path":"/-","value":{deep}}}]"#)
            )
            .is_err()
        );
        Ok(())
    }
    #[test]
    fn test_checks_current_value_and_exact_decimal_exponents() -> Result<()> {
        for exponent in -120..=120 {
            for shift in 0..=12 {
                let left = format!("12.3e{exponent}");
                let right = format!("123{}e{:+}", "0".repeat(shift), exponent - 1 - shift as i32);
                assert!(equal_numbers(&left, &right), "{left} {right}");
                assert!(!equal_numbers(&left, &format!("-{right}")));
            }
        }
        assert!(equal_numbers(
            "1e-99999999999999999999",
            "10e-100000000000000000000"
        ));
        assert!(!equal_numbers("9007199254740992", "9007199254740993"));
        let patch = r#"[{"op":"replace","path":"/0","value":{"a":1,"b":true}},{"op":"test","path":"/0","value":{"b":true,"a":1.00}}]"#;
        assert_eq!(apply("[null]", patch)?, (r#"[{"a":1,"b":true}]"#.into(), 2));
        let err = apply("[null]", &patch.replace("1.00", "false")).unwrap_err();
        assert!(err.to_string().contains("第 2 筆"));
        Ok(())
    }

    #[test]
    fn move_and_copy_preserve_tokens_and_isolate_changes() -> Result<()> {
        let patch = r#"[
            {"op":"move","from":"/items/0","path":"/items/-"},
            {"op":"copy","from":"/items","path":"/a~1b"},
            {"op":"remove","path":"/items/0"}
        ]"#;
        assert_eq!(
            apply(r#"{"items":[9007199254740993,1.20e999]}"#, patch)?,
            (
                r#"{"a/b":[1.20e999,9007199254740993],"items":[9007199254740993]}"#.into(),
                3
            )
        );
        assert!(
            apply(
                r#"{"a":{}}"#,
                r#"[{"op":"move","from":"/a","path":"/a/x"}]"#
            )
            .is_err()
        );
        assert!(apply("[]", r#"[{"op":"move","from":"/0","path":"/0"}]"#).is_err());
        let deep = format!("{}0{}", "[".repeat(128), "]".repeat(128));
        assert!(apply(&deep, r#"[{"op":"copy","from":"","path":"/-"}]"#).is_err());
        let branch = Node::parse(&mut r#"{"中":1}"#)?;
        assert!(branch.duplicate(&mut 131).is_err());
        let mut budget = 132;
        branch.duplicate(&mut budget)?;
        assert_eq!(budget, 0);
        Ok(())
    }

    #[test]
    fn reject_partial_or_ambiguous_changes() {
        for bad in [
            r#"{"op":"remove","path":"/01"}"#,
            r#"{"op":"add","path":"/-"}"#,
            r#"{"op":"remove","path":"/0","op":"remove"}"#,
            r#"{"op":"remove","path":"/~2"}"#,
            r#"{"op":"replace","path":"/1","value":null}"#,
        ] {
            let result = apply(
                "[]",
                &format!(r#"[{{"op":"add","path":"/-","value":0}},{bad}]"#),
            );
            assert!(result.unwrap_err().to_string().contains("第 2 筆"));
        }
    }
}
