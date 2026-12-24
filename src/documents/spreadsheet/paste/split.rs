//! 每個來源格各是一筆記錄。先讀完所有來源，才能安全地把結果寫回重疊範圍。
use super::*;
use ironcalc::base::types::{CellType, SheetState};

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(in crate::documents::spreadsheet) struct SplitText {
    sheet: u32,
    row: i32,
    bottom: i32,
    column: i32,
    delimiter: char,
    destination: Option<PagePosition>,
    #[serde(default)]
    merge_delimiters: bool,
    #[serde(default)]
    trim: bool,
    #[serde(default)]
    pub(super) overwrite: bool,
}

// 以儲存格為記錄邊界，換行留在欄內。只有欄首的雙引號會開始引用。
fn fields(
    text: &str,
    delimiter: char,
    merge: bool,
    trim: bool,
    limit: usize,
) -> Result<Vec<String>> {
    let mut chars = text.chars().peekable();
    let mut output = Vec::new();
    // 明確要求修剪空白時，也允許引用欄外出現空白，不能吃掉空格或 Tab 分隔符號。
    let padding = |ch: &char| trim && *ch != delimiter && ch.is_whitespace();
    loop {
        ensure!(output.len() < limit, "分欄後超出工作表邊界或 2048 格上限");
        while chars.next_if(padding).is_some() {}
        let mut field = String::new();
        if chars.next_if_eq(&'"').is_some() {
            loop {
                let ch = chars.next().context("缺少結尾引號")?;
                if ch == '"' && chars.next_if_eq(&'"').is_none() {
                    break;
                }
                field.push(ch);
            }
            while chars.next_if(padding).is_some() {}
            ensure!(
                chars.peek().is_none_or(|ch| *ch == delimiter),
                "結尾引號後應接分隔符號"
            );
        } else {
            while let Some(ch) = chars.next_if(|ch| *ch != delimiter) {
                field.push(ch);
            }
        }
        let value = if trim { field.trim() } else { &field };
        output.push(if value.is_empty() {
            String::new()
        } else {
            format!("'{value}")
        });
        if chars.next().is_none() {
            break;
        }
        if merge {
            while chars.next_if_eq(&delimiter).is_some() {}
        }
    }
    Ok(output)
}

impl SplitText {
    pub(super) fn prepare(self, book: &Workbook) -> Result<Block> {
        let Self {
            sheet,
            row,
            bottom,
            column,
            delimiter,
            destination,
            merge_delimiters,
            trim,
            ..
        } = self;
        ensure!(
            coordinate(row, column) && (row..=ROW_LIMIT).contains(&bottom),
            "請選取同一欄中的連續儲存格"
        );
        ensure!(
            !delimiter.is_control() && delimiter != '"' || delimiter == '\t',
            "請使用一個非雙引號的可見字元、空格或 Tab"
        );
        let start = destination.unwrap_or(PagePosition {
            row,
            column: column + 1,
        });
        let height = bottom - row + 1;
        ensure!(
            height <= 2048
                && coordinate(start.row, start.column)
                && start.row <= ROW_LIMIT - height + 1,
            "分欄輸出位置無效或超過 2048 格"
        );
        let limit = (2048 / height).min(COLUMN_LIMIT - start.column + 1) as usize;
        let source = book
            .model
            .workbook
            .worksheet(sheet)
            .map_err(anyhow::Error::msg)?;
        ensure!(source.state == SheetState::Visible, "請指定可見工作表");
        let mut rows = Vec::with_capacity(height as usize);
        let mut width = 0;
        let mut bytes = 0;
        for r in row..=bottom {
            ensure!(
                book.model
                    .get_cell_type(sheet, r, column)
                    .map_err(anyhow::Error::msg)?
                    != CellType::ErrorValue,
                "第 {r} 列的來源是錯誤值"
            );
            let raw = value_input(book, sheet, r, column)?;
            let text = raw.strip_prefix('\'').unwrap_or(&raw);
            ensure!(
                text.len() <= CELL_LIMIT && !text.contains('\0'),
                "第 {r} 列來源過長或含無效字元"
            );
            let cells = fields(text, delimiter, merge_delimiters, trim, limit)
                .with_context(|| format!("第 {r} 列"))?;
            width = width.max(cells.len());
            for input in &cells {
                bytes += input.len();
                ensure!(
                    input.len() <= CELL_LIMIT && bytes <= REQUEST_LIMIT,
                    "分欄結果超出資料大小限制"
                );
            }
            rows.push(cells);
        }
        ensure!(width > 1, "沒有可分欄的內容，請檢查分隔符號");
        let mut edits = Vec::with_capacity(width * rows.len());
        for (r, mut cells) in rows.into_iter().enumerate() {
            cells.resize_with(width, String::new);
            edits.extend(cells.into_iter().enumerate().map(|(c, input)| Edit {
                sheet,
                row: start.row + r as i32,
                column: start.column + c as i32,
                input,
                rich_runs: None,
            }));
        }
        Ok(Block {
            sheet,
            row: start.row,
            column: start.column,
            bottom: start.row + height - 1,
            right: start.column + width as i32 - 1,
            edits,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn one_cell_is_one_record_and_output_is_literal() -> Result<()> {
        assert_eq!(
            fields("01,\"a,b\",\"x\"\"y\",\n=1+2,,", ',', false, false, 8)?,
            ["'01", "'a,b", "'x\"y", "'\n=1+2", "", ""]
        );
        assert_eq!(
            fields("　北，南，，，  甲  ，", '，', true, true, 4)?,
            ["'北", "'南", "'甲", ""]
        );
        assert_eq!(fields("x,,\"\",,y", ',', true, false, 3)?, ["'x", "", "'y"]);
        assert_eq!(fields("a🟢🟢b", '🟢', false, false, 3)?, ["'a", "", "'b"]);
        assert_eq!(
            fields(" x, \"a,b\"  ,z", ',', false, true, 3)?,
            ["'x", "'a,b", "'z"]
        );
        assert_eq!(
            fields(" a  b ", ' ', false, true, 5)?,
            ["", "'a", "", "'b", ""]
        );
        for invalid in ["\"x", "\"x\"y", "x,y,z"] {
            assert!(fields(invalid, ',', false, false, 2).is_err());
        }
        Ok(())
    }
}
