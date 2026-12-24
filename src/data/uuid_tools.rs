//! 本機 UUID 產生與格式轉換。v7 採用毫秒時間和隨機尾碼。
use anyhow::{Context, Result, bail, ensure};
use base64::{Engine as _, engine::general_purpose::URL_SAFE_NO_PAD};
use chrono::{DateTime, SecondsFormat, Utc};
use serde_json::{Value, json};
use uuid::Uuid;

pub(crate) const VERSIONS: [&str; 2] = ["v4", "v7"];
pub(crate) const FORMATS: [&str; 8] = ["standard", "compact", "upper", "urn", "guid_le", "base64url", "braced", "decimal"];
pub(crate) const FILTERS: [&str; 3] = ["unique", "duplicates", "singletons"];
const HELP: &str = "agenticos --uuid [v4|v7] [數量] [standard|compact|upper|urn|guid_le|base64url|braced|decimal] [--json]
agenticos --uuid inspect 識別碼 [--json]
agenticos --uuid convert 格式 [識別碼清單|-] [--json]
agenticos --uuid filter unique|duplicates|singletons 格式 [識別碼清單|-] [--json]
依首次出現順序去重、只列重複或只列單次出現的識別碼。JSON 附原始行號。
批次轉換時每行一筆，最多 100 筆，預設讀取標準輸入。保留順序與重複值。
十進位格式使用 dec: 加 1 至 39 位無號十進位數，braced 為大括號包住的大寫 GUID。
可輸入 22 字元 Base64URL，或 guid-le: 加 32 個十六進位字元的 Windows GUID 記憶體表示。
檢查 v1、v6 或 v7 時顯示 UTC 與 Unix 毫秒。v1 和 v6 另提供 100 奈秒計數及另一版本的識別碼。
預設產生一個 v4，數量 1 至 100。v7 依時間排列，同批使用相同毫秒時間並依隨機尾碼排序。";

fn format_id(id: Uuid, format: &str) -> String {
    match format {
        "guid_le" => format!("guid-le:{}", Uuid::from_bytes(id.to_bytes_le()).simple()),
        "base64url" => URL_SAFE_NO_PAD.encode(id.as_bytes()),
        "braced" => format!("{{{}}}", id.to_string().to_ascii_uppercase()),
        "decimal" => format!("dec:{}", id.as_u128()),
        "compact" => id.simple().to_string(),
        "upper" => id.to_string().to_ascii_uppercase(),
        "urn" => id.urn().to_string(),
        _ => id.to_string(),
    }
}

pub(crate) fn generate(version: &str, count: &str, format: &str) -> Result<Value> {
    ensure!(
        VERSIONS.contains(&version) && FORMATS.contains(&format),
        "{HELP}"
    );
    ensure!(count.bytes().all(|b| b.is_ascii_digit()), "{HELP}");
    let n = count.parse::<usize>().context("請輸入 1 至 100 的整數")?;
    ensure!((1..=100).contains(&n), "數量須介於 1 至 100");
    let mut values = Vec::with_capacity(n);
    let ms = Utc::now().timestamp_millis();
    if version == "v7" {
        ensure!((0..1i64 << 48).contains(&ms), "時間超出 UUID v7 範圍");
    }
    for _ in 0..n {
        // v4 已設定 RFC 變體。覆蓋時間與版本後，仍保留 74 位隨機資料。
        let mut bytes = Uuid::new_v4().into_bytes();
        if version == "v7" {
            bytes[..6].copy_from_slice(&ms.to_be_bytes()[2..]);
            bytes[6] = 0x70 | (bytes[6] & 15);
        }
        values.push(Uuid::from_bytes(bytes));
    }
    if version == "v7" {
        values.sort_unstable();
    }
    // 先依原始位元組排序，GUID 小端序和 Base64URL 的文字順序都不能替代時序。
    let values: Vec<_> = values.into_iter().map(|id| format_id(id, format)).collect();
    Ok(json!({"version":version,"format":format,"count":n,"values":values}))
}

