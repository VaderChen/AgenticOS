//! 今日總覽只讀取已原子發布的各來源快照，並以可見資料和篩選條件核對續頁。
use super::{Event, conflict_ids, habits, inventory, lending, load, occasions, tasks, validate_event};
use anyhow::{Result, ensure};
use chrono::NaiveDate;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{collections::HashSet, path::Path};

const PAGE: usize = 8;

#[derive(Clone, Copy, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "snake_case")]
enum Source {
    Calendar,
    Tasks,
    Occasions,
    Habits,
    Lending,
    Inventory,
}

#[derive(Default, Clone, Copy, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    All,
    Today,
    Overdue,
    Upcoming,
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum Operation {
    DaybookQuery,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    #[serde(rename = "op")]
    _op: Operation,
    days: Option<u32>,
    source: Option<Source>,
    #[serde(default)]
    text: String,
    #[serde(default)]
    view: View,
    date: Option<NaiveDate>,
    revision: Option<String>,
    #[serde(default)]
    offset: usize,
}

#[derive(Serialize)]
pub(super) struct Item {
    pub id: String,
    pub date: NaiveDate,
    pub title: String,
    #[serde(flatten)]
    pub details: Details,
}

#[derive(Serialize)]
#[serde(tag = "source", rename_all = "snake_case")]
pub(super) enum Details {
    Calendar {
        time: String,
        end: String,
        overlap: bool,
    },
    Tasks {
        list: String,
        important: bool,
    },
    Occasions,
    Habits,
    Lending {
        direction: &'static str,
        person: String,
        remaining: u32,
        unit: String,
    },
    Inventory {
        location: String,
        lot: String,
        quantity: u32,
        unit: String,
    },
}

impl Item {
    fn fields(&self) -> [&str; 4] {
        let (a, b, c) = match &self.details {
            Details::Calendar { time, end, .. } => (time.as_str(), end.as_str(), ""),
            Details::Habits | Details::Occasions => ("", "", ""),
            Details::Tasks { list, .. } => (list.as_str(), "", ""),
            Details::Lending { person, unit, .. } => (person.as_str(), unit.as_str(), ""),
            Details::Inventory {
                location,
                lot,
                unit,
                ..
            } => (location.as_str(), lot.as_str(), unit.as_str()),
        };
        [&self.title, a, b, c]
    }

    fn rank(&self, today: NaiveDate) -> (u8, NaiveDate, u8, &str) {
        let period = match self.date.cmp(&today) {
            std::cmp::Ordering::Equal => 0,
            std::cmp::Ordering::Less => 1,
            std::cmp::Ordering::Greater => 2,
        };
        let (priority, time) = match &self.details {
            Details::Calendar { time, .. } => (0, time.as_str()),
            Details::Tasks { important, .. } => (if *important { 1 } else { 2 }, ""),
            Details::Lending { .. } => (3, ""),
            Details::Inventory { .. } => (4, ""),
            Details::Habits => (5, ""),
            Details::Occasions => (6, ""),
        };
        (period, self.date, priority, time)
    }
}

fn calendar(dir: &Path, today: NaiveDate, end: NaiveDate) -> Result<Vec<Item>> {
    let mut events: Vec<Event> = load(&dir.join("calendar.json"))?;
    for event in &mut events {
        validate_event(event)?;
    }
    let (start, stop) = (today.to_string(), end.to_string());
    events.retain(|e| start <= e.date && e.date <= stop);
    // 先算整日衝突，即使搜尋只命中其中一場仍須提示。
    let (_, overlaps) = conflict_ids(&events);
    events
        .into_iter()
        .map(|e| {
            let overlap = overlaps.contains(&e.id);
            Ok(Item {
                id: e.id,
                title: e.title,
                date: e.date.parse()?,
                details: Details::Calendar {
                    time: e.time,
                    end: e.end,
                    overlap,
                },
            })
        })
        .collect()
}

