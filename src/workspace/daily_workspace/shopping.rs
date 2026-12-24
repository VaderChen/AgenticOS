//! 已買的部分僅計實付，待買的部分使用預估。未計價與免費分開顯示。
use super::lists::{self, BATCH, ITEMS, LISTS, valid_name, valid_text};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{collections::HashSet, path::Path};
use uuid::Uuid;

#[derive(Default, Deserialize)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    All,
    Pending,
    Bought,
    Unpriced,
}

#[derive(Clone, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Item {
    id: String,
    name: String,
    note: String,
    unit: String,
    quantity: u16,
    bought: u16,
    price: String,
    paid_price: String,
}

#[derive(Default, Deserialize)]
#[serde(deny_unknown_fields)]
struct ItemFields {
    name: Option<String>,
    note: Option<String>,
    unit: Option<String>,
    quantity: Option<u16>,
    bought: Option<u16>,
    price: Option<String>,
    paid_price: Option<String>,
}

#[derive(PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct ListInfo {
    id: String,
    name: String,
    budget: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ListFields {
    name: Option<String>,
    budget: Option<String>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct List {
    info: ListInfo,
    items: Vec<Item>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Book {
    revision: String,
    lists: Vec<List>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Mark {
    id: String,
    bought: u16,
    paid_price: Option<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, tag = "op", rename_all = "snake_case")]
enum Request {
    ShoppingQuery {
        revision: Option<String>,
        list_id: Option<String>,
        anchor_id: Option<String>,
        #[serde(default)]
        view: View,
        #[serde(default)]
        text: String,
        #[serde(default)]
        offset: usize,
    },
    ShoppingListCreate {
        revision: String,
        list: ListFields,
        copy_from: Option<String>,
        items: Option<Vec<ItemFields>>,
    },
    ShoppingListUpdate {
        revision: String,
        list_id: String,
        list: ListFields,
    },
    ShoppingListDelete {
        revision: String,
        list_id: String,
    },
    ShoppingAdd {
        revision: String,
        list_id: String,
        items: Vec<ItemFields>,
    },
    ShoppingMark {
        revision: String,
        list_id: String,
        updates: Vec<Mark>,
    },
    ShoppingUpdate {
        revision: String,
        list_id: String,
        id: String,
        item: ItemFields,
    },
    ShoppingDelete {
        revision: String,
        list_id: String,
        id: String,
    },
}

fn cents(value: &str) -> Result<Option<u128>> {
    if value.is_empty() {
        Ok(None)
    } else {
        decimal(value, 2).map(Some)
    }
}
fn amount(value: Option<String>, prev: &str) -> Result<String> {
    let v = value.as_deref().unwrap_or(prev).trim();
    Ok(cents(v)?.map(|n| fixed(n, 2)).unwrap_or_default())
}
impl Item {
    fn validate(&self) -> Result<()> {
        ensure!(
            valid_name(&self.name) && valid_text(&self.note, 240) && valid_text(&self.unit, 96),
            "品項名稱、規格或備註無效"
        );
        ensure!(
            (1..=999).contains(&self.quantity) && self.bought <= self.quantity,
            "採買件數無效"
        );
        ensure!(
            self.bought > 0 || self.paid_price.is_empty(),
            "尚未購買不能填寫實付單價"
        );
        for p in [&self.price, &self.paid_price] {
            ensure!(amount(None, p)? == *p, "單價格式無效");
        }
        Ok(())
    }
    fn updated(&self, f: ItemFields) -> Result<Self> {
        ensure!(
            f.name.is_some()
                || f.note.is_some()
                || f.unit.is_some()
                || f.quantity.is_some()
                || f.bought.is_some()
                || f.price.is_some()
                || f.paid_price.is_some(),
            "請提供品項欄位"
        );
        let bought = f.bought.unwrap_or(self.bought);
        let item = Self {
            id: self.id.clone(),
            name: f.name.as_deref().unwrap_or(&self.name).trim().into(),
            note: f.note.as_deref().unwrap_or(&self.note).trim().into(),
            unit: f.unit.as_deref().unwrap_or(&self.unit).trim().into(),
            quantity: f.quantity.unwrap_or(self.quantity),
            bought,
            price: amount(f.price, &self.price)?,
            paid_price: amount(
                f.paid_price,
                if bought == 0 { "" } else { &self.paid_price },
            )?,
        };
        item.validate()?;
        Ok(item)
    }
    fn missing_price(&self) -> bool {
        (self.bought > 0 && self.paid_price.is_empty())
            || (self.bought < self.quantity && self.price.is_empty())
    }
}
impl ListInfo {
    fn validate(&self) -> Result<()> {
        ensure!(
            valid_name(&self.name) && amount(None, &self.budget)? == self.budget,
            "清單名稱或預算無效"
        );
        Ok(())
    }
    fn updated(&self, f: ListFields) -> Result<Self> {
        ensure!(f.name.is_some() || f.budget.is_some(), "請提供清單欄位");
        let info = Self {
            id: self.id.clone(),
            name: f.name.as_deref().unwrap_or(&self.name).trim().into(),
            budget: amount(f.budget, &self.budget)?,
        };
        info.validate()?;
        Ok(info)
    }
}
#[derive(Default)]
struct Subtotal {
    known: u128,
    unknown: u32,
}
impl Subtotal {
    fn add(&mut self, n: u16, unit: Option<u128>) {
        match unit {
            Some(p) => self.known += p * u128::from(n),
            None => self.unknown += u32::from(n),
        }
    }
    fn describe(&self) -> Value {
        let s = fixed(self.known, 2);
        json!({"subtotal":s,"unknown":self.unknown,"total":(self.unknown==0).then_some(&s)})
    }
}

impl List {
    fn add(&mut self, fields: Vec<ItemFields>) -> Result<Vec<String>> {
        ensure!(
            (1..=BATCH).contains(&fields.len()) && self.items.len() + fields.len() <= ITEMS,
            "新增品項數量超出範圍"
        );
        let mut ids = Vec::new();
        for f in fields {
            let item = Item {
                id: Uuid::new_v4().to_string(),
                name: String::new(),
                note: String::new(),
                unit: String::new(),
                quantity: 1,
                bought: 0,
                price: String::new(),
                paid_price: String::new(),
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
            .context("找不到品項")
    }

    fn totals(&self) -> Result<Value> {
        let (mut bought, mut quantity) = (0u32, 0u32);
        let (mut planned, mut spent, mut remaining) = (
            Subtotal::default(),
            Subtotal::default(),
            Subtotal::default(),
        );
        for x in &self.items {
            let estimate = cents(&x.price)?;
            quantity += u32::from(x.quantity);
            bought += u32::from(x.bought);
            planned.add(x.quantity, estimate);
            spent.add(x.bought, cents(&x.paid_price)?);
            remaining.add(x.quantity - x.bought, estimate);
        }
        let projected = Subtotal {
            known: spent.known + remaining.known,
            unknown: spent.unknown + remaining.unknown,
        };
        let budget = cents(&self.info.budget)?;
        let over = budget
            .filter(|&b| projected.known > b)
            .map(|b| fixed(projected.known - b, 2));
        let balance = budget
            .filter(|&b| projected.unknown == 0 && b >= projected.known)
            .map(|b| fixed(b - projected.known, 2));
        Ok(
            json!({"quantity":quantity,"bought":bought,"planned":planned.describe(),"spent":spent.describe(),
             "remaining":remaining.describe(),"projected":projected.describe(),"over_by":over,"balance":balance}),
        )
    }
}

impl Book {
    fn index(&self, id: &str) -> Result<usize> {
        self.lists
            .iter()
            .position(|x| x.info.id == id)
            .context("找不到清單")
    }

    fn list(&mut self, id: &str) -> Result<&mut List> {
        let i = self.index(id)?;
        Ok(&mut self.lists[i])
    }

    fn validate(&self) -> Result<()> {
        ensure!(
            Uuid::parse_str(&self.revision).is_ok() && self.lists.len() <= LISTS,
            "採買版本或清單數量無效"
        );
        let mut ids = HashSet::new();
        for t in &self.lists {
            t.info.validate()?;
            ensure!(
                ids.insert(Uuid::parse_str(&t.info.id)?) && t.items.len() <= ITEMS,
                "清單重複或品項過多"
            );
            for x in &t.items {
                x.validate()?;
                ensure!(ids.insert(Uuid::parse_str(&x.id)?), "品項識別碼重複");
            }
        }
        Ok(())
    }

    fn handle(&mut self, req: Request) -> Result<Value> {
        use Request::*;
        let revision = match &req {
            ShoppingQuery {
                revision, offset, ..
            } => {
                ensure!(*offset == 0 || revision.is_some(), "翻頁請提供版本");
                revision.as_ref()
            }
            ShoppingListCreate { revision, .. }
            | ShoppingListUpdate { revision, .. }
            | ShoppingListDelete { revision, .. }
            | ShoppingAdd { revision, .. }
            | ShoppingUpdate { revision, .. }
            | ShoppingMark { revision, .. }
            | ShoppingDelete { revision, .. } => Some(revision),
        };
        if revision.is_some_and(|r| r != &self.revision) {
            return Ok(json!({"error":"shopping_changed"}));
        }
        let mut changed = true;
        let mut result = match req {
            ShoppingQuery {
                list_id,
                anchor_id,
                view,
                text,
                offset,
                ..
            } => {
                ensure!(valid_text(&text, 240), "搜尋無效");
                let lists = self.lists.iter().map(|t| &t.info).collect::<Vec<_>>();
                let selected = match list_id {
                    None => self.lists.first(),
                    Some(id) => Some(&self.lists[self.index(&id)?]),
                };
                let query = text.trim().to_lowercase();
                let rows: Vec<_> = selected
                    .into_iter()
                    .flat_map(|t| &t.items)
                    .filter(|x| match view {
                        View::All => true,
                        View::Pending => x.bought < x.quantity,
                        View::Bought => x.bought == x.quantity,
                        View::Unpriced => x.missing_price(),
                    })
                    .filter(|x| {
                        query.is_empty()
                            || x.name.to_lowercase().contains(&query)
                            || x.unit.to_lowercase().contains(&query)
                            || x.note.to_lowercase().contains(&query)
                    })
                    .collect();
                let total = rows.len();
                let (start, end) =
                    lists::page(rows.iter().map(|x| x.id.as_str()), offset, anchor_id)?;
                changed = false;
                json!({
                    "lists": lists,
                    "list": selected.map(|t| &t.info),
                    "totals": selected.map(List::totals).transpose()?,
                    "item_count": selected.map_or(0, |t| t.items.len()),
                    "total": total,
                    "items": &rows[start..end],
                    "offset": start,
                    "prev_offset": (start > 0).then_some(start.saturating_sub(lists::PAGE)),
                    "next_offset": (end < total).then_some(end)
                })
            }
            ShoppingListCreate {
                list,
                copy_from,
                items,
                ..
            } => {
                ensure!(self.lists.len() < LISTS, "清單已達上限");
                ensure!(
                    copy_from.is_none() || items.is_none(),
                    "不能同時複製及指定品項"
                );
                let mut new = List {
                    info: ListInfo {
                        id: Uuid::new_v4().to_string(),
                        name: String::new(),
                        budget: String::new(),
                    },
                    items: vec![],
                };
                if let Some(id) = copy_from {
                    let old = &self.lists[self.index(&id)?];
                    new.info.budget = old.info.budget.clone();
                    new.items = old
                        .items
                        .iter()
                        .map(|x| Item {
                            id: Uuid::new_v4().to_string(),
                            bought: 0,
                            paid_price: String::new(),
                            ..x.clone()
                        })
                        .collect();
                }
                new.info = new.info.updated(list)?;
                if let Some(items) = items {
                    new.add(items)?;
                }
                self.lists.insert(0, new);
                json!({"list":self.lists[0].info,"count":self.lists[0].items.len()})
            }
            ShoppingListUpdate { list_id, list, .. } => {
                let t = self.list(&list_id)?;
                let next = t.info.updated(list)?;
                changed = next != t.info;
                t.info = next;
                json!({"list":t.info})
            }
            ShoppingListDelete { list_id, .. } => {
                let i = self.index(&list_id)?;
                self.lists.remove(i);
                json!({"deleted_list":list_id})
            }
            ShoppingAdd { list_id, items, .. } => {
                let ids = self.list(&list_id)?.add(items)?;
                json!({"ids":ids})
            }
            ShoppingMark {
                list_id, updates, ..
            } => {
                ensure!(
                    (1..=BATCH).contains(&updates.len()),
                    "請一次標記 1 到 24 種品項"
                );
                let t = self.list(&list_id)?;
                let mut seen = HashSet::new();
                changed = false;
                for mark in updates {
                    let i = t.index(&mark.id)?;
                    let x = &mut t.items[i];
                    ensure!(seen.insert(i), "品項重複");
                    let next = x.updated(ItemFields {
                        bought: Some(mark.bought),
                        paid_price: mark.paid_price,
                        ..Default::default()
                    })?;
                    changed |= *x != next;
                    *x = next;
                }
                json!({"marked":seen.len(),"totals":t.totals()?})
            }
            ShoppingUpdate {
                list_id, id, item, ..
            } => {
                let t = self.list(&list_id)?;
                let i = t.index(&id)?;
                let next = t.items[i].updated(item)?;
                changed = t.items[i] != next;
                t.items[i] = next;
                json!({"item":t.items[i]})
            }
            ShoppingDelete { list_id, id, .. } => {
                let t = self.list(&list_id)?;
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
    let read_only = matches!(req, Request::ShoppingQuery { .. });
    lists::transact(dir, "shopping", read_only, |stored: Option<Book>| {
        let mut book = match stored {
            Some(b) => {
                b.validate()?;
                b
            }
            None => Book {
                revision: "empty".into(),
                lists: vec![],
            },
        };
        let prev = book.revision.clone();
        let result = book.handle(req)?;
        Ok((result, (prev != book.revision).then_some(book)))
    })
}
