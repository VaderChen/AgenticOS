use anyhow::{Context, Result, ensure};
use std::fs;

pub(super) fn build(widths: &[u8]) -> Result<()> {
    let lexicon: serde_json::Value = serde_json::from_slice(
        &fs::read("assets/zhuyin-lexicon.json")
            .context("缺少注音詞表，請執行 scripts/prepare-source-assets.sh")?,
    )?;
    let readings = lexicon["characters"].as_object().context("缺少注音讀音")?;
    let mut rows = Vec::new();
    for (character, reading) in readings {
        let mut chars = character.chars();
        let Some(ch) = chars.next() else { continue };
        if chars.next().is_some() || widths.get(ch as usize).is_none_or(|&n| n == 0) {
            continue;
        }
        let Some(reading) = reading.as_str() else {
            continue;
        };
        let mut symbols = reading.chars();
        let Some(tone @ '1'..='5') = symbols.next_back() else {
            continue;
        };
        let (mut key, mut count) = (0u32, 0);
        for symbol in symbols {
            if !('ㄅ'..='ㄩ').contains(&symbol) {
                count = 0;
                break;
            }
            key = key * 38 + (symbol as u32 - 'ㄅ' as u32 + 1);
            count += 1;
        }
        if !(1..=3).contains(&count) {
            continue;
        }
        let frequency = lexicon["frequencies"][character].as_u64().unwrap_or(0);
        rows.push((
            key * 6 + tone as u32 - '0' as u32,
            std::cmp::Reverse(frequency),
            ch as u32,
        ));
    }
    ensure!(rows.len() > 10_000, "注音詞表不完整");
    rows.sort_unstable();
    let mut binary = Vec::with_capacity(rows.len() * 8);
    for (key, _, cp) in rows {
        binary.extend(key.to_le_bytes());
        binary.extend(cp.to_le_bytes());
    }
    Ok(fs::write("build/zhuyin.bin", binary)?)
}
