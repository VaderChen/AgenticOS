//! 篩選檢視只讀取公式重算後的數值與顯示值，不更改 XLSX 的原始順序和隱藏列。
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
    rank: Option<Rank>,
    #[serde(default)]
    query: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Rank {
    column: i32,
    mode: RankMode,
    count: Option<usize>,
    percent: Option<usize>,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum RankMode {
    Top,
    Bottom,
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
#[serde(untagged, deny_unknown_fields)]
enum Criterion {
    Values {
        column: i32,
        values: Vec<String>,
        #[serde(default)]
        exclude: bool,
    },
    Text {
        column: i32,
        text: String,
        operator: TextOperator,
        #[serde(default)]
        exclude: bool,
    },
    Numeric {
        column: i32,
        min: Option<f64>,
        max: Option<f64>,
    },
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SortColumn {
    column: i32,
    #[serde(default)]
    descending: bool,
}

#[derive(Deserialize, Clone, Copy)]
#[serde(rename_all = "snake_case")]
enum TextOperator {
    Contains,
    StartsWith,
    EndsWith,
}

enum DisplayFilter<'a> {
    Values(HashSet<&'a str>),
    Text(TextOperator, String),
}

impl DisplayFilter<'_> {
    fn accepts(&self, text: &str) -> bool {
        match self {
            Self::Values(values) => values.contains(text),
            Self::Text(op, pattern) => {
                let lower;
                let text = if text.is_ascii() && !text.bytes().any(|b| b.is_ascii_uppercase()) {
                    text
                } else {
                    lower = text.to_lowercase();
                    &lower
                };
                match op {
                    TextOperator::Contains => text.contains(pattern),
                    TextOperator::StartsWith => text.starts_with(pattern),
                    TextOperator::EndsWith => text.ends_with(pattern),
                }
            }
        }
    }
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

// 只排列這一頁。呼叫端以先前的排名打破同值，分割後仍保留次要欄與原列順序。
fn sort_window<T>(values: &mut [T], offset: usize, compare: impl Fn(&T, &T) -> Ordering) {
    if offset >= values.len() {
        return;
    }
    if offset > 0 {
        values.select_nth_unstable_by(offset, &compare);
    }
    let tail = &mut values[offset..];
    let count = PAGE_ROWS as usize;
    if tail.len() > count {
        tail.select_nth_unstable_by(count, &compare);
        tail[..count].sort_unstable_by(compare);
    } else {
        tail.sort_unstable_by(compare);
    }
}

impl FilterRange {
    // 只選取分界值，不排序整份資料。第二次掃描保留原列順序與所有同分列。
    fn ranked_rows(&self, book: &Workbook, indices: &mut Vec<i32>, rank: &Rank) -> Result<()> {
        // 查詢範圍最多十萬格。全選時只需濾掉非數值，不保留額外的數值陣列。
        let all = rank.percent == Some(100) || rank.count.is_some_and(|n| n >= indices.len());
        let mut numbers = Vec::with_capacity(if all { 0 } else { indices.len() });
        let mut used = 0;
        for i in 0..indices.len() {
            let row = indices[i];
            let raw = book
                .model
                .get_cell_value_by_index(self.sheet, row, rank.column)
                .map_err(anyhow::Error::msg)?;
            if let CellValue::Number(n) = raw
                && n.is_finite()
            {
                indices[used] = row;
                if !all {
                    numbers.push(n);
                }
                used += 1;
            }
        }
        indices.truncate(used);
        let count = match (rank.count, rank.percent) {
            (Some(n), None) => n,
            (None, Some(p)) => (used * p).div_ceil(100),
            _ => anyhow::bail!("排名須指定筆數或百分比"),
        };
        if count >= used {
            return Ok(());
        }
        let top = matches!(rank.mode, RankMode::Top);
        let position = if top {
            used - count
        } else {
            count - 1
        };
        let mut keys = numbers.clone();
        let cutoff = *keys.select_nth_unstable_by(position, f64::total_cmp).1;
        let mut values = numbers.into_iter();
        indices.retain(|_| {
            let n = values.next().unwrap();
            if top { n >= cutoff } else { n <= cutoff }
        });
        Ok(())
    }

    fn sort_rows(&self, book: &Workbook, indices: &mut [i32]) -> Result<()> {
        // 先排次要欄，再穩定排序主要欄。每輪只保留一欄鍵值，不複製整張表。
        for (column_index, key) in self.sort.iter().enumerate().rev() {
            let mut bytes = 0;
            let mut values = Vec::with_capacity(indices.len());
            for (rank, &row) in indices.iter().enumerate() {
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
                values.push((row, rank as u32, value));
            }
            if column_index == 0 {
                sort_window(&mut values, self.offset, |a, b| {
                    key.compare(&a.2, &b.2).then_with(|| a.1.cmp(&b.1))
                });
                for (index, item) in indices
                    .iter_mut()
                    .zip(&values)
                    .skip(self.offset)
                    .take(PAGE_ROWS as usize)
                {
                    *index = item.0;
                }
            } else {
                values.sort_by(|a, b| key.compare(&a.2, &b.2));
                for (index, item) in indices.iter_mut().zip(values) {
                    *index = item.0;
                }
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
        if let Some(rank) = &self.rank {
            ensure!(
                columns.contains(&rank.column)
                    && matches!((rank.count, rank.percent),
                        (Some(1..=100_000), None) | (None, Some(1..=100)))
                    && self.choices.is_none(),
                "排名須指定選區內的欄，筆數（1 至 100000）與百分比（1 至 100）擇一，不可同時查詢候選值"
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
        let mut ranges = BTreeMap::new();
        for rule in &self.criteria {
            let &col = match rule {
                Criterion::Values { column, .. }
                | Criterion::Text { column, .. }
                | Criterion::Numeric { column, .. } => column,
            };
            ensure!(
                columns.contains(&col)
                    && !conditions.contains_key(&col)
                    && !ranges.contains_key(&col),
                "每欄只能指定一組選區內的篩選條件"
            );
            match rule {
                Criterion::Values {
                    values, exclude, ..
                } => {
                    ensure!(
                        (1..=256).contains(&values.len())
                            && values.iter().all(|t| t.len() <= CELL_LIMIT),
                        "每欄請指定一組 1 至 256 個篩選值"
                    );
                    conditions.insert(
                        col,
                        (
                            DisplayFilter::Values(values.iter().map(String::as_str).collect()),
                            *exclude,
                        ),
                    );
                }
                Criterion::Text {
                    text,
                    operator,
                    exclude,
                    ..
                } => {
                    ensure!(
                        !text.is_empty() && text.len() <= CELL_LIMIT,
                        "文字條件不可為空或超過儲存格長度上限"
                    );
                    conditions.insert(
                        col,
                        (
                            DisplayFilter::Text(*operator, text.to_lowercase()),
                            *exclude,
                        ),
                    );
                }
                Criterion::Numeric { min, max, .. } => {
                    ensure!(
                        (min.is_some() || max.is_some())
                            && min.zip(*max).is_none_or(|(a, b)| a <= b),
                        "請提供數值下限或上限，下限不可大於上限"
                    );
                    ranges.insert(
                        col,
                        min.unwrap_or(f64::NEG_INFINITY)..=max.unwrap_or(f64::INFINITY),
                    );
                }
            }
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
        let target = self
            .choices
            .or_else(|| self.frequency.as_ref().map(|rule| rule.column));
        let rows = self.row + 1..=self.bottom;
        // 未套用條件時直接取當頁列號，頁數可由選區高度算出。
        if self.rank.is_none()
            && target.is_none()
            && ranges.is_empty()
            && conditions.is_empty()
            && self.sort.is_empty()
        {
            matches = height as usize;
            indices.extend(rows.skip(self.offset).take(PAGE_ROWS as usize));
        } else {
            'rows: for row in rows {
                let mut displayed = None;
                let mut current = true;
                // 先檢查實際數值，未通過的列不必配置格式化文字。
                for (&col, range) in &ranges {
                    let raw = book
                        .model
                        .get_cell_value_by_index(self.sheet, row, col)
                        .map_err(anyhow::Error::msg)?;
                    if !matches!(raw, CellValue::Number(n) if range.contains(&n)) {
                        if Some(col) != self.choices {
                            continue 'rows;
                        }
                        current = false;
                    }
                }
                let mut other = true;
                for (&col, (filter, exclude)) in &conditions {
                    let text = value(row, col)?;
                    let accepted = filter.accepts(&text) != *exclude;
                    if Some(col) == target {
                        displayed = Some(text);
                    }
                    if !accepted {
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
                    let text = match displayed.take() {
                        Some(text) => text,
                        None => value(row, col)?,
                    };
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
                    let key = match displayed {
                        Some(text) => text,
                        None => value(row, rule.column)?,
                    };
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
                    && (self.rank.is_some()
                        || !self.sort.is_empty()
                        || (matches >= self.offset && indices.len() < PAGE_ROWS as usize))
                {
                    indices.push(row);
                }
                matches += 1;
            }
        }
        if let Some(rule) = &self.frequency {
            let duplicate = matches!(rule.mode, FrequencyMode::Duplicate);
            drop(first);
            let mut flags = repeated.into_iter();
            indices.retain(|_| flags.next() == Some(duplicate));
            matches = indices.len();
        }
        if let Some(rank) = &self.rank {
            self.ranked_rows(book, &mut indices, rank)?;
            matches = indices.len();
        }
        let mut result =
            json!({"revision":book.revision,"sheet":self.sheet,"total":height,"matches":matches});
        if self.choices.is_some() {
            result["choices"] = json!(choices.into_iter().collect::<Vec<_>>());
            result["clipped"] = json!(clipped);
        } else {
            self.sort_rows(book, &mut indices)?;
            let skip = if self.rank.is_none() && self.sort.is_empty() && self.frequency.is_none() {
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;

    #[test]
    fn window_matches_stable_sort() {
        for size in [0usize, 1, 27, 28, 29, 56, 127, 999] {
            for descending in [false, true] {
                let key = SortColumn {
                    column: 1,
                    descending,
                };
                let source = || {
                    (0..size)
                        .map(|rank| {
                            let value = match rank % 9 {
                                0 => CellValue::None,
                                1 => CellValue::Boolean(rank % 2 == 1),
                                2 => CellValue::String((rank % 7).to_string()),
                                _ => CellValue::Number((rank * 71 % 17) as f64),
                            };
                            (rank, value)
                        })
                        .collect::<Vec<_>>()
                };
                let mut expected = source();
                expected.sort_by(|a, b| key.compare(&a.1, &b.1));
                for offset in
                    (0..=size + 1)
                        .step_by(7)
                        .chain([size.saturating_sub(1), size, size + 1])
                {
                    let mut actual = source();
                    sort_window(&mut actual, offset, |a, b| {
                        key.compare(&a.1, &b.1).then_with(|| a.0.cmp(&b.0))
                    });
                    let page = |v: &[(usize, CellValue)]| {
                        v.iter()
                            .skip(offset)
                            .take(PAGE_ROWS as usize)
                            .map(|p| p.0)
                            .collect::<Vec<_>>()
                    };
                    assert_eq!(page(&expected), page(&actual));
                }
            }
        }
    }

    #[test]
    fn large_page_comparisons() {
        let source: Vec<_> = (0u32..100_000)
            .map(|i| (i.wrapping_mul(2654435761) % 10007, i))
            .collect();
        let full = Cell::new(0usize);
        let mut expected = source.clone();
        expected.sort_by(|a, b| {
            full.set(full.get() + 1);
            a.0.cmp(&b.0)
        });
        for offset in [0, 50000, 99972] {
            let count = Cell::new(0usize);
            let mut actual = source.clone();
            sort_window(&mut actual, offset, |a, b| {
                count.set(count.get() + 1);
                a.cmp(b)
            });
            let range = offset..offset + PAGE_ROWS as usize;
            assert_eq!(actual[range.clone()], expected[range]);
            println!(
                "位移 {offset}，完整排序比較 {} 次，當頁比較 {} 次",
                full.get(),
                count.get()
            );
            assert!(count.get() < full.get());
        }
    }
}
