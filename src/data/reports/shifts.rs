//! 同一地點的班表採當地鐘面時間，沿班次起訖切段，重複排班不重複計人。
use super::{MAX_INPUT, date};
use anyhow::{Context, Result, ensure};
use chrono::{NaiveDateTime, NaiveTime};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};

pub(crate) const ID: &str = "office.shift-plan";
pub(crate) const HELP: &str = r#"團隊排班表，檢查缺人、跨夜與重複排班。request 為 JSON 字串，例如 {"start":"2028-02-29T22:00","end":"2028-03-01T06:00","minimum":2,"rows":"小林\t2028-02-29T22:00\t2028-03-01T06:00"}。同一地點，日期時間 YYYY-MM-DDTHH:MM，起訖相隔最多 31 日。minimum 為每時段最少人數 1 至 128。rows 每行姓名、開始、結束，以 Tab 分隔，不含欄名，最多 128 班。跨夜須寫次日日期。按起訖切段，同名只算一人，items 的 rows 和 conflicts 是原始行號（從 1 開始）。short_minutes 缺人分鐘，missing_person_minutes 缺口人分，conflict_minutes 重複排班分鐘。issues_only 為 true 只列異常，合計涵蓋整個查詢區間。limit 預設 20，最多 50，密集排班時依回覆容量縮小 page_size，以 next_offset 接續 offset。"#;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    start: String,
    end: String,
    minimum: usize,
    rows: String,
    #[serde(default)]
    issues_only: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

fn moment(text: &str) -> Result<NaiveDateTime> {
    ensure!(
        text.len() == 16 && text.is_ascii() && matches!(text.as_bytes()[10], b'T' | b' '),
        "日期時間須為 YYYY-MM-DDTHH:MM"
    );
    let clock = &text[11..];
    let time = NaiveTime::parse_from_str(clock, "%H:%M").context("時間無效")?;
    ensure!(time.format("%H:%M").to_string() == clock, "時間須為 HH:MM");
    Ok(date(&text[..10])?.and_time(time))
}

