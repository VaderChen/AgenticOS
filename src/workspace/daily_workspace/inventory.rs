//! 個人與辦公耗材按批次保存。預覽和實際領用在相同版本、日期及排序下計算。
use super::{load, save};
use anyhow::{Context, Result, ensure};
use chrono::NaiveDate;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{collections::BTreeSet, fs::File, path::Path};
use uuid::Uuid;

const PAGE: usize = 8;
const MAX_QUANTITY: u32 = 1_000_000;

#[derive(Serialize, Deserialize)]
struct Stock {
    revision: String,
    items: Vec<Lot>,
}
impl Default for Stock {
    fn default() -> Self {
        Self {
            revision: "empty".into(),
            items: vec![],
        }
    }
}

#[derive(Serialize, Deserialize, Default)]
struct Lot {
    id: String,
    name: String,
    unit: String,
    location: String,
    lot: String,
    expires: String,
    quantity: u32,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Fields {
    name: Option<String>,
    unit: Option<String>,
    location: Option<String>,
    lot: Option<String>,
    expires: Option<String>,
    quantity: Option<u32>,
}

fn clean(raw: &str, max: usize) -> Result<String> {
    let text = raw.trim();
    ensure!(
        text.len() <= max && !text.chars().any(char::is_control),
        "欄位過長或含控制字元"
    );
    Ok(text.into())
}

impl Lot {
    fn apply(&mut self, fields: Fields) -> Result<()> {
        if let Some(v) = fields.name {
            self.name = clean(&v, 160)?
        }
        if let Some(v) = fields.unit {
            self.unit = clean(&v, 32)?
        }
        if let Some(v) = fields.location {
            self.location = clean(&v, 80)?
        }
        if let Some(v) = fields.lot {
            self.lot = clean(&v, 80)?
        }
        if let Some(v) = fields.expires {
            self.expires = clean(&v, 10)?;
            self.date()?;
        }
        if let Some(quantity) = fields.quantity {
            ensure!(quantity <= MAX_QUANTITY, "數量超出範圍");
            self.quantity = quantity;
        }
        ensure!(
            !self.name.is_empty() && !self.unit.is_empty(),
            "請填寫品名及單位"
        );
        Ok(())
    }

    fn date(&self) -> Result<Option<NaiveDate>> {
        if self.expires.is_empty() {
            return Ok(None);
        }
        let d = self.expires.parse::<NaiveDate>().context("到期日無效")?;
        ensure!(
            self.expires.len() == 10
                && !self.expires.starts_with("0000")
                && d.to_string() == self.expires,
            "到期日無效"
        );
        Ok(Some(d))
    }

