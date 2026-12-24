//! 依指定欄位比對整列。比較用的文字正規化不改變匯出的值。
use super::*;
use ironcalc::base::types::{CellType, SheetState};

#[derive(Default, Deserialize)]
#[serde(rename_all = "snake_case")]
enum Keep {
    #[default]
    First,
    Last,
    Single,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(in crate::documents::spreadsheet) struct DistinctRows {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    columns: Option<Vec<i32>>,
    destination: Option<PagePosition>,
    #[serde(default)]
    keep: Keep,
    #[serde(default)]
    header: bool,
    #[serde(default)]
    trim: bool,
    #[serde(default)]
    ignore_case: bool,
    #[serde(default)]
    pub(super) overwrite: bool,
}

impl DistinctRows {
    fn key(&self, value: &str) -> String {
        // 保留文字前綴，讓文字「1」、數字 1 及布林值彼此有別。
        if let Some(text) = value.strip_prefix('\'') {
            let text = if self.trim { text.trim() } else { text };
            if self.ignore_case {
                return format!("'{}", text.to_lowercase());
            }
            return format!("'{text}");
        }
        value.to_owned()
    }

    pub(super) fn prepare(mut self, book: &Workbook) -> Result<(Block, Value)> {
        let Self {
            sheet,
            row,
            column,
            bottom,
            right,
            ..
        } = self;
        ensure!(
            coordinate(row, column)
                && coordinate(bottom, right)
                && row <= bottom
                && column <= right,
            "選取範圍無效"
        );
        let width = right - column + 1;
        ensure!(bottom - row + 1 <= 2048 / width, "一次最多可比對 2048 格");
        let first = row + i32::from(self.header);
        ensure!(first <= bottom, "標題下方須有資料列");
        let mut columns = self
            .columns
            .take()
            .unwrap_or_else(|| (column..=right).collect());
        ensure!(
            !columns.is_empty() && columns.len() <= width as usize,
            "請指定有效的比對欄"
        );
        columns.sort_unstable();
        ensure!(
            columns.iter().all(|c| (column..=right).contains(c))
                && columns.windows(2).all(|w| w[0] != w[1]),
            "比對欄不能重複或超出來源範圍"
        );
        let source = book
            .model
            .workbook
            .worksheet(sheet)
            .map_err(anyhow::Error::msg)?;
        ensure!(source.state == SheetState::Visible, "請指定可見工作表");

        // 直接以欄位陣列分組，避免資料中的分隔符號造成誤判。
        let mut groups = HashMap::new();
        let mut data = Vec::new();
        let mut bytes = 0;
        let mut blank = 0;
        for r in row..=bottom {
            let mut values = Vec::with_capacity(width as usize);
            for c in column..=right {
                ensure!(
                    book.model
                        .get_cell_type(sheet, r, c)
                        .map_err(anyhow::Error::msg)?
                        != CellType::ErrorValue,
                    "第 {r} 列第 {c} 欄含有錯誤值"
                );
                let value = value_input(book, sheet, r, c)?;
                bytes += value.len();
                ensure!(
                    value.len() <= CELL_LIMIT && !value.contains('\0') && bytes <= REQUEST_LIMIT,
                    "來源含無效字元或超出資料大小限制"
                );
                values.push(value);
            }
            if r >= first {
                if values.iter().all(String::is_empty) {
                    blank += 1;
                } else {
                    let key: Vec<_> = columns
                        .iter()
                        .map(|&c| self.key(&values[(c - column) as usize]))
                        .collect();
                    let group = groups.entry(key).or_insert((r, 0));
                    if matches!(self.keep, Keep::Last) {
                        group.0 = r;
                    }
                    group.1 += 1;
                }
            }
            data.push(values);
        }
        let mut selected: Vec<_> = groups
            .into_values()
            .filter_map(|(r, count)| {
                (count == 1 || !matches!(self.keep, Keep::Single)).then_some(r)
            })
            .collect();
        ensure!(!selected.is_empty(), "沒有符合條件的資料列");
        let kept = selected.len() as i32;
        if self.header {
            selected.push(row);
        }
        selected.sort_unstable();
        let start = self.destination.unwrap_or(PagePosition {
            row,
            column: right + 1,
        });
        ensure!(coordinate(start.row, start.column), "請指定有效的輸出起點");
        let end_row = start.row + selected.len() as i32 - 1;
        let end_column = start.column + width - 1;
        ensure!(coordinate(end_row, end_column), "輸出清單超出工作表邊界");
        ensure!(
            start.row > bottom || end_row < row || start.column > right || end_column < column,
            "請選擇與原始資料不重疊的輸出位置"
        );
        let mut edits = Vec::with_capacity(selected.len() * width as usize);
        for (i, &r) in selected.iter().enumerate() {
            for (j, input) in data[(r - row) as usize].drain(..).enumerate() {
                edits.push(Edit {
                    sheet,
                    row: start.row + i as i32,
                    column: start.column + j as i32,
                    input,
                    rich_runs: None,
                });
            }
        }
        let total = bottom - first + 1;
        Ok((
            Block {
                sheet,
                row: start.row,
                column: start.column,
                bottom: end_row,
                right: end_column,
                edits,
            },
            json!({"source_rows":selected, "input_rows":total, "kept_rows":kept,
                "excluded_rows":total-kept, "blank_rows":blank}),
        ))
    }
}
