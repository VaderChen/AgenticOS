//! 十進位定點試算。整數最多十二位、小數四位，乘積與顯示縮放均在 i128 範圍內。
use anyhow::{Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "office.percentage";
pub(crate) const HELP: &str = r#"百分比試算。request 是 JSON 字串，如 {"mode":"change","a":"80","b":"100","digits":2}。share 計算部分 a 占總數 b 的百分比，change 計算原值 a 到新值 b 的增減幅，adjust 將原值 a 調整 b%，reverse 由調整後的 a 和增減率 b% 反推原值。八折用 b="-20"。a、b 為非負十進位字串，增減率可為負，最多 12 位整數和 4 位小數，digits 為 0 至 4，預設 2。value 為四捨五入字串，unit 為 % 或空字串。"#;
const SCALE: i128 = 10000;
const FULL: i128 = 100 * SCALE;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    mode: String,
    a: String,
    b: String,
    #[serde(default = "default_digits")]
    digits: u32,
}
fn default_digits() -> u32 {
    2
}
fn decimal(text: &str) -> Result<i128> {
    let text = text.trim();
    let digits = text.strip_prefix('-').unwrap_or(text);
    let (whole, frac) = digits.split_once('.').unwrap_or((digits, ""));
    ensure!(
        (1..=12).contains(&whole.len())
            && frac.len() <= 4
            && !digits.ends_with('.')
            && whole
                .bytes()
                .chain(frac.bytes())
                .all(|c| c.is_ascii_digit()),
        "請輸入最多 12 位整數、4 位小數的十進位數字"
    );
    let mut value = whole.parse::<i128>()? * SCALE;
    if !frac.is_empty() {
        value += frac.parse::<i128>()? * 10i128.pow(4 - frac.len() as u32);
    }
    Ok(if text.starts_with('-') { -value } else { value })
}
pub fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= 2048, "輸入過長");
    let Request { mode, a, b, digits } = serde_json::from_str(input)?;
    ensure!(digits <= 4, "小數位數須介於 0 至 4");
    let (x, y) = (decimal(&a)?, decimal(&b)?);
    ensure!(x >= 0, "數值不可為負");
    let (num, den, unit) = match mode.as_str() {
        "share" => {
            ensure!(y > 0, "總數須大於零");
            (x * 100, y, "%")
        }
        "change" => {
            ensure!(x > 0 && y >= 0, "原值須大於零，新值不可為負");
            ((y - x) * 100, x, "%")
        }
        "adjust" => {
            ensure!(y >= -FULL, "增減率不可低於 -100%");
            (x * (FULL + y), SCALE * FULL, "")
        }
        "reverse" => {
            ensure!(y > -FULL, "反推時增減率須大於 -100%");
            (x * 100, FULL + y, "")
        }
        _ => bail!("不支援此計算模式"),
    };
    let place = 10i128.pow(digits);
    let rounded = (num.abs() * place + den / 2) / den;
    let mut value = if num < 0 && rounded != 0 {
        "-".to_owned()
    } else {
        String::new()
    };
    value.push_str(&(rounded / place).to_string());
    if digits > 0 {
        value.push_str(&format!(
            ".{:0width$}",
            rounded % place,
            width = digits as usize
        ));
    }
    Ok(json!({"mode":mode,"value":value,"unit":unit,"digits":digits}))
}
pub fn cli(args: &[String]) -> Result<()> {
    let mut input = String::new();
    match args {
        [s] if s == "--help" || s == "-h" => {
            println!("agenticos --percentage [JSON|-]\n{HELP}");
            return Ok(());
        }
        [s] if s != "-" => input = s.clone(),
        [] | [_] => {
            io::stdin().take(2049).read_to_string(&mut input)?;
        }
        _ => bail!("用法  agenticos --percentage [JSON|-]"),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
