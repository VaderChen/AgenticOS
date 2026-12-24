//! 名單依類別連續輪派，換類別時不重設組號，兼顧各類人數與每組總人數。
use super::{MAX_INPUT, label, page};
use anyhow::{Context, Result, ensure};
use rand::{SeedableRng, rngs::StdRng, seq::SliceRandom};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;

pub(crate) const ID: &str = "office.team-plan";
pub(crate) const HELP: &str = r#"活動分組。request 為 JSON 字串，例如 {"size":2,"rows":"小林\t設計\n小安\t設計\n小雨\t研發\n阿杰\t研發"}。rows 每行姓名、選填類別、選填出席狀態（in 或 out），Tab 分欄，無標題，最多 256 人。同名依原始行號區分。mode 為 teams（預設，size 指組數）或 capacity（size 指每組人數上限）。spread 預設 true，平均分散同類成員。seed 為 0 時依序，1 到 4294967295 可重現洗牌。teams 是組數，included 是出席人數，items 依組號排列，row 從 1 起算，缺席者排最後且 team 為 null。limit 預設 20，最多 50，以 next_offset 續查 offset。"#;

#[derive(Default, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Mode {
    #[default]
    Teams,
    Capacity,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    rows: String,
    size: usize,
    #[serde(default)]
    mode: Mode,
    #[serde(default = "spread_default")]
    spread: bool,
    #[serde(default)]
    seed: u32,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

fn spread_default() -> bool {
    true
}

struct Member<'a> {
    row: usize,
    name: &'a str,
    tag: &'a str,
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "分組資料上限 64 KiB");
    let req: Request = serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("分組參數無效"))?;
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "limit 須為 1 至 50");
    ensure!((1..=256).contains(&req.size), "組數或人數上限須為 1 至 256");
    let mut lookup = BTreeMap::new();
    let mut buckets: Vec<Vec<Member<'_>>> = Vec::new();
    let mut absent = Vec::new();
    let mut included = 0;
    let mut longest = 1;
    for (i, line) in req.rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        let row = i + 1;
        ensure!(included + absent.len() < 256, "第 {row} 行超過 256 人");
        let mut cols = line.split('\t');
        let name = label(cols.next().unwrap()).with_context(|| format!("第 {row} 行姓名無效"))?;
        ensure!(!name.is_empty(), "第 {row} 行缺少姓名");
        let tag =
            label(cols.next().unwrap_or("")).with_context(|| format!("第 {row} 行類別無效"))?;
        let attendance = cols.next().unwrap_or("").trim();
        ensure!(cols.next().is_none(), "第 {row} 行超過三欄");
        ensure!(
            matches!(attendance, "" | "in" | "out"),
            "第 {row} 行出席狀態須為 in 或 out"
        );
        // 單行文字已排除控制碼，引號與反斜線在 JSON 中至多佔兩倍長度。
        longest = longest.max(80 + 2 * (name.len() + tag.len()));
        let member = Member { row, name, tag };
        if attendance == "out" {
            absent.push(member);
        } else {
            let key = if req.spread { tag } else { "" };
            let index = *lookup.entry(key).or_insert_with(|| {
                buckets.push(Vec::new());
                buckets.len() - 1
            });
            buckets[index].push(member);
            included += 1;
        }
    }
    ensure!(included != 0, "請至少保留一位出席者");
    let teams = match req.mode {
        Mode::Teams => {
            ensure!(req.size <= included, "組數不能超過出席人數");
            req.size
        }
        Mode::Capacity => included.div_ceil(req.size),
    };
    if req.seed != 0 {
        let mut rng = StdRng::seed_from_u64(req.seed.into());
        buckets.shuffle(&mut rng);
        for bucket in &mut buckets {
            bucket.shuffle(&mut rng);
        }
    }
    let excluded = absent.len();
    let mut roster = Vec::with_capacity(included + excluded);
    for (i, person) in buckets.into_iter().flatten().enumerate() {
        roster.push((Some(i % teams + 1), person));
    }
    roster.sort_by_key(|(team, p)| (*team, p.row));
    roster.extend(absent.into_iter().map(|p| (None, p)));
    // 只為當頁建立 JSON，為 Apple 本機通道和摘要保留空間。
    let page_size = limit.min(14 * 1024 / longest);
    let mut out = page(
        roster,
        req.offset,
        page_size,
        |team, p| json!({"team":team,"row":p.row,"name":p.name,"tag":p.tag}),
    )?;
    out["page_size"] = json!(page_size);
    out["teams"] = json!(teams);
    out["included"] = json!(included);
    out["excluded"] = json!(excluded);
    out["smallest"] = json!(included / teams);
    out["largest"] = json!(included.div_ceil(teams));
    out["seed"] = json!(req.seed);
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn same_name_and_blank_lines_preserve_source_rows() {
        let request = json!({"size":2, "rows":"林\t乙\n\n張\t甲\n林\t乙\n李\t丙\tout\n陳\t甲"});
        let v = calculate(&request.to_string()).unwrap();
        assert_eq!(v["teams"], 2);
        assert_eq!(v["excluded"], 1);
        let items = v["items"].as_array().unwrap();
        assert_eq!(
            items
                .iter()
                .map(|p| p["row"].as_u64().unwrap())
                .collect::<Vec<_>>(),
            [1, 3, 4, 6, 5]
        );
        assert!(items[4]["team"].is_null());
    }

    #[test]
    fn balanced_across_all_team_counts() {
        let rows = (0..47)
            .map(|i| format!("人{i}\t{}", i * i % 13))
            .collect::<Vec<_>>()
            .join("\n");
        for size in 1..=47 {
            let request = json!({"size":size,"seed":823,"rows":rows,"limit":50});
            let out = calculate(&request.to_string()).unwrap();
            let mut counts = vec![vec![0; size]; 14];
            for p in out["items"].as_array().unwrap() {
                let t = p["team"].as_u64().unwrap() as usize - 1;
                counts[p["tag"].as_str().unwrap().parse::<usize>().unwrap()][t] += 1;
                counts[13][t] += 1;
            }
            for n in counts {
                assert!(n.iter().max().unwrap() - n.iter().min().unwrap() <= 1);
            }
        }
    }
}
