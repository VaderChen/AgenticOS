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
    query(expression, None, after, count)
}

pub(crate) fn query(
    expression: &str,
    other: Option<&str>,
    after: &str,
    count: &str,
) -> Result<Value> {
    let (start, count, previous) = parameters(after, count)?;
    let rule = parse(expression)?;
    let second = other.map(parse).transpose().context("第二條排程無效")?;
    let runs = occurrences(&rule, second.as_ref(), start, count, 146098, previous);
    let mut result = json!({"expression":rule.expression,"after":after,"runs":runs,"complete":runs.len()==count,"day_match":rule.mode()});
    if let Some(second) = second {
        result["other"] = json!(second.expression);
        result["other_day_match"] = json!(second.mode());
    }
    Ok(result)
}

#[cfg(any(target_os = "linux", test))]
pub(crate) fn next_local(expression: &str, start: NaiveDateTime) -> Option<String> {
    occurrences(&parse(expression).ok()?, None, start, 1, 8 * 366, false).pop()
}

struct Rule {
    expression: String,
    minutes: u64,
    hours: u64,
    dates: u64,
    months: u64,
    weekdays: u64,
    either: bool,
}
impl Rule {
    fn mode(&self) -> &'static str {
        if self.either { "or" } else { "and" }
    }
    fn matches_day(&self, date: chrono::NaiveDate) -> bool {
        let dow = date.weekday().num_days_from_sunday();
        let d = self.dates & (1 << date.day()) != 0;
        let w = self.weekdays & (1 << dow) != 0 || (dow == 0 && self.weekdays & (1 << 7) != 0);
        if self.either { d || w } else { d && w }
    }
}
fn parse(expression: &str) -> Result<Rule> {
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
    Ok(Rule {
        expression: fields.join(" "),
        minutes,
        hours,
        dates,
        months,
        weekdays,
        either,
    })
}

