//! 篩選檢視只讀取公式重算後的顯示值，不更改 XLSX 的原始順序和隱藏列。
use super::*;
use ironcalc::base::{cell::CellValue, types::SheetState};
use std::cmp::Ordering;
use std::collections::{BTreeMap, HashSet};

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct FilterRange {
    pub(super) sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    #[serde(default)]
    criteria: Vec<Criterion>,
    #[serde(default)]
    sort: Vec<SortColumn>,
    #[serde(default)]
    offset: usize,
    choices: Option<i32>,
    frequency: Option<Frequency>,
    #[serde(default)]
    query: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Frequency {
    column: i32,
    mode: FrequencyMode,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum FrequencyMode {
    Duplicate,
    Unique,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Criterion {
    column: i32,
    values: Vec<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SortColumn {
    column: i32,
    #[serde(default)]
    descending: bool,
}

impl SortColumn {
    fn compare(&self, a: &CellValue, b: &CellValue) -> Ordering {
        use CellValue::*;
        // 空白和回傳空字串的公式在兩種方向都排最後。
        let order = match (a, b) {
            (None, None) => return Ordering::Equal,
            (None, _) => return Ordering::Greater,
            (_, None) => return Ordering::Less,
            (Number(x), Number(y)) => x.total_cmp(y),
            (String(x), String(y)) => x.cmp(y),
            (Boolean(x), Boolean(y)) => x.cmp(y),
            (Number(_), _) | (String(_), Boolean(_)) => Ordering::Less,
            _ => Ordering::Greater,
        };
        if self.descending {
            order.reverse()
        } else {
            order
        }
    }
}

impl FilterRange {
    fn sort_rows(&self, book: &Workbook, indices: &mut [i32]) -> Result<()> {
        // 先排次要欄，再穩定排序主要欄。每輪只保留一欄鍵值，不複製整張表。
        for key in self.sort.iter().rev() {
            let mut bytes = 0;
            let mut values = Vec::with_capacity(indices.len());
            for &row in indices.iter() {
                let raw = book
                    .model
                    .get_cell_value_by_index(self.sheet, row, key.column)
                    .map_err(anyhow::Error::msg)?;
                let value = match raw {
                    CellValue::String(s) if s.is_empty() => CellValue::None,
                    CellValue::String(s) => {
                        let text = s.to_lowercase();
                        bytes += text.len();
                        ensure!(bytes <= 16 * 1024 * 1024, "排序文字超過 16 MiB，請縮小範圍");
                        CellValue::String(text)
                    }
                    other => other,
                };
                values.push((row, value));
            }
            values.sort_by(|a, b| key.compare(&a.1, &b.1));
            for (index, (row, _)) in indices.iter_mut().zip(values) {
                *index = row;
            }
        }
        Ok(())
    }

    pub(super) fn read(&self, book: &Workbook) -> Result<Value> {
        ensure!(
            coordinate(self.row, self.column)
                && coordinate(self.bottom, self.right)
                && self.bottom > self.row
                && self.right >= self.column,
            "請選取標題列及至少一列資料"
        );
        let width = self.right - self.column + 1;
        let height = self.bottom - self.row;
        ensure!(
            width <= 32 && width * height <= 100_000 && self.offset <= height as usize,
            "篩選最多 32 欄、十萬個資料格，請縮小選區或檢查位移"
        );
        let sheet = book
            .model
            .workbook
            .worksheet(self.sheet)
            .map_err(anyhow::Error::msg)?;
        ensure!(sheet.state == SheetState::Visible, "請指定可見工作表");
        let columns = self.column..=self.right;
        ensure!(
            self.choices.is_none_or(|col| columns.contains(&col))
                && (self.query.is_empty() || self.choices.is_some())
                && self.query.len() <= 512,
            "請檢查篩選欄與搜尋文字"
        );
        if let Some(rule) = &self.frequency {
            ensure!(
                columns.contains(&rule.column) && self.choices.is_none(),
                "次數篩選須指定選區內的欄，且不可同時查詢候選值"
            );
        }
        let mut order = HashSet::new();
        ensure!(
            self.sort
                .iter()
                .all(|key| columns.contains(&key.column) && order.insert(key.column)),
            "排序欄必須在範圍內且不能重複"
        );
        let mut conditions = BTreeMap::new();
        for rule in &self.criteria {
            ensure!(
                columns.contains(&rule.column)
                    && !conditions.contains_key(&rule.column)
                    && (1..=256).contains(&rule.values.len())
                    && rule.values.iter().all(|text| text.len() <= CELL_LIMIT),
                "每欄請指定一組 1 至 256 個篩選值"
            );
            conditions.insert(
                rule.column,
                rule.values
                    .iter()
                    .map(String::as_str)
                    .collect::<HashSet<_>>(),
            );
        }
        let value = |row, col| -> Result<String> {
            let text = book
                .model
                .get_formatted_cell_value(self.sheet, row, col)
                .map_err(anyhow::Error::msg)?;
            ensure!(text.len() <= CELL_LIMIT, "篩選值長度超過上限");
            Ok(text)
        };
        // 記錄每個非空顯示值的首列，第二次遇到時一併標記首列。
        let mut first = std::collections::HashMap::<String, usize>::new();
        let mut repeated = Vec::new();
        let mut matches = 0;
        let mut indices = Vec::new();
        let mut choices = BTreeMap::<String, usize>::new();
        let mut clipped = false;
        let query = self.query.to_lowercase();
        let mut bytes = 0;
        for row in self.row + 1..=self.bottom {
            let mut current = true;
            let mut other = true;
            for (&col, allowed) in &conditions {
                if !allowed.contains(value(row, col)?.as_str()) {
                    if Some(col) == self.choices {
                        current = false;
                    } else {
                        other = false;
                        break;
                    }
                }
            }
            if !other {
                continue;
            }
            // 展開某一欄時仍可選取該欄目前排除的值，其他欄的條件繼續生效。
            if let Some(col) = self.choices {
                let text = value(row, col)?;
                if query.is_empty() || text.to_lowercase().contains(&query) {
                    if let Some(n) = choices.get_mut(&text) {
                        *n += 1;
                    } else if choices.len() < 256 && bytes + text.len() <= 128 * 1024 {
                        bytes += text.len();
                        choices.insert(text, 1);
                    } else {
                        clipped = true;
                    }
                }
            }
            if !current {
                continue;
            }
            if let Some(rule) = &self.frequency {
                let key = value(row, rule.column)?;
                if key.is_empty() {
                    continue;
                }
                if let Some(&index) = first.get(&key) {
                    repeated[index] = true;
                    repeated.push(true);
                } else {
                    bytes += key.len();
                    ensure!(
                        bytes <= 16 * 1024 * 1024,
                        "次數篩選文字超過 16 MiB，請縮小範圍"
                    );
                    first.insert(key, indices.len());
                    repeated.push(false);
                }
                indices.push(row);
                continue;
            }
            if self.choices.is_none()
                && (!self.sort.is_empty()
                    || (matches >= self.offset && indices.len() < PAGE_ROWS as usize))
            {
                indices.push(row);
            }
            matches += 1;
        }
        if let Some(rule) = &self.frequency {
            let duplicate = matches!(rule.mode, FrequencyMode::Duplicate);
            drop(first);
            let mut flags = repeated.into_iter();
            indices.retain(|_| flags.next() == Some(duplicate));
            matches = indices.len();
        }
        let mut result =
            json!({"revision":book.revision,"sheet":self.sheet,"total":height,"matches":matches});
        if self.choices.is_some() {
            result["choices"] = json!(choices.into_iter().collect::<Vec<_>>());
            result["clipped"] = json!(clipped);
        } else {
            self.sort_rows(book, &mut indices)?;
            let skip = if self.sort.is_empty() && self.frequency.is_none() {
                0
            } else {
                self.offset
            };
            let mut rows = Vec::new();
            for row in indices.into_iter().skip(skip).take(PAGE_ROWS as usize) {
                let mut cells = Vec::new();
                for col in columns.clone() {
                    let mut text = value(row, col)?;
                    text.truncate(text.floor_char_boundary(text.len().min(768)));
                    cells.push(text);
                }
                rows.push(json!({"row":row,"cells":cells}));
            }
            let headers = columns
                .map(|col| value(self.row, col))
                .collect::<Result<Vec<_>>>()?;
            let end = self.offset + rows.len();
            result["headers"] = json!(headers);
            result["next_offset"] = json!((end < matches).then_some(end));
            result["rows"] = Value::Array(rows);
        }
        Ok(result)
    }
}
