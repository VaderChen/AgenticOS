//! 單一產品損益試算。金額先轉成分，損益與門檻皆用整數計算。
use anyhow::{Result, ensure};
use serde_json::{Value, json};

pub(crate) const ID: &str = "office.break-even";

fn amount(raw: &str) -> Result<i64> {
    let raw = raw.trim();
    let (units, fraction) = raw.split_once('.').unwrap_or((raw, "0"));
    ensure!(
        (1..=7).contains(&units.len())
            && (1..=2).contains(&fraction.len())
            && units
                .bytes()
                .chain(fraction.bytes())
                .all(|c| c.is_ascii_digit()),
        "金額須為非負數，整數最多七位，小數最多兩位"
    );
    Ok(units.parse::<i64>()? * 100
        + fraction.parse::<i64>()? * if fraction.len() == 1 { 10 } else { 1 })
}

pub fn calculate(
    fixed: &str,
    price: &str,
    variable: &str,
    units: &str,
    target: &str,
) -> Result<Value> {
    let (fixed, price, variable, target) = (
        amount(fixed)?,
        amount(price)?,
        amount(variable)?,
        amount(target)?,
    );
    let units = units.trim();
    ensure!(
        (1..=7).contains(&units.len()) && units.bytes().all(|b| b.is_ascii_digit()),
        "銷量須為整數"
    );
    let units = units.parse::<i64>()?;
    ensure!(units <= 1_000_000, "預估銷量上限為 1000000");
    // 銷量限制使所有乘積也能以 WebView 的安全整數精確表示。
    let margin = price - variable;
    let threshold = |needed: i64| {
        if needed == 0 {
            Some(0)
        } else if margin > 0 {
            Some((needed + margin - 1) / margin)
        } else {
            None
        }
    };
    let profit = units * margin - fixed;
    Ok(json!({
        "fixed_cents":fixed, "price_cents":price, "variable_cents":variable,
        "units":units, "target_cents":target, "contribution_cents":margin,
        "revenue_cents":units * price, "cost_cents":fixed + units * variable,
        "profit_cents":profit, "break_even_units":threshold(fixed),
        "target_units":threshold(fixed + target), "target_met":profit >= target
    }))
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --break-even 固定成本 單價 單位變動成本 預估銷量 目標利潤\n例如 agenticos --break-even 30000 250 150 420 20000\n回傳金額以分為單位，無法達成的銷量門檻為 null。";
    match args {
        [a, b, c, d, e] => println!("{}", calculate(a, b, c, d, e)?),
        [help] if help == "--help" || help == "-h" => println!("{HELP}"),
        _ => anyhow::bail!(HELP),
    }
    Ok(())
}