fn occurrences(
    rule: &Rule,
    other: Option<&Rule>,
    start: NaiveDateTime,
    count: usize,
    days: usize,
    previous: bool,
) -> Vec<String> {
    let second = other.unwrap_or(rule);
    let minutes = rule.minutes & second.minutes;
    let hours = rule.hours & second.hours;
    let months = rule.months & second.months;
    if minutes == 0 || hours == 0 || months == 0 {
        return Vec::new();
    }
    let mut runs = Vec::with_capacity(count);
    let mut date = start.date();
    // 若整個公曆週期連同起點當天的另一半都無匹配，即可停止。
    // 找到首筆後仍可跨週期補齊罕見的閏日與星期組合。
    'dates: for i in 0.. {
        if i >= days && runs.is_empty() {
            break;
        }
        if months & (1 << date.month()) != 0
            && rule.matches_day(date)
            && other.is_none_or(|r| r.matches_day(date))
        {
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
    runs
}

fn parameters(after: &str, count: &str) -> Result<(NaiveDateTime, usize, bool)> {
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
    Ok((start, count, previous))
}

fn duration(text: &str) -> Result<i32> {
    ensure!(
        text.bytes().all(|b| b.is_ascii_digit()),
        "執行分鐘數須為 1 至 1440 的整數"
    );
    let value = text
        .parse::<i32>()
        .context("執行分鐘數須為 1 至 1440 的整數")?;
    ensure!(
        (1..=1440).contains(&value),
        "執行分鐘數須為 1 至 1440 的整數"
    );
    Ok(value)
}

// 每個重疊起點只列一次。若同一工作有多個執行個體，最近一次的結束時間最晚。
#[derive(Clone, Copy)]
struct Conflict {
    first: i32,
    second: i32,
    minutes: i32,
}

fn daily_conflicts(
    times: &[Vec<i32>; 2],
    lengths: [i32; 2],
    mask: usize,
    previous: bool,
) -> Vec<Conflict> {
    let mut last = [-1440; 2];
    let mut index = [0; 2];
    for k in 0..2 {
        if mask & (4 << k) != 0 {
            last[k] = times[k].last().unwrap() - 1440;
        }
        if mask & (1 << k) == 0 {
            index[k] = times[k].len()
        }
    }
    let mut out = Vec::new();
    loop {
        let start = (0..2).filter_map(|k| times[k].get(index[k]).copied()).min();
        let Some(start) = start else { break };
        for k in 0..2 {
            if times[k].get(index[k]) == Some(&start) {
                last[k] = start;
                index[k] += 1;
            }
        }
        let minutes = (last[0] + lengths[0]).min(last[1] + lengths[1]) - start;
        if minutes > 0 {
            out.push(Conflict {
                first: last[0],
                second: last[1],
                minutes,
            });
        }
    }
    if previous {
        out.reverse()
    }
    out
}

pub(crate) fn windows(
    expression: &str,
    other: &str,
    after: &str,
    count: &str,
    minutes: &str,
    other_minutes: &str,
) -> Result<Value> {
    use chrono::TimeDelta;
    let (start, count, previous) = parameters(after, count)?;
    let first = parse(expression)?;
    let second = parse(other).context("第二條排程無效")?;
    let lengths = [duration(minutes)?, duration(other_minutes)?];
    let times = [&first, &second].map(|r| {
        slots(r.hours, false)
            .flat_map(|h| slots(r.minutes, false).map(move |m| (60 * h + m) as i32))
            .collect::<Vec<_>>()
    });
    let active = |date: chrono::NaiveDate| {
        let matches = |r: &Rule| r.months & (1 << date.month()) != 0 && r.matches_day(date);
        usize::from(matches(&first)) + 2 * usize::from(matches(&second))
    };
    // 最長一天，因此日期只影響今日及昨日兩組旗標。相同組合共用掃描結果。
    let mut cache: [Option<Vec<Conflict>>; 16] = Default::default();
    let mut date = start.date();
    let mut runs = Vec::with_capacity(count);
    let mut conflicts = Vec::with_capacity(count);
    'days: for i in 0.. {
        if !(1..=9999).contains(&date.year()) || (i >= 146098 && runs.is_empty()) {
            break;
        }
        let today = active(date);
        if today != 0 {
            let yesterday = if date == chrono::NaiveDate::from_ymd_opt(1, 1, 1).unwrap() {
                0
            } else {
                active(date.pred_opt().unwrap())
            };
            let mask = today | (yesterday << 2);
            let candidates =
                cache[mask].get_or_insert_with(|| daily_conflicts(&times, lengths, mask, previous));
            let midnight = date.and_hms_opt(0, 0, 0).unwrap();
            let timestamp = |m: i32| midnight + TimeDelta::minutes(i64::from(m));
            let format = |m: i32| timestamp(m).format("%Y-%m-%dT%H:%M").to_string();
            for hit in candidates.iter() {
                let later = hit.first.max(hit.second);
                let at = timestamp(later);
                if at == start || (at < start) != previous {
                    continue;
                }
                runs.push(format(later));
                conflicts.push(json!({"first":format(hit.first),"second":format(hit.second),"overlap_minutes":hit.minutes}));
                if runs.len() == count {
                    break 'days;
                }
            }
        }
        date = if previous {
            date.pred_opt()
        } else {
            date.succ_opt()
        }
        .unwrap();
    }
    Ok(
        json!({"expression":first.expression,"other":second.expression,"minutes":lengths[0],"other_minutes":lengths[1],"after":after,"complete":runs.len()==count,"runs":runs,"conflicts":conflicts}),
    )
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[s] if s=="--help" || s=="-h") {
        println!(
            "agenticos --cron-preview '0 9 * * MON-FRI' 2026-12-16T08:00 [筆數] [--with 第二條排程 [--minutes 分鐘數 第二條分鐘數]]\n加上 --with 僅列出同一分鐘啟動的時刻。另加 --minutes 可比對執行期間，每項 1 至 1440 分鐘。正數往後、負數往前，起點不計，最近的排程時刻排在前面。預設 8 筆，最多 32 筆。按輸入的鐘面時間計算，未套用夏令時間。"
        );
        return Ok(());
    }
    let (args, lengths) = match args {
        [args @ .., flag, a, b] if flag == "--minutes" => (args, Some((a, b))),
        _ => (args, None),
    };
    let (args, other) = match args {
        [args @ .., flag, second] if flag == "--with" => (args, Some(second.as_str())),
        _ => (args, None),
    };
    ensure!(
        (2..=3).contains(&args.len()),
        "請提供排程、起點和選填筆數，詳見 --cron-preview --help"
    );
    let count = args.get(2).map_or("8", String::as_str);
    let result = if let Some((a, b)) = lengths {
        windows(
            &args[0],
            other.context("--minutes 需要 --with 第二條排程")?,
            &args[1],
            count,
            a,
            b,
        )?
    } else {
        query(&args[0], other, &args[1], count)?
    };
    println!("{result}");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn execution_windows() -> Result<()> {
        let run = |a, b, after, n, m, k| windows(a, b, after, n, m, k);
        let pivot = "2026-01-01T00:00";
        let year = run(
            "55 23 31 DEC *",
            "0 0 1 JAN *",
            "2025-12-31T23:58",
            "1",
            "10",
            "15",
        )?;
        assert_eq!(year["runs"][0], pivot);
        assert_eq!(year["conflicts"][0]["overlap_minutes"], 5);
        let dense = run("*/5 * * * *", "*/3 * * * *", pivot, "-4", "10", "6")?;
        assert_eq!(
            dense["runs"],
            json!([
                "2025-12-31T23:57",
                "2025-12-31T23:55",
                "2025-12-31T23:54",
                "2025-12-31T23:51"
            ])
        );
        assert_eq!(dense["conflicts"][0]["first"], "2025-12-31T23:55");
        let edge = run(
            "59 23 * * *",
            "1 0 * * *",
            "0001-01-01T00:00",
            "1",
            "1440",
            "1",
        )?;
        assert_eq!(edge["runs"][0], "0001-01-02T00:01");
        assert_eq!(
            run("@daily", "@hourly", "9999-12-31T23:00", "1", "1440", "60")?["complete"],
            false
        );
        let mixed = run("0 9 1 * MON", "15 9 * * FRI", pivot, "2", "15", "60")?;
        assert_eq!(mixed["runs"], json!([]));
        let regular = query("*/5 * * * *", Some("*/3 * * * *"), pivot, "32")?;
        assert_eq!(
            run("*/5 * * * *", "*/3 * * * *", pivot, "32", "1", "1")?["runs"],
            regular["runs"]
        );
        Ok(())
    }

    #[test]
    fn common_starts() -> Result<()> {
        let start = "2026-12-31T08:00";
        let both = |a, b, n| query(a, Some(b), start, n);
        let x = both("0 8 1 * MON", "0 8 * * FRI", "2")?;
        assert_eq!(x["runs"], json!(["2027-01-01T08:00", "2027-10-01T08:00"]));
        assert_eq!(x["day_match"], "or");
        assert_eq!(x["other_day_match"], "and");
        assert_eq!(
            both("0 8 * * 7", "0 8 * * SUN", "-1")?["runs"][0],
            "2026-12-27T08:00"
        );
        assert_eq!(both("@daily", "30 * * * *", "1")?["runs"], json!([]));
        assert_eq!(both("@daily", "0 0 30 FEB *", "1")?["complete"], false);
        assert_eq!(both("0 0 29 FEB *", "0 0 * * MON", "32")?["complete"], true);
        assert!(both("@daily", "@reboot", "1").is_err());
        Ok(())
    }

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
