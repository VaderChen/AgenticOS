//! 報價單。以千分之一件、分和百分之一個百分點計算，跨頁保留整張報價。
use super::{MAX_INPUT, label, page};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};

pub(crate) const ID: &str = "office.sales-quote";
pub(crate) const HELP: &str = r#"報價單，輸入同一幣別的品項試算折扣、未稅額和總價。request 是 JSON 字串，例如 {"rows":"設計\t2.5\t800\t10\n印刷\t100\t3","tax_rate":"5","inclusive":false,"currency":"TWD"}。每行品名、數量、單價、選填的減價百分比以 Tab 分隔，無標題，最多 128 行。數量大於零，最多三位小數。單價、減價百分比及 tax_rate 為非負十進位文字，最多兩位小數，百分比範圍 0 至 100。逐行原價和折扣分別四捨五入至分，折後合計整單算稅。inclusive=true 表示單價已含稅。預設無折扣、稅率為零、未稅單價。可附 customer、reference 及三碼 currency，無換匯。total 是含稅總額，net 是未稅額。以 next_offset 當 offset 續查，limit 預設 20，最多 50，長品名會依通道容量縮小 page_size。"#;

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
struct Request {
    rows: String,
    customer: String,
    reference: String,
    currency: String,
    #[serde(default = "zero")]
    tax_rate: String,
    inclusive: bool,
    offset: usize,
    limit: Option<usize>,
}

fn zero() -> String {
    "0".into()
}

fn rate(text: &str) -> Result<u128> {
    let value = decimal(text, 2)?;
    ensure!(value <= 10000, "百分比須在 0 到 100 之間");
    Ok(value)
}

// 整數部分各限九位，128 筆加總乘上百分比仍遠小於 u128 上限。
fn rounded(value: u128, divisor: u128) -> u128 {
    (value + divisor / 2) / divisor
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "報價單上限 64 KiB");
    let req: Request = serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("報價單參數無效"))?;
    let customer = label(&req.customer).context("客戶名稱無效")?;
    let reference = label(&req.reference).context("報價編號無效")?;
    let currency = super::currency(&req.currency)?;
    let tax_rate = rate(&req.tax_rate).context("稅率無效")?;
    let mut items = Vec::new();
    let (mut subtotal, mut discount) = (0u128, 0u128);
    for (i, line) in req.rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        ensure!(items.len() < 128, "報價單上限 128 筆");
        let row = i + 1;
        let mut fields = line.split('\t');
        let name = label(fields.next().unwrap_or_default())
            .with_context(|| format!("第 {row} 行品名無效"))?;
        ensure!(!name.is_empty(), "第 {row} 行請填品名");
        let quantity = decimal(fields.next().unwrap_or_default(), 3)
            .with_context(|| format!("第 {row} 行數量無效"))?;
        ensure!(quantity > 0, "第 {row} 行數量須大於零");
        let price = decimal(fields.next().unwrap_or_default(), 2)
            .with_context(|| format!("第 {row} 行單價無效"))?;
        let percent = rate(
            fields
                .next()
                .filter(|x| !x.trim().is_empty())
                .unwrap_or("0"),
        )
        .with_context(|| format!("第 {row} 行減價百分比無效"))?;
        ensure!(fields.next().is_none(), "第 {row} 行限三或四欄");
        let base = rounded(quantity * price, 1000);
        let reduction = rounded(base * percent, 10000);
        subtotal += base;
        discount += reduction;
        items.push((row, (name, quantity, price, percent, base, reduction)));
    }
    ensure!(!items.is_empty(), "請輸入報價品項");
    let amount = subtotal - discount;
    let divisor = if req.inclusive {
        10000 + tax_rate
    } else {
        10000
    };
    let tax = rounded(amount * tax_rate, divisor);
    let total = if req.inclusive { amount } else { amount + tax };
    // Apple 工具通道每則 16 KiB。預留 2 KiB 給摘要、客戶及編號，固定每頁容量以支援上一頁。
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "每頁須為 1 至 50 筆");
    let longest = items
        .iter()
        .map(|(_, (name, ..))| name.chars().map(|c| c.len_utf8().max(2)).sum::<usize>())
        .max()
        .unwrap_or(0);
    let page_size = limit.min(14 * 1024 / (256 + longest));
    let mut output = page(
        items,
        req.offset,
        page_size,
        |row, (name, quantity, price, percent, base, reduction)| {
            json!({
                "row":row,"name":name,"quantity":fixed(quantity,3),"unit_price":fixed(price,2),
                "discount_rate":fixed(percent,2),"base":fixed(base,2),"discount":fixed(reduction,2),"amount":fixed(base-reduction,2)
            })
        },
    )?;
    output["page_size"] = json!(page_size);
    output["customer"] = json!(customer);
    output["reference"] = json!(reference);
    output["currency"] = json!(currency);
    output["inclusive"] = json!(req.inclusive);
    output["tax_rate"] = json!(fixed(tax_rate, 2));
    output["subtotal"] = json!(fixed(subtotal, 2));
    output["discount"] = json!(fixed(discount, 2));
    output["net"] = json!(fixed(total - tax, 2));
    output["tax"] = json!(fixed(tax, 2));
    output["total"] = json!(fixed(total, 2));
    Ok(output)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn invoice_level_tax_and_fractional_rows() -> Result<()> {
        let r = calculate(
            r#"{"rows":"A\t0.5\t0.01\nB\t1\t0.01\nC\t2\t0.05\t50","tax_rate":"10","limit":1}"#,
        )?;
        assert_eq!(r["items"][0]["base"], "0.01");
        assert_eq!(r["subtotal"], "0.12");
        assert_eq!(r["discount"], "0.05");
        assert_eq!(r["tax"], "0.01");
        assert_eq!(r["total"], "0.08");
        assert_eq!(r["next_offset"], 1);
        let r = calculate(r#"{"rows":"A\t1\t0.01","tax_rate":"100","inclusive":true}"#)?;
        assert_eq!(r["tax"], "0.01");
        assert_eq!(r["net"], "0.00");
        assert_eq!(r["total"], "0.01");
        Ok(())
    }

    #[test]
    fn long_lines_fit_apple_frames() -> Result<()> {
        let name = "🌲".repeat(64);
        let rows = format!("{name}\t999999999.999\t999999999.99\t10.01\n").repeat(128);
        let mut request = json!({"rows":rows, "customer":name, "reference":name, "limit":50});
        let mut consumed = 0;
        loop {
            let result = calculate(&request.to_string())?;
            assert!(result.to_string().len() + 128 <= 16384);
            assert_eq!(result["offset"], consumed);
            consumed += result["items"].as_array().unwrap().len();
            if result["next_offset"].is_null() {
                break;
            }
            assert_eq!(result["next_offset"], consumed);
            request["offset"] = json!(consumed);
        }
        assert_eq!(consumed, 128);
        Ok(())
    }

    #[test]
    fn defaults_and_validation() -> Result<()> {
        let r = calculate(r#"{"rows":"A\t1\t30"}"#)?;
        assert_eq!(r["total"], "30.00");
        assert_eq!(r["tax"], "0.00");
        for rows in [
            "A\t0\t1",
            "A\t1\t-1",
            "A\t1\t2\t100.01",
            "B\t1\t0.001",
            "A\t0.0001\t9",
            "A\t1\t2\t3\t4",
        ] {
            assert!(calculate(&json!({"rows":rows}).to_string()).is_err());
        }
        Ok(())
    }
}
