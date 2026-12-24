//! 單一幣別、同一基準日的未結清帳款。僅最後分頁才複製名稱與格式化金額。
use super::{MAX_INPUT, date, delimited_rows, page};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use chrono::NaiveDate;
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    cmp::Reverse,
    collections::{BTreeMap, HashSet},
};

pub(crate) const AGING: &str = "office.aging";
pub(crate) const AGING_HELP: &str = r#"整理同一幣別的應收或應付帳齡。request 是 JSON 字串，例如 {"as_of":"2026-12-31","data":"甲公司,A01,2026-12-10,900,200"}。每列為往來對象、單號、到期日、原額、選填已結清額（以基準日為準）。無標題列，金額最多兩位小數。format 為 csv 或 tsv。group 為 party（預設）或 invoice。bucket 可選 current、d1_30、d31_60、d61_90、d91_plus，只篩選 items。summary 與 buckets 涵蓋全表。當日到期不算逾期。limit 1 到 50，next_offset 可作下一頁 offset。"#;
const PERIODS: [&str; 5] = ["current", "d1_30", "d31_60", "d61_90", "d91_plus"];

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Input {
    as_of: String,
    data: String,
    format: Option<String>,
    group: Option<String>,
    bucket: Option<String>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

#[derive(Default, Clone, Copy)]
struct Open {
    count: usize,
    balance: u128,
    overdue: u128,
    earliest: Option<NaiveDate>,
}

fn amount(n: u128) -> String {
    fixed(n, 2)
}

impl Open {
    fn add(&mut self, balance: u128, due: NaiveDate, late: bool) {
        self.count += 1;
        self.balance += balance;
        if late {
            self.overdue += balance;
        }
        self.earliest = Some(self.earliest.map_or(due, |d| d.min(due)));
    }
    fn report(self, today: NaiveDate) -> Value {
        let days = self
            .earliest
            .map_or(0, |day| (today - day).num_days().max(0));
        json!({"open_count":self.count,"outstanding":amount(self.balance),"overdue":amount(self.overdue),
            "earliest_due":self.earliest.map(|day|day.to_string()),"max_days_overdue":days})
    }
}

fn label(s: &str, n: usize) -> Result<&str> {
    let s = s.trim();
    ensure!(
        !s.is_empty() && s.len() <= 128 && !s.chars().any(char::is_control),
        "第 {n} 列的往來對象與單號須為 1 到 128 位元組的單行文字"
    );
    Ok(s)
}

pub(crate) fn aging(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "請求上限 64 KiB");
    let req: Input = serde_json::from_str(raw).context("請填入 data 和 as_of 並核對帳齡選項")?;
    let today = date(&req.as_of).context("請核對基準日")?;
    let group = req.group.as_deref().unwrap_or("party");
    ensure!(
        matches!(group, "party" | "invoice"),
        "group 須為 party 或 invoice"
    );
    let filter = req.bucket.as_deref();
    ensure!(
        filter.is_none_or(|b| PERIODS.contains(&b)),
        "未知的帳齡範圍"
    );
    let rows = delimited_rows(&req.data, req.format.as_deref())?;
    let mut unique = HashSet::new();
    let mut groups = BTreeMap::<(&str, Option<&str>), Open>::new();
    let mut periods = [Open::default(); 5];
    let mut all = Open::default();
    let mut settled = 0u128;
    for (i, r) in rows.iter().enumerate() {
        let n = i + 1;
        ensure!(
            (4..=5).contains(&r.len()),
            "第 {n} 列需要往來對象、單號、到期日、原額，可附已結清額"
        );
        let party = label(&r[0], n)?;
        let id = label(&r[1], n)?;
        ensure!(unique.insert((party, id)), "第 {n} 列的往來對象與單號重複");
        let due =
            date(r[2].trim()).with_context(|| format!("第 {n} 列到期日無效，請使用 YYYY-MM-DD"))?;
        let original = decimal(&r[3], 2).with_context(|| format!("第 {n} 列原額無效"))?;
        let paid = match r.get(4).map(|s| s.trim()) {
            None | Some("") => 0,
            Some(s) => decimal(s, 2).with_context(|| format!("第 {n} 列已結清額無效"))?,
        };
        ensure!(
            original > 0 && paid <= original,
            "第 {n} 列原額須大於零，已結清額不可超過原額"
        );
        settled += paid;
        let balance = original - paid;
        if balance == 0 {
            continue;
        }
        let period = match (today - due).num_days() {
            ..=0 => 0,
            1..=30 => 1,
            31..=60 => 2,
            61..=90 => 3,
            _ => 4,
        };
        all.add(balance, due, period != 0);
        periods[period].add(balance, due, period != 0);
        if filter.is_none_or(|b| b == PERIODS[period]) {
            let key = (party, (group == "invoice").then_some(id));
            groups
                .entry(key)
                .or_default()
                .add(balance, due, period != 0);
        }
    }
    drop(unique);
    let mut groups: Vec<_> = groups.into_iter().collect();
    groups.sort_unstable_by_key(|(key, g)| {
        (Reverse(g.overdue), Reverse(g.balance), g.earliest, *key)
    });
    let mut output = page(
        groups,
        req.offset,
        req.limit.unwrap_or(20),
        |(name, id), g| {
            let mut item = g.report(today);
            item["name"] = json!(name);
            if let Some(id) = id {
                item["invoice"] = json!(id);
            }
            item
        },
    )?;
    output["summary"] = all.report(today);
    output["summary"]["settled_count"] = json!(rows.len() - all.count);
    output["summary"]["paid"] = json!(amount(settled));
    output["summary"]["billed"] = json!(amount(settled + all.balance));
    output["as_of"] = json!(req.as_of);
    output["group"] = json!(group);
    output["bucket"] = json!(filter);
    output["buckets"]=Value::Array(periods.iter().zip(PERIODS).map(|(stats,id)|
        json!({"id":id,"count":stats.count,"outstanding":amount(stats.balance)})).collect());
    Ok(output)
}