fn parse_id(text: &str) -> Result<(Uuid, String)> {
    let text = text.trim();
    ensure!(text.len() <= 45, "UUID 長度不符");
    let lower = text.to_ascii_lowercase();
    let id = if let Some(hex) = lower.strip_prefix("guid-le:") {
        ensure!(hex.len() == 32 && hex.bytes().all(|b| b.is_ascii_hexdigit()), "GUID 位元組格式錯誤");
        Uuid::from_bytes_le(*Uuid::parse_str(hex)?.as_bytes())
    } else if let Some(digits) = lower.strip_prefix("dec:") {
        ensure!((1..=39).contains(&digits.len()) && digits.bytes().all(|c| c.is_ascii_digit()),
                "dec: 後須為 1 至 39 位十進位數字");
        Uuid::from_u128(digits.parse().context("識別碼超出 128 位元範圍")?)
    } else if text.len() == 22 {
        let bytes = URL_SAFE_NO_PAD.decode(text).context("無效的 Base64URL 識別碼")?;
        Uuid::from_slice(&bytes)?
    } else {
        Uuid::parse_str(&lower).context("無效的 UUID 格式")?
    };
    let b = id.as_bytes();
    let version = if id.is_nil() {
        "nil".to_owned()
    } else if id.as_u128() == u128::MAX {
        "max".to_owned()
    } else {
        ensure!(b[8] & 0xc0 == 0x80, "UUID 變體不符");
        let v = b[6] >> 4;
        ensure!((1..=8).contains(&v), "不支援的 UUID 版本");
        format!("v{v}")
    };
    Ok((id, version))
}

const MAX_INPUT: usize = 8192;

fn parse_batch(text: &str) -> Result<Vec<Uuid>> {
    ensure!(text.len() <= MAX_INPUT, "UUID 清單不可超過 8 KiB");
    let mut values = Vec::new();
    for (index, line) in text.lines().enumerate() {
        ensure!(index < 100, "最多轉換 100 筆 UUID");
        let (id, _) = parse_id(line).with_context(|| format!("第 {} 行的 UUID 無效", index + 1))?;
        values.push(id);
    }
    ensure!(!values.is_empty(), "請輸入至少一筆 UUID");
    Ok(values)
}

pub(crate) fn convert(text: &str, format: &str) -> Result<Value> {
    ensure!(FORMATS.contains(&format), "不支援的 UUID 格式");
    let values: Vec<_> = parse_batch(text)?.into_iter().map(|id| format_id(id, format)).collect();
    Ok(json!({"format":format,"count":values.len(),"values":values}))
}

pub(crate) fn filter(text: &str, mode: &str, format: &str) -> Result<Value> {
    ensure!(FILTERS.contains(&mode) && FORMATS.contains(&format), "不支援的 UUID 篩選或格式");
    let ids = parse_batch(text)?;
    let mut positions = std::collections::HashMap::<Uuid, Vec<usize>>::new();
    for (i, &id) in ids.iter().enumerate() {
        positions.entry(id).or_default().push(i + 1);
    }
    // 依輸入順序取出整組，避免雜湊表的走訪順序影響結果。
    let mut values = Vec::new();
    let mut lines = Vec::new();
    for id in &ids {
        let Some(group) = positions.remove(id) else { continue };
        if mode == "unique" || (mode == "duplicates") == (group.len() > 1) {
            values.push(format_id(*id, format));
            lines.push(group);
        }
    }
    Ok(json!({"mode":mode,"format":format,"input_count":ids.len(),"count":values.len(),
              "values":values,"lines":lines}))
}

pub(crate) fn inspect(text: &str) -> Result<Value> {
    let (id, version) = parse_id(text)?;
    let mut value = json!({"version":version});
    for format in FORMATS {
        value[format] = format_id(id, format).into();
    }
    if matches!(version.as_str(), "v1" | "v6") {
        // v1 的時間欄由低到高排列，v6 將高 48 位放在版本前，兩者的後 64 位相同。
        let high = (id.as_u128() >> 64) as u64;
        let ticks = if version == "v1" {
            ((high & 0xfff) << 48) | (((high >> 16) & 0xffff) << 32) | (high >> 32)
        } else {
            ((high >> 16) << 12) | (high & 0xfff)
        };
        let (key, converted) = if version == "v1" {
            ("converted_v6", ((ticks >> 12) << 16) | 0x6000 | (ticks & 0xfff))
        } else {
            ("converted_v1", (ticks << 32) | (((ticks >> 32) & 0xffff) << 16) | 0x1000 | (ticks >> 48))
        };
        let tail = id.as_u128() & u128::from(u64::MAX);
        value[key] = Uuid::from_u128((u128::from(converted) << 64) | tail).to_string().into();
        // 先以整數換算，保留 Unix 紀元以前的次毫秒部分。60 位元計數以字串傳給 JS。
        let unix = ticks as i64 - 122_192_928_000_000_000;
        let ms = unix.div_euclid(10_000);
        let utc = DateTime::<Utc>::from_timestamp_millis(ms).context("時間超出範圍")?;
        value["gregorian_100ns"] = ticks.to_string().into();
        value["milliseconds"] = ms.into();
        value["utc"] = format!("{}{:04}Z", utc.format("%Y-%m-%dT%H:%M:%S%.3f"), unix.rem_euclid(10_000)).into();
    } else if version == "v7" {
        let ms = (id.as_u128() >> 80) as i64;
        let utc = DateTime::<Utc>::from_timestamp_millis(ms).context("時間超出範圍")?;
        value["milliseconds"] = ms.into();
        value["utc"] = utc.to_rfc3339_opts(SecondsFormat::Millis, true).into();
    }
    Ok(value)
}

