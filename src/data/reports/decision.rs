//! 方案評比。以固定端點換算加權分數，必要條件只看原始量測值。
use super::MAX_INPUT;
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeSet;

pub(crate) const ID: &str = "office.decision-matrix";
pub(crate) const HELP: &str = r#"方案評比。request 為 JSON 字串，例如 {"criteria":"品質\t60\t60\t100\t80\n延遲\t40\t900\t100\t500","rows":"甲\t92\t300\n乙\t99\t550"}。criteria 每行是指標名稱、正權重、零分值、滿分值、可省略的必要門檻。滿分值較小表示越低越好且需 ≤ 門檻，反之需 ≥ 門檻。rows 每行是方案名稱及依序對應的原始數值。兩表皆用 Tab 分欄不含標題，亦可傳二維字串陣列。最多 10 項指標、256 個方案，數字最多 9 位整數與 4 位小數。單項線性換算至 0–100 後按權重加總，items.points 依指標順序列出加權貢獻，blocked 為未達標指標。只有合格方案有名次。並列或無人合格時 winner 為 null，leaders 為第一名人數。eligible_only 僅篩選明細。limit 預設 20，最多 50，以 next_offset 接續 offset。"#;

const MAX_METRICS: usize = 10;
const MAX_ROWS: usize = 256;
const HUNDRED: u128 = 100_000_000; // 單項分數保留六位小數

#[derive(Deserialize)]
#[serde(untagged)]
enum Table {
    Text(String),
    Cells(Vec<Vec<String>>),
}

impl Table {
    fn text(self, max: usize) -> Result<String> {
        match self {
            Self::Text(s) => Ok(s),
            Self::Cells(rows) => {
                ensure!(rows.len() <= max, "表格最多 {max} 行");
                let mut result = String::new();
                for (i, cells) in rows.iter().enumerate() {
                    ensure!(
                        !cells.is_empty()
                            && cells.iter().all(|s| !s.contains(['\t', '\r', '\n']))
                            && cells.iter().any(|s| !s.trim().is_empty()),
                        "第 {} 行有空列或欄內換行、定位字元",
                        i + 1
                    );
                    if i > 0 {
                        result.push('\n');
                    }
                    for (j, value) in cells.iter().enumerate() {
                        if j > 0 {
                            result.push('\t');
                        }
                        result.push_str(value);
                    }
                }
                Ok(result)
            }
        }
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    criteria: Table,
    rows: Table,
    #[serde(default)]
    eligible_only: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

fn number(raw: &str) -> Result<i64> {
    let (sign, digits) = raw.strip_prefix('-').map_or((1, raw), |s| (-1, s));
    ensure!(!digits.starts_with(char::is_whitespace), "數值格式錯誤");
    Ok(sign * decimal(digits, 4)? as i64)
}

fn valid_name<'a>(names: &mut BTreeSet<&'a str>, name: &'a str) -> bool {
    !name.is_empty()
        && name.len() <= 64
        && !name.chars().any(char::is_control)
        && names.insert(name)
}

struct Metric<'a> {
    name: &'a str,
    weight: u128,
    zero: i64,
    full: i64,
    threshold: Option<i64>,
}

impl Metric<'_> {
    fn evaluate(&self, raw: i64) -> (u128, bool) {
        let gain = if self.full > self.zero {
            raw - self.zero
        } else {
            self.zero - raw
        };
        let range = self.full.abs_diff(self.zero) as u128;
        let value = (gain.max(0) as u128).min(range);
        let pass = self.threshold.is_none_or(|t| {
            if self.full > self.zero {
                raw >= t
            } else {
                raw <= t
            }
        });
        ((value * HUNDRED + range / 2) / range * self.weight, pass)
    }
}

