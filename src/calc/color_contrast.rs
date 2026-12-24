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

fn contrast(a: f64, b: f64) -> f64 {
    (a.max(b) + 0.05) / (a.min(b) + 0.05)
}

fn hex([r, g, b]: [u8; 3]) -> String {
    format!("#{r:02X}{g:02X}{b:02X}")
}

// 沿 sRGB 到黑、白的兩條線各找第一個達標色，再比較 RGB 位移。
fn suggest(fg: [u8; 3], background: f64, target: f64) -> Option<[u8; 3]> {
    [0u32, 255]
        .into_iter()
        .filter_map(|end| {
            let mix = |step: u32| {
                fg.map(|v| ((u32::from(v) * (255 - step) + end * step + 127) / 255) as u8)
            };
            let passes = |step| contrast(luminance(mix(step)), background) >= target;
            if !passes(255) {
                return None;
            }
            let (mut low, mut high) = (0, 255);
            while low + 1 < high {
                let mid = (low + high) / 2;
                if passes(mid) {
                    high = mid;
                } else {
                    low = mid;
                }
            }
            Some(mix(high))
        })
        .min_by_key(|rgb| {
            rgb.iter()
                .zip(fg)
                .map(|(&x, y)| u32::from(x.abs_diff(y)).pow(2))
                .sum::<u32>()
        })
}

pub(crate) fn check(foreground: &str, background: &str) -> Result<Value> {
    let fg = parse(foreground)?;
    let bg = parse(background)?;
    let (a, b) = (luminance(fg), luminance(bg));
    let ratio = contrast(a, b);
    let suggestions: Vec<_> = [3.0, 4.5, 7.0]
        .into_iter()
        .filter(|&target| ratio < target)
        .map(|target| {
            let color = suggest(fg, b, target);
            json!({"target":target,"foreground":color.map(hex),
                "ratio":color.map(|rgb| contrast(luminance(rgb), b))})
        })
        .collect();
    Ok(json!({
        "foreground": {"hex":hex(fg), "rgb":fg},
        "background": {"hex":hex(bg), "rgb":bg},
        "ratio":ratio,
        "suggestions":suggestions,
        "normal":{"aa":ratio>=4.5,"aaa":ratio>=7.0},
        "large":{"aa":ratio>=3.0,"aaa":ratio>=4.5},
        "css": format!("color: {}; background-color: {};", hex(fg), hex(bg))
    }))
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --color-contrast 前景色 背景色\n輸入不透明 sRGB 色碼，例如 agenticos --color-contrast '#123' '#FFFFFF'。輸出 JSON，normal 為一般文字，large 為大字，suggestions 列出未達門檻的前景色建議。";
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
    fn suggestions_keep_background() -> Result<()> {
        assert_eq!(check("000", "fff")?["suggestions"], json!([]));
        assert_eq!(
            check("777", "fff")?["suggestions"][0]["foreground"],
            "#767676"
        );
        assert_eq!(
            check("777", "777")?["suggestions"][2]["foreground"],
            Value::Null
        );
        for bg in (0..=255).step_by(5) {
            let background = hex([bg; 3]);
            for fg in ["777", "cf0", "f28", "27e", "000", "fff"] {
                let report = check(fg, &background)?;
                for row in report["suggestions"].as_array().unwrap() {
                    let target = row["target"].as_f64().unwrap();
                    if let Some(color) = row["foreground"].as_str() {
                        let actual = contrast(luminance(parse(color)?), luminance([bg; 3]));
                        assert!(actual >= target);
                        assert_eq!(row["ratio"], actual);
                    } else {
                        assert_eq!(target, 7.0);
                        assert!(
                            [0, 255]
                                .into_iter()
                                .all(|v| contrast(luminance([v; 3]), luminance([bg; 3])) < target)
                        );
                    }
                }
            }
        }
        Ok(())
    }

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