fn interval(start: &str, end: &str) -> Result<(NaiveDateTime, NaiveDateTime)> {
    let a = moment(start)?;
    let b = moment(end)?;
    ensure!(
        a < b && (b - a).num_minutes() <= 31 * 1440,
        "結束須晚於開始，最多 31 日"
    );
    Ok((a, b))
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "輸入超過 64 KiB");
    let req: Request = serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("排班參數無效"))?;
    let (start, end) = interval(&req.start, &req.end).context("請檢查排班區間")?;
    ensure!((1..=128).contains(&req.minimum), "最少人數須為 1 至 128");
    let mut events = BTreeMap::new();
    events.insert(start, Vec::new());
    events.insert(end, Vec::new());
    let mut shifts = 0;
    let mut included = 0;
    for (i, line) in req.rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        shifts += 1;
        ensure!(shifts <= 128, "最多 128 班");
        let row = i + 1;
        let mut fields = line.split('\t').map(str::trim);
        let name = fields.next().unwrap_or_default();
        let a = fields.next().unwrap_or_default();
        let b = fields.next().unwrap_or_default();
        ensure!(
            fields.next().is_none()
                && !name.is_empty()
                && name.chars().count() <= 48
                && !name.chars().any(char::is_control),
            "第 {row} 行須有三欄，姓名限 1 至 48 字"
        );
        let (a, b) = interval(a, b).with_context(|| format!("第 {row} 行請檢查起訖日期和時間"))?;
        let (a, b) = (a.max(start), b.min(end));
        if a >= b {
            continue;
        }
        included += 1;
        events.entry(a).or_default().push((row, name, true));
        events.entry(b).or_default().push((row, name, false));
    }
    let mut active = BTreeMap::<&str, BTreeSet<usize>>::new();
    // 先以同時在班的最大行數估計回覆上界。兩個行號陣列加上固定欄位，
    // 預留 1 KiB 給摘要和通道封裝，讓 16 KiB 的 Apple 通道也能逐頁取完。
    let mut concurrent = 0_usize;
    let mut peak = 0;
    let mut width = 1;
    for changes in events.values() {
        for &(row, _, enter) in changes {
            width = width.max(row.ilog10() as usize + 1);
            if enter {
                concurrent += 1
            } else {
                concurrent -= 1
            }
        }
        peak = peak.max(concurrent);
    }
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "每頁須為 1 至 50 筆");
    let page_size = limit.min(15 * 1024 / (160 + 2 * peak * (width + 1)));
    let mut groups = 0;
    let mut items = Vec::with_capacity(page_size);
    let (mut short, mut shortage, mut conflict, mut staffed) = (0, 0, 0, 0);
    let mut events = events.into_iter().peekable();
    while let Some((at, changes)) = events.next() {
        let Some(&(until, _)) = events.peek() else {
            break;
        };
        // 同一分鐘的到離班全部套用後才統計，交接點不會多算一班。
        for (row, name, enter) in changes {
            if enter {
                active.entry(name).or_default().insert(row);
            } else if let Some(rows) = active.get_mut(name) {
                rows.remove(&row);
                if rows.is_empty() {
                    active.remove(name);
                }
            }
        }
        let minutes = (until - at).num_minutes() as usize;
        let present = active.len();
        let missing = req.minimum.saturating_sub(present);
        let duplicate = active.values().any(|rows| rows.len() > 1);
        staffed += present * minutes;
        shortage += missing * minutes;
        if missing > 0 {
            short += minutes;
        }
        if duplicate {
            conflict += minutes;
        }
        if req.issues_only && !duplicate && missing == 0 {
            continue;
        }
        groups += 1;
        if groups <= req.offset || items.len() == page_size {
            continue;
        }
        let mut rows = Vec::new();
        let mut conflicts = Vec::new();
        for set in active.values() {
            rows.extend(set.iter().copied());
            if set.len() > 1 {
                conflicts.extend(set.iter().copied());
            }
        }
        rows.sort_unstable();
        conflicts.sort_unstable();
        items.push(json!({
            "start":at.format("%Y-%m-%dT%H:%M").to_string(),
            "end":until.format("%Y-%m-%dT%H:%M").to_string(),
            "minutes":minutes, "present":present, "missing":missing,
            "rows":rows, "conflicts":conflicts
        }));
    }
    ensure!(req.offset <= groups, "請核對 offset");
    let next = req.offset + items.len();
    Ok(json!({
        "groups":groups,"offset":req.offset,"page_size":page_size,
        "next_offset":(next<groups).then_some(next),"items":items,
        "shifts":shifts, "included":included,
        "short_minutes":short,"missing_person_minutes":shortage,
        "staffed_person_minutes":staffed,"conflict_minutes":conflict
    }))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn midnight_overlap_and_handoff() -> Result<()> {
        let req = json!({"start":"2028-02-29T22:00","end":"2028-03-01T02:00","minimum":2,
            "rows":"甲\t2028-02-29 20:00\t2028-03-01 00:00\n\n甲\t2028-02-29T23:00\t2028-03-01T01:00\n乙\t2028-03-01T00:00\t2028-03-01T04:00\n甲\t2028-03-01T01:00\t2028-03-01T02:00"});
        let output = calculate(&req.to_string())?;
        assert_eq!(output["groups"], 4);
        assert_eq!(output["short_minutes"], 120);
        assert_eq!(output["missing_person_minutes"], 120);
        assert_eq!(output["staffed_person_minutes"], 360);
        assert_eq!(output["conflict_minutes"], 60);
        assert_eq!(output["items"][1]["conflicts"], json!([1, 3]));
        assert_eq!(output["items"][3]["conflicts"], json!([]));
        Ok(())
    }
}
