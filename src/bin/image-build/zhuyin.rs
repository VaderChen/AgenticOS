use anyhow::{Context, Result, ensure};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;

fn reading_key(reading: &str) -> Option<u32> {
    let mut symbols = reading.chars();
    let tone = symbols.next_back()?.to_digit(10)?;
    if !(1..=5).contains(&tone) {
        return None;
    }
    let (mut key, mut count) = (0u32, 0);
    for symbol in symbols {
        if !('ㄅ'..='ㄩ').contains(&symbol) || count == 3 {
            return None;
        }
        key = key * 38 + (symbol as u32 - 'ㄅ' as u32 + 1);
        count += 1;
    }
    (count > 0).then_some(key * 6 + tone)
}

fn visible(widths: &[u8], ch: char) -> bool {
    widths.get(ch as usize).is_some_and(|&n| n != 0)
}

fn frequency(counts: &serde_json::Map<String, serde_json::Value>, text: &str) -> u64 {
    counts
        .get(text)
        .and_then(serde_json::Value::as_u64)
        .unwrap_or(0)
}

pub(super) fn build(widths: &[u8]) -> Result<()> {
    let lexicon: serde_json::Value = serde_json::from_slice(
        &fs::read("assets/zhuyin-lexicon.json")
            .context("缺少注音詞表，請執行 scripts/prepare-source-assets.sh")?,
    )?;
    let readings = lexicon["characters"].as_object().context("缺少注音讀音")?;
    let counts = lexicon["frequencies"].as_object().context("缺少注音詞頻")?;
    let mut rows = Vec::new();
    for (character, reading) in readings {
        let mut chars = character.chars();
        let Some(ch) = chars.next() else { continue };
        if chars.next().is_some() || !visible(widths, ch) {
            continue;
        }
        let Some(key) = reading.as_str().and_then(reading_key) else {
            continue;
        };
        rows.push((
            key,
            std::cmp::Reverse(frequency(counts, character)),
            ch as u32,
        ));
    }
    ensure!(rows.len() > 10_000, "注音詞表不完整");
    rows.sort_unstable();
    let mut binary = Vec::with_capacity(rows.len() * 8);
    let mut singles = BTreeMap::new();
    for (key, std::cmp::Reverse(count), cp) in rows {
        binary.extend(key.to_le_bytes());
        binary.extend(cp.to_le_bytes());
        singles.entry(key).or_insert((count, cp));
    }
    fs::write("build/zhuyin.bin", binary)?;

    let phrases = lexicon["phrases"].as_object().context("缺少注音詞組")?;
    let total = counts
        .values()
        .filter_map(serde_json::Value::as_u64)
        .sum::<u64>();
    let cost = |count: u64| ((total as f64 / (count + 1) as f64).log2() * 8.0).round() as u32;
    let mut keys: BTreeSet<_> = singles.keys().copied().collect();
    let mut entries = Vec::new();
    for (text, pronunciation) in phrases {
        let count = frequency(counts, text);
        let Some(readings) = pronunciation.as_array() else {
            continue;
        };
        if count < 2
            || !(2..=5).contains(&readings.len())
            || text.chars().count() != readings.len()
            || !text.chars().all(|ch| visible(widths, ch))
        {
            continue;
        }
        let Some(word) = readings
            .iter()
            .map(|r| r.as_str().and_then(reading_key))
            .collect::<Option<Vec<_>>>()
        else {
            continue;
        };
        keys.extend(word.iter().copied());
        entries.push((word, count, text));
    }

    // 五個 12 位元音節可表示一組讀音，留下 0 給未知音節。
    ensure!(keys.len() < 4096, "智慧注音音節索引超過容量");
    let ids: BTreeMap<_, _> = keys
        .iter()
        .enumerate()
        .map(|(i, &key)| (key, (i + 1) as u64))
        .collect();
    let mut reading_bytes = Vec::with_capacity(keys.len() * 12);
    for key in keys {
        let (count, cp) = singles.get(&key).copied().unwrap_or_default();
        reading_bytes.extend(key.to_le_bytes());
        reading_bytes.extend(cp.to_le_bytes());
        reading_bytes.extend(cost(count).to_le_bytes());
    }
    let mut best = BTreeMap::new();
    for (word, count, text) in entries {
        let key = word
            .iter()
            .fold(0u64, |key, syllable| (key << 12) | ids[syllable]);
        let entry = best.entry(key).or_insert((count, text));
        if count > entry.0 {
            *entry = (count, text);
        }
    }
    ensure!(best.len() > 20_000, "智慧注音詞組不完整");
    let mut phrase_bytes = Vec::with_capacity(best.len() * 16);
    let mut text_bytes = Vec::new();
    for (key, (count, text)) in best {
        phrase_bytes.extend(key.to_le_bytes());
        phrase_bytes.extend(u32::try_from(text_bytes.len())?.to_le_bytes());
        phrase_bytes.extend(cost(count).to_le_bytes());
        text_bytes.extend(text.as_bytes());
        text_bytes.push(0);
    }
    fs::write("build/zhuyin-readings.bin", reading_bytes)?;
    fs::write("build/zhuyin-phrases.bin", phrase_bytes)?;
    Ok(fs::write("build/zhuyin-text.bin", text_bytes)?)
}
