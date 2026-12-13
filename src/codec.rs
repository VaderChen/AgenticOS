//! 在位元組層轉換表示法。僅命令列可讀寫未編碼的二進位資料。
use anyhow::{Context, Result, bail, ensure};
use base64::{
    Engine,
    engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD},
};
use serde_json::json;
use std::io::{Read, Write};

pub(crate) const ID: &str = "development.codec";
pub(crate) const FORMATS: [&str; 7] = [
    "utf8",
    "base64",
    "base64url",
    "hex",
    "url",
    "form",
    "json-string",
];
const LIMIT: usize = 1 << 20;
const HELP: &str = "agenticos --codec 來源格式 目標格式 [檔案|-]
可用格式為 utf8、base64、base64url、hex、url、form、json-string 和 raw。
url 代表單一 URL 元件，form 代表單一表單欄位（+ 表示空格），json-string 包含外層雙引號，raw 代表原始位元組。
預設讀取標準輸入，最多 1 MiB。輸出不另加換行。";

pub(crate) fn manifest() -> Result<crate::apps::Manifest> {
    crate::apps::parse(&json!({
        "format":1,"revision":2,"id":ID,"category":"development",
        "name":{"en":"Data Converter","zh-TW":"編解碼工具","ja":"データ変換","ko":"데이터 변환"},
        "fields":[],"actions":[],
        "view":{"type":"web","html":include_str!("../apps/codec/index.html"),"script":include_str!("../apps/codec/codec.js")}
    }).to_string())
}

