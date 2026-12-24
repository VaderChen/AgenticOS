//! 費用報銷以同一份憑證索引檢查整張單，最後才分頁。所有金額用分計算。
use super::{MAX_INPUT, currency, date, label, page};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;

pub(crate) const ID: &str = "office.expense-claim";
pub(crate) const HELP: &str = r#"費用報銷，核對代墊款和預支款。request 是 JSON 字串，例如 {"rows":"2028-02-29\t車票\t650\tpersonal\tA01\n2028-03-01\t旅館\t1800\tcompany","advance":"500","currency":"TWD"}。rows 無標題，Tab 分隔日期 YYYY-MM-DD、用途、正金額、付款人 personal 或 company、選填的唯一憑證編號。最多 128 筆。選填 claimant、project、三碼 currency、非負 advance。金額用十進位文字，最多九位整數及兩位小數。total 含公司付款，eligible 僅含有憑證的個人代墊，pending 為缺憑證的個人款。eligible 抵扣預支後，due 是應補給個人的金額，refund 是個人應繳回的金額。僅試算。offset 從 0 起，limit 預設 20，最多 50，使用 next_offset 續查。"#;

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
struct Request {
    rows: String,
    claimant: String,
    project: String,
    currency: String,
    advance: Option<String>,
    offset: usize,
    limit: Option<usize>,
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "費用報銷上限 64 KiB");
    let req: Request = serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("報銷參數無效"))?;
    let claimant = label(&req.claimant).context("申請人無效")?;
    let project = label(&req.project).context("專案無效")?;
    let currency = currency(&req.currency)?;
    let advance = decimal(req.advance.as_deref().unwrap_or("0"), 2).context("預支款無效")?;
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "每頁須為 1 至 50 筆");

    let mut receipts = BTreeMap::new();
    let mut items = Vec::new();
    let (mut eligible, mut pending, mut company) = (0, 0, 0);
    let mut longest = 0;
    for (index, line) in req.rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        ensure!(items.len() < 128, "每張報銷單上限 128 筆");
        let row = index + 1;
        let mut fields = line.split('\t').map(str::trim);
        let day = fields.next().unwrap_or_default();
        date(day).with_context(|| format!("第 {row} 行日期須為 YYYY-MM-DD"))?;
        let name = label(fields.next().unwrap_or_default())
            .with_context(|| format!("第 {row} 行用途無效"))?;
        ensure!(!name.is_empty(), "第 {row} 行請填用途");
        let amount = decimal(fields.next().unwrap_or_default(), 2)
            .with_context(|| format!("第 {row} 行金額無效"))?;
        ensure!(amount > 0, "第 {row} 行金額須大於零");
        let payer = fields.next().unwrap_or_default();
        ensure!(
            matches!(payer, "personal" | "company"),
            "第 {row} 行付款人請填 personal 或 company"
        );
        let receipt = label(fields.next().unwrap_or_default())
            .with_context(|| format!("第 {row} 行憑證編號無效"))?;
        ensure!(fields.next().is_none(), "第 {row} 行限四或五欄");
        if !receipt.is_empty() {
            if let Some(first) = receipts.insert(receipt.to_ascii_uppercase(), row) {
                anyhow::bail!("第 {row} 行憑證與第 {first} 行重複");
            }
        }
        let status = if payer == "company" {
            company += amount;
            "company"
        } else if receipt.is_empty() {
            pending += amount;
            "pending"
        } else {
            eligible += amount;
            "eligible"
        };
        // 先量測實際 JSON 長度，將跨頁結果限制在 Apple 工具通道的 16 KiB 以內。
        let item = json!({"row":row,"date":day,"name":name,"amount":fixed(amount,2),
                          "payer":payer,"receipt":receipt,"status":status});
        longest = longest.max(item.to_string().len() + 1);
        items.push((row, item));
    }
    ensure!(!items.is_empty(), "請輸入費用明細");
    let page_size = limit.min(14 * 1024 / longest);
    let missing = items.len() - receipts.len();
    let mut out = page(items, req.offset, page_size, |_, item| item)?;
    out["page_size"] = json!(page_size);
    out["claimant"] = json!(claimant);
    out["project"] = json!(project);
    out["currency"] = json!(currency);
    out["missing"] = json!(missing);
    for (key, value) in [
        ("total", company + eligible + pending),
        ("company", company),
        ("personal", eligible + pending),
        ("eligible", eligible),
        ("pending", pending),
        ("advance", advance),
        ("due", eligible.saturating_sub(advance)),
        ("refund", advance.saturating_sub(eligible)),
    ] {
        out[key] = json!(fixed(value, 2));
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn whole_claim_before_paging() {
        let mut req = json!({"rows":"2028-02-29\t車票\t0.10\tpersonal\tA\n\n2028-03-01\t餐費\t0.20\tpersonal\tB\n2028-03-01\t住宿\t3\tcompany\tC\n2028-03-02\t運費\t1\tpersonal",
                           "advance":"0.42","limit":1,"offset":1});
        let run = |r: &Value| calculate(&r.to_string()).unwrap();
        let v = run(&req);
        assert_eq!(v["items"][0]["row"], 3);
        assert_eq!(v["total"], "4.30");
        assert_eq!(v["eligible"], "0.30");
        assert_eq!(v["pending"], "1.00");
        assert_eq!(v["refund"], "0.12");
        assert_eq!(v["due"], "0.00");
        req["advance"] = json!("0.30");
        assert_eq!(run(&req)["refund"], "0.00");
        req["advance"] = json!("0.29");
        assert_eq!(run(&req)["due"], "0.01");
        req["rows"] = json!(format!(
            "{}\n2028-03-03\t重複\t1\tcompany\t a ",
            req["rows"].as_str().unwrap()
        ));
        assert!(
            calculate(&req.to_string())
                .unwrap_err()
                .to_string()
                .contains("第 6 行憑證與第 1 行重複")
        );
    }

    #[test]
    fn channel_capacity() {
        let rows = (0..128)
            .map(|n| {
                format!(
                    "2028-01-01\t{}\t999999999.99\tpersonal\t{n}{}",
                    "🧾".repeat(64),
                    "A".repeat(61)
                )
            })
            .collect::<Vec<_>>()
            .join("\n");
        let data =
            json!({"rows":rows,"limit":50,"project":"甲".repeat(64),"claimant":"乙".repeat(64)});
        let v = calculate(&data.to_string()).unwrap();
        assert!(v.to_string().len() < 16 * 1024);
        assert_eq!(v["next_offset"], v["page_size"]);
        assert_eq!(v["due"], "127999999998.72");
    }
}
