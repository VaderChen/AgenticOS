//! 共用字元查詢，供原生桌面、命令列與 Agent 使用。
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::io::{self, Write};

const GROUPS: &[(&str, &str)] = &[
    ("common", "©®™§¶†‡•…·–—℃°µ±×÷−√∞≠≈≤≥∑→←↑↓✓✗★☆♥♬"),
    ("math", "±×÷−∕⁄¼½¾⅓⅔⅛⅜⅝⅞√∛∜∞∑∏∫∬∂∆∇≈≠≡≤≥≪≫∈∉∅⊂⊆∪∩∧∨¬∴∵²³⁴⁻"),
    ("arrows", "←↑→↓↔↕↖↗↘↙↩↪↵↺↻⇐⇑⇒⇓⇔⇕➔➜➤⟵⟶⟷"),
    ("currency", "$¢£¤¥֏؋৳฿៛₡₦₩₪₫€₭₮₱₲₴₹₺₽₿"),
    (
        "punctuation",
        "‘’“”«»‹›–—―…·•‣†‡§¶※¡¿、。〈〉《》「」『』【】〔〕",
    ),
    ("shapes", "■□▪▫▴▵▾▿◆◇○●◐◑◦◌◉★☆✓✔✗✘☐☑☒♥♦♣♠♫♬─│┌┐└┘├┤┬┴┼"),
    ("letters", "αβγδεζηθικλμνξοπρστυφχψωΓΔΘΛΞΠΣΦΨΩµÅÆŒßéñ"),
];
const ALIASES: &[(char, &str)] = &[
    ('√', "radical root 根號 平方根 ルート 제곱근"),
    ('∛', "radical root 立方根 立方根 세제곱근"),
    ('∑', "sum sigma 求和 加總 総和 합계"),
    ('∫', "integral 積分 積分 적분"),
    ('∞', "infinity 無限 無限 무한"),
    ('¼', "fraction 分數 四分之一 分数 분수"),
    ('½', "fraction 分數 二分之一 分数 분수"),
    ('¾', "fraction 分數 四分之三 分数 분수"),
    ('⅓', "fraction 分數 三分之一 分数 분수"),
    ('⅔', "fraction 分數 三分之二 分数 분수"),
    ('→', "arrow right 箭頭 向右 矢印 화살표"),
    ('←', "arrow left 箭頭 向左 矢印 화살표"),
    ('↑', "arrow up 箭頭 向上 矢印 화살표"),
    ('↓', "arrow down 箭頭 向下 矢印 화살표"),
    ('✓', "tick checkmark 勾選 打勾 チェック 체크"),
    ('©', "copyright 著作權 版權 著作権 저작권"),
    ('™', "trademark 商標 商標 상표"),
    ('€', "euro 歐元 ユーロ 유로"),
    ('℃', "celsius 攝氏 溫度 摂氏 섭씨"),
];

#[derive(Serialize)]
pub struct Entry {
    codepoint: String,
    character: char,
    name: Option<String>,
}

impl Entry {
    fn new(character: char) -> Self {
        Self {
            codepoint: format!("U+{:04X}", character as u32),
            character,
            name: unicode_names2::name(character).map(|name| name.to_string()),
        }
    }
}

#[derive(Serialize)]
pub struct Results {
    characters: Vec<Entry>,
    limited: bool,
}

pub fn search(query: &str, group: &str, limit: usize) -> Result<Results> {
    let catalog = GROUPS
        .iter()
        .find(|(key, _)| *key == group)
        .map(|(_, catalog)| *catalog)
        .context("找不到指定的字元分類")?;
    ensure!((1..=64).contains(&limit), "結果筆數須介於 1 到 64");
    ensure!(
        query.len() <= 256 && !query.chars().any(char::is_control),
        "請輸入單行搜尋文字，最多 256 個 UTF-8 位元組"
    );
    let query = query.trim();
    let prefix = query.as_bytes().get(..2);
    let codepoint = matches!(prefix, Some(b"u+" | b"U+" | b"0x" | b"0X"));
    let exact = if codepoint {
        let digits = &query[2..];
        ensure!(
            (1..=6).contains(&digits.len()) && digits.bytes().all(|byte| byte.is_ascii_hexdigit()),
            "請輸入 U+ 後接一到六個十六進位數字"
        );
        char::from_u32(u32::from_str_radix(digits, 16)?)
    } else if query.chars().count() == 1 {
        query.chars().next()
    } else if query.is_empty() {
        None
    } else {
        unicode_names2::character(query)
    };
    let mut characters = Vec::new();
    if let Some(character) = exact.filter(|character| !character.is_control()) {
        characters.push(Entry::new(character));
    } else if query.is_empty() {
        characters.extend(catalog.chars().take(limit + 1).map(Entry::new));
    } else if !codepoint {
        let terms: Vec<_> = query.split_whitespace().map(str::to_lowercase).collect();
        let mut seen = Vec::new();
        for character in GROUPS.iter().flat_map(|(_, catalog)| catalog.chars()) {
            if seen.contains(&character) {
                continue;
            }
            seen.push(character);
            let entry = Entry::new(character);
            let alias = ALIASES
                .iter()
                .find(|(item, _)| *item == character)
                .map_or("", |(_, text)| *text);
            let label = format!("{} {alias}", entry.name.as_deref().unwrap_or("")).to_lowercase();
            if terms.iter().all(|term| label.contains(term.as_str())) {
                characters.push(entry);
                if characters.len() > limit {
                    break;
                }
            }
        }
    }
    let limited = characters.len() > limit;
    characters.truncate(limit);
    Ok(Results {
        characters,
        limited,
    })
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --characters [--category common|math|arrows|currency|punctuation|shapes|letters] [--json] [查詢]\n      agenticos --characters --open  開啟 Linux 桌面的字元檢視器";
    let mut group = None;
    let mut query = None;
    let mut json = false;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            "--json" if !json => json = true,
            "--category" if group.is_none() => {
                group = Some(args.next().context("--category 缺少分類名稱")?);
            }
            "--" if query.is_none() => {
                query = Some(args.next().context("缺少字元查詢")?);
                ensure!(args.next().is_none(), "{USAGE}");
            }
            text if !text.starts_with("--") && query.is_none() => query = Some(arg),
            _ => bail!("{USAGE}"),
        }
    }
    let found = search(
        query.as_deref().unwrap_or(""),
        group.as_deref().unwrap_or("common"),
        64,
    )?;
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &found)?;
        writeln!(out)?;
    } else {
        for entry in found.characters {
            writeln!(
                out,
                "{}\t{}\t{}",
                entry.codepoint,
                entry.character,
                entry.name.as_deref().unwrap_or("")
            )?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn common_names_and_direct_unicode_search_share_the_same_result() -> Result<()> {
        for query in ["√", "U+221A", "0x221a", "square root", "根號", "제곱근"] {
            assert_eq!(search(query, "common", 16)?.characters[0].character, '√');
        }
        assert_eq!(
            search("U+1F600", "common", 16)?.characters[0].character,
            '😀'
        );
        assert!(search("U+D800", "common", 16)?.characters.is_empty());
        assert!(search("U+001B", "common", 16)?.characters.is_empty());
        assert!(search("U+ZZZZ", "common", 16).is_err());
        let page = search("", "math", 3)?;
        assert!(page.limited && page.characters.len() == 3);
        assert!(search("不存在的名稱", "common", 16)?.characters.is_empty());
        Ok(())
    }
}
