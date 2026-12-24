//! 磁碟陣列的離線規劃。以千分之一位元組為中間單位，顯示時才捨入。
use crate::calc::fixed_decimal::{decimal, decimal_with_digits, fixed};
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.raid-capacity";
pub(crate) const HELP: &str = r#"離線比較 RAID 0、1、5、6、10 可用容量。request 為 JSON 字串，例如 {"size":"4","unit":"TB","drives":5,"spares":1}。單碟 size 為正數字串，最多三位小數，unit 為 GB、TB、GiB 或 TiB。drives 為本組顆數，含選填預留碟 spares，合計至少兩顆參與。混搭時可提供 additional 陣列，例如 [{"size":"8","drives":2,"spares":1}]，最多追加 15 組，共用 unit。每組 drives 含該組預留，合計上限 128 顆。以最小參與碟為基準，unused 為較大參與碟的未利用空間。預留碟不可小於基準。RAID 1 採全組鏡像，10 採雙碟配對。選填 parity_groups 指定 RAID 50、60 的等大分組數，至少兩組，參與碟須整除，每組至少三顆才有 RAID 50、四顆才有 RAID 60。選填 target 為相同單位的可用容量目標正數字串，整數最多 12 位、小數最多 3 位。各配置回傳 meets_target、shortfall 及 additional_drives。以最小參與碟大小增購、保留分組與預留顆數，總數不超過 128，無解時增購數為 null。未扣除格式化及系統開銷，不操作磁碟。"#;
const LIMIT: usize = 4096;
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    unit: String,
    target: Option<String>,
    parity_groups: Option<u8>,
    #[serde(default)]
    additional: Vec<Group>,
    size: String,
    drives: u8,
    #[serde(default)]
    spares: u8,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Group {
    size: String,
    drives: u8,
    #[serde(default)]
    spares: u8,
}
pub(crate) fn calculate(text: &str) -> Result<Value> {
    ensure!(text.len() <= LIMIT, "輸入超過 4 KiB");
    let req: Request = serde_json::from_str(text)?;
    let scale: u128 = match req.unit.as_str() {
        "GB" => 1_000_000_000,
        "TB" => 1_000_000_000_000,
        "GiB" => 1 << 30,
        "TiB" => 1 << 40,
        _ => anyhow::bail!("單位須為 GB、TB、GiB 或 TiB"),
    };
    let target = req
        .target
        .as_deref()
        .map(|s| decimal_with_digits(s, 3, 12))
        .transpose()?;
    ensure!(target != Some(0), "目標容量須大於零");
    ensure!(req.additional.len() <= 15, "最多 16 組磁碟");
    let first = Group {
        size: req.size,
        drives: req.drives,
        spares: req.spares,
    };
    let (mut raw, mut reserved) = (0u128, 0u128);
    let (mut total, mut n) = (0u8, 0u8);
    let (mut size, mut smallest_spare) = (u128::MAX, u128::MAX);
    for group in std::iter::once(&first).chain(&req.additional) {
        let disk = decimal(&group.size, 3)?;
        ensure!(disk > 0, "單碟容量須大於零");
        ensure!(
            (1..=128 - total).contains(&group.drives) && group.spares <= group.drives,
            "每組至少一顆、預留不可超過該組顆數，總數最多 128 顆"
        );
        let active = group.drives - group.spares;
        total += group.drives;
        n += active;
        raw += disk * u128::from(group.drives);
        reserved += disk * u128::from(group.spares);
        if active > 0 {
            size = size.min(disk);
        }
        if group.spares > 0 {
            smallest_spare = smallest_spare.min(disk);
        }
    }
    ensure!(n >= 2, "扣除預留碟後至少兩顆");
    ensure!(smallest_spare >= size, "預留碟容量不可小於最小參與碟");
    let capacity = |count: u8| fixed(size * u128::from(count), 3);
    let mut levels = Vec::new();
    let level_info = |level: u8, data: u8| {
        let tib = (size * u128::from(data) * scale + (1 << 39)) >> 40;
        let mut row = json!({"level":level,"usable":capacity(data),"usable_tib":fixed(tib,3),
            "redundancy":capacity(n-data),"data_drives":data});
        if let Some(goal) = target {
            let gap = goal.saturating_sub(size * u128::from(data));
            // 每增加一批磁碟，可多用幾顆的容量。分組固定時須對每組同時擴充。
            let (batch, gain) = match level {
                1 => (1, 0),
                10 => (2, 1),
                50 | 60 => {
                    let groups = u128::from(req.parity_groups.unwrap());
                    (groups, groups)
                }
                _ => (1, 1),
            };
            let extra = if gap == 0 {
                Some(0)
            } else if gain == 0 {
                None
            } else {
                let needed = gap.div_ceil(size * gain) * batch;
                (needed <= u128::from(128 - total)).then_some(needed)
            };
            row["meets_target"] = json!(gap == 0);
            row["shortfall"] = json!(fixed(gap, 3));
            row["additional_drives"] = json!(extra);
        }
        row
    };
    for (level, min) in [(0, 2), (1, 2), (5, 3), (6, 4), (10, 4)] {
        if n < min || (level == 10 && n % 2 != 0) {
            continue;
        }
        let data = match level {
            0 => n,
            1 => 1,
            5 => n - 1,
            6 => n - 2,
            _ => n / 2,
        };
        levels.push(level_info(level, data));
    }
    if let Some(groups) = req.parity_groups {
        ensure!(
            groups >= 2 && n % groups == 0 && n / groups >= 3,
            "RAID 50 或 60 須將參與碟均分為至少兩組，每組至少三顆"
        );
        let members = n / groups;
        for (level, parity) in [(50, 1), (60, 2)] {
            if members >= parity + 2 {
                let mut row = level_info(level, n - groups * parity);
                row["parity_groups"] = json!(groups);
                row["drives_per_group"] = json!(members);
                levels.push(row);
            }
        }
    }
    let mut result = json!({"unit":req.unit,"raw":fixed(raw,3),"reserved":fixed(reserved,3),
        "active_drives":n,"levels":levels});
    if let Some(goal) = target {
        result["target"] = json!(fixed(goal, 3));
    }
    if !req.additional.is_empty() {
        result["member_size"] = json!(fixed(size, 3));
        result["unused"] = json!(fixed(raw - reserved - size * u128::from(n), 3));
    }
    Ok(result)
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --raid-capacity [JSON|-]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn minimum_expansion_matches_enumerated_arrays() {
        for n in 2..=127u64 {
            let groups = (2..=n / 3).rev().find(|g| n % g == 0);
            for goal in [1, 3125, 3126, 12500, 18751, 97000, 396875, 396876] {
                let request = json!({"size":"3.125","unit":"TiB","drives":n+1,"spares":1,
                    "parity_groups":groups,"target":fixed(goal,3)});
                let report = calculate(&request.to_string()).unwrap();
                for row in report["levels"].as_array().unwrap() {
                    let level = row["level"].as_u64().unwrap();
                    let expected = (n..=127).find_map(|k| {
                        let usable = match level {
                            0 => k,
                            1 => 1,
                            5 => k - 1,
                            6 => k - 2,
                            10 if k % 2 == 0 => k / 2,
                            50 | 60 if k % groups.unwrap() == 0 => {
                                let g = groups.unwrap();
                                (k / g - if level == 50 { 1 } else { 2 }) * g
                            }
                            _ => return None,
                        };
                        (u128::from(usable) * 3125 >= goal).then_some(k - n)
                    });
                    assert_eq!(row["additional_drives"], json!(expected), "{request} {row}");
                    assert_eq!(row["meets_target"], expected == Some(0));
                }
            }
        }
    }
}
