//! 個人物品借還。借出、借入分開統計，各筆歸還以登記順序記錄。
use super::{load, save};
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, NaiveDate};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{fs::File, path::Path};
use uuid::Uuid;

const PAGE: usize = 8;
const LIMIT: usize = 2048;
const MAX_RETURNS: usize = 32_768;

#[derive(Serialize, Deserialize, PartialEq, Clone, Copy)]
#[serde(rename_all = "snake_case")]
enum Direction {
    Lent,
    Borrowed,
}

#[derive(Default, Deserialize, Clone, Copy)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    Open,
    Overdue,
    Soon,
    Closed,
    All,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Return {
    date: NaiveDate,
    amount: u32,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Entry {
    id: String,
    direction: Direction,
    name: String,
    person: String,
    unit: String,
    quantity: u32,
    start: NaiveDate,
    due: Option<NaiveDate>,
    note: String,
    returns: Vec<Return>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Book {
    revision: String,
    items: Vec<Entry>,
}

impl Default for Book {
    fn default() -> Self {
        Self {
            revision: "empty".into(),
            items: vec![],
        }
    }
}

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
struct Fields {
    direction: Option<Direction>,
    name: Option<String>,
    person: Option<String>,
    unit: Option<String>,
    quantity: Option<u32>,
    start: Option<String>,
    due: Option<String>,
    note: Option<String>,
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Request {
    LendingQuery {
        revision: Option<String>,
        today: Option<String>,
        #[serde(default)]
        view: View,
        direction: Option<Direction>,
        #[serde(default)]
        text: String,
        days: Option<u16>,
        #[serde(default)]
        offset: usize,
        anchor_id: Option<String>,
    },
    LendingHistory {
        revision: String,
        id: String,
        #[serde(default)]
        offset: usize,
    },
    LendingCreate {
        revision: String,
        item: Fields,
    },
    LendingUpdate {
        revision: String,
        id: String,
        item: Fields,
    },
    LendingReturn {
        revision: String,
        id: String,
        amount: u32,
        date: Option<String>,
    },
    LendingUndoReturn {
        revision: String,
        id: String,
    },
    LendingDelete {
        revision: String,
        id: String,
    },
}

fn text_field(raw: String, max: usize, required: bool) -> Result<String> {
    let s = raw.trim();
    ensure!(!required || !s.is_empty(), "請填寫品名、對方與單位");
    ensure!(
        s.len() <= max && !s.chars().any(char::is_control),
        "欄位過長或有控制字元"
    );
    Ok(s.to_owned())
}

fn date(value: &str) -> Result<NaiveDate> {
    let d = value
        .parse::<NaiveDate>()
        .context("請使用 YYYY-MM-DD 日期")?;
    ensure!(
        (1..=9999).contains(&d.year()) && d.to_string() == value,
        "日期格式不符"
    );
    Ok(d)
}

impl Entry {
    fn returned(&self) -> u32 {
        self.returns.iter().map(|r| r.amount).sum()
    }

    fn apply(&mut self, f: Fields, today: NaiveDate) -> Result<()> {
        if let Some(v) = f.direction {
            self.direction = v;
        }
        if let Some(v) = f.name {
            self.name = text_field(v, 120, true)?;
        }
        if let Some(v) = f.person {
            self.person = text_field(v, 100, true)?;
        }
        if let Some(v) = f.unit {
            self.unit = text_field(v, 24, true)?;
        }
        if let Some(v) = f.note {
            self.note = text_field(v, 320, false)?;
        }
        if let Some(v) = f.quantity {
            self.quantity = v;
        }
        if let Some(v) = f.start {
            self.start = date(&v)?;
        }
        if let Some(v) = f.due {
            self.due = if v.is_empty() { None } else { Some(date(&v)?) };
        }
        ensure!(
            !self.name.is_empty() && !self.person.is_empty() && !self.unit.is_empty(),
            "缺少品名、對方或單位"
        );
        ensure!(
            (1..=1_000_000).contains(&self.quantity) && self.quantity >= self.returned(),
            "總量無效或小於已還數量"
        );
        ensure!(
            self.start <= today
                && self.due.is_none_or(|v| v >= self.start)
                && self.returns.first().is_none_or(|r| r.date >= self.start),
            "借用日期或約定日期無效"
        );
        Ok(())
    }

    fn summary(&self, today: NaiveDate, returned: u32) -> Value {
        let left = self.quantity - returned;
        let days = self.due.map(|d| (d - today).num_days());
        let status = if left == 0 {
            "closed"
        } else if days.is_some_and(|n| n < 0) {
            "overdue"
        } else if days == Some(0) {
            "today"
        } else {
            "open"
        };
        json!({"id":self.id,"name":self.name,"direction":self.direction,"person":self.person,
               "unit":self.unit,"quantity":self.quantity,"start":self.start,"due":self.due,"note":self.note,
               "returned":returned,"remaining":left,"status":status,"days_left":if left>0 {days} else {None},
               "return_count":self.returns.len(),"first_return_date":self.returns.first().map(|r|r.date),"last_return":self.returns.last()})
    }
}

fn page(total: usize, offset: usize) -> Result<Value> {
    ensure!(offset == 0 || offset < total, "分頁位置無效");
    Ok(
        json!({"total":total,"offset":offset,"next_offset":(offset+PAGE<total).then_some(offset+PAGE)}),
    )
}

impl Book {
    fn index(&self, id: &str) -> Result<usize> {
        self.items
            .iter()
            .position(|v| v.id == id)
            .context("找不到這筆借還")
    }

    fn handle(&mut self, req: Request, today: NaiveDate) -> Result<Value> {
        use Request::*;
        let expected = match &req {
            LendingQuery {
                revision,
                today: stamp,
                offset,
                ..
            } => {
                ensure!(
                    *offset == 0 || (revision.is_some() && stamp.is_some()),
                    "續頁需要版本和查詢日期"
                );
                if stamp.as_deref().is_some_and(|d| d != today.to_string()) {
                    return Ok(json!({"error":"lending_changed"}));
                }
                revision.as_ref()
            }
            LendingCreate { revision, .. }
            | LendingHistory { revision, .. }
            | LendingUpdate { revision, .. }
            | LendingReturn { revision, .. }
            | LendingUndoReturn { revision, .. }
            | LendingDelete { revision, .. } => Some(revision),
        };
        if expected.is_some_and(|r| r != &self.revision) {
            return Ok(json!({"error":"lending_changed"}));
        }
        let writing = !matches!(&req, LendingQuery { .. } | LendingHistory { .. });
        let mut out = match req {
            LendingQuery {
                view,
                direction,
                text,
                days,
                offset,
                anchor_id,
                ..
            } => {
                let horizon = days.unwrap_or(7);
                ensure!(horizon <= 365, "查詢天數不能超過 365 天");
                let needle = text_field(text, 160, false)?.to_lowercase();
                let mut counts = [0usize; 5];
                let mut rows = vec![];
                for e in &self.items {
                    if direction.is_some_and(|d| d != e.direction)
                        || (!needle.is_empty()
                            && ![&e.name, &e.person, &e.note]
                                .iter()
                                .any(|v| v.to_lowercase().contains(&needle)))
                    {
                        continue;
                    }
                    let returned = e.returned();
                    let active = returned < e.quantity;
                    let days = e.due.map(|d| (d - today).num_days());
                    let flags = [
                        active,
                        active && days.is_some_and(|d| d < 0),
                        active && days.is_some_and(|d| (0..=i64::from(horizon)).contains(&d)),
                        !active,
                        true,
                    ];
                    for (total, yes) in counts.iter_mut().zip(flags) {
                        *total += usize::from(yes);
                    }
                    if flags[view as usize] {
                        rows.push((e, returned));
                    }
                }
                // 未還按最早到期優先，無期限排在後面。已還按最新歸還時間排序。
                rows.sort_by_key(|(e, n)| {
                    if *n == e.quantity {
                        (
                            true,
                            None,
                            std::cmp::Reverse(e.returns.last().map(|r| r.date)),
                        )
                    } else {
                        (
                            false,
                            Some((e.due.is_none(), e.due)),
                            std::cmp::Reverse(Some(e.start)),
                        )
                    }
                });
                let offset = anchor_id.map_or(offset, |id| {
                    rows.iter().position(|(e, _)| e.id == id).unwrap_or(0) / PAGE * PAGE
                });
                let mut v = page(rows.len(), offset)?;
                let [open, overdue, soon, closed, all] = counts;
                v["counts"] =
                    json!({"open":open,"overdue":overdue,"soon":soon,"closed":closed,"all":all});
                v["days"] = json!(horizon);
                v["items"] = Value::Array(
                    rows.into_iter()
                        .skip(offset)
                        .take(PAGE)
                        .map(|(e, n)| e.summary(today, n))
                        .collect(),
                );
                v
            }
            LendingHistory { id, offset, .. } => {
                let e = &self.items[self.index(&id)?];
                let mut v = page(e.returns.len(), offset)?;
                v["item"] = e.summary(today, e.returned());
                v["returns"] = json!(
                    e.returns
                        .iter()
                        .rev()
                        .skip(offset)
                        .take(PAGE)
                        .collect::<Vec<_>>()
                );
                v
            }
            LendingCreate { item, .. } => {
                ensure!(self.items.len() < LIMIT, "已達借還紀錄上限");
                let mut e = Entry {
                    id: Uuid::new_v4().to_string(),
                    direction: item.direction.context("請指定借出或借入")?,
                    name: String::new(),
                    person: String::new(),
                    unit: String::new(),
                    quantity: 0,
                    start: today,
                    due: None,
                    note: String::new(),
                    returns: vec![],
                };
                e.apply(item, today)?;
                let v = json!({"item":e.summary(today,0)});
                self.items.push(e);
                v
            }
            LendingDelete { id, .. } => {
                let index = self.index(&id)?;
                self.items.remove(index);
                json!({"deleted":id})
            }
            LendingUpdate { id, item, .. } => {
                let index = self.index(&id)?;
                let e = &mut self.items[index];
                e.apply(item, today)?;
                json!({"item":e.summary(today,e.returned())})
            }
            LendingReturn {
                id,
                amount,
                date: when,
                ..
            } => {
                ensure!(
                    self.items.iter().map(|e| e.returns.len()).sum::<usize>() < MAX_RETURNS,
                    "歸還紀錄已滿"
                );
                let index = self.index(&id)?;
                let e = &mut self.items[index];
                let when = when.as_deref().map(date).transpose()?.unwrap_or(today);
                ensure!(
                    when <= today && when >= e.returns.last().map_or(e.start, |r| r.date),
                    "歸還日期無效"
                );
                let returned = e.returned();
                ensure!(
                    amount > 0 && amount <= e.quantity - returned,
                    "歸還量須在未還數量內"
                );
                e.returns.push(Return { date: when, amount });
                json!({"item":e.summary(today,returned+amount)})
            }
            LendingUndoReturn { id, .. } => {
                let index = self.index(&id)?;
                let e = &mut self.items[index];
                e.returns.pop().context("沒有可撤回的歸還紀錄")?;
                json!({"item":e.summary(today,e.returned())})
            }
        };
        if writing {
            self.revision = Uuid::new_v4().to_string();
        }
        out["today"] = json!(today);
        out["revision"] = json!(self.revision);
        Ok(out)
    }
}

pub(super) fn execute(dir: &Path, input: &Value) -> Result<Value> {
    let req: Request = serde_json::from_value(input.clone())?;
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("lending.lock"))?;
    lock.try_lock().context("借還紀錄忙碌中，請稍後重試")?;
    let path = dir.join("lending.json");
    let mut book = load_book(&path)?;
    let previous = book.revision.clone();
    let out = book.handle(req, chrono::Local::now().date_naive())?;
    if book.revision != previous {
        save(&path, &book)?;
    }
    Ok(out)
}

fn load_book(path: &Path) -> Result<Book> {
    let book: Book = load(path)?;
    // 不以溢位、重複 ID 或逆序的歸還資料推算餘量，也不覆寫有問題的帳本。
    let mut ids = std::collections::HashSet::new();
    ensure!(
        book.items.len() <= LIMIT
            && book.items.iter().map(|e| e.returns.len()).sum::<usize>() <= MAX_RETURNS,
        "借還資料超過上限"
    );
    for e in &book.items {
        ensure!(
            ids.insert(&e.id)
                && Uuid::parse_str(&e.id).is_ok()
                && (1..=1_000_000).contains(&e.quantity)
                && e.due.is_none_or(|d| d >= e.start),
            "借還資料無效"
        );
        let mut left = e.quantity;
        let mut last = e.start;
        for r in &e.returns {
            ensure!(
                r.date >= last && (1..=left).contains(&r.amount),
                "歸還紀錄無效"
            );
            left -= r.amount;
            last = r.date;
        }
    }
    Ok(book)
}

pub(super) fn daybook(dir: &Path) -> Result<Vec<super::daybook::Item>> {
    use super::daybook::{Details, Item};
    let book = load_book(&dir.join("lending.json"))?;
    let mut rows = Vec::new();
    for e in book.items {
        let Some(date) = e.due else { continue };
        let remaining = e.quantity - e.returned();
        if remaining == 0 {
            continue;
        }
        let direction = match e.direction {
            Direction::Lent => "lent",
            Direction::Borrowed => "borrowed",
        };
        rows.push(Item {
            id: e.id, title: e.name, date,
            details: Details::Lending { direction, person: e.person, remaining, unit: e.unit },
        });
    }
    Ok(rows)
}
