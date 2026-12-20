//! 按本地日曆記錄習慣。排程按生效日保存，改期或暫停不重寫過去的打卡。
use super::{load, save};
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, Days, NaiveDate};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{collections::HashSet, fs::File, path::Path};
use uuid::Uuid;

const PAGE: usize = 6;
const MAX_ITEMS: usize = 512;
const MAX_RECORDS: usize = 100_000;

#[derive(Serialize, Deserialize, Clone)]
#[serde(deny_unknown_fields)]
struct Plan {
    from: NaiveDate,
    weekdays: Vec<u8>,
    paused: bool,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Habit {
    id: String,
    name: String,
    daybook: bool,
    plans: Vec<Plan>,
    marks: Vec<NaiveDate>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Book {
    revision: String,
    items: Vec<Habit>,
}
impl Default for Book {
    fn default() -> Self {
        Self {
            revision: "empty".into(),
            items: vec![],
        }
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Fields {
    name: Option<String>,
    weekdays: Option<Vec<u8>>,
    start: Option<NaiveDate>,
    daybook: Option<bool>,
    paused: Option<bool>,
}

#[derive(Deserialize, Default, Clone, Copy)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    Active,
    Today,
    Paused,
    All,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, tag = "op", rename_all = "snake_case")]
enum Request {
    HabitQuery {
        revision: Option<String>,
        today: Option<NaiveDate>,
        week: Option<NaiveDate>,
        #[serde(default)]
        view: View,
        #[serde(default)]
        offset: usize,
        #[serde(default)]
        text: String,
        anchor_id: Option<String>,
    },
    HabitCreate {
        revision: String,
        item: Fields,
    },
    HabitUpdate {
        revision: String,
        id: String,
        item: Fields,
    },
    HabitMark {
        revision: String,
        id: String,
        date: NaiveDate,
        done: bool,
    },
    HabitDelete {
        revision: String,
        id: String,
    },
}

fn valid_days(days: &[u8]) -> bool {
    !days.is_empty()
        && days.iter().all(|n| (1..=7).contains(n))
        && days.windows(2).all(|w| w[0] < w[1])
}
fn valid_text(s: &str) -> bool {
    s.len() <= 160 && !s.chars().any(char::is_control)
}
fn monday(day: NaiveDate) -> Result<NaiveDate> {
    ensure!((1..=9999).contains(&day.year()), "日期超出範圍");
    let first = day - Days::new(day.weekday().num_days_from_monday().into());
    ensure!((first + Days::new(6)).year() <= 9999, "日期超出範圍");
    Ok(first)
}
impl Plan {
    fn includes(&self, date: NaiveDate) -> bool {
        !self.paused
            && self
                .weekdays
                .contains(&(date.weekday().number_from_monday() as u8))
    }
}

impl Habit {
    fn latest(&self) -> &Plan {
        self.plans.last().unwrap()
    }
    fn scheduled(&self, date: NaiveDate) -> bool {
        let end = self.plans.partition_point(|p| p.from <= date);
        end > 0 && self.plans[end - 1].includes(date)
    }
    fn done(&self, date: NaiveDate) -> bool {
        self.marks.binary_search(&date).is_ok()
    }

    // 反查上一次預定日。每段有效排程最多看七天，跳過整段暫停期。
    fn previous(&self, mut before: NaiveDate) -> Option<NaiveDate> {
        let n = self.plans.partition_point(|p| p.from < before);
        for plan in self.plans[..n].iter().rev() {
            if !plan.paused {
                for i in 1..=7 {
                    let d = before - Days::new(i);
                    if d < plan.from {
                        break;
                    }
                    if plan.includes(d) {
                        return Some(d);
                    }
                }
            }
            before = plan.from;
        }
        None
    }
    fn streaks(&self, today: NaiveDate) -> (usize, usize) {
        let (mut last, mut current, mut best) = (None, 0, 0);
        for &date in self.marks.iter().take_while(|&&date| date <= today) {
            current = if last == self.previous(date) {
                current + 1
            } else {
                1
            };
            best = best.max(current);
            last = Some(date);
        }
        // 今天仍可打卡，直到明天才會因漏掉今天而中斷。
        if last != Some(today) && last != self.previous(today) {
            current = 0
        }
        (current, best)
    }
    fn update(&mut self, f: Fields, today: NaiveDate) -> Result<()> {
        ensure!(f.start.is_none(), "開始日期只可在新增時設定");
        if let Some(name) = f.name {
            ensure!(
                valid_text(&name) && !name.trim().is_empty(),
                "請填名稱，最多 160 位元組"
            );
            self.name = name.trim().into();
        }
        if let Some(show) = f.daybook {
            self.daybook = show
        }
        if f.weekdays.is_some() || f.paused.is_some() {
            let latest = self.latest();
            let mut days = f.weekdays.unwrap_or_else(|| latest.weekdays.clone());
            days.sort_unstable();
            ensure!(valid_days(&days), "請選擇週一至週日，不可重複");
            let paused = f.paused.unwrap_or(latest.paused);
            if days != latest.weekdays || paused != latest.paused {
                let from = if self.done(today) {
                    today + Days::new(1)
                } else {
                    today
                };
                ensure!(
                    self.marks.last().is_none_or(|&d| d < from)
                        && latest.from <= today + Days::new(1),
                    "請核對本機日期"
                );
                self.plans.retain(|p| p.from < from);
                if self
                    .plans
                    .last()
                    .is_none_or(|p| p.weekdays != days || p.paused != paused)
                {
                    self.plans.push(Plan {
                        from,
                        weekdays: days,
                        paused,
                    });
                }
            }
        }
        Ok(())
    }
    fn row(&self, week: NaiveDate, today: NaiveDate) -> Value {
        let plan = self.latest();
        let (streak, best) = self.streaks(today);
        let days: Vec<_> = (0..7)
            .map(|n| {
                let day = week + Days::new(n);
                if !self.scheduled(day) {
                    "off"
                } else if self.done(day) {
                    "done"
                } else if day > today {
                    "future"
                } else if day == today {
                    "due"
                } else {
                    "missed"
                }
            })
            .collect();
        json!({"id":self.id,"name":self.name,"start":self.plans[0].from,"weekdays":plan.weekdays,
          "paused":plan.paused,"effective":plan.from,"daybook":self.daybook,"days":days,
          "streak":streak,"best":best,"completed":self.marks.len(),"last":self.marks.last()})
    }
}

fn read_book(dir: &Path) -> Result<Book> {
    let book: Book = load(&dir.join("habits.json"))?;
    let mut ids = HashSet::new();
    ensure!(
        book.items.len() <= MAX_ITEMS
            && (Uuid::parse_str(&book.revision).is_ok()
                || (book.revision == "empty" && book.items.is_empty())),
        "習慣資料版本無效"
    );
    ensure!(book.size() <= MAX_RECORDS, "習慣紀錄超過上限");
    for h in &book.items {
        ensure!(
            ids.insert(&h.id)
                && Uuid::parse_str(&h.id).is_ok()
                && valid_text(&h.name)
                && !h.name.trim().is_empty()
                && !h.plans.is_empty()
                && h.plans
                    .iter()
                    .all(|p| (1..=9999).contains(&p.from.year()) && valid_days(&p.weekdays))
                && h.plans.windows(2).all(|p| p[0].from < p[1].from)
                && h.marks.windows(2).all(|d| d[0] < d[1])
                && h.marks.iter().all(|&d| h.scheduled(d) && d.year() <= 9999),
            "習慣資料有誤，保留原檔"
        );
    }
    Ok(book)
}

impl Book {
    fn size(&self) -> usize {
        self.items
            .iter()
            .map(|h| h.marks.len() + h.plans.len())
            .sum()
    }
    fn index(&self, id: &str) -> Result<usize> {
        self.items
            .iter()
            .position(|h| h.id == id)
            .context("找不到習慣")
    }
    fn handle(&mut self, request: Request, today: NaiveDate) -> Result<Value> {
        use Request::*;
        let expected = match &request {
            HabitQuery {
                revision,
                today: stamp,
                offset,
                ..
            } => {
                ensure!(
                    *offset == 0 || (stamp.is_some() && revision.is_some()),
                    "續頁須提供版本和日期"
                );
                if stamp.is_some_and(|d| d != today) {
                    return Ok(json!({"error":"habits_changed"}));
                }
                revision.as_ref()
            }
            HabitCreate { revision, .. }
            | HabitMark { revision, .. }
            | HabitUpdate { revision, .. }
            | HabitDelete { revision, .. } => Some(revision),
        };
        if expected.is_some_and(|v| v != &self.revision) {
            return Ok(json!({"error":"habits_changed"}));
        }
        let mut changed = true;
        let mut out = match request {
            HabitQuery {
                week,
                view,
                text,
                offset,
                anchor_id,
                ..
            } => {
                changed = false;
                ensure!(valid_text(&text), "搜尋文字過長");
                let text = text.trim().to_lowercase();
                let first = monday(week.unwrap_or(today))?;
                let (mut active, mut paused, mut due, mut done) = (0, 0, 0, 0);
                let rows: Vec<_> = self
                    .items
                    .iter()
                    .filter(|h| {
                        if !text.is_empty() && !h.name.to_lowercase().contains(&text) {
                            return false;
                        }
                        let on = h.scheduled(today);
                        if on {
                            due += 1;
                            if h.done(today) {
                                done += 1
                            }
                        }
                        if h.latest().paused {
                            paused += 1
                        } else {
                            active += 1
                        }
                        match view {
                            View::All => true,
                            View::Today => on,
                            View::Paused => h.latest().paused,
                            View::Active => !h.latest().paused,
                        }
                    })
                    .collect();
                let total = rows.len();
                let offset = anchor_id
                    .as_ref()
                    .and_then(|id| rows.iter().position(|h| &h.id == id))
                    .map_or(offset, |n| n / PAGE * PAGE);
                ensure!(offset <= total, "頁面超出範圍");
                let items: Vec<_> = rows[offset..]
                    .iter()
                    .take(PAGE)
                    .map(|h| h.row(first, today))
                    .collect();
                json!({"week":first,"page_size":PAGE,"total":total,"offset":offset,
                  "next_offset":(offset+PAGE<total).then_some(offset+PAGE),
                  "counts":{"active":active,"paused":paused,"due":due,"done":done},"items":items})
            }
            HabitCreate { mut item, .. } => {
                ensure!(self.items.len() < MAX_ITEMS, "習慣已達上限");
                ensure!(item.name.is_some(), "請填習慣名稱");
                let from = item.start.take().unwrap_or(today);
                ensure!(from.year() >= 1 && from <= today, "開始日期不能晚於今天");
                let mut weekdays = item.weekdays.take().unwrap_or_else(|| (1..=7).collect());
                weekdays.sort_unstable();
                ensure!(valid_days(&weekdays), "請選擇週一至週日，不可重複");
                let mut h = Habit {
                    id: Uuid::new_v4().to_string(),
                    name: String::new(),
                    daybook: false,
                    marks: vec![],
                    plans: vec![Plan {
                        from,
                        weekdays,
                        paused: item.paused.take().unwrap_or(false),
                    }],
                };
                h.update(item, today)?;
                self.items.push(h);
                json!({"item":self.items.last().unwrap().row(monday(today)?,today)})
            }
            HabitUpdate { id, item, .. } => {
                let i = self.index(&id)?;
                let h = &mut self.items[i];
                ensure!(
                    item.name.is_some()
                        || item.weekdays.is_some()
                        || item.paused.is_some()
                        || item.daybook.is_some(),
                    "請指定要更新的欄位"
                );
                h.update(item, today)?;
                json!({"item":h.row(monday(today)?,today)})
            }
            HabitMark { id, date, done, .. } => {
                let i = self.index(&id)?;
                let h = &mut self.items[i];
                ensure!(
                    date <= today && h.scheduled(date),
                    "只能登記今天或過去有排定的日期"
                );
                match (h.marks.binary_search(&date), done) {
                    (Ok(n), false) => {
                        h.marks.remove(n);
                    }
                    (Err(n), true) => h.marks.insert(n, date),
                    _ => changed = false,
                }
                json!({"item":h.row(monday(date)?,today),"week":monday(date)?,"changed":changed})
            }
            HabitDelete { id, .. } => {
                let i = self.index(&id)?;
                self.items.remove(i);
                json!({"deleted":id})
            }
        };
        if changed {
            ensure!(self.size() <= MAX_RECORDS, "習慣紀錄已達上限");
            self.revision = Uuid::new_v4().to_string();
        }
        out["revision"] = json!(self.revision);
        out["today"] = json!(today);
        Ok(out)
    }
}

pub(super) fn execute(dir: &Path, input: &Value) -> Result<Value> {
    let req: Request = serde_json::from_value(input.clone())?;
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("habits.lock"))?;
    lock.try_lock().context("習慣追蹤忙碌中，請重試")?;
    let mut book = read_book(dir)?;
    let old = book.revision.clone();
    let out = book.handle(req, chrono::Local::now().date_naive())?;
    if book.revision != old {
        save(&dir.join("habits.json"), &book)?
    }
    Ok(out)
}

pub(super) fn daybook(
    dir: &Path,
    today: NaiveDate,
    end: NaiveDate,
) -> Result<Vec<super::daybook::Item>> {
    use super::daybook::{Details, Item};
    let mut rows = Vec::new();
    for h in read_book(dir)?.items.into_iter().filter(|h| h.daybook) {
        for date in today.iter_days().take_while(|&d| d <= end) {
            if h.scheduled(date) && !h.done(date) {
                rows.push(Item {
                    id: h.id.clone(),
                    title: h.name.clone(),
                    date,
                    details: Details::Habits,
                });
            }
        }
    }
    Ok(rows)
}

#[cfg(test)]
mod tests {
    use super::*;