    fn order(&self) -> (bool, &str) {
        (self.expires.is_empty(), &self.expires)
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Count {
    id: String,
    quantity: u32,
}

#[derive(Default, Deserialize)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    Stock,
    Soon,
    Expired,
    Empty,
    All,
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Request {
    InventoryQuery {
        #[serde(default)]
        view: View,
        location: Option<String>,
        #[serde(default)]
        text: String,
        days: Option<u16>,
        #[serde(default)]
        offset: usize,
        revision: Option<String>,
        today: Option<String>,
        anchor_id: Option<String>,
    },
    InventoryCreate {
        revision: String,
        items: Vec<Fields>,
    },
    InventoryUpdate {
        revision: String,
        id: String,
        item: Fields,
    },
    InventoryCountPreview {
        revision: String,
        today: Option<String>,
        counts: Vec<Count>,
    },
    InventoryCount {
        revision: String,
        today: String,
        counts: Vec<Count>,
    },
    InventoryDelete {
        revision: String,
        id: String,
    },
    InventoryPick {
        revision: String,
        id: String,
        amount: u32,
        today: Option<String>,
        #[serde(default)]
        offset: usize,
    },
    InventoryWithdraw {
        revision: String,
        id: String,
        amount: u32,
        today: String,
    },
}

fn page(total: usize, offset: usize) -> Result<Value> {
    ensure!(offset == 0 || offset < total, "頁碼無效");
    let next = offset + PAGE;
    Ok(json!({"total":total,"offset":offset,"next_offset":(next<total).then_some(next)}))
}

impl Stock {
    fn index(&self, id: &str) -> Result<usize> {
        self.items
            .iter()
            .position(|i| i.id == id)
            .context("找不到批次")
    }
    fn locations(&self) -> BTreeSet<&str> {
        self.items
            .iter()
            .map(|i| i.location.as_str())
            .filter(|v| !v.is_empty())
            .collect()
    }

    // 同效期依入庫順序，不以字串批號或隨機識別碼決定順序。
    fn pick(
        &mut self,
        id: &str,
        amount: u32,
        day: &str,
        offset: usize,
        commit: bool,
    ) -> Result<Value> {
        ensure!(amount > 0, "領用量必須大於零");
        let target = &self.items[self.index(id)?];
        let mut candidates: Vec<_> = self
            .items
            .iter()
            .enumerate()
            .filter(|(_, i)| {
                i.quantity > 0
                    && i.name == target.name
                    && i.location == target.location
                    && i.unit == target.unit
                    && (i.expires.is_empty() || i.expires.as_str() >= day)
            })
            .map(|(n, _)| n)
            .collect();
        candidates.sort_by_key(|&n| self.items[n].order());
        let mut remaining = amount;
        let mut available = 0u64;
        let mut picks = vec![];
        for n in candidates {
            let quantity = self.items[n].quantity;
            available += u64::from(quantity);
            let take = quantity.min(remaining);
            if take > 0 {
                picks.push((n, take));
                remaining -= take;
            }
        }
        let mut result = page(picks.len(), offset)?;
        result["available"] = json!(available);
        result["shortage"] = json!(remaining);
        result["amount"] = json!(amount);
        result["items"] = Value::Array(
            picks
                .iter()
                .skip(offset)
                .take(PAGE)
                .map(|&(n, take)| {
                    let row = &self.items[n];
                    json!({
                        "id": row.id, "lot": row.lot, "expires": row.expires,
                        "quantity": row.quantity, "take": take, "left": row.quantity - take
                    })
                })
                .collect(),
        );
        if commit {
            // 領用會改變版本，完整的跨頁明細須在預覽時取得。
            result["next_offset"] = Value::Null;
            if remaining > 0 {
                result["error"] = json!("inventory_shortage");
            } else {
                for (n, take) in picks {
                    self.items[n].quantity -= take
                }
                result["withdrawn"] = json!(amount);
            }
        }
        Ok(result)
    }

    // 先核對整批，再套用差異。各批的單位可以不同，只合計批次數。
    fn count(&mut self, counts: Vec<Count>, commit: bool) -> Result<Value> {
        ensure!((1..=24).contains(&counts.len()), "一次盤點 1 至 24 批");
        let mut seen = BTreeSet::new();
        let mut updates = Vec::with_capacity(counts.len());
        let mut rows = Vec::with_capacity(counts.len());
        let (mut increased, mut decreased) = (0, 0);
        for count in &counts {
            ensure!(count.quantity <= MAX_QUANTITY, "盤點數量超出範圍");
            let n = self.index(&count.id)?;
            ensure!(seen.insert(n), "盤點批次不可重複");
            let lot = &self.items[n];
            let delta = i64::from(count.quantity) - i64::from(lot.quantity);
            increased += usize::from(delta > 0);
            decreased += usize::from(delta < 0);
            if delta != 0 {
                updates.push((n, count.quantity));
            }
            rows.push(json!({
                "id":lot.id, "unit":lot.unit, "previous":lot.quantity,
                "quantity":count.quantity, "delta":delta,
            }));
        }
        let changed = updates.len();
        if commit {
            for (index, quantity) in updates {
                self.items[index].quantity = quantity;
            }
        }
        Ok(json!({
            "items":rows, "increased":increased, "decreased":decreased,
            "unchanged":rows.len()-changed, "changed":changed, "applied":if commit {changed} else {0},
        }))
    }

    fn handle(&mut self, req: Request, now: NaiveDate) -> Result<Value> {
        use Request::*;
        let date = now.to_string();
        let (expected, day, offset) = match &req {
            InventoryQuery {
                revision,
                today,
                offset,
                ..
            } => (revision.as_ref(), today.as_ref(), *offset),
            InventoryPick {
                revision,
                today,
                offset,
                ..
            } => (Some(revision), today.as_ref(), *offset),
            InventoryCountPreview { revision, today, .. } => (Some(revision), today.as_ref(), 0),
            InventoryCount { revision, today, .. } | InventoryWithdraw {
                revision, today, ..
            } => (Some(revision), Some(today), 0),
            InventoryCreate { revision, .. }
            | InventoryUpdate { revision, .. }
            | InventoryDelete { revision, .. } => (Some(revision), None, 0),
        };
        ensure!(
            offset == 0 || (expected.is_some() && day.is_some()),
            "續頁需要 revision 和 today"
        );
        if expected.is_some_and(|r| r != &self.revision) || day.is_some_and(|d| d != &date) {
            return Ok(json!({"error":"inventory_changed"}));
        }
        let mut write = !matches!(
            req,
            InventoryQuery { .. } | InventoryPick { .. } | InventoryCountPreview { .. }
        );
        let mut result = match req {
            InventoryQuery {
                view,
                location,
                text,
                days,
                offset,
                anchor_id,
                ..
            } => {
                let horizon = days.unwrap_or(30);
                ensure!(horizon <= 365, "到期範圍最多 365 天");
                let needle = clean(&text, 160)?.to_lowercase();
                let (mut stocked, mut near, mut late, mut empty) = (0usize, 0usize, 0usize, 0usize);
                let mut rows = vec![];
                for lot in &self.items {
                    if location.as_ref().is_some_and(|v| v != &lot.location)
                        || (!needle.is_empty()
                            && ![&lot.name, &lot.lot, &lot.location]
                                .iter()
                                .any(|v| v.to_lowercase().contains(&needle)))
                    {
                        continue;
                    }
                    let left = lot.date()?.map(|d| (d - now).num_days());
                    let stock = lot.quantity != 0;
                    let soon = stock && left.is_some_and(|v| (0..=i64::from(horizon)).contains(&v));
                    let expired = stock && left.is_some_and(|v| v < 0);
                    stocked += usize::from(stock);
                    near += usize::from(soon);
                    late += usize::from(expired);
                    empty += usize::from(!stock);
                    if match view {
                        View::Stock => stock,
                        View::Soon => soon,
                        View::Expired => expired,
                        View::Empty => !stock,
                        View::All => true,
                    } {
                        rows.push((lot, left));
                    }
                }
                rows.sort_by_key(|(i, _)| (i.quantity == 0, i.order()));
                let start = anchor_id.map_or(offset, |id| {
                    rows.iter()
                        .position(|(i, _)| i.id == id)
                        .unwrap_or_default()
                        / PAGE
                        * PAGE
                });
                let mut data = page(rows.len(), start)?;
                data["locations"] = json!(self.locations());
                data["days"] = json!(horizon);
                data["counts"] = json!({"stock":stocked,"soon":near,"expired":late,"empty":empty,"all":stocked+empty});
                data["items"] = Value::Array(
                    rows.into_iter()
                        .skip(start)
                        .take(PAGE)
                        .map(|(lot, left)| {
                            let mut v = json!(lot);
                            v["days_left"] = json!(left);
                            v
                        })
                        .collect(),
                );
                data
            }
            InventoryCreate { items, .. } => {
                ensure!(
                    (1..=24).contains(&items.len()) && self.items.len() + items.len() <= 4096,
                    "一次新增 1 至 24 批，最多 4096 批"
                );
                let mut created = vec![];
                for fields in items {
                    ensure!(fields.quantity.is_some(), "請填寫數量");
                    let mut lot = Lot {
                        id: Uuid::new_v4().to_string(),
                        ..Lot::default()
                    };
                    lot.apply(fields)?;
                    created.push(lot.id.clone());
                    self.items.push(lot);
                }
                json!({"created":created})
            }
            InventoryUpdate { item, id, .. } => {
                let n = self.index(&id)?;
                self.items[n].apply(item)?;
                json!({"item":self.items[n]})
            }
            InventoryCountPreview { counts, .. } => self.count(counts, false)?,
            InventoryCount { counts, .. } => {
                let report = self.count(counts, true)?;
                write = report["applied"] != 0;
                report
            }
            InventoryDelete { id, .. } => {
                let n = self.index(&id)?;
                self.items.remove(n);
                json!({"deleted":id})
            }
            InventoryPick {
                id, amount, offset, ..
            } => self.pick(&id, amount, &date, offset, false)?,
            InventoryWithdraw { id, amount, .. } => self.pick(&id, amount, &date, 0, true)?,
        };
        if write && result.get("error").is_none() {
            ensure!(self.locations().len() <= 64, "最多 64 個位置");
            self.revision = Uuid::new_v4().to_string();
        }
        result["revision"] = json!(self.revision);
        result["today"] = json!(date);
        Ok(result)
    }
}

pub(super) fn execute(dir: &Path, input: &Value) -> Result<Value> {
    let req: Request = serde_json::from_value(input.clone())?;
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("inventory.lock"))?;
    lock.try_lock().context("庫存忙碌中，請稍後重試")?;
    let path = dir.join("inventory.json");
    let mut stock: Stock = load(&path)?;
    let before = stock.revision.clone();
    let result = stock.handle(req, chrono::Local::now().date_naive())?;
    if stock.revision != before {
        save(&path, &stock)?;
    }
    Ok(result)
}

pub(super) fn daybook(dir: &Path) -> Result<Vec<super::daybook::Item>> {
    use super::daybook::{Details, Item};
    let stock: Stock = load(&dir.join("inventory.json"))?;
    let mut rows = Vec::new();
    for i in stock.items {
        if i.quantity == 0 {
            continue;
        }
        let Some(date) = i.date()? else { continue };
        ensure!(i.quantity <= MAX_QUANTITY, "庫存數量無效");
        rows.push(Item {
            id: i.id, title: i.name, date,
            details: Details::Inventory {
                location: i.location, lot: i.lot, quantity: i.quantity, unit: i.unit,
            },
        });
    }
    Ok(rows)
}
