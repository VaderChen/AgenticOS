//! 個人待辦清單。查詢及條件寫入共用跨程序鎖，整批驗證後才替換資料檔。
use super::{load, save, valid_calendar_date};
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, Days, Months, NaiveDate, Weekday};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{collections::BTreeSet, fs::File, path::Path};

const PAGE: usize = 8;
#[derive(Clone, Copy, Debug, Default, Deserialize, Serialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
enum Repeat {
    #[default]
    None,
    Daily,
    Weekdays,
    Weekly,
    Biweekly,
    Monthly,
    Yearly,
}

impl Repeat {
    fn inactive(&self) -> bool {
        *self == Self::None
    }

    // 由原到期日直接跳至今天之後的第一期，不逐日回放逾期紀錄。
    fn next(self, due: NaiveDate, today: NaiveDate, anchor: Option<u32>) -> Option<NaiveDate> {
        let cutoff = today.max(due);
        let date = match self {
            Self::None => return None,
            Self::Daily => cutoff.succ_opt()?,
            Self::Weekdays => {
                let next = cutoff.succ_opt()?;
                let skip = match next.weekday() {
                    Weekday::Sat => 2,
                    Weekday::Sun => 1,
                    _ => 0,
                };
                next.checked_add_days(Days::new(skip))?
            }
            Self::Weekly | Self::Biweekly => {
                let step = if self == Self::Weekly { 7 } else { 14 };
                let elapsed = (cutoff - due).num_days() as u64;
                cutoff.checked_add_days(Days::new(step - elapsed % step))?
            }
            Self::Monthly | Self::Yearly => {
                let day = anchor.unwrap_or(due.day());
                let interval = if self == Self::Monthly { 1 } else { 12 };
                let elapsed =
                    (cutoff.year() - due.year()) as u32 * 12 + cutoff.month() - due.month();
                let occurrence = |month| {
                    let first = due.with_day(1)?.checked_add_months(Months::new(month))?;
                    first
                        .with_day(day)
                        .or_else(|| first.checked_add_months(Months::new(1))?.pred_opt())
                };
                let month = elapsed / interval * interval;
                let candidate = occurrence(month)?;
                if candidate > cutoff {
                    candidate
                } else {
                    occurrence(month + interval)?
                }
            }
        };
        (date.year() <= 9999).then_some(date)
    }
}

#[derive(Clone, Serialize, Deserialize)]
struct Task {
    id: String,
    title: String,
    list: String,
    due: String,
    note: String,
    important: bool,
    completed_at: Option<String>,
    #[serde(default, skip_serializing_if = "Repeat::inactive")]
    repeat: Repeat,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    anchor_day: Option<u32>,
}

#[derive(Serialize, Deserialize)]
struct Board {
    revision: String,
    items: Vec<Task>,
}
impl Default for Board {
    fn default() -> Self {
        Self {
            revision: "empty".into(),
            items: vec![],
        }
    }
}

#[derive(Clone, Default, Deserialize)]
#[serde(deny_unknown_fields)]
struct Fields {
    title: Option<String>,
    list: Option<String>,
    due: Option<String>,
    note: Option<String>,
    important: Option<bool>,
    done: Option<bool>,
    repeat: Option<Repeat>,
}

fn clean(s: String, max: usize, lines: bool) -> Result<String> {
    let value = s.trim();
    ensure!(
        value.len() <= max
            && value
                .chars()
                .all(|c| !c.is_control() || (lines && c == '\n')),
        "文字過長或含控制字元"
    );
    Ok(value.to_owned())
}

impl Task {
    fn apply(&mut self, fields: Fields) -> Result<()> {
        if let Some(title) = fields.title {
            self.title = clean(title, 320, false)?;
        }
        ensure!(!self.title.is_empty(), "請填寫待辦標題");
        if let Some(list) = fields.list {
            self.list = clean(list, 80, false)?;
        }
        if let Some(note) = fields.note {
            self.note = clean(note.replace("\r\n", "\n"), 640, true)?;
        }
        if let Some(due) = fields.due {
            ensure!(
                due.is_empty()
                    || (valid_calendar_date(&due)
                        && !due.starts_with("0000")
                        && due.as_bytes()[4] == b'-'
                        && due.as_bytes()[7] == b'-'),
                "到期日無效"
            );
            if self.due != due {
                self.anchor_day = None;
                self.due = due;
            }
        }
        if let Some(repeat) = fields.repeat
            && self.repeat != repeat
        {
            self.repeat = repeat;
            self.anchor_day = None;
        }
        if !self.repeat.inactive() {
            ensure!(
                !self.due.is_empty(),
                "重複待辦需要到期日，清除日期前請先取消重複"
            );
            if matches!(self.repeat, Repeat::Monthly | Repeat::Yearly) && self.anchor_day.is_none()
            {
                self.anchor_day = Some(self.due.parse::<NaiveDate>()?.day());
            }
        }
        if let Some(important) = fields.important {
            self.important = important;
        }
        if let Some(done) = fields.done
            && done != self.completed_at.is_some()
        {
            self.completed_at =
                done.then(|| chrono::Utc::now().to_rfc3339_opts(chrono::SecondsFormat::Secs, true));
        }
        Ok(())
    }

