//! 以指定的牆上時間預覽五欄 cron。僅計算日期，不讀取或執行工作。
use anyhow::{Context, Result, bail, ensure};
use chrono::{Datelike, NaiveDateTime, Timelike};
use serde_json::{Value, json};

pub(crate) const ID: &str = "development.cron-preview";
const MONTHS: &str = "JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC";
const DAYS: &str = "SUN MON TUE WED THU FRI SAT";

fn field(text: &str, min: u32, max: u32, names: &str) -> Result<u64> {
    let number = |s: &str| -> Result<u32> {
        ensure!(
            !s.is_empty() && s.bytes().all(|c| c.is_ascii_digit()),
            "請輸入數字"
        );
        Ok(s.parse()?)
    };
    let value = |s: &str| -> Result<u32> {
        let n = match names
            .split_ascii_whitespace()
            .position(|v| v.eq_ignore_ascii_case(s))
        {
            Some(i) => min + i as u32,
            None => number(s)?,
        };
        ensure!((min..=max).contains(&n), "超出範圍 {min}–{max}");
        Ok(n)
    };
    let mut bits = 0;
    for part in text.split(',') {
        let (range, step) = match part.split_once('/') {
            Some((range, s)) => (range, number(s)?),
            None => (part, 1),
        };
        ensure!((1..=max - min + 1).contains(&step), "間隔超出欄位範圍");
        let (a, b) = if range == "*" {
            (min, max)
        } else if let Some((left, right)) = range.split_once('-') {
            (value(left)?, value(right)?)
        } else {
            ensure!(!part.contains('/'), "間隔須搭配星號或範圍");
            let n = value(range)?;
            (n, n)
        };
        ensure!(a <= b, "範圍須由小到大");
        for n in (a..=b).step_by(step as usize) {
            bits |= 1u64 << n;
        }
    }
    Ok(bits)
}

fn slots(mut bits: u64, previous: bool) -> impl Iterator<Item = u32> {
    std::iter::from_fn(move || {
        if bits == 0 {
            return None;
        }
        let n = if previous {
            63 - bits.leading_zeros()
        } else {
            bits.trailing_zeros()
        };
        bits &= !(1u64 << n);
        Some(n)
    })
}

pub(crate) fn preview(expression: &str, after: &str, count: &str) -> Result<Value> {
    let start = NaiveDateTime::parse_from_str(after, "%Y-%m-%dT%H:%M")
        .context("起點須為 YYYY-MM-DDTHH:MM")?;
    ensure!(
        (1..=9999).contains(&start.year()) && start.format("%Y-%m-%dT%H:%M").to_string() == after,
        "起點須為 YYYY-MM-DDTHH:MM"
    );
    let previous = count.starts_with('-');
    let count = count.strip_prefix('-').unwrap_or(count);
    ensure!(
        !count.is_empty() && count.bytes().all(|c| c.is_ascii_digit()),
        "筆數須為 1 至 32 或 -1 至 -32"
    );
    let count = count.parse::<usize>()?;
    ensure!((1..=32).contains(&count), "筆數須為 1 至 32 或 -1 至 -32");
    // 一個公曆週期已含全部星期與閏年組合。
    let (rule, either, runs) = occurrences(expression, start, count, 146097, previous)?;
    Ok(
        json!({"expression":rule,"after":after,"runs":runs,"complete":runs.len()==count,"day_match":if either {"or"}else{"and"}}),
    )
}

// 監視器每次最多讀取 256 項工作。只找第一筆，限制無效日期的掃描成本。
#[cfg(any(target_os = "linux", test))]
pub(crate) fn next_local(expression: &str, start: NaiveDateTime) -> Option<String> {
    let (_, _, mut runs) = occurrences(expression, start, 1, 8 * 366, false).ok()?;
    runs.pop()
}

