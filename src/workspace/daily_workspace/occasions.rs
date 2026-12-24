//! 以本機日曆計算紀念日，每次從原始日期推算，避免平年調整永久改掉閏日。
use super::save;
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, NaiveDate};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    collections::HashSet,
    fs::File,
    io::{self, Read},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};
use uuid::Uuid;

const PAGE: usize = 7;
const LIMIT: usize = 2048;
const FILE_BYTES: u64 = 4 * 1024 * 1024;

#[derive(Clone, Copy, PartialEq, Serialize, Deserialize, Default)]
#[serde(rename_all = "snake_case")]
enum Kind {
    #[default]
    Once,
    Birthday,
    Anniversary,
}

#[derive(Clone, Copy, PartialEq, Serialize, Deserialize, Default)]
#[serde(rename_all = "snake_case")]
enum Leap {
    #[default]
    Feb28,
    Mar1,
    Skip,
}

#[derive(Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
struct Occasion {
    id: String,
    name: String,
    date: NaiveDate,
    kind: Kind,
    leap: Leap,
    note: String,
    daybook: bool,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Fields {
    name: Option<String>,
    date: Option<NaiveDate>,
    kind: Option<Kind>,
    leap: Option<Leap>,
    note: Option<String>,
    daybook: Option<bool>,
}

#[derive(Deserialize, Default)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    All,
    Today,
    Soon,
    Past,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, tag = "op", rename_all = "snake_case")]
enum Request {
    OccasionQuery {
        revision: Option<String>,
        today: Option<NaiveDate>,
        #[serde(default)]
        offset: usize,
        #[serde(default)]
        view: View,
        #[serde(default)]
        text: String,
        kind: Option<Kind>,
        anchor_id: Option<String>,
        on: Option<NaiveDate>,
        #[serde(default)]
        calendar: bool,
    },
    OccasionCreate {
        revision: String,
        item: Fields,
    },
    OccasionUpdate {
        revision: String,
        id: String,
        item: Fields,
    },
    OccasionDelete {
        revision: String,
        id: String,
    },
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Book {
    revision: String,
    items: Vec<Occasion>,
}

fn valid_text(text: &str, limit: usize) -> bool {
    text.len() <= limit && !text.chars().any(char::is_control)
}
impl Occasion {
    fn validate(&self) -> Result<()> {
        ensure!(
            !self.name.trim().is_empty()
                && valid_text(&self.name, 160)
                && valid_text(&self.note, 480),
            "名稱或備註無效"
        );
        ensure!((1..=9999).contains(&self.date.year()), "日期超出範圍");
        Ok(())
    }

    fn updated(&self, f: Fields) -> Result<Self> {
        ensure!(
            f.name.is_some()
                || f.date.is_some()
                || f.kind.is_some()
                || f.leap.is_some()
                || f.daybook.is_some()
                || f.note.is_some(),
            "請提供更新欄位"
        );
        let item = Self {
            id: self.id.clone(),
            name: f.name.as_deref().unwrap_or(&self.name).trim().into(),
            date: f.date.unwrap_or(self.date),
            kind: f.kind.unwrap_or(self.kind),
            leap: f.leap.unwrap_or(self.leap),
            note: f.note.as_deref().unwrap_or(&self.note).trim().into(),
            daybook: f.daybook.unwrap_or(self.daybook),
        };
        item.validate()?;
        Ok(item)
    }

    fn occurrence(&self, today: NaiveDate) -> Result<NaiveDate> {
        if self.kind == Kind::Once || self.date >= today {
            return Ok(self.date);
        }
        // 相鄰兩個閏年在世紀邊界最多隔八年。
        for year in today.year()..=(today.year() + 8).min(9999) {
            let day = self.date.with_year(year).or_else(|| match self.leap {
                Leap::Feb28 => NaiveDate::from_ymd_opt(year, 2, 28),
                Leap::Mar1 => NaiveDate::from_ymd_opt(year, 3, 1),
                Leap::Skip => None,
            });
            if let Some(day) = day
                && day >= today
            {
                return Ok(day);
            }
        }
        anyhow::bail!("下次紀念日超出日曆範圍")
    }

    fn row(&self, today: NaiveDate, occurrence: NaiveDate) -> Value {
        let mut row = json!(self);
        row["occurrence"] = json!(occurrence);
        row["days"] = json!((occurrence - today).num_days());
        row["elapsed_days"] = json!((today >= self.date).then(|| (today - self.date).num_days()));
        row["years"] =
            json!((self.kind != Kind::Once).then_some(occurrence.year() - self.date.year()));
        row
    }
}

fn read(dir: &Path) -> Result<Book> {
    let file = match File::options()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(dir.join("occasions.json"))
    {
        Ok(f) => f,
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            return Ok(Book {
                revision: "empty".into(),
                items: vec![],
            });
        }
        Err(e) => return Err(e.into()),
    };
    let meta = file.metadata()?;
    ensure!(meta.is_file() && meta.len() <= FILE_BYTES, "紀念日檔案無效");
    let book: Book = serde_json::from_reader(io::BufReader::new(file.take(FILE_BYTES + 1)))?;
    ensure!(
        Uuid::parse_str(&book.revision).is_ok() && book.items.len() <= LIMIT,
        "紀念日版本或數量無效"
    );
    let mut ids = HashSet::new();
    for item in &book.items {
        item.validate()?;
        ensure!(ids.insert(Uuid::parse_str(&item.id)?), "紀念日識別碼重複");
    }
    Ok(book)
}