    fn update(
        &mut self,
        fields: Fields,
        today: &str,
        following: &mut Vec<(String, Task)>,
    ) -> Result<()> {
        let was_open = self.completed_at.is_none();
        self.apply(fields)?;
        if self.completed_at.is_some() && !self.repeat.inactive() {
            ensure!(was_open, "請先重開待辦，再設定重複週期");
            let due = self
                .repeat
                .next(self.due.parse()?, today.parse()?, self.anchor_day)
                .context("下次日期超出範圍，請先取消重複")?;
            // 只有新一期承接週期。重開或重新勾選已完成的舊項目不會再建立下一期。
            let mut next = self.clone();
            next.id = uuid::Uuid::new_v4().to_string();
            next.due = due.to_string();
            next.completed_at = None;
            following.push((self.id.clone(), next));
            self.repeat = Repeat::None;
            self.anchor_day = None;
        }
        Ok(())
    }
}

#[derive(Deserialize)]
#[serde(tag = "op", deny_unknown_fields)]
enum Request {
    #[serde(rename = "task_query")]
    Query {
        #[serde(default)]
        view: View,
        list: Option<String>,
        #[serde(default)]
        text: String,
        #[serde(default)]
        offset: usize,
        anchor_id: Option<String>,
        revision: Option<String>,
    },
    #[serde(rename = "task_create")]
    Create {
        revision: String,
        tasks: Vec<Fields>,
    },
    #[serde(rename = "task_update")]
    Update {
        revision: String,
        id: Option<String>,
        ids: Option<Vec<String>>,
        task: Fields,
    },
    #[serde(rename = "task_delete")]
    Delete { revision: String, id: String },
}

#[derive(Default, Deserialize)]
#[serde(rename_all = "snake_case")]
enum View {
    #[default]
    Open,
    Today,
    Overdue,
    Important,
    Recurring,
    Done,
    All,
}

fn changed() -> Value {
    json!({"error":"tasks_changed","hint":"清單已變更，請重新查詢並核對"})
}