fn read(source: Source, dir: &Path, today: NaiveDate, end: NaiveDate) -> Result<Vec<Item>> {
    let rows = match source {
        Source::Calendar => calendar(dir, today, end)?,
        Source::Tasks => tasks::daybook(dir)?,
        Source::Lending => lending::daybook(dir)?,
        Source::Occasions => occasions::daybook(dir, today, end)?,
        Source::Habits => habits::daybook(dir, today, end)?,
        Source::Inventory => inventory::daybook(dir)?,
    };
    let mut ids = HashSet::new();
    for item in &rows {
        ensure!(
            ids.insert((&item.id, (source == Source::Habits).then_some(item.date)))
                && uuid::Uuid::parse_str(&item.id).is_ok()
                && !item.title.trim().is_empty()
                && item
                    .fields()
                    .iter()
                    .all(|s| s.len() <= 480 && !s.chars().any(char::is_control)),
            "總覽來源資料無效"
        );
    }
    Ok(rows)
}

pub(super) fn execute(dir: &Path, input: &Value) -> Result<Value> {
    let req: Request = serde_json::from_value(input.clone())?;
    let days = req.days.unwrap_or(7);
    ensure!((1..=31).contains(&days), "請選擇 1 到 31 天");
    ensure!(
        req.text.len() <= 160 && !req.text.chars().any(char::is_control),
        "搜尋文字無效"
    );
    ensure!(
        req.offset == 0 || req.revision.is_some(),
        "續頁需要 revision"
    );
    let text = req.text.trim().to_lowercase();
    let today = chrono::Local::now().date_naive();
    let end = today + chrono::Days::new(u64::from(days - 1));
    let mut items = Vec::new();
    let mut unavailable = Vec::new();
    for source in [
        Source::Calendar,
        Source::Tasks,
        Source::Lending,
        Source::Inventory,
        Source::Habits,
        Source::Occasions,
    ] {
        if req.source.is_some_and(|s| s != source) {
            continue;
        }
        match read(source, dir, today, end) {
            Ok(rows) => items.extend(rows.into_iter().filter(|row| {
                row.date <= end
                    && (text.is_empty()
                        || row
                            .fields()
                            .iter()
                            .any(|s| s.to_lowercase().contains(&text)))
            })),
            Err(_) => unavailable.push(source),
        }
    }
    // 只雜湊本次可見欄位，避免回傳未選來源的版本或由私人備註引起翻頁中斷。
    let mut hash = Sha256::new();
    serde_json::to_writer(
        &mut hash,
        &(
            today,
            end,
            req.source,
            req.view,
            req.date,
            text,
            &items,
            &unavailable,
        ),
    )?;
    let revision = format!("{:x}", hash.finalize());
    if req.revision.as_ref().is_some_and(|r| r != &revision) {
        return Ok(json!({"error":"daybook_changed"}));
    }

    if let Some(date) = req.date {
        ensure!(
            req.view == View::All && (today..=end).contains(&date),
            "指定日期須在期間內，且不可搭配其他檢視"
        );
    }
    let mut periods = vec![0usize; days as usize];
    let mut overdue = 0;
    let all = items.len();
    items.retain(|item| {
        let delta = (item.date - today).num_days();
        if delta < 0 {
            overdue += 1
        } else {
            periods[delta as usize] += 1
        }
        match req.view {
            View::All => req.date.is_none_or(|date| item.date == date),
            View::Overdue => delta < 0,
            View::Today => delta == 0,
            View::Upcoming => delta > 0,
        }
    });
    let total = items.len();
    let offset = req.offset;
    ensure!(offset <= total, "頁面超出範圍");
    // 只排序當頁，並以原始順序穩定處理同一時間的多筆事件。
    let mut order: Vec<_> = items.iter().enumerate().collect();
    let compare = |a: &(usize, &Item), b: &(usize, &Item)| {
        (a.1.rank(today), a.0).cmp(&(b.1.rank(today), b.0))
    };
    let stop = (offset + PAGE).min(total);
    if stop < total {
        order.select_nth_unstable_by(stop, compare);
    }
    let rows = &mut order[..stop];
    if offset > 0 && offset < stop {
        rows.select_nth_unstable_by(offset, compare);
    }
    rows[offset..].sort_unstable_by(compare);
    let page: Vec<_> = rows[offset..].iter().map(|(_, item)| item).collect();
    Ok(json!({
        "today":today,"end":end,"revision":revision,"unavailable":unavailable,
        "counts":{"all":all,"overdue":overdue,"today":periods[0],"upcoming":all-overdue-periods[0]},
        "daily":periods,"total":total,"offset":offset,"prev_offset":(offset>0).then_some(offset.saturating_sub(PAGE)),
        "next_offset":(stop<total).then_some(stop),"items":page
    }))
}
