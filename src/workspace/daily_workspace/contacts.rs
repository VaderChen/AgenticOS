//! 通訊錄。清單只傳摘要，單筆查詢及指定兩筆的合併預覽才提供備註。
use super::{load, save};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{collections::HashMap, fs::File, path::Path};
use uuid::Uuid;

const PAGE: usize = 16;
const LIMIT: usize = 4096;

#[derive(Serialize, Deserialize)]
struct Book {
    revision: String,
    contacts: Vec<Contact>,
}
impl Default for Book {
    fn default() -> Self {
        Self {
            revision: "empty".into(),
            contacts: Vec::new(),
        }
    }
}

#[derive(Serialize, Deserialize)]
struct Contact {
    id: String,
    #[serde(flatten)]
    fields: Fields,
}

#[derive(Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Fields {
    name: String,
    #[serde(default)]
    organization: String,
    #[serde(default)]
    email: String,
    #[serde(default)]
    phone: String,
    #[serde(default)]
    note: String,
    #[serde(default)]
    favorite: bool,
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Request {
    ContactsQuery {
        revision: Option<String>,
        id: Option<String>,
        #[serde(default)]
        text: String,
        #[serde(default)]
        favorites: bool,
        #[serde(default)]
        duplicates: bool,
        matches_for: Option<String>,
        #[serde(default)]
        offset: usize,
        anchor: Option<String>,
    },
    ContactsCreate {
        revision: String,
        contact: Fields,
    },
    ContactsUpdate {
        revision: String,
        id: String,
        contact: serde_json::Map<String, Value>,
    },
    ContactsDelete {
        revision: String,
        id: String,
    },
    ContactsMergePreview(Merge),
    ContactsMerge(Merge),
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Merge {
    revision: String,
    id: String,
    other_id: String,
    #[serde(default)]
    choices: HashMap<String, Source>,
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum Source {
    Keep,
    Other,
}

struct MatchKeys {
    email: String,
    phone: String,
}

impl MatchKeys {
    fn new(fields: &Fields) -> Self {
        Self {
            email: fields.email.to_ascii_lowercase(),
            phone: digits(&fields.phone),
        }
    }

    fn matches(&self, other: &Self) -> bool {
        (!self.email.is_empty() && self.email == other.email)
            || (!self.phone.is_empty() && self.phone == other.phone)
    }
}

fn digits(value: &str) -> String {
    value.chars().filter(char::is_ascii_digit).collect()
}

impl Fields {
    fn validate(&mut self) -> Result<()> {
        for (text, limit) in [
            (&mut self.name, 80),
            (&mut self.organization, 100),
            (&mut self.email, 254),
            (&mut self.phone, 48),
        ] {
            *text = text.trim().to_owned();
            ensure!(
                text.encode_utf16().count() <= limit && !text.chars().any(char::is_control),
                "聯絡人欄位過長或包含控制字元"
            );
        }
        ensure!(!self.name.is_empty(), "請填寫姓名");
        ensure!(
            self.email.is_empty() || crate::workspace::mailto::email(&self.email),
            "請填寫單一有效電子郵件地址"
        );
        ensure!(
            self.phone.is_empty()
                || (!digits(&self.phone).is_empty()
                    && self
                        .phone
                        .bytes()
                        .all(|b| b.is_ascii_digit() || b" +()-.*#xX".contains(&b))),
            "電話格式不正確"
        );
        self.note = self
            .note
            .replace("\r\n", "\n")
            .replace('\r', "\n")
            .trim()
            .to_owned();
        ensure!(
            self.note.encode_utf16().count() <= 512
                && !self
                    .note
                    .chars()
                    .any(|c| c.is_control() && !matches!(c, '\n' | '\t')),
            "備註格式不正確"
        );
        Ok(())
    }
}

fn changed() -> Value {
    json!({"error":"contacts_changed","hint":"聯絡人已變更，請重新查詢並核對資料"})
}

impl Book {
    fn position(&self, id: &str) -> Result<usize> {
        self.contacts
            .iter()
            .position(|c| c.id == id)
            .context("找不到指定聯絡人")
    }

    // 預覽與寫入走相同規則。寫入時只接受欄位來源，重新從已鎖定的通訊錄產生結果。
    fn merge(&mut self, request: Merge, apply: bool) -> Result<Value> {
        let Merge {
            id,
            other_id,
            mut choices,
            ..
        } = request;
        ensure!(id != other_id, "須指定兩筆不同的聯絡人");
        let a = self.position(&id)?;
        let b = self.position(&other_id)?;
        let keep = &self.contacts[a];
        let other = &self.contacts[b];
        let right = &other.fields;
        ensure!(
            MatchKeys::new(&keep.fields).matches(&MatchKeys::new(right)),
            "兩筆聯絡人沒有共同的電話或信箱"
        );
        let mut merged = keep.fields.clone();
        merged.favorite |= right.favorite;
        let mut note = std::mem::take(&mut merged.note);
        if !right.note.is_empty() && note != right.note {
            if !note.is_empty() {
                note.push_str("\n\n");
            }
            note.push_str(&right.note);
        }
        let mut conflicts = Vec::new();
        let mut missing = Vec::new();
        for (key, field, value) in [
            ("name", &mut merged.name, &right.name),
            (
                "organization",
                &mut merged.organization,
                &right.organization,
            ),
            ("email", &mut merged.email, &right.email),
            ("phone", &mut merged.phone, &right.phone),
        ] {
            if field.is_empty() {
                field.clone_from(value);
            } else if !value.is_empty() && field != value {
                // 相同門號的排版差異不必詢問。國碼、分機與特殊撥號字元仍需核對。
                let dial = |s: &str| {
                    s.replace([' ', '(', ')', '-', '.'], "")
                        .to_ascii_lowercase()
                };
                if (key == "email" && field.eq_ignore_ascii_case(value))
                    || (key == "phone" && dial(field) == dial(value))
                {
                    continue;
                }
                conflicts.push(key);
                let alternate = match choices.remove(key) {
                    Some(Source::Other) => std::mem::replace(field, value.clone()),
                    Some(Source::Keep) => value.clone(),
                    None => {
                        missing.push(key);
                        continue;
                    }
                };
                if !note.is_empty() {
                    note.push('\n');
                }
                note.push_str(&alternate);
            }
        }
        ensure!(choices.is_empty(), "只能為有差異的欄位指定來源");
        merged.note = note;
        let too_long = merged.note.encode_utf16().count() > 512;
        let ready = missing.is_empty() && !too_long;
        if !apply {
            return Ok(json!({
                "revision":self.revision, "keep":keep, "other":other, "conflicts":conflicts,
                "missing":missing, "note_too_long":too_long, "ready":ready,
                "result":missing.is_empty().then_some(&merged)
            }));
        }
        ensure!(missing.is_empty(), "請先為每個衝突欄位選擇來源");
        ensure!(!too_long, "合併後備註超過 512 字，請先編輯聯絡人");
        merged.validate()?;
        self.contacts[a].fields = merged;
        self.contacts.remove(b);
        Ok(json!({"id":id,"removed_id":other_id,"merged":true}))
    }

    fn list(
        &self,
        text: &str,
        favorites: bool,
        duplicates: bool,
        matches_for: Option<String>,
        mut offset: usize,
        anchor: Option<String>,
    ) -> Result<Value> {
        ensure!(
            text.encode_utf16().count() <= 120 && !text.chars().any(char::is_control),
            "搜尋文字格式不正確"
        );
        let text = text.to_lowercase();
        let terms: Vec<_> = text
            .split_whitespace()
            .map(|term| {
                let phone = term
                    .bytes()
                    .all(|b| b.is_ascii_digit() || b"+-().".contains(&b));
                (term, if phone { digits(term) } else { String::new() })
            })
            .collect();
        // 比對整本通訊錄，避免同一組重複資料分頁或套用篩選後消失。
        let target = matches_for
            .as_deref()
            .map(|id| self.position(id))
            .transpose()?;
        let keys: Vec<_> = self
            .contacts
            .iter()
            .map(|c| MatchKeys::new(&c.fields))
            .collect();
        // 只借用已正規化的字串，不再為每筆信箱和電話配置第二份文字。
        let mut emails = HashMap::new();
        let mut phones = HashMap::new();
        if target.is_none() {
            for key in &keys {
                if !key.email.is_empty() {
                    *emails.entry(&key.email).or_insert(0usize) += 1;
                }
                if !key.phone.is_empty() {
                    *phones.entry(&key.phone).or_insert(0usize) += 1;
                }
            }
        }
        let mut rows = Vec::new();
        for (i, (c, key)) in self.contacts.iter().zip(&keys).enumerate() {
            if target.is_some_and(|t| i == t || !key.matches(&keys[t])) {
                continue;
            }
            let MatchKeys { email, phone } = key;
            let f = &c.fields;
            if favorites && !f.favorite {
                continue;
            }
            let duplicate = target.is_some()
                || emails.get(email).is_some_and(|n| *n > 1)
                || phones.get(phone).is_some_and(|n| *n > 1);
            if duplicates && !duplicate {
                continue;
            }
            if !terms.is_empty() {
                let searchable =
                    format!("{}\n{}\n{email}\n{}", f.name, f.organization, f.phone).to_lowercase();
                if !terms.iter().all(|(term, num)| {
                    searchable.contains(term) || !num.is_empty() && phone.contains(num)
                }) {
                    continue;
                }
            }
            rows.push((c, duplicate));
        }
        if let Some(id) = anchor {
            ensure!(offset == 0, "不能同時指定定位與頁碼");
            offset = rows.iter().position(|(c, _)| c.id == id).unwrap_or(0) / PAGE * PAGE;
        }
        let total = rows.len();
        let contacts: Vec<_> = rows.get(offset..).context("查詢位置無效")?.iter().take(PAGE).map(|(c,duplicate)| {
            let f = &c.fields;
            json!({"id":c.id,"name":f.name,"organization":f.organization,"email":f.email,"phone":f.phone,
                "favorite":f.favorite,"duplicate":duplicate})
        }).collect();
        let next = offset + contacts.len();
        Ok(
            json!({"revision":self.revision,"total":total,"offset":offset,"contacts":contacts,
            "next_offset":(next<total).then_some(next), "previous_offset":(offset>0).then_some(offset.saturating_sub(PAGE))}),
        )
    }
}

pub(super) fn execute(dir: &Path, request: &Value) -> Result<Value> {
    let request: Request = serde_json::from_value(request.clone()).context("聯絡人操作參數錯誤")?;
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(dir.join("contacts.lock"))?;
    lock.try_lock().context("通訊錄忙碌中，請稍後再試")?;
    let path = dir.join("contacts.json");
    let mut book: Book = load(&path)?;
    let revision = match &request {
        Request::ContactsQuery {
            revision, offset, ..
        } => {
            ensure!(*offset == 0 || revision.is_some(), "續頁須指定通訊錄版本");
            revision.as_ref()
        }
        Request::ContactsCreate { revision, .. }
        | Request::ContactsUpdate { revision, .. }
        | Request::ContactsDelete { revision, .. } => Some(revision),
        Request::ContactsMergePreview(m) | Request::ContactsMerge(m) => Some(&m.revision),
    };
    if revision.is_some_and(|r| *r != book.revision) {
        return Ok(changed());
    }
    let result = match request {
        Request::ContactsQuery {
            id,
            text,
            favorites,
            duplicates,
            matches_for,
            offset,
            anchor,
            ..
        } => {
            if let Some(id) = id {
                ensure!(
                    text.is_empty()
                        && !favorites
                        && !duplicates
                        && offset == 0
                        && anchor.is_none()
                        && matches_for.is_none(),
                    "單筆查詢不能同時篩選"
                );
                let contact = &book.contacts[book.position(&id)?];
                let email = &contact.fields.email;
                let uri = if email.is_empty() {
                    None
                } else {
                    Some(crate::workspace::mailto::link(
                        &json!({"to":email}).to_string(),
                    )?)
                };
                return Ok(json!({"revision":book.revision,"contact":contact,"uri":uri}));
            }
            return book.list(&text, favorites, duplicates, matches_for, offset, anchor);
        }
        Request::ContactsMergePreview(m) => return book.merge(m, false),
        Request::ContactsMerge(m) => book.merge(m, true)?,
        Request::ContactsDelete { id, .. } => {
            let index = book.position(&id)?;
            book.contacts.remove(index);
            json!({"id":id,"deleted":true})
        }
        Request::ContactsCreate { mut contact, .. } => {
            ensure!(book.contacts.len() < LIMIT, "通訊錄已達上限");
            contact.validate()?;
            let id = Uuid::new_v4().to_string();
            book.contacts.push(Contact {
                id: id.clone(),
                fields: contact,
            });
            json!({"id":id,"created":true})
        }
        Request::ContactsUpdate { id, contact, .. } => {
            ensure!(!contact.is_empty(), "請指定要修改的欄位");
            let index = book.position(&id)?;
            // 清單不含備註。部分更新只覆蓋指定欄位，再由同一份欄位定義驗證完整資料。
            let mut merged = serde_json::to_value(&book.contacts[index].fields)?;
            merged
                .as_object_mut()
                .context("聯絡人資料格式錯誤")?
                .extend(contact);
            let mut updated: Fields = serde_json::from_value(merged)?;
            updated.validate()?;
            book.contacts[index].fields = updated;
            json!({"id":id,"updated":true})
        }
    };
    book.contacts
        .sort_by_cached_key(|c| c.fields.name.to_lowercase());
    book.revision = Uuid::new_v4().to_string();
    save(&path, &book)?;
    let mut result = result;
    result["revision"] = json!(book.revision);
    Ok(result)
}
