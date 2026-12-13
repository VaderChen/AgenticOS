//! 格線、CLI 與 Agent 共用的矩形貼上。先驗證整批，再交給一般儲存格編輯流程。
use super::*;
use ironcalc::base::expressions::types::CellReferenceIndex;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Origin {
    sheet: u32,
    row: i32,
    column: i32,
    #[serde(default)]
    text: Vec<usize>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Paste {
    sheet: u32,
    row: i32,
    column: i32,
    tsv: String,
    origin: Option<Origin>,
    #[serde(default)]
    values_only: bool,
    #[serde(default)]
    transpose: bool,
}

impl Paste {
    // 同一個轉換雙向使用。文字索引保持剪貼簿順序，只有目的座標交換行列。
    fn offsets(&self, row: i32, column: i32) -> (i32, i32) {
        if self.transpose {
            (column, row)
        } else {
            (row, column)
        }
    }

    // 保留空列、空欄與引號內的換行。最後一個列結束符不會多清除下一列。
    fn parse(&self) -> Result<Vec<Edit>> {
        ensure!(coordinate(self.row, self.column), "貼上位置超出工作表範圍");
        let mut chars = self.tsv.chars().peekable();
        let mut result = Vec::new();
        let mut width = None;
        let (mut r, mut c) = (0, 0);
        loop {
            let (dr, dc) = self.offsets(r, c);
            let (row, column) = (self.row + dr, self.column + dc);
            ensure!(coordinate(row, column), "貼上範圍超出工作表邊界");
            ensure!(result.len() < 2048, "一次最多可貼上 2048 格");
            let mut input = String::new();
            let mut quoted = chars.next_if_eq(&'"').is_some();
            while let Some(&ch) = chars.peek() {
                if !quoted && matches!(ch, '\t' | '\n' | '\r') {
                    break;
                }
                chars.next();
                if quoted && ch == '"' {
                    if chars.next_if_eq(&'"').is_none() {
                        quoted = false;
                        ensure!(
                            matches!(chars.peek(), None | Some('\t' | '\n' | '\r')),
                            "貼上資料的引號後有多餘文字"
                        );
                        break;
                    }
                }
                if ch == '\r' {
                    chars.next_if_eq(&'\n');
                    input.push('\n');
                } else {
                    input.push(ch);
                }
                ensure!(
                    input.len() <= CELL_LIMIT && ch != '\0',
                    "貼上儲存格內容無效或過長"
                );
            }
            ensure!(!quoted, "貼上資料缺少結尾引號");
            result.push(Edit {
                sheet: self.sheet,
                row,
                column,
                input,
                rich_runs: None,
            });
            match chars.next() {
                Some('\t') => c += 1,
                separator => {
                    ensure!(*width.get_or_insert(c) == c, "貼上資料每列的欄數必須相同");
                    if separator == Some('\r') {
                        chars.next_if_eq(&'\n');
                    }
                    if chars.peek().is_none() {
                        return Ok(result);
                    }
                    r += 1;
                    c = 0;
                }
            }
        }
    }
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum Direction {
    Down,
    Right,
    Up,
    Left,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Fill {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    direction: Direction,
}

struct Block {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    edits: Vec<Edit>,
}

// 匯入的文字不一定有 Excel 的 quotePrefix。用輸入協定的文字前綴保留型別，
// 避免前導零、等號、日期形文字在複製、填滿或復原時被重新解讀。
pub(super) fn transfer_input(
    book: &Workbook,
    sheet: u32,
    row: i32,
    column: i32,
) -> Result<(String, bool)> {
    let model = &book.model;
    if let Some(formula) = model
        .get_cell_formula(sheet, row, column)
        .map_err(anyhow::Error::msg)?
    {
        return Ok((formula, true));
    }
    Ok((value_input(book, sheet, row, column)?, false))
}

// 使用計算後的實際型別，避免從顯示字串反推數字或執行文字中的等號。
pub(super) fn value_input(book: &Workbook, sheet: u32, row: i32, column: i32) -> Result<String> {
    use ironcalc::base::{cell::CellValue, types::CellType};
    let model = &book.model;
    let value = model
        .get_cell_value_by_index(sheet, row, column)
        .map_err(anyhow::Error::msg)?;
    let input = match value {
        CellValue::String(text)
            if model
                .get_cell_type(sheet, row, column)
                .map_err(anyhow::Error::msg)?
                == CellType::Text =>
        {
            format!("'{text}")
        }
        CellValue::Number(number) => number.to_string(),
        CellValue::Boolean(value) => if value { "TRUE" } else { "FALSE" }.to_owned(),
        CellValue::None => String::new(),
        CellValue::String(error) => error,
    };
    Ok(input)
}

impl Fill {
    fn prepare(self, workbook: &Workbook) -> Result<Block> {
        let Self {
            sheet,
            row,
            column,
            bottom,
            right,
            direction,
        } = self;
        ensure!(
            coordinate(row, column)
                && coordinate(bottom, right)
                && bottom >= row
                && right >= column,
            "填滿範圍無效"
        );
        let size = i64::from(bottom - row + 1) * i64::from(right - column + 1);
        ensure!(size <= 2048, "一次最多可選取 2048 格填滿");
        // 沿填滿方向保留來源邊。該方向僅選一格時，來源移到選區外相鄰的一格。
        let (dr, dc) = match direction {
            Direction::Down => (1, 0),
            Direction::Up => (-1, 0),
            Direction::Right => (0, 1),
            Direction::Left => (0, -1),
        };
        let vertical = dr != 0;
        let (span, lanes) = if vertical {
            (bottom - row, right - column)
        } else {
            (right - column, bottom - row)
        };
        let outside = i32::from(span == 0);
        let source_row = if dr < 0 { bottom } else { row } - dr * outside;
        let source_column = if dc < 0 { right } else { column } - dc * outside;
        ensure!(
            coordinate(source_row, source_column),
            "填滿範圍外沒有可用來源"
        );
        let mut edits = Vec::with_capacity(size as usize);
        let mut bytes = 0;
        let model = &workbook.model;
        // 先取出每條來源軸的原始輸入。公式直接用引擎已解析的語法樹計算目的參照。
        for offset in 0..=lanes {
            let (r, c) = if vertical {
                (source_row, source_column + offset)
            } else {
                (source_row + offset, source_column)
            };
            let (source, formula) = transfer_input(workbook, sheet, r, c)?;
            ensure!(source.len() <= CELL_LIMIT, "來源儲存格過長");
            for step in 1..=span.max(1) {
                let (row, column) = (r + dr * step, c + dc * step);
                let input = if formula {
                    model
                        .extend_to(sheet, r, c, row, column)
                        .map_err(anyhow::Error::msg)?
                } else {
                    source.clone()
                };
                bytes += input.len();
                ensure!(bytes <= REQUEST_LIMIT, "填滿內容超出大小限制");
                edits.push(Edit {
                    sheet,
                    row,
                    column,
                    input,
                    rich_runs: None,
                });
            }
        }
        Ok(Block {
            sheet,
            row,
            column,
            bottom,
            right,
            edits,
        })
    }
}

// 外部 TSV 沒有型別資訊。僅辨識明確的十進位數和布林值，保留長編號、
// 前導零、日期與可能被當成公式的文字。空白欄沿用清除語意。
pub(super) fn external_value(input: &mut String) -> Result<()> {
    if input.is_empty() || matches!(input.as_str(), "TRUE" | "FALSE") {
        return Ok(());
    }
    let magnitude = input.strip_prefix('-').unwrap_or(input);
    if !magnitude.is_empty()
        && magnitude.bytes().all(|c| c.is_ascii_digit() || c == b'.')
        && magnitude.bytes().filter(u8::is_ascii_digit).count() <= 15
        && serde_json::from_str::<serde_json::Number>(magnitude).is_ok()
    {
        return Ok(());
    }
    ensure!(input.len() < CELL_LIMIT, "文字超出儲存格上限");
    input.insert(0, '\'');
    Ok(())
}

fn prepare_paste(workbook: &mut Workbook, paste: Paste) -> Result<Block> {
    let mut edits = paste.parse()?;
    let last = edits.last().unwrap();
    let (bottom, right) = (last.row, last.column);
    if paste.values_only {
        ensure!(paste.origin.is_none(), "外部純值貼上不能指定公式來源");
        for edit in &mut edits {
            external_value(&mut edit.input)?;
        }
    } else if let Some(origin) = &paste.origin {
        let (dr, dc) = paste.offsets(bottom - paste.row, right - paste.column);
        ensure!(
            coordinate(origin.row, origin.column)
                && coordinate(origin.row + dr, origin.column + dc),
            "複製來源超出工作表範圍"
        );
        workbook
            .model
            .workbook
            .worksheet(origin.sheet)
            .map_err(anyhow::Error::msg)?;
        // 先還原文字型別，避免把文字中的等號交給公式引擎。
        let mut previous = None;
        for &index in &origin.text {
            ensure!(previous.is_none_or(|last| index > last), "文字位置必須遞增");
            let edit = edits.get_mut(index).context("文字位置超出貼上範圍")?;
            ensure!(edit.input.len() < CELL_LIMIT, "文字超出儲存格上限");
            edit.input.insert(0, '\'');
            previous = Some(index);
        }
        // 依複製時的快照解析，來源與目的地重疊也不會讀到正在覆寫的資料。
        for edit in &mut edits {
            if !edit.input.starts_with('=') {
                continue;
            }
            let (dr, dc) = paste.offsets(edit.row - paste.row, edit.column - paste.column);
            let from = CellReferenceIndex {
                sheet: origin.sheet,
                row: origin.row + dr,
                column: origin.column + dc,
            };
            let to = CellReferenceIndex {
                sheet: edit.sheet,
                row: edit.row,
                column: edit.column,
            };
            if from != to {
                edit.input = workbook
                    .model
                    .extend_copied_value(&edit.input, &from, &to)
                    .map_err(anyhow::Error::msg)?;
                ensure!(edit.input.len() <= CELL_LIMIT, "調整後的公式超出儲存格上限");
            }
        }
    }
    Ok(Block {
        sheet: paste.sheet,
        row: paste.row,
        column: paste.column,
        bottom,
        right,
        edits,
    })
}

pub(super) fn apply_block(
    workbook: &mut Workbook,
    request: &mut Request,
    originals: &mut OriginalInputs,
) -> Result<Option<Value>> {
    let Block {
        sheet,
        row,
        column,
        bottom,
        right,
        edits,
    } = match (request.paste.take(), request.fill.take()) {
        (None, None) => return Ok(None),
        (Some(paste), None) => prepare_paste(workbook, paste)?,
        (None, Some(fill)) => fill.prepare(workbook)?,
        _ => bail!("請分開執行貼上與填滿"),
    };
    let mut previous = Vec::new();
    let mut bytes = 0;
    let mut changed = Vec::new();
    for edit in edits {
        let before = transfer_input(workbook, edit.sheet, edit.row, edit.column)?.0;
        if before == edit.input {
            continue;
        }
        ensure!(before.len() <= CELL_LIMIT, "目標含有超出編輯上限的儲存格");
        bytes += before.len() + edit.input.len();
        ensure!(bytes <= REQUEST_LIMIT, "修改資料與原始內容超出復原上限");
        previous
            .push(json!({"row":edit.row,"column":edit.column,"before":before,"after":edit.input}));
        changed.push(edit);
    }
    if !changed.is_empty() {
        let replaced: std::collections::HashSet<_> =
            changed.iter().map(|e| (e.row, e.column)).collect();
        request
            .edits
            .retain(|e| e.sheet != sheet || !replaced.contains(&(e.row, e.column)));
        let prior: usize = request
            .sheet_ops
            .iter()
            .map(|op| op.preceding_edits().len())
            .sum();
        ensure!(
            prior + request.edits.len() + changed.len() <= 2048,
            "一次最多可套用 2048 筆編輯"
        );
        for (key, value) in edit_cells(workbook, &changed, request.capture_rich)? {
            originals.entry(key).or_insert(value);
        }
        request.edits.extend(changed);
    }
    Ok(Some(
        json!({"sheet":sheet,"row":row,"column":column,"bottom":bottom,"right":right,"changes":previous}),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(tsv: &str) -> Result<Vec<Edit>> {
        Paste {
            sheet: 0,
            row: 28,
            column: 12,
            tsv: tsv.into(),
            values_only: false,
            transpose: false,
            origin: None,
        }
        .parse()
    }

    #[test]
    fn quoted_table_preserves_empty_fields_and_embedded_lines() -> Result<()> {
        let edits = parse("\"甲\t乙\"\t\"A\"\"B\"\t\r\n\"上\r\n下\"\t\t=1+2\r\n")?;
        assert_eq!(
            edits.iter().map(|e| e.input.as_str()).collect::<Vec<_>>(),
            ["甲\t乙", "A\"B", "", "上\n下", "", "=1+2"]
        );
        assert_eq!((edits[5].row, edits[5].column), (29, 14));
        assert_eq!(parse("1\r\r3\r")?.len(), 3);
        Ok(())
    }

    #[test]
    fn invalid_or_oversized_paste_is_rejected() {
        for bad in ["1\t2\n3", "\"x", "\"a\"b", "\0"] {
            assert!(parse(bad).is_err());
        }
        assert!(parse(&"\t".repeat(2048)).is_err());
        assert!(parse(&"界".repeat(2731)).is_err());
        assert!(
            Paste {
                sheet: 0,
                row: ROW_LIMIT,
                column: COLUMN_LIMIT,
                tsv: "1\t2".into(),
                values_only: false,
                transpose: false,
                origin: None
            }
            .parse()
            .is_err()
        );
    }
}