fn execute_request(board: &mut Board, request: Request, today: &str) -> Result<Value> {
    let expected = match &request {
        Request::Query {
            revision, offset, ..
        } => {
            ensure!(*offset == 0 || revision.is_some(), "續頁需要 revision");
            revision.as_ref()
        }
        Request::Create { revision, .. }
        | Request::Update { revision, .. }
        | Request::Delete { revision, .. } => Some(revision),
    };
    if expected.is_some_and(|v| v != &board.revision) {
        return Ok(changed());
    }
    let mut following = vec![];
    let mut result = match request {
        Request::Query {
            view,
            list,
            text,
            offset,
            anchor_id,
            ..
        } => {
            let needle = clean(text, 320, false)?.to_lowercase();
            let lists: BTreeSet<_> = board
                .items
                .iter()
                .map(|t| &t.list)
                .filter(|s| !s.is_empty())
                .collect();
            let mut rows = vec![];
            let mut recurring = 0usize;
            let (mut open, mut due, mut late, mut stars, mut done) = (0, 0, 0, 0, 0);
            for t in &board.items {
                if list.as_ref().is_some_and(|l| l != &t.list)
                    || (!needle.is_empty()
                        && ![&t.title, &t.list, &t.note]
                            .iter()
                            .any(|s| s.to_lowercase().contains(&needle)))
                {
                    continue;
                }
                let pending = t.completed_at.is_none();
                let is_today = pending && t.due == today;
                let overdue = pending && !t.due.is_empty() && t.due.as_str() < today;
                let important = pending && t.important;
                let repeats = pending && !t.repeat.inactive();
                recurring += usize::from(repeats);
                open += usize::from(pending);
                due += usize::from(is_today);
                late += usize::from(overdue);
                stars += usize::from(important);
                done += usize::from(!pending);
                if match view {
                    View::Open => pending,
                    View::Today => is_today,
                    View::Overdue => overdue,
                    View::Important => important,
                    View::Recurring => repeats,
                    View::Done => !pending,
                    View::All => true,
                } {
                    rows.push(t);
                }
            }
            rows.sort_by_key(|t| {
                (
                    t.completed_at.is_some(),
                    std::cmp::Reverse(&t.completed_at),
                    t.due.is_empty(),
                    &t.due,
                    !t.important,
                )
            });
            let total = rows.len();
            let offset = if let Some(anchor) = anchor_id {
                ensure!(offset == 0, "指定 anchor_id 時不可另外指定頁次");
                rows.iter()
                    .position(|t| t.id == anchor)
                    .map_or(0, |i| i / PAGE * PAGE)
            } else {
                offset
            };
            ensure!(offset <= total, "頁次超出清單");
            let end = (offset + PAGE).min(total);
            return Ok(
                json!({"revision":board.revision,"today":today,"lists":lists,"recurring_count":recurring,
                "counts":{"open":open,"today":due,"overdue":late,"important":stars,"done":done,"all":open+done},
                "total":total,"offset":offset,"previous_offset":(offset>0).then(||offset.saturating_sub(PAGE)),"next_offset":(end<total).then_some(end),"tasks":&rows[offset..end]}),
            );
        }
        Request::Create { tasks, .. } => {
            ensure!(
                (1..=24).contains(&tasks.len()) && board.items.len() + tasks.len() <= 4096,
                "一次新增 1 至 24 項，總計最多 4096 項"
            );
            let mut ids = vec![];
            for fields in tasks {
                let id = uuid::Uuid::new_v4().to_string();
                let mut task = Task {
                    id: id.clone(),
                    title: String::new(),
                    list: String::new(),
                    due: String::new(),
                    note: String::new(),
                    important: false,
                    completed_at: None,
                    repeat: Repeat::None,
                    anchor_day: None,
                };
                task.apply(fields)?;
                ensure!(
                    task.completed_at.is_none() || task.repeat.inactive(),
                    "新增重複待辦時不可標為已完成"
                );
                ids.push(id);
                board.items.push(task);
            }
            json!({"created":ids})
        }
        Request::Update { id, ids, task, .. } => {
            ensure!(
                task.title.is_some()
                    || task.list.is_some()
                    || task.due.is_some()
                    || task.note.is_some()
                    || task.important.is_some()
                    || task.done.is_some()
                    || task.repeat.is_some(),
                "請指定要更新的欄位"
            );
            match (id, ids) {
                (Some(id), None) => {
                    let item = board
                        .items
                        .iter_mut()
                        .find(|t| t.id == id)
                        .context("找不到待辦事項")?;
                    item.update(task, today, &mut following)?;
                    json!({"task":item})
                }
                (None, Some(ids)) => {
                    ensure!((1..=24).contains(&ids.len()), "一次修改 1 至 24 項");
                    ensure!(
                        task.title.is_none() && task.note.is_none(),
                        "標題和備註請逐筆修改"
                    );
                    let mut pending: BTreeSet<_> = ids.iter().collect();
                    ensure!(pending.len() == ids.len(), "待辦識別碼不可重複");
                    // 先核對整批識別碼，再套用同一份修改。版本與資料檔都只更新一次。
                    let mut selected = Vec::with_capacity(ids.len());
                    for item in &mut board.items {
                        if pending.remove(&item.id) {
                            selected.push(item);
                        }
                    }
                    ensure!(pending.is_empty(), "找不到待辦事項");
                    for item in selected {
                        item.update(task.clone(), today, &mut following)?;
                    }
                    json!({"updated":ids})
                }
                _ => anyhow::bail!("請指定 id 或 ids 其中一種"),
            }
        }
        Request::Delete { id, .. } => {
            let i = board
                .items
                .iter()
                .position(|t| t.id == id)
                .context("找不到待辦事項")?;
            board.items.remove(i);
            json!({"deleted":id})
        }
    };
    if !following.is_empty() {
        ensure!(
            board.items.len() + following.len() <= 4096,
            "待辦上限 4096 項，請先整理已完成項目"
        );
        result["scheduled"] = Value::Array(following.iter().map(|(source, next)| {
            json!({"source_id":source, "id":next.id, "due":next.due, "repeat":next.repeat})
        }).collect());
        board
            .items
            .extend(following.into_iter().map(|(_, next)| next));
    }
    ensure!(
        board
            .items
            .iter()
            .map(|t| &t.list)
            .filter(|l| !l.is_empty())
            .collect::<BTreeSet<_>>()
            .len()
            <= 64,
        "最多 64 份清單"
    );
    board.revision = uuid::Uuid::new_v4().to_string();
    result["revision"] = json!(board.revision);
    Ok(result)
}

