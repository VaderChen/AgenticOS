//! 行李以件數計進度。整趟旅程的重量與未秤件數不受查詢條件、分頁影響。
use super::lists::{self, BATCH, ITEMS, LISTS, valid_name, valid_text};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{collections::HashSet, path::Path};
use uuid::Uuid;

#[derive(Default, Clone, Copy, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "snake_case")]
enum Bag {
    #[default]
    Carry,
    Checked,
}

#[derive(Default, Deserialize)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    All,
    Pending,
    Packed,
}

#[derive(Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Item {
    id: String,
    name: String,
    note: String,
    bag: Bag,
    quantity: u16,
    packed: u16,
    grams: u32,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ItemFields {
    name: Option<String>,
    note: Option<String>,
    bag: Option<Bag>,
    quantity: Option<u16>,
    packed: Option<u16>,
    grams: Option<u32>,
}

#[derive(PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct TripInfo {
    id: String,
    name: String,
    date: String,
    carry_limit_g: u32,
    checked_limit_g: u32,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct TripFields {
    name: Option<String>,
    date: Option<String>,
    carry_limit_g: Option<u32>,
    checked_limit_g: Option<u32>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Trip {
    info: TripInfo,
    items: Vec<Item>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Book {
    revision: String,
    trips: Vec<Trip>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Mark {
    id: String,
    packed: u16,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, tag = "op", rename_all = "snake_case")]
enum Request {
    PackingQuery {
        revision: Option<String>,
        trip_id: Option<String>,
        bag: Option<Bag>,
        anchor_id: Option<String>,
        #[serde(default)]
        view: View,
        #[serde(default)]
        text: String,
        #[serde(default)]
        offset: usize,
    },
    PackingTripCreate {
        revision: String,
        trip: TripFields,
        copy_from: Option<String>,
        items: Option<Vec<ItemFields>>,
    },
    PackingTripUpdate {
        revision: String,
        trip_id: String,
        trip: TripFields,
    },
    PackingTripDelete {
        revision: String,
        trip_id: String,
    },
    PackingAdd {
        revision: String,
        trip_id: String,
        items: Vec<ItemFields>,
    },
    PackingMark {
        revision: String,
        trip_id: String,
        updates: Vec<Mark>,
    },
    PackingUpdate {
        revision: String,
        trip_id: String,
        id: String,
        item: ItemFields,
    },
    PackingDelete {
        revision: String,
        trip_id: String,
        id: String,
    },
}

impl Item {
    fn validate(&self) -> Result<()> {
        ensure!(
            valid_name(&self.name) && valid_text(&self.note, 240),
            "物品名稱或備註無效"
        );
        ensure!(
            (1..=999).contains(&self.quantity) && self.packed <= self.quantity,
            "裝箱件數無效"
        );
        ensure!(self.grams <= 1_000_000, "單件重量超出範圍");
        Ok(())
    }

    fn updated(&self, f: ItemFields) -> Result<Self> {
        ensure!(
            f.name.is_some()
                || f.note.is_some()
                || f.bag.is_some()
                || f.quantity.is_some()
                || f.packed.is_some()
                || f.grams.is_some(),
            "請提供物品欄位"
        );
        let item = Self {
            id: self.id.clone(),
            name: f.name.as_deref().unwrap_or(&self.name).trim().into(),
            note: f.note.as_deref().unwrap_or(&self.note).trim().into(),
            bag: f.bag.unwrap_or(self.bag),
            quantity: f.quantity.unwrap_or(self.quantity),
            packed: f.packed.unwrap_or(self.packed),
            grams: f.grams.unwrap_or(self.grams),
        };
        item.validate()?;
        Ok(item)
    }
}

impl TripInfo {
    fn validate(&self) -> Result<()> {
        ensure!(valid_name(&self.name), "旅程名稱無效");
        if !self.date.is_empty() {
            ensure!(
                self.date.len() == 10
                    && !self.date.starts_with("0000")
                    && self.date.parse::<chrono::NaiveDate>()?.to_string() == self.date,
                "出發日無效"
            );
        }
        ensure!(
            self.carry_limit_g <= 1_000_000 && self.checked_limit_g <= 1_000_000,
            "行李限重超出範圍"
        );
        Ok(())
    }

    fn updated(&self, f: TripFields) -> Result<Self> {
        ensure!(
            f.name.is_some()
                || f.date.is_some()
                || f.carry_limit_g.is_some()
                || f.checked_limit_g.is_some(),
            "請提供旅程欄位"
        );
        let info = Self {
            id: self.id.clone(),
            name: f.name.as_deref().unwrap_or(&self.name).trim().into(),
            date: f.date.unwrap_or_else(|| self.date.clone()),
            carry_limit_g: f.carry_limit_g.unwrap_or(self.carry_limit_g),
            checked_limit_g: f.checked_limit_g.unwrap_or(self.checked_limit_g),
        };
        info.validate()?;
        Ok(info)
    }
}

#[derive(Default, Serialize)]
struct Totals {
    quantity: u64,
    packed: u64,
    grams: u64,
    packed_g: u64,
    unknown: u64,
    over_g: u64,
}

impl Totals {
    fn add(&mut self, item: &Item, limit: u32) {
        let n = u64::from(item.quantity);
        let done = u64::from(item.packed);
        self.quantity += n;
        self.packed += done;
        self.grams += n * u64::from(item.grams);
        self.packed_g += done * u64::from(item.grams);
        if item.grams == 0 {
            self.unknown += n;
        }
        if limit != 0 {
            self.over_g = self.grams.saturating_sub(u64::from(limit))
        }
    }
}

impl Trip {
    fn add(&mut self, fields: Vec<ItemFields>) -> Result<Vec<String>> {
        ensure!(
            (1..=BATCH).contains(&fields.len()) && self.items.len() + fields.len() <= ITEMS,
            "新增物品數量超出範圍"
        );
        let mut ids = Vec::new();
        for f in fields {
            let item = Item {
                id: Uuid::new_v4().to_string(),
                name: String::new(),
                note: String::new(),
                bag: Bag::Carry,
                quantity: 1,
                packed: 0,
                grams: 0,
            }
            .updated(f)?;
            ids.push(item.id.clone());
            self.items.push(item);
        }
        Ok(ids)
    }

    fn index(&self, id: &str) -> Result<usize> {
        self.items
            .iter()
            .position(|x| x.id == id)
            .context("找不到物品")
    }

    fn totals(&self) -> Value {
        let (mut all, mut carry, mut checked) =
            (Totals::default(), Totals::default(), Totals::default());
        for x in &self.items {
            all.add(x, 0);
            match x.bag {
                Bag::Carry => carry.add(x, self.info.carry_limit_g),
                Bag::Checked => checked.add(x, self.info.checked_limit_g),
            }
        }
        all.over_g = carry.over_g + checked.over_g;
        json!({"all":all,"carry":carry,"checked":checked})
    }
}

impl Book {
    fn index(&self, id: &str) -> Result<usize> {
        self.trips
            .iter()
            .position(|x| x.info.id == id)
            .context("找不到旅程")
    }

    fn trip(&mut self, id: &str) -> Result<&mut Trip> {
        let i = self.index(id)?;
        Ok(&mut self.trips[i])
    }

    fn validate(&self) -> Result<()> {
        ensure!(
            Uuid::parse_str(&self.revision).is_ok() && self.trips.len() <= LISTS,
            "行李版本或旅程數量無效"
        );
        let mut ids = HashSet::new();
        for t in &self.trips {
            t.info.validate()?;
            ensure!(
                ids.insert(Uuid::parse_str(&t.info.id)?) && t.items.len() <= ITEMS,
                "旅程重複或物品過多"
            );
            for x in &t.items {
                x.validate()?;
                ensure!(ids.insert(Uuid::parse_str(&x.id)?), "物品識別碼重複");
            }
        }
        Ok(())
    }

    fn handle(&mut self, req: Request) -> Result<Value> {
        use Request::*;
        let revision = match &req {
            PackingQuery {
                revision, offset, ..
            } => {
                ensure!(*offset == 0 || revision.is_some(), "翻頁請提供版本");
                revision.as_ref()
            }
            PackingTripCreate { revision, .. }
            | PackingTripUpdate { revision, .. }
            | PackingTripDelete { revision, .. }
            | PackingAdd { revision, .. }
            | PackingUpdate { revision, .. }
            | PackingMark { revision, .. }
            | PackingDelete { revision, .. } => Some(revision),
        };
        if revision.is_some_and(|r| r != &self.revision) {
            return Ok(json!({"error":"packing_changed"}));
        }
        let mut changed = true;
        let mut result = match req {
            PackingQuery {
                trip_id,
                bag,
                anchor_id,
                view,
                text,
                offset,
                ..
            } => {
                ensure!(valid_text(&text, 240), "搜尋無效");
                let trips = self.trips.iter().map(|t| &t.info).collect::<Vec<_>>();
                let selected = match trip_id {
                    None => self.trips.first(),
                    Some(id) => Some(&self.trips[self.index(&id)?]),
                };
                let query = text.trim().to_lowercase();
                let rows: Vec<_> = selected
                    .into_iter()
                    .flat_map(|t| &t.items)
                    .filter(|x| bag.is_none_or(|b| b == x.bag))
                    .filter(|x| match view {
                        View::All => true,
                        View::Pending => x.packed < x.quantity,
                        View::Packed => x.packed == x.quantity,
                    })
                    .filter(|x| {
                        query.is_empty()
                            || x.name.to_lowercase().contains(&query)
                            || x.note.to_lowercase().contains(&query)
                    })
                    .collect();
                let total = rows.len();
                let (start, end) =
                    lists::page(rows.iter().map(|x| x.id.as_str()), offset, anchor_id)?;
                changed = false;
                json!({
                    "trips": trips,
                    "trip": selected.map(|t| &t.info),
                    "totals": selected.map(Trip::totals),
                    "item_count": selected.map_or(0, |t| t.items.len()),
                    "total": total,
                    "items": &rows[start..end],
                    "offset": start,
                    "prev_offset": (start > 0).then_some(start.saturating_sub(lists::PAGE)),
                    "next_offset": (end < total).then_some(end)
                })
            }
            PackingTripCreate {
                trip,
                copy_from,
                items,
                ..
            } => {
                ensure!(self.trips.len() < LISTS, "旅程已達上限");
                ensure!(
                    copy_from.is_none() || items.is_none(),
                    "不能同時複製及指定物品"
                );
                let mut new = Trip {
                    info: TripInfo {
                        id: Uuid::new_v4().to_string(),
                        name: String::new(),
                        date: String::new(),
                        carry_limit_g: 0,
                        checked_limit_g: 0,
                    },
                    items: vec![],
                };
                if let Some(id) = copy_from {
                    let old = &self.trips[self.index(&id)?];
                    new.info.carry_limit_g = old.info.carry_limit_g;
                    new.info.checked_limit_g = old.info.checked_limit_g;
                    new.items = old
                        .items
                        .iter()
                        .map(|x| Item {
                            id: Uuid::new_v4().to_string(),
                            packed: 0,
                            ..x.clone()
                        })
                        .collect();
                }
                new.info = new.info.updated(trip)?;
                if let Some(items) = items {
                    new.add(items)?;
                }
                self.trips.insert(0, new);
                json!({"trip":self.trips[0].info,"count":self.trips[0].items.len()})
            }
            PackingTripUpdate { trip_id, trip, .. } => {
                let t = self.trip(&trip_id)?;
                let next = t.info.updated(trip)?;
                changed = next != t.info;
                t.info = next;
                json!({"trip":t.info})
            }
            PackingTripDelete { trip_id, .. } => {
                let i = self.index(&trip_id)?;
                self.trips.remove(i);
                json!({"deleted_trip":trip_id})
            }
            PackingAdd { trip_id, items, .. } => {
                let ids = self.trip(&trip_id)?.add(items)?;
                json!({"ids":ids})
            }
            PackingMark {
                trip_id, updates, ..
            } => {
                ensure!(
                    (1..=BATCH).contains(&updates.len()),
                    "請一次標記 1 到 24 種物品"
                );
                let t = self.trip(&trip_id)?;
                let mut seen = HashSet::new();
                changed = false;
                for mark in updates {
                    let i = t.index(&mark.id)?;
                    let x = &mut t.items[i];
                    ensure!(
                        seen.insert(i) && mark.packed <= x.quantity,
                        "物品重複或裝箱件數過多"
                    );
                    changed |= x.packed != mark.packed;
                    x.packed = mark.packed;
                }
                json!({"marked":seen.len(),"totals":t.totals()})
            }
            PackingUpdate {
                trip_id, id, item, ..
            } => {
                let t = self.trip(&trip_id)?;
                let i = t.index(&id)?;
                let next = t.items[i].updated(item)?;
                changed = t.items[i] != next;
                t.items[i] = next;
                json!({"item":t.items[i]})
            }
            PackingDelete { trip_id, id, .. } => {
                let t = self.trip(&trip_id)?;
                let i = t.index(&id)?;
                t.items.remove(i);
                json!({"deleted":id})
            }
        };
        if changed {
            self.revision = Uuid::new_v4().to_string();
        }
        result["revision"] = json!(self.revision);
        Ok(result)
    }
}

pub(super) fn execute(dir: &Path, input: &Value) -> Result<Value> {
    let req: Request = serde_json::from_value(input.clone())?;
    let read_only = matches!(req, Request::PackingQuery { .. });
    lists::transact(dir, "packing", read_only, |stored: Option<Book>| {
        let mut book = match stored {
            Some(b) => {
                b.validate()?;
                b
            }
            None => Book {
                revision: "empty".into(),
                trips: vec![],
            },
        };
        let prev = book.revision.clone();
        let result = book.handle(req)?;
        Ok((result, (prev != book.revision).then_some(book)))
    })
}
