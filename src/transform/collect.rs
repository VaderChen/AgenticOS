//! 將前一步輸入及同一對話中已驗證的結果組成 JSON，保留數字與字串的原始型別。
use super::{LIMIT, Observation, coalesce::Selector, select_raw, verified_input};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use std::{borrow::Cow, collections::HashSet};

#[derive(Deserialize)]
pub(super) struct Item {
    name: Option<String>,
    call_id: Option<String>,
    #[serde(flatten)]
    selector: Selector,
    json_pointer: Option<String>,
    #[serde(skip)]
    resolved: Option<String>,
}

impl Item {
    fn extract<'a>(&'a self, input: &'a str) -> Result<Cow<'a, str>> {
        let raw = self.selector.pick(serde_json::from_str(input)?)?;
        let Some(path) = &self.json_pointer else {
            return Ok(Cow::Borrowed(raw));
        };
        // 僅在明確指定第二層路徑時解析字串，避免將一般文字誤判為 JSON。
        ensure!(raw.starts_with('"'), "json_pointer 需要內含 JSON 的字串");
        let decoded: String = serde_json::from_str(raw)?;
        Ok(Cow::Owned(select_raw(&decoded, path)?.to_owned()))
    }
}

pub(super) fn prepare<'a>(
    items: &mut [Item],
    resolve: &impl Fn(&str) -> Result<&'a Observation>,
) -> Result<()> {
    ensure!((1..=16).contains(&items.len()), "請指定 1 至 16 個項目");
    let named = items[0].name.is_some();
    let mut names = HashSet::new();
    let mut bytes = 0;
    for (i, item) in items.iter_mut().enumerate() {
        ensure!(
            item.name.is_some() == named,
            "所有項目須一致使用或省略 name"
        );
        if let Some(name) = &item.name {
            ensure!(
                !name.trim().is_empty()
                    && !name.chars().any(char::is_control)
                    && names.insert(name.as_str()),
                "第 {} 項欄名無效或重複",
                i + 1
            );
        }
        if let Some(path) = &item.json_pointer {
            super::check_path(path)?;
        }
        if let Some(id) = &item.call_id {
            let value = resolve(id)
                .and_then(verified_input)
                .and_then(|input| item.extract(input))
                .map_err(|e| anyhow::anyhow!("第 {} 項無法讀取工具結果，{e}", i + 1))?;
            bytes += value.len();
            ensure!(bytes <= LIMIT, "彙整結果超過 256 KiB");
            item.resolved = Some(value.into_owned());
        }
    }
    Ok(())
}

pub(super) fn apply(items: Vec<Item>, input: &str) -> Result<String> {
    let named = items.first().context("缺少彙整項目")?.name.is_some();
    let mut out = String::from(if named { "{" } else { "[" });
    for (i, mut item) in items.into_iter().enumerate() {
        if i > 0 {
            out.push(',');
        }
        if let Some(name) = &item.name {
            out.push_str(&serde_json::to_string(name)?);
            out.push(':');
        }
        let raw = match item.resolved.take() {
            Some(value) => Cow::Owned(value),
            None => {
                ensure!(item.call_id.is_none(), "未解析的工具結果");
                item.extract(input)
                    .map_err(|e| anyhow::anyhow!("第 {} 項擷取失敗，{e}", i + 1))?
            }
        };
        ensure!(out.len() + raw.len() < LIMIT, "彙整結果超過 256 KiB");
        out.push_str(&raw);
    }
    out.push(if named { '}' } else { ']' });
    Ok(out)
}