impl Book {
    fn index(&self, id: &str) -> Result<usize> {
        self.items
            .iter()
            .position(|i| i.id == id)
            .context("找不到紀念日")
    }

    fn handle(&mut self, req: Request, today: NaiveDate) -> Result<Value> {
        use Request::*;
        let revision = match &req {
            OccasionQuery {
                revision,
                today: stamp,
                offset,
                ..
            } => {
                ensure!(
                    *offset == 0 || (revision.is_some() && stamp.is_some()),
                    "翻頁需要 revision 和 today"
                );
                if stamp.is_some_and(|d| d != today) {
                    return Ok(json!({"error":"occasions_changed"}));
                }
                revision.as_ref()
            }
            OccasionCreate { revision, .. }
            | OccasionUpdate { revision, .. }
            | OccasionDelete { revision, .. } => Some(revision),
        };
        if revision.is_some_and(|r| r != &self.revision) {
            return Ok(json!({"error":"occasions_changed"}));
        }
        let mut changed = false;
        let mut out = match req {
            OccasionQuery {
                view,
                kind,
                text,
                offset,
                anchor_id,
                on,
                calendar,
                ..
            } => {
                ensure!(valid_text(&text, 160), "搜尋文字無效");
                ensure!(offset == 0 || anchor_id.is_none(), "不可同時指定位置和續頁");
                let text = text.trim().to_lowercase();
                let (mut all, mut now, mut soon, mut past) = (0, 0, 0, 0);
                ensure!(
                    on.is_none() || matches!(view, View::All),
                    "指定日期僅可搭配全部檢視"
                );
                let mut daily = [0usize; 31];
                let mut rows = vec![];
                for item in &self.items {
                    if kind.is_some_and(|v| v != item.kind)
                        || (!text.is_empty()
                            && !item.name.to_lowercase().contains(&text)
                            && !item.note.to_lowercase().contains(&text))
                    {
                        continue;
                    }
                    let day = item.occurrence(today)?;
                    let days = (day - today).num_days();
                    all += 1;
                    let close = (1..=30).contains(&days);
                    now += usize::from(days == 0);
                    soon += usize::from(close);
                    past += usize::from(days < 0);
                    if let Ok(index) = usize::try_from(days)
                        && let Some(n) = daily.get_mut(index)
                    {
                        *n += 1;
                    }
                    if on.is_some_and(|d| d != day) {
                        continue;
                    }
                    if match view {
                        View::All => true,
                        View::Today => days == 0,
                        View::Soon => close,
                        View::Past => days < 0,
                    } {
                        rows.push((day, item));
                    }
                }
                // 先列今天與未來，再從最近過去的單次事件往回排。同日保留新增順序。
                rows.sort_by_key(|(day, _)| (*day < today, (*day - today).num_days().abs()));
                let total = rows.len();
                let offset = anchor_id
                    .and_then(|id| rows.iter().position(|(_, r)| r.id == id))
                    .map_or(offset, |i| i / PAGE * PAGE);
                ensure!(offset <= total, "頁面超出範圍");
                let items: Vec<_> = rows[offset..]
                    .iter()
                    .take(PAGE)
                    .map(|(date, r)| r.row(today, *date))
                    .collect();
                let mut response = json!({"items":items,"counts":{"all":all,"today":now,"soon":soon,"past":past},"total":total,
                  "offset":offset,"page_size":PAGE,"next_offset":(offset+PAGE<total).then_some(offset+PAGE),
                  "prev_offset":(offset>0).then_some(offset.saturating_sub(PAGE))});
                if calendar {
                    response["weekday"] = json!(today.weekday().number_from_monday());
                    response["calendar"] = json!(
                        today
                            .iter_days()
                            .zip(daily)
                            .map(|(d, count)| json!({"date":d,"count":count}))
                            .collect::<Vec<_>>()
                    );
                }
                response
            }
            OccasionCreate { item, .. } => {
                ensure!(self.items.len() < LIMIT, "紀念日已達上限");
                let new = Occasion {
                    id: Uuid::new_v4().to_string(),
                    name: String::new(),
                    date: item.date.context("請輸入日期")?,
                    kind: Kind::Once,
                    leap: Leap::Feb28,
                    note: String::new(),
                    daybook: false,
                }
                .updated(item)?;
                let row = new.row(today, new.occurrence(today)?);
                self.items.push(new);
                changed = true;
                json!({"item":row})
            }
            OccasionUpdate { id, item, .. } => {
                let idx = self.index(&id)?;
                let new = self.items[idx].updated(item)?;
                changed = new != self.items[idx];
                self.items[idx] = new;
                let saved = &self.items[idx];
                json!({"item":saved.row(today,saved.occurrence(today)?)})
            }
            OccasionDelete { id, .. } => {
                let idx = self.index(&id)?;
                self.items.remove(idx);
                changed = true;
                json!({"deleted":id})
            }
        };
        if changed {
            self.revision = Uuid::new_v4().to_string()
        }
        out["revision"] = json!(self.revision);
        out["today"] = json!(today);
        Ok(out)
    }
}