    // 用固定日曆核對改期及跨月補登。跨越休息日仍連續，錯過排定日才歸零。
    #[test]
    fn schedule_history_and_streaks() {
        let date = |s: &str| s.parse::<NaiveDate>().unwrap();
        let mut book = Book::default();
        let mut apply = |mut req: Value, day: &str| {
            req["revision"] = json!(book.revision);
            book.handle(serde_json::from_value(req).unwrap(), date(day))
                .unwrap()
        };
        let first = apply(
            json!({"op":"habit_create","item":{"name":"閱讀","weekdays":[4,1]}}),
            "2024-02-26",
        );
        let id = &first["item"]["id"];
        let mark = |d: &str| json!({"op":"habit_mark","id":id,"date":d,"done":true});
        let change = |item: Value| json!({"op":"habit_update","id":id,"item":item});
        let query = || json!({"op":"habit_query","view":"all"});
        apply(mark("2024-02-26"), "2024-02-26");
        assert_eq!(apply(query(), "2024-02-29")["items"][0]["streak"], 1);
        assert_eq!(apply(query(), "2024-03-01")["items"][0]["streak"], 0);
        assert_eq!(apply(mark("2024-02-29"), "2024-03-01")["item"]["streak"], 2);
        apply(change(json!({"paused":true})), "2024-03-04");
        assert_eq!(apply(query(), "2025-03-04")["items"][0]["streak"], 2);
        apply(
            change(json!({"paused":false,"weekdays":[2,3]})),
            "2025-03-04",
        );
        assert_eq!(apply(mark("2025-03-04"), "2025-03-04")["item"]["streak"], 3);
        let updated = apply(change(json!({"weekdays":[5]})), "2025-03-04");
        assert_eq!(updated["item"]["effective"], "2025-03-05");
        let past = apply(
            json!({"op":"habit_query","week":"2024-02-29"}),
            "2025-03-07",
        );
        assert_eq!(
            past["items"][0]["days"],
            json!(["done", "off", "off", "done", "off", "off", "off"])
        );
        assert_eq!(apply(query(), "2025-03-07")["items"][0]["streak"], 3);
        let missed = apply(query(), "2025-03-08");
        assert_eq!(missed["items"][0]["streak"], 0);
        assert_eq!(missed["items"][0]["best"], 3);
    }
}
