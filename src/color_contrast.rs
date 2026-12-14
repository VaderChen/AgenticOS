//! 不透明 sRGB 色碼，依 WCAG 2.2 相對亮度計算文字對比。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};

pub(crate) const ID: &str = "development.color-contrast";

fn parse(input: &str) -> Result<[u8; 3]> {
    let raw = input.trim();
    let hex = raw.strip_prefix('#').unwrap_or(raw);
    ensure!(
        matches!(hex.len(), 3 | 6) && hex.bytes().all(|c| c.is_ascii_hexdigit()),
        "請輸入三或六位十六進位 sRGB 色碼"
    );
    let mut rgb = [0; 3];
    let width = hex.len() / 3;
    for (i, channel) in rgb.iter_mut().enumerate() {
        let part = &hex[i * width..(i + 1) * width];
        *channel = u8::from_str_radix(part, 16)? * if width == 1 { 17 } else { 1 };
    }
    Ok(rgb)
}

fn luminance(rgb: [u8; 3]) -> f64 {
    let [r, g, b] = rgb.map(|n| {
        let x = f64::from(n) / 255.;
        if x <= 0.04045 {
            x / 12.92
        } else {
            ((x + 0.055) / 1.055).powf(2.4)
        }
    });
    0.2126 * r + 0.7152 * g + 0.0722 * b
}

pub(crate) fn check(foreground: &str, background: &str) -> Result<Value> {
    let fg = parse(foreground)?;
    let bg = parse(background)?;
    let (a, b) = (luminance(fg), luminance(bg));
    let ratio = (a.max(b) + 0.05) / (a.min(b) + 0.05);
    let hex = |[r, g, b]: [u8; 3]| format!("#{r:02X}{g:02X}{b:02X}");
    Ok(json!({
        "foreground": {"hex":hex(fg), "rgb":fg},
        "background": {"hex":hex(bg), "rgb":bg},
        "ratio":ratio,
        "normal":{"aa":ratio>=4.5,"aaa":ratio>=7.0},
        "large":{"aa":ratio>=3.0,"aaa":ratio>=4.5},
        "css": format!("color: {}; background-color: {};", hex(fg), hex(bg))
    }))
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --color-contrast 前景色 背景色\n輸入不透明 sRGB 色碼，例如 agenticos --color-contrast '#123' '#FFFFFF'。輸出 JSON，normal 為一般文字，large 為大字。";
    match args {
        [flag] if flag == "--help" || flag == "-h" => println!("{HELP}"),
        [fg, bg] => println!("{}", check(fg, bg)?),
        _ => bail!("{HELP}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn contrast_uses_unrounded_ratios() -> Result<()> {
        let result = check(" #77767c ", "fff")?;
        assert_eq!(result["foreground"]["rgb"], json!([119, 118, 124]));
        assert!((4.499..4.5).contains(&result["ratio"].as_f64().unwrap()));
        assert_eq!(result["normal"]["aa"], false);
        assert_eq!(result["large"], json!({"aa":true,"aaa":false}));
        assert_eq!(check("#fff", "#000")?["ratio"], 21.0);
        assert_eq!(check("#abc", "AABBCC")?["ratio"], 1.0);
        for invalid in ["", "##abc", "fff0", "000000ff", "一", "12 3", "rgb(0,0,0)"] {
            assert!(check("fff", invalid).is_err());
        }
        Ok(())
    }
}