pub(super) fn execute(dir: &Path, input: &Value) -> Result<Value> {
    let req: Request = serde_json::from_value(input.clone())?;
    // 查詢只讀取原子替換後的單份快照，寫入才建立鎖檔。
    let _lock = if matches!(req, Request::OccasionQuery { .. }) {
        None
    } else {
        let lock = File::options()
            .create(true)
            .write(true)
            .truncate(false)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .mode(0o600)
            .open(dir.join("occasions.lock"))?;
        ensure!(lock.metadata()?.is_file(), "紀念日鎖檔無效");
        lock.try_lock().context("紀念日忙碌中，請重試")?;
        Some(lock)
    };
    let mut book = read(dir)?;
    let previous = book.revision.clone();
    let out = book.handle(req, chrono::Local::now().date_naive())?;
    if previous != book.revision {
        save(&dir.join("occasions.json"), &book)?
    }
    Ok(out)
}

pub(super) fn daybook(
    dir: &Path,
    today: NaiveDate,
    end: NaiveDate,
) -> Result<Vec<super::daybook::Item>> {
    use super::daybook::{Details, Item};
    let mut rows = vec![];
    for item in read(dir)?.items.into_iter().filter(|i| i.daybook) {
        let date = item.occurrence(today)?;
        if (today..=end).contains(&date) {
            rows.push(Item {
                id: item.id,
                date,
                title: item.name,
                details: Details::Occasions,
            });
        }
    }
    Ok(rows)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn date(s: &str) -> NaiveDate {
        s.parse().unwrap()
    }
    #[test]
    fn leap_days_are_always_derived_from_the_original_date() {
        let mut birth = Occasion {
            id: Uuid::new_v4().to_string(),
            name: "生日".into(),
            note: String::new(),
            date: date("2000-02-29"),
            kind: Kind::Birthday,
            leap: Leap::Feb28,
            daybook: false,
        };
        for (policy, now, expected) in [
            (Leap::Feb28, "2023-02-28", "2023-02-28"),
            (Leap::Feb28, "2023-03-01", "2024-02-29"),
            (Leap::Mar1, "2023-02-28", "2023-03-01"),
            (Leap::Mar1, "2024-02-29", "2024-02-29"),
            (Leap::Skip, "2096-03-01", "2104-02-29"),
            (Leap::Skip, "1995-01-01", "2000-02-29"),
        ] {
            birth.leap = policy;
            assert_eq!(birth.occurrence(date(now)).unwrap(), date(expected));
        }
        assert_eq!(
            birth.row(date("2023-03-01"), date("2024-02-29"))["years"],
            24
        );
    }

    #[test]
    fn annual_rollover_does_not_recur_past_single_events() {
        let mut book = Book {
            revision: "empty".into(),
            items: vec![],
        };
        let today = date("2026-12-31");
        for (kind, day) in [
            ("once", "2026-12-29"),
            ("anniversary", "2000-01-01"),
            ("once", "2026-12-31"),
            ("once", "2026-12-30"),
            ("birthday", "2029-12-31"),
        ] {
            let req = json!({"op":"occasion_create","revision":book.revision,"item":{"kind":kind,"name":kind,"date":day}});
            book.handle(serde_json::from_value(req).unwrap(), today)
                .unwrap();
        }
        let resp = book
            .handle(
                serde_json::from_value(json!({"op":"occasion_query"})).unwrap(),
                today,
            )
            .unwrap();
        let rows = resp["items"].as_array().unwrap();
        assert_eq!(resp["counts"], json!({"all":5,"soon":1,"today":1,"past":2}));
        assert_eq!(
            rows.iter()
                .map(|r| r["days"].as_i64().unwrap())
                .collect::<Vec<_>>(),
            [0, 1, 1096, -1, -2]
        );
        assert_eq!(rows[1]["years"], 27);
        assert_eq!(rows[2]["years"], 0);
        assert!(rows[2]["elapsed_days"].is_null());
        assert_eq!(rows[3]["elapsed_days"], 1);
        assert_eq!(rows[3]["years"], Value::Null);
    }
}