fn occurrences(
    expression: &str,
    start: NaiveDateTime,
    count: usize,
    days: usize,
    previous: bool,
) -> Result<(String, bool, Vec<String>)> {
    ensure!(
        expression.is_ascii() && expression.len() <= 256,
        "排程限 256 個半形字元"
    );
    let expression = match expression.trim() {
        "@hourly" => "0 * * * *",
        "@daily" | "@midnight" => "0 0 * * *",
        "@weekly" => "0 0 * * 0",
        "@monthly" => "0 0 1 * *",
        "@yearly" | "@annually" => "0 0 1 1 *",
        s => s,
    };
    let fields: Vec<_> = expression.split_ascii_whitespace().collect();
    let [minute, hour, day, month, weekday] = fields.as_slice() else {
        bail!("請只提供五欄排程，不含指令")
    };
    let minutes = field(minute, 0, 59, "").context("分鐘欄無效")?;
    let hours = field(hour, 0, 23, "").context("小時欄無效")?;
    let dates = field(day, 1, 31, "").context("日期欄無效")?;
    let months = field(month, 1, 12, MONTHS).context("月份欄無效")?;
    let weekdays = field(weekday, 0, 7, DAYS).context("星期欄無效")?;
    let either = !day.starts_with('*') && !weekday.starts_with('*');
    let mut runs = Vec::with_capacity(count);
    let mut date = start.date();
    'dates: for _ in 0..days {
        let dow = date.weekday().num_days_from_sunday();
        let d = dates & (1 << date.day()) != 0;
        let w = weekdays & (1 << dow) != 0 || (dow == 0 && weekdays & (1 << 7) != 0);
        if months & (1 << date.month()) != 0 && if either { d || w } else { d && w } {
            for h in slots(hours, previous) {
                for m in slots(minutes, previous) {
                    if date == start.date() {
                        let pivot = (start.hour(), start.minute());
                        if (h, m) == pivot || ((h, m) < pivot) != previous {
                            continue;
                        }
                    }
                    runs.push(format!("{date}T{h:02}:{m:02}"));
                    if runs.len() == count {
                        break 'dates;
                    }
                }
            }
        }
        date = if previous {
            date.pred_opt()
        } else {
            date.succ_opt()
        }
        .unwrap();
        if !(1..=9999).contains(&date.year()) {
            break;
        }
    }
    Ok((fields.join(" "), either, runs))
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[s] if s=="--help" || s=="-h") {
        println!(
            "agenticos --cron-preview '0 9 * * MON-FRI' 2026-12-16T08:00 [筆數]\n正數往後、負數往前，起點不計，最近的排程時刻排在前面。預設 8 筆，最多 32 筆。按輸入的鐘面時間計算，未套用夏令時間。"
        );
        return Ok(());
    }
    ensure!(
        (2..=3).contains(&args.len()),
        "請提供排程、起點和選填筆數，詳見 --cron-preview --help"
    );
    println!(
        "{}",
        preview(&args[0], &args[1], args.get(2).map_or("8", String::as_str))?
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn day_rules_and_boundaries() -> Result<()> {
        for (expr, start, expected) in [
            (
                "0 8 1 * fri",
                "2026-12-31T08:00",
                ["2027-01-01T08:00", "2027-01-08T08:00"],
            ),
            (
                "0 8 1 * mon",
                "2026-12-31T08:00",
                ["2027-01-01T08:00", "2027-01-04T08:00"],
            ),
            (
                "*/20 6-9/3 * * 0,7",
                "2026-12-20T06:40",
                ["2026-12-20T09:00", "2026-12-20T09:20"],
            ),
            (
                "30 23 29 FEB *",
                "2096-02-29T23:30",
                ["2104-02-29T23:30", "2108-02-29T23:30"],
            ),
        ] {
            assert_eq!(preview(expr, start, "2")?["runs"], json!(expected));
        }
        assert_eq!(
            preview("@daily", "9999-12-31T23:59", "1")?["complete"],
            false
        );
        assert_eq!(
            preview("0 0 31 APR *", "2026-01-01T00:00", "1")?["runs"],
            json!([])
        );
        Ok(())
    }
    #[test]
    fn invalid_schedule() {
        for s in [
            "* * * *",
            "* * * * * command",
            "*/0 * * * *",
            "60 0 * * *",
            "0 0 * foo *",
            "0 0 * * 5-1",
            "0 0 0 * *",
            "0 0 * * 8",
            "@reboot",
        ] {
            assert!(preview(s, "2026-01-01T00:00", "1").is_err(), "{s}");
        }
    }
}
