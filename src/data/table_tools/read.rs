//! 同一套分隔文字解析器。可編輯表格接收字串所有權，唯讀工具重用儲存格緩衝。
use super::{MAX_BYTES, MAX_CELLS, Rows, parse_rows};
use anyhow::{Result, bail, ensure};

pub(super) fn visit(
    input: &str,
    separator: char,
    max_rows: usize,
    max_columns: usize,
    mut emit: impl FnMut(usize, usize, &mut String),
) -> Result<()> {
    let mut line = 0;
    let mut cell = String::new();
    let mut chars = input.chars().peekable();
    let mut cells = 0;
    while chars.peek().is_some() {
        ensure!(line < max_rows, "超過 {max_rows} 列");
        line += 1;
        let mut col = 0;
        loop {
            cells += 1;
            ensure!(cells <= MAX_CELLS, "超過 {MAX_CELLS} 格");
            ensure!(col < max_columns, "第 {line} 列超過 {max_columns} 欄");
            col += 1;
            cell.clear();
            if chars.next_if_eq(&'"').is_some() {
                loop {
                    match chars.next() {
                        Some('"') if chars.next_if_eq(&'"').is_some() => cell.push('"'),
                        Some('"') => break,
                        Some(c) => cell.push(c),
                        None => bail!("第 {line} 列第 {col} 欄缺少結尾引號"),
                    }
                }
            } else {
                while let Some(c) = chars.next_if(|&c| c != separator && c != '\r' && c != '\n') {
                    ensure!(c != '"', "第 {line} 列第 {col} 欄有未跳脫的引號");
                    cell.push(c);
                }
            }
            emit(line, col, &mut cell);
            match chars.next() {
                Some(c) if c == separator => continue,
                Some('\r') => {
                    chars.next_if_eq(&'\n');
                }
                None | Some('\n') => {}
                _ => bail!("第 {line} 列第 {col} 欄引號後有多餘文字"),
            }
            break;
        }
    }
    Ok(())
}

/// CSV、TSV 解碼後的內容連續存放。每格只需一個終點，空格共用前一個終點。
pub(crate) enum ReadTable {
    Text {
        data: String,
        ends: Vec<u32>,
        width: usize,
    },
    Json(Rows),
}

impl ReadTable {
    pub(crate) fn parse(input: &str, format: &str) -> Result<Self> {
        let separator = match format {
            "csv" => ',',
            "tsv" => '\t',
            _ => return parse_rows(input, format).map(Self::Json),
        };
        ensure!(input.len() <= MAX_BYTES, "輸入超過 256 KiB");
        let input = input.strip_prefix('\u{feff}').unwrap_or(input);
        let mut data = String::with_capacity(input.len());
        let mut ends = vec![0];
        let mut width = 0;
        let mut rows = 0;
        let mut last_width = 0;
        let mut mismatch = None;
        visit(
            input,
            separator,
            MAX_CELLS,
            MAX_CELLS,
            |line, column, cell| {
                if column == 1 && rows > 0 && last_width != width {
                    mismatch.get_or_insert((rows, last_width));
                }
                if line == 1 {
                    width = column;
                }
                rows = line;
                last_width = column;
                data.push_str(cell);
                // 原始資料有 256 KiB 上限，解碼只會縮短。
                ends.push(data.len() as u32);
            },
        )?;
        ensure!(width > 0, "請提供表格資料");
        ensure!(rows <= MAX_CELLS / width, "超過 {MAX_CELLS} 格");
        if last_width != width {
            mismatch.get_or_insert((rows, last_width));
        }
        if let Some((row, actual)) = mismatch {
            bail!("第 {row} 列有 {actual} 欄，應為 {width} 欄");
        }
        Ok(Self::Text { data, ends, width })
    }

    pub(crate) fn len(&self) -> usize {
        match self {
            Self::Text { ends, width, .. } => (ends.len() - 1) / width,
            Self::Json(rows) => rows.len(),
        }
    }

    pub(crate) fn width(&self) -> usize {
        match self {
            Self::Text { width, .. } => *width,
            Self::Json(rows) => rows[0].len(),
        }
    }

    pub(crate) fn value(&self, row: usize, column: usize) -> &str {
        match self {
            Self::Text { data, ends, width } => {
                let i = row * width + column;
                &data[ends[i] as usize..ends[i + 1] as usize]
            }
            Self::Json(rows) => &rows[row][column],
        }
    }

    pub(crate) fn row(&self, row: usize) -> impl Iterator<Item = &str> {
        (0..self.width()).map(move |i| self.value(row, i))
    }

    pub(crate) fn contains_nul(&self) -> bool {
        match self {
            Self::Text { data, .. } => data.contains('\0'),
            Self::Json(rows) => rows.iter().flatten().any(|s| s.contains('\0')),
        }
    }
}