struct Candidate<'a> {
    row: usize,
    name: &'a str,
    values: Vec<&'a str>,
    score: u128,
    failures: u16,
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "輸入超過 64 KiB");
    let req: Request =
        serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("方案評比參數無效"))?;
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "每頁請選 1 至 50 筆");
    let input = req.criteria.text(MAX_METRICS)?;
    let rows = req.rows.text(MAX_ROWS)?;
    let mut names = BTreeSet::new();
    let mut metrics = Vec::new();
    let mut weight = 0u128;
    let mut labels = 0;
    for (i, line) in input
        .lines()
        .enumerate()
        .filter(|(_, l)| !l.trim().is_empty())
    {
        let row = i + 1;
        ensure!(metrics.len() < MAX_METRICS, "最多 10 項指標");
        let mut fields = line.split('\t').map(str::trim);
        let name = fields.next().unwrap();
        ensure!(
            valid_name(&mut names, name),
            "指標第 {row} 行名稱缺漏、重複或超過 64 位元組"
        );
        let w = decimal(fields.next().unwrap_or_default(), 4)
            .with_context(|| format!("指標第 {row} 行權重無效"))?;
        ensure!(w > 0, "指標第 {row} 行權重須大於零");
        let zero = number(fields.next().unwrap_or_default())
            .with_context(|| format!("指標第 {row} 行零分值無效"))?;
        let full = number(fields.next().unwrap_or_default())
            .with_context(|| format!("指標第 {row} 行滿分值無效"))?;
        ensure!(zero != full, "指標第 {row} 行的零分值與滿分值不可相同");
        let threshold = fields
            .next()
            .filter(|v| !v.is_empty())
            .map(number)
            .transpose()
            .with_context(|| format!("指標第 {row} 行門檻無效"))?;
        ensure!(fields.next().is_none(), "指標第 {row} 行應為四至五欄");
        metrics.push(Metric {
            name,
            weight: w,
            zero,
            full,
            threshold,
        });
        labels += name.len();
        weight += w;
    }
    ensure!(!metrics.is_empty(), "至少需要一項指標");
    // 數值上限 10^13，10 項加權總分小於 10^22，使用 u128 避免浮點同分誤差。
    let scale = weight * 100;
    let score = |sum: u128| (sum + scale / 2) / scale;
    let mut candidates = Vec::new();
    names.clear();
    for (i, line) in rows
        .lines()
        .enumerate()
        .filter(|(_, l)| !l.trim().is_empty())
    {
        let row = i + 1;
        ensure!(candidates.len() < MAX_ROWS, "最多 256 個方案");
        let mut fields = line.split('\t').map(str::trim);
        let name = fields.next().unwrap();
        ensure!(
            valid_name(&mut names, name),
            "方案第 {row} 行名稱缺漏、重複或超過 64 位元組"
        );
        let mut sum = 0;
        let mut failures = 0;
        let mut values = Vec::with_capacity(metrics.len());
        for (j, metric) in metrics.iter().enumerate() {
            let text = fields.next().unwrap_or_default();
            let value =
                number(text).with_context(|| format!("方案第 {row} 行第 {} 項數值無效", j + 1))?;
            let (points, pass) = metric.evaluate(value);
            sum += points;
            if !pass {
                failures |= 1 << j;
            }
            values.push(text);
        }
        ensure!(fields.next().is_none(), "方案第 {row} 行欄位過多");
        candidates.push(Candidate {
            row,
            name,
            values,
            score: score(sum),
            failures,
        });
    }
    let total = candidates.len();
    ensure!(total > 0, "至少需要一個方案");
    candidates.sort_unstable_by_key(|c| (c.failures != 0, std::cmp::Reverse(c.score), c.row));
    let eligible = candidates.partition_point(|c| c.failures == 0);
    let best = candidates[..eligible].first();
    let leaders = candidates[..eligible]
        .iter()
        .take_while(|c| c.score == candidates[0].score)
        .count();
    let groups = if req.eligible_only { eligible } else { total };
    ensure!(req.offset <= groups, "起點超出結果範圍");
    // 名稱最壞需雙倍 JSON 跳脫空間，為摘要與通道留空間。分頁前只保留原值切片和失敗位元。
    let page_size = limit.min(14 * 1024 / (268 + 2 * labels + 36 * metrics.len()));
    let end = groups.min(req.offset + page_size);
    let mut items = Vec::with_capacity(end - req.offset);
    let mut rank = 0;
    for (i, c) in candidates[..end].iter().enumerate() {
        if i == 0 || candidates[i - 1].score != c.score {
            rank = i + 1;
        }
        if i < req.offset {
            continue;
        }
        let mut blocked = Vec::new();
        let mut points = Vec::with_capacity(metrics.len());
        for (j, metric) in metrics.iter().enumerate() {
            if c.failures & (1 << j) != 0 {
                blocked.push(metric.name);
            }
            points.push(fixed(score(metric.evaluate(number(c.values[j])?).0), 4));
        }
        items.push(
            json!({"name":c.name,"row":c.row,"rank":(c.failures==0).then_some(rank),
            "score":fixed(c.score,4),"values":c.values,"points":points,"blocked":blocked}),
        );
    }
    Ok(
        json!({"total":total,"eligible":eligible,"rejected":total-eligible,
        "leaders":leaders,"winner":(leaders==1).then_some(candidates[0].name),"best_score":best.map(|c| fixed(c.score,4)),
        "criteria":metrics.iter().map(|m|m.name).collect::<Vec<_>>(),
        "groups":groups,"offset":req.offset,"page_size":page_size,"next_offset":(end<groups).then_some(end),"items":items}),
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rank_only_eligible_and_preserve_ties_across_pages() -> Result<()> {
        let mut req = json!({"criteria":"升\t1\t-1\t1\t0\n降\t3\t5\t2\t5",
            "rows":"未達\t-0.0001\t1\n甲\t1\t4\n乙\t2\t4\n丙\t0\t5","limit":1});
        let page = calculate(&req.to_string())?;
        assert_eq!(page["leaders"], 2);
        assert!(page["winner"].is_null());
        assert_eq!(page["best_score"], "50.0000");
        assert_eq!(page["items"][0]["points"], json!(["25.0000", "25.0000"]));
        for (offset, (name, rank)) in [
            ("甲", Some(1)),
            ("乙", Some(1)),
            ("丙", Some(3)),
            ("未達", None),
        ]
        .into_iter()
        .enumerate()
        {
            req["offset"] = json!(offset);
            let item = &calculate(&req.to_string())?["items"][0];
            assert_eq!(item["name"], name);
            assert_eq!(item["rank"], json!(rank));
        }
        req["rows"] = json!([["另案", "-1", "9"]]);
        req["offset"] = json!(0);
        let page = calculate(&req.to_string())?;
        assert_eq!(page["items"][0]["blocked"], json!(["升", "降"]));
        assert!(page["winner"].is_null() && page["best_score"].is_null());
        req["eligible_only"] = json!(true);
        let page = calculate(&req.to_string())?;
        assert_eq!(page["groups"], 0);
        assert!(page["next_offset"].is_null());
        Ok(())
    }

    #[test]
    fn bounded_pages_for_escaped_names_and_maximum_values() -> Result<()> {
        let name = |i| format!("{i:03}{}", "\\".repeat(61));
        for count in [1, 3, 10] {
            let criteria = (0..count)
                .map(|i| {
                    format!(
                        "{}\t999999999.9999\t999999999.9999\t-999999999.9998\t-999999999.9999",
                        name(i)
                    )
                })
                .collect::<Vec<_>>()
                .join("\n");
            let rows = (0..160)
                .map(|i| format!("{}{}", name(i), "\t-999999999.9998".repeat(count)))
                .collect::<Vec<_>>()
                .join("\n");
            let mut req = json!({"criteria":criteria,"rows":rows,"limit":50});
            let mut next = 0;
            loop {
                req["offset"] = json!(next);
                let page = calculate(&req.to_string())?;
                assert!(page.to_string().len() + 37 <= 16384);
                assert_eq!(page["items"][0]["row"], next + 1);
                assert_eq!(page["items"][0]["score"], "100.0000");
                assert_eq!(page["eligible"], 0);
                next += page["items"].as_array().unwrap().len();
                if page["next_offset"].is_null() {
                    break;
                }
                assert_eq!(page["next_offset"], next);
            }
            assert_eq!(next, 160);
        }
        Ok(())
    }
}
