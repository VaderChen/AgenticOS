//! 以工作日序號計算最早與最晚開工日。每項任務的結束序號不含當天。
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, Days, NaiveDate};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::{HashMap, VecDeque},
    io::{self, Read},
};

pub(crate) const ID: &str = "office.gantt";
pub(crate) const HELP: &str = r#"專案甘特圖與關鍵路徑。request 為 JSON 字串，例如 {"start":"2026-12-18","rows":"A\t規劃\t2\nB\t測試\t3\tA","weekdays":true}。無標題 TSV 每列為 ID、名稱、天數（1–365）、選填前置 ID（逗號分隔）。最多 64 項、8 KiB。預設跳過週末，不扣國定假日，前置完成後下一工作日開始。回傳完工日、總工期、各項起迄日、可延後天數及關鍵任務。依輸入順序每頁 16 項，next_offset 非空時帶回 offset 取得下一頁。不執行任務。"#;
const MAX: usize = 8192;
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    start: String,
    rows: String,
    weekdays: Option<bool>,
    #[serde(default)]
    offset: usize,
}
struct Task<'a> {
    id: &'a str,
    name: &'a str,
    duration: u32,
    requires: Vec<&'a str>,
}
fn date(start: NaiveDate, n: u32, weekdays: bool) -> Result<NaiveDate> {
    let days = if weekdays {
        n + 2 * ((start.weekday().num_days_from_monday() + n) / 5)
    } else {
        n
    };
    let result = start
        .checked_add_days(Days::new(days.into()))
        .context("日期超出範圍")?;
    ensure!(result.year() <= 9999, "日期超出範圍");
    Ok(result)
}
pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= MAX, "輸入上限為 8 KiB");
    let req: Request = serde_json::from_str(input)?;
    let weekdays = req.weekdays.unwrap_or(true);
    let mut start =
        NaiveDate::parse_from_str(&req.start, "%Y-%m-%d").context("請使用 YYYY-MM-DD")?;
    ensure!(
        start.year() > 0 && start.to_string() == req.start,
        "請使用 YYYY-MM-DD"
    );
    if weekdays && start.weekday().num_days_from_monday() >= 5 {
        start = date(start, 7 - start.weekday().num_days_from_monday(), false)?;
    }
    let mut tasks = Vec::new();
    let mut ids = HashMap::new();
    for (i, line) in req.rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        let row = i + 1;
        ensure!(tasks.len() < 64, "最多 64 項任務");
        let fields: Vec<_> = line.split('\t').map(str::trim).collect();
        ensure!((3..=4).contains(&fields.len()), "第 {row} 列需要 3 或 4 欄");
        let (id, name, d) = (fields[0], fields[1], fields[2]);
        ensure!(
            (1..=16).contains(&id.len())
                && id.as_bytes()[0].is_ascii_alphanumeric()
                && id
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_-.".contains(&b)),
            "第 {row} 列 ID 無效"
        );
        ensure!(ids.insert(id, tasks.len()).is_none(), "第 {row} 列 ID 重複");
        ensure!(
            !name.is_empty() && name.len() <= 96 && !name.chars().any(char::is_control),
            "第 {row} 列名稱無效"
        );
        let duration = d.parse::<u32>().unwrap_or(0);
        ensure!(
            (1..=365).contains(&duration) && d.bytes().all(|b| b.is_ascii_digit()),
            "第 {row} 列工期無效"
        );
        let mut requires = Vec::new();
        if let Some(list) = fields.get(3).filter(|x| !x.is_empty()) {
            for dep in list.split(',').map(str::trim) {
                ensure!(
                    !dep.is_empty() && !requires.contains(&dep),
                    "第 {row} 列前置項目空白或重複"
                );
                requires.push(dep);
            }
        }
        tasks.push(Task {
            id,
            name,
            duration,
            requires,
        });
    }
    let n = tasks.len();
    ensure!(n > 0 && req.offset < n, "請檢查任務清單與分頁位置");
    let mut next = vec![Vec::new(); n];
    let mut degree = Vec::new();
    let mut ready = VecDeque::new();
    for (i, t) in tasks.iter().enumerate() {
        degree.push(t.requires.len());
        if t.requires.is_empty() {
            ready.push_back(i);
        }
        for dep in &t.requires {
            let source = *ids
                .get(dep)
                .with_context(|| format!("{} 的前置任務不存在", t.id))?;
            next[source].push(i);
        }
    }
    let mut early = vec![0; n];
    let mut order = Vec::new();
    let mut length = 0;
    while let Some(i) = ready.pop_front() {
        order.push(i);
        let finish = early[i] + tasks[i].duration;
        length = length.max(finish);
        for &j in &next[i] {
            early[j] = early[j].max(finish);
            degree[j] -= 1;
            if degree[j] == 0 {
                ready.push_back(j);
            }
        }
    }
    ensure!(order.len() == n, "任務相依關係有循環");
    let mut late = vec![length; n];
    for &i in order.iter().rev() {
        late[i] = next[i].iter().map(|&j| late[j]).min().unwrap_or(length) - tasks[i].duration;
    }
    let end = (req.offset + 16).min(n);
    let mut items = Vec::new();
    for i in req.offset..end {
        let t = &tasks[i];
        items.push(json!({"id":t.id,"name":t.name,"days":t.duration,
   "start":date(start,early[i],weekdays)?.to_string(),"finish":date(start,early[i]+t.duration-1,weekdays)?.to_string(),
   "slack":late[i]-early[i],"critical":early[i]==late[i]}));
    }
    Ok(
        json!({"start":start.to_string(),"finish":date(start,length-1,weekdays)?.to_string(),
 "weekdays":weekdays,"days":length,"count":n,"critical_count":(0..n).filter(|&i|early[i]==late[i]).count(),
 "tasks":items,"next_offset":(end<n).then_some(end)}),
    )
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut text = String::new();
    match args.first().map(String::as_str) {
        Some("--help" | "-h") => {
            println!("agenticos --project-schedule [JSON|-]\n{HELP}");
            return Ok(());
        }
        None | Some("-") => {
            io::stdin().take(MAX as u64 + 1).read_to_string(&mut text)?;
        }
        Some(value) => text.push_str(value),
    }
    println!("{}", calculate(&text)?);
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    fn plan(rows: &str) -> Result<Value> {
        calculate(&json!({"start":"2028-02-26","rows":rows}).to_string())
    }
    #[test]
    fn branches_and_leap_day() {
        let p = plan("D\t整合\t1\tB,C\nA\t開始\t2\nB\t長\t4\tA\nC\t短\t1\tA\nE\t其他\t1").unwrap();
        assert_eq!(p["start"], "2028-02-28");
        assert_eq!(p["tasks"][1]["finish"], "2028-02-29");
        assert_eq!(p["finish"], "2028-03-07");
        assert_eq!(p["critical_count"], 3);
        assert_eq!(p["tasks"][3]["slack"], 3);
        assert_eq!(p["tasks"][4]["slack"], 6);
    }
    #[test]
    fn invalid_graphs() {
        for rows in [
            "A\ta\t1\tA",
            "A\ta\t2\tC",
            "A\ta\t1\tB\nB\tb\t2\tA",
            "A\ta\t1\nA\tb\t2",
            "A\ta\t1\nB\tb\t2\tA,A",
            "A\ta\t0",
            "A\ta\t+2",
        ] {
            assert!(plan(rows).is_err());
        }
    }
    #[test]
    fn page_keeps_full_dependencies() {
        let rows = (1..=17)
            .map(|i| {
                format!(
                    "{i}\t工作\t1\t{}",
                    if i == 1 {
                        String::new()
                    } else {
                        (i - 1).to_string()
                    }
                )
            })
            .collect::<Vec<_>>()
            .join("\n");
        let first = plan(&rows).unwrap();
        assert_eq!(first["next_offset"], 16);
        let last =
            calculate(&json!({"start":"2028-02-26","rows":rows,"offset":16}).to_string()).unwrap();
        assert_eq!(last["tasks"][0]["finish"], first["finish"]);
        assert!(last["next_offset"].is_null());
    }
}