pub(super) fn execute(dir: &Path, request: &Value) -> Result<Value> {
    let request: Request = serde_json::from_value(request.clone())?;
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("tasks.lock"))?;
    lock.try_lock().context("待辦清單忙碌中，請稍後再試")?;
    let path = dir.join("tasks.json");
    let mut board: Board = load(&path)?;
    let before = board.revision.clone();
    let result = execute_request(
        &mut board,
        request,
        &chrono::Local::now().date_naive().to_string(),
    )?;
    if board.revision != before {
        save(&path, &board)?;
    }
    Ok(result)
}

/// 快照讀取已公開的完整版本，不必等待下一次寫入，也不載入備註。
pub(super) fn due_summary(dir: &Path, today: &str) -> Result<Option<(usize, String)>> {
    #[derive(Deserialize, Default)]
    struct Snapshot {
        items: Vec<Due>,
    }
    #[derive(Deserialize)]
    struct Due {
        title: String,
        due: String,
        important: bool,
        completed_at: Option<String>,
    }
    let snapshot: Snapshot = load(&dir.join("tasks.json"))?;
    let mut count = 0;
    let mut first = None;
    let mut starred = false;
    for item in snapshot.items {
        if item.completed_at.is_some() || item.due.is_empty() || item.due.as_str() > today {
            continue;
        }
        count += 1;
        if first.as_ref().is_none_or(|(date, _): &(String, String)| {
            item.due < *date || (item.due == *date && item.important && !starred)
        }) {
            starred = item.important;
            first = Some((item.due, item.title));
        }
    }
    Ok(first.map(|(_, title)| (count, title)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn skips_missed_dates_without_shifting_the_series() {
        use Repeat::{Biweekly, Daily, Monthly, Weekdays, Weekly, Yearly};
        for (freq, due, today, anchor, expected) in [
            (Daily, "0001-01-01", "2028-02-28", None, "2028-02-29"),
            (Daily, "2028-12-31", "2027-01-01", None, "2029-01-01"),
            (Weekdays, "2026-12-18", "2026-12-18", None, "2026-12-21"),
            (Weekdays, "2026-12-12", "2026-12-19", None, "2026-12-21"),
            (Weekly, "2026-12-07", "2026-12-19", None, "2026-12-21"),
            (Biweekly, "2026-12-07", "2026-12-21", None, "2027-01-04"),
            (Monthly, "2027-12-31", "2028-02-05", Some(31), "2028-02-29"),
            (Monthly, "2028-02-29", "2028-03-30", Some(31), "2028-03-31"),
            (Monthly, "2028-02-29", "2028-03-31", Some(31), "2028-04-30"),
            (Yearly, "2024-02-29", "2026-02-27", Some(29), "2026-02-28"),
            (Yearly, "2027-02-28", "2027-03-01", Some(29), "2028-02-29"),
        ] {
            assert_eq!(
                freq.next(due.parse().unwrap(), today.parse().unwrap(), anchor)
                    .unwrap()
                    .to_string(),
                expected,
                "{freq:?} {due} {today}"
            );
        }
        let last = "9999-12-31".parse().unwrap();
        for freq in [Daily, Weekdays, Weekly, Biweekly, Monthly, Yearly] {
            assert!(freq.next(last, last, None).is_none());
        }
    }
}

pub(super) fn daybook(dir: &Path) -> Result<Vec<super::daybook::Item>> {
    use super::daybook::{Details, Item};
    let board: Board = load(&dir.join("tasks.json"))?;
    let mut rows = Vec::new();
    for task in board.items {
        if task.completed_at.is_some() || task.due.is_empty() {
            continue;
        }
        rows.push(Item {
            id: task.id, title: task.title, date: task.due.parse()?,
            details: Details::Tasks { list: task.list, important: task.important },
        });
    }
    Ok(rows)
}
