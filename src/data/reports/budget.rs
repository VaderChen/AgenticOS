//! 同一幣別的預算執行分析。金額以分累加，使用率最後才四捨五入。
use super::{MAX_INPUT, delimited_rows, money, page};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;

pub(crate) const BUDGET: &str = "office.budget";
pub(crate) const BUDGET_HELP: &str = r#"預算執行分析。request 是 JSON 字串，例如 {"data":"設備,12000,8900,4100"}。同一幣別，每列依序為項目、預算、實支、選填已承諾未付金額，無標題，非負金額最多兩位小數。同名各欄加總。format 選 csv（預設）或 tsv。status 可選 over、exact、under，只篩選明細。summary 為全表，over_amount 為各項超支合計。utilization 為含承諾的百分比，零預算為 null。limit 1 到 50，下一頁 offset 取 next_offset。"#;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Input {
    data: String,
    format: Option<String>,
    status: Option<String>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

#[derive(Default, Clone, Copy)]
struct Amounts {
    budget: i64,
    actual: i64,
    committed: i64,
}
impl Amounts {
    fn add(&mut self, row: Self) {
        self.budget += row.budget;
        self.actual += row.actual;
        self.committed += row.committed;
    }
    fn remaining(self) -> i64 {
        self.budget - self.actual - self.committed
    }
    fn status(self) -> &'static str {
        match self.remaining().signum() {
            -1 => "over",
            0 => "exact",
            _ => "under",
        }
    }
    fn report(self) -> Value {
        let utilization = (self.budget > 0).then(|| {
            let used = (self.actual + self.committed) as u128;
            let budget = self.budget as u128;
            fixed((used * 10000 + budget / 2) / budget, 2)
        });
        json!({"budget":money(self.budget),"actual":money(self.actual),"committed":money(self.committed),
    "remaining":money(self.remaining()),"status":self.status(),"utilization":utilization})
    }
}

pub(crate) fn budget(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "請求上限 64 KiB");
    let req: Input = serde_json::from_str(raw).context("請核對預算資料與選項")?;
    let filter = req.status.as_deref();
    ensure!(
        matches!(filter, None | Some("over" | "exact" | "under")),
        "status 須為 over、exact 或 under"
    );
    let rows = delimited_rows(&req.data, req.format.as_deref())?;
    let mut groups = BTreeMap::<&str, Amounts>::new();
    let mut total = Amounts::default();
    for (i, r) in rows.iter().enumerate() {
        let n = i + 1;
        ensure!(
            (3..=4).contains(&r.len()),
            "第 {n} 列需要項目、預算、實支，可附已承諾未付金額"
        );
        let name = r[0].trim();
        ensure!(
            !name.is_empty() && name.len() <= 128 && !name.chars().any(char::is_control),
            "第 {n} 列的項目須為 1 到 128 位元組的單行文字"
        );
        // 上限 4096 列，每欄最多 11 位數（含兩位小數），合計可用 i64 表示。
        let amount = |j: usize| {
            decimal(&r[j], 2)
                .map(|v| v as i64)
                .with_context(|| format!("第 {n} 列第 {} 欄請填非負金額，最多兩位小數", j + 1))
        };
        let row = Amounts {
            budget: amount(1)?,
            actual: amount(2)?,
            committed: if r.len() == 4 { amount(3)? } else { 0 },
        };
        groups.entry(name).or_default().add(row);
        total.add(row);
    }
    let mut summary = total.report();
    summary["groups"] = json!(groups.len());
    let mut count = 0;
    let mut deficit = 0;
    let mut entries = Vec::with_capacity(groups.len());
    for (name, v) in groups {
        if v.remaining() < 0 {
            count += 1;
            deficit -= v.remaining();
        }
        if filter.is_none_or(|s| s == v.status()) {
            entries.push((name, v));
        }
    }
    summary["over_count"] = json!(count);
    summary["over_amount"] = json!(money(deficit));
    entries.sort_unstable_by_key(|&(name, v)| (v.remaining(), name));
    let mut result = page(entries, req.offset, req.limit.unwrap_or(20), |name, v| {
        let mut item = v.report();
        item["name"] = json!(name);
        item
    })?;
    result["summary"] = summary;
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn aggregate_before_filter() {
        let out =
            budget(r#"{"data":"甲,0,0.01\n 甲,0.01,0\n乙,0,0,1\n丙,32,1.00","status":"over"}"#)
                .unwrap();
        assert_eq!(out["groups"], 1);
        assert_eq!(out["items"][0]["utilization"], Value::Null);
        assert_eq!(out["summary"]["remaining"], "30.00");
        assert_eq!(out["summary"]["over_amount"], "1.00");
        assert_eq!(out["summary"]["groups"], 3);
        assert_eq!(
            budget(r#"{"data":"甲,32,1"}"#).unwrap()["summary"]["utilization"],
            "3.13"
        );
    }
}