fn decode_pair(bytes: &[u8]) -> Result<u8> {
    ensure!(bytes.len() >= 2, "十六進位數字不完整");
    let digit = |v: u8| (v as char).to_digit(16).context("無效的十六進位數字");
    Ok((digit(bytes[0])? * 16 + digit(bytes[1])?) as u8)
}
fn convert(input: &[u8], from: &str, to: &str) -> Result<Vec<u8>> {
    ensure!(input.len() <= LIMIT, "輸入超過 1 MiB");
    let bytes = match from {
        "raw" => input.to_vec(),
        "utf8" => std::str::from_utf8(input)?.as_bytes().to_vec(),
        "base64" | "base64url" | "hex" => {
            let compact: Vec<u8> = input
                .iter()
                .copied()
                .filter(|b| !matches!(b, b' ' | b'\t' | b'\n' | b'\r'))
                .collect();
            match from {
                "hex" => compact
                    .chunks(2)
                    .map(decode_pair)
                    .collect::<Result<Vec<_>>>()?,
                "base64" => STANDARD.decode(compact).context("Base64 格式錯誤")?,
                _ => URL_SAFE_NO_PAD
                    .decode(compact)
                    .context("請使用不含填補字元的 Base64URL")?,
            }
        }
        "json-string" => serde_json::from_slice::<String>(input)
            .map_err(|_| anyhow::anyhow!("請輸入單一有效的 JSON 字串"))?
            .into_bytes(),
        "url" | "form" => {
            std::str::from_utf8(input)?;
            let mut output = Vec::with_capacity(input.len());
            let mut i = 0;
            while i < input.len() {
                if input[i] == b'%' {
                    output.push(
                        decode_pair(&input[i + 1..])
                            .with_context(|| format!("位元組 {} 的百分比編碼錯誤", i + 1))?,
                    );
                    i += 3;
                } else {
                    output.push(if from == "form" && input[i] == b'+' {
                        b' '
                    } else {
                        input[i]
                    });
                    i += 1;
                }
            }
            output
        }
        _ => bail!("{HELP}"),
    };
    match to {
        "raw" => Ok(bytes),
        "utf8" => {
            std::str::from_utf8(&bytes).context("資料不是有效的 UTF-8，請改用十六進位")?;
            Ok(bytes)
        }
        "base64" => Ok(STANDARD.encode(bytes).into_bytes()),
        "base64url" => Ok(URL_SAFE_NO_PAD.encode(bytes).into_bytes()),
        "json-string" => Ok(serde_json::to_vec(
            std::str::from_utf8(&bytes).context("JSON 字串需要有效的 UTF-8")?,
        )?),
        "hex" | "url" | "form" => {
            const DIGITS: &[u8] = b"0123456789ABCDEF";
            let mut out = Vec::with_capacity(bytes.len() * if to == "hex" { 2 } else { 3 });
            let safe = if to == "form" { b"-._*" } else { b"-._~" };
            for b in bytes {
                if to != "hex" {
                    if to == "form" && b == b' ' {
                        out.push(b'+');
                        continue;
                    }
                    if b.is_ascii_alphanumeric() || safe.contains(&b) {
                        out.push(b);
                        continue;
                    }
                    out.push(b'%');
                }
                out.push(DIGITS[(b >> 4) as usize]);
                out.push(DIGITS[(b & 15) as usize]);
            }
            Ok(out)
        }
        _ => bail!("{HELP}"),
    }
}
pub(crate) fn text(input: &str, from: &str, to: &str) -> Result<String> {
    ensure!(
        FORMATS.contains(&from) && FORMATS.contains(&to),
        "不支援此編解碼格式"
    );
    Ok(String::from_utf8(convert(input.as_bytes(), from, to)?)?)
}
pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[opt] if opt=="--help"||opt=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    let [from, to, tail @ ..] = args else {
        bail!("{HELP}")
    };
    ensure!(
        tail.len() <= 1
            && [from, to]
                .iter()
                .all(|v| *v == "raw" || FORMATS.contains(&v.as_str())),
        "{HELP}"
    );
    let reader: Box<dyn Read> = match tail.first().map(String::as_str) {
        None | Some("-") => Box::new(std::io::stdin().lock()),
        Some(path) => Box::new(std::fs::File::open(path)?),
    };
    let mut input = Vec::new();
    reader.take(LIMIT as u64 + 1).read_to_end(&mut input)?;
    std::io::stdout()
        .lock()
        .write_all(&convert(&input, from, to)?)?;
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn codec_install_respects_uninstall_on_restart() -> Result<()> {
        let home = tempfile::tempdir()?;
        let root = std::path::Path::new(".");
        let mut store = crate::store::Store::open(home.path())?;
        store.seed(root)?;
        let app = &store.desktop.apps[ID];
        assert!(app.installed && !crate::workbench_apps::trusted(app));
        store.update(|desktop| desktop.install(ID, false))?;
        store.update(|desktop| {
            let prior = &mut desktop.apps.get_mut(ID).unwrap().manifest;
            prior.revision = 1;
            prior.view = None;
            Ok(())
        })?;
        drop(store);
        let mut reopened = crate::store::Store::open(home.path())?;
        reopened.seed(root)?;
        assert!(!reopened.desktop.apps[ID].installed);
        assert!(reopened.desktop.apps[ID].manifest == manifest()?);
        Ok(())
    }
    #[test]
    fn codec_roundtrip() -> Result<()> {
        let raw: Vec<u8> = (0..=255).collect();
        for format in ["base64", "base64url", "hex", "url", "form"] {
            let encoded = convert(&raw, "raw", format)?;
            assert_eq!(convert(&encoded, format, "raw")?, raw);
        }
        assert_eq!(text("中 +/", "utf8", "url")?, "%E4%B8%AD%20%2B%2F");
        assert_eq!(text("+%20", "url", "utf8")?, "+ ");
        assert_eq!(text("FB FF", "hex", "base64url")?, "-_8");
        assert_eq!(text("中 +~*&=", "utf8", "form")?, "%E4%B8%AD+%2B%7E*%26%3D");
        assert_eq!(text("+%2B%20", "form", "url")?, "%20%2B%20");
        assert_eq!(
            text(r#""\ud83e\udde9\n\"""#, "json-string", "utf8")?,
            "🧩\n\""
        );
        assert_eq!(text("\u{000b}\t", "utf8", "json-string")?, r#""\u000b\t""#);
        assert!(text("FF", "hex", "json-string").is_err());
        for (src, format) in [
            ("%", "form"),
            (r#""\ud800""#, "json-string"),
            ("null", "json-string"),
            ("[]", "json-string"),
            ("Zh==", "base64"),
            ("Zg==", "base64url"),
            ("F", "hex"),
            ("FF", "hex"),
            ("%F", "url"),
            ("%GG", "url"),
            ("x", "raw"),
        ] {
            assert!(text(src, format, "utf8").is_err());
        }
        assert!(convert(&vec![0; LIMIT + 1], "raw", "hex").is_err());
        Ok(())
    }
}