pub fn cli(args: &[String]) -> Result<()> {
    if args == ["--help"] || args == ["-h"] {
        println!("{HELP}");
        return Ok(());
    }
    let json = args.last().is_some_and(|a| a == "--json");
    let args = &args[..args.len() - usize::from(json)];
    let get = |i: usize, default: &'static str| args.get(i).map_or(default, String::as_str);
    let output = match args {
        [command, rest @ ..] if command == "convert" || command == "filter" => {
            let (mode, format, rest) = match rest {
                [format, tail @ ..] if command == "convert" && tail.len() <= 1 => (None, format, tail),
                [mode, format, tail @ ..] if command == "filter" && tail.len() <= 1 => (Some(mode), format, tail),
                _ => bail!(HELP),
            };
            let apply = |text: &str| match mode {
                Some(mode) => filter(text, mode, format),
                None => convert(text, format),
            };
            use std::io::Read;
            match rest.first().map(String::as_str) {
                None | Some("-") => {
                    let mut input = String::new();
                    std::io::stdin().take(MAX_INPUT as u64 + 1).read_to_string(&mut input)?;
                    apply(&input)?
                }
                Some(text) => apply(text)?,
            }
        }
        [mode, text] if mode == "inspect" => inspect(text)?,
        _ if args.len() <= 3 => generate(get(0, "v4"), get(1, "1"), get(2, "standard"))?,
        _ => bail!(HELP),
    };
    if json {
        println!("{output}");
    } else if let Some(ids) = output["values"].as_array() {
        for id in ids {
            println!("{}", id.as_str().unwrap());
        }
    } else {
        for key in [
            "version",
            "standard",
            "compact",
            "upper",
            "urn",
            "guid_le",
            "base64url",
            "braced",
            "decimal",
            "utc",
            "milliseconds",
            "gregorian_100ns",
            "converted_v1",
            "converted_v6",
        ] {
            if let Some(v) = output.get(key) {
                if let Some(s) = v.as_str() {
                    println!("{key}\t{s}");
                } else {
                    println!("{key}\t{v}");
                }
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn v1_and_v6_preserve_timestamp_and_tail() -> Result<()> {
        let first = inspect("C232AB00-9414-11EC-B3C8-9F6BDECED846")?;
        let sixth = inspect("1EC9414C-232A-6B00-B3C8-9F6BDECED846")?;
        assert_eq!(first["converted_v6"], sixth["standard"]);
        assert_eq!(sixth["converted_v1"], first["standard"]);
        for result in [first, sixth] {
            assert_eq!(result["gregorian_100ns"], "138648505420000000");
            assert_eq!(result["utc"], "2022-02-22T19:22:22.0000000Z");
            assert_eq!(result["milliseconds"], 1645557742000i64);
        }
        let before = inspect("13813fff-1dd2-11b2-8000-000000000000")?;
        assert_eq!(before["milliseconds"], -1);
        assert_eq!(before["utc"], "1969-12-31T23:59:59.9999999Z");
        Ok(())
    }
    #[test]
    fn rfc9562_v7_and_formats() -> Result<()> {
        let value = inspect("017F22E2-79B0-7CC3-98C4-DC0C0C07398F")?;
        assert_eq!(value["milliseconds"], 1645557742000i64);
        assert_eq!(value["utc"], "2022-02-22T19:22:22.000Z");
        for f in FORMATS {
            assert_eq!(inspect(value[f].as_str().unwrap())?, value);
        }
        assert_eq!(inspect(&"0".repeat(32))?["version"], "nil");
        assert_eq!(inspect(&"f".repeat(32))?["version"], "max");
        assert!(inspect("00000000-0000-7000-0000-000000000000").is_err());
        assert!(inspect("00000000-0000-9000-8000-000000000000").is_err());
        Ok(())
    }
    #[test]
    fn batch_versions_and_limits() -> Result<()> {
        for version in VERSIONS {
            for f in FORMATS {
                let batch = generate(version, "100", f)?;
                let values = batch["values"].as_array().unwrap();
                assert_eq!(values.len(), 100);
                let mut seen = std::collections::HashSet::new();
                for id in values {
                    assert!(seen.insert(id));
                    assert_eq!(inspect(id.as_str().unwrap())?["version"], version);
                }
                if version == "v7" {
                    let ids = values.iter().map(|v| parse_id(v.as_str().unwrap()).unwrap().0).collect::<Vec<_>>();
                    assert!(ids.windows(2).all(|p| p[0] < p[1]));
                }
            }
        }
        for count in ["0", "101", "1.5", "-2", ""] {
            assert!(generate("v4", count, "standard").is_err());
        }
        Ok(())
    }
}
