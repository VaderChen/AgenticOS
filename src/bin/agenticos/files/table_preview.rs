use super::hex;
use serde::Serialize;
use std::{
    ffi::OsStr,
    fs::{self, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};

const SCAN_BYTES: u64 = 1024 * 1024;
const ROWS: usize = 128;
const COLUMNS: usize = 24;
const CELL_BYTES: usize = 192;
const DISPLAY_BYTES: usize = 16 * 1024;

#[derive(Serialize)]
struct TablePreview {
    format: &'static str,
    columns: usize,
    rows: Vec<Vec<String>>,
    rows_truncated: bool,
    columns_truncated: bool,
    cells_truncated: bool,
}

impl TablePreview {
    fn read(source: impl Read, tsv: bool) -> io::Result<Self> {
        let mut table = Self {
            format: if tsv { "tsv" } else { "csv" },
            columns: 0,
            rows: Vec::new(),
            rows_truncated: false,
            columns_truncated: false,
            cells_truncated: false,
        };
        let mut reader = csv::ReaderBuilder::new()
            .delimiter(if tsv { b'\t' } else { b',' })
            .quoting(!tsv)
            .has_headers(false)
            .flexible(true)
            .from_reader(source.take(SCAN_BYTES));
        let mut record = csv::StringRecord::new();
        let mut remaining = DISPLAY_BYTES;
        loop {
            let read = reader.read_record(&mut record);
            if reader.position().byte() >= SCAN_BYTES {
                table.rows_truncated = true;
                break;
            }
            if !read.map_err(file_error)? {
                break;
            }
            if table.rows.len() == ROWS {
                table.rows_truncated = true;
                break;
            }
            let mut length = 0;
            let mut shortened = false;
            let row: Vec<_> = record
                .iter()
                .take(COLUMNS)
                .map(|cell| {
                    if cell
                        .chars()
                        .any(|c| c.is_control() && !matches!(c, '\r' | '\n' | '\t'))
                    {
                        return Err(ErrorKind::InvalidData.into());
                    }
                    let end = cell.floor_char_boundary(cell.len().min(CELL_BYTES));
                    shortened |= end < cell.len();
                    length += end;
                    Ok(cell[..end].to_owned())
                })
                .collect::<io::Result<_>>()?;
            if length > remaining {
                table.rows_truncated = true;
                break;
            }
            remaining -= length;
            table.columns = table.columns.max(row.len());
            table.columns_truncated |= record.len() > COLUMNS;
            table.cells_truncated |= shortened;
            table.rows.push(row);
        }
        Ok(table)
    }

    fn write(&self, out: &mut impl Write, ui: bool) -> io::Result<()> {
        if !ui {
            serde_json::to_writer(&mut *out, self)?;
            return writeln!(out);
        }
        let limits = u8::from(self.rows_truncated)
            | (u8::from(self.columns_truncated) << 1)
            | (u8::from(self.cells_truncated) << 2);
        writeln!(out, "G\t{}\t{}\t{limits}", self.rows.len(), self.columns)?;
        for row in &self.rows {
            write!(out, "R")?;
            for cell in row {
                write!(out, "\t{}", hex(OsStr::new(cell)))?;
            }
            writeln!(out)?;
        }
        Ok(())
    }
}

fn file_error(error: csv::Error) -> io::Error {
    match error.into_kind() {
        csv::ErrorKind::Io(error) => error,
        _ => ErrorKind::InvalidData.into(),
    }
}

pub(super) fn preview(path: &Path, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let ext = path
        .extension()
        .and_then(OsStr::to_str)
        .ok_or(ErrorKind::Unsupported)?;
    if !ext.eq_ignore_ascii_case("csv") && !ext.eq_ignore_ascii_case("tsv") {
        return Err(ErrorKind::Unsupported.into());
    }
    if !fs::symlink_metadata(path)?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    TablePreview::read(file, ext.eq_ignore_ascii_case("tsv"))?.write(out, ui)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_quoted_csv_and_keeps_the_first_record() {
        let data = "\u{feff}城市,備註,\r\n新竹,\"a,b\r\n\"\"c\"\"\",\r\n\"=1+1\"";
        let table = TablePreview::read(data.as_bytes(), false).unwrap();
        assert_eq!(table.columns, 3);
        assert_eq!(table.rows[0], ["城市", "備註", ""]);
        assert_eq!(table.rows[1], ["新竹", "a,b\r\n\"c\"", ""]);
        assert_eq!(table.rows[2], ["=1+1"]);
        assert!(!table.rows_truncated);
    }

    #[test]
    fn keeps_tsv_quotes_and_reports_preview_limits() {
        let table = TablePreview::read(b"\"a\"\tb\t\n".as_slice(), true).unwrap();
        assert_eq!(table.rows[0], ["\"a\"", "b", ""]);
        let table = TablePreview::read("資料a\n".repeat(ROWS + 1).as_bytes(), false).unwrap();
        assert_eq!(table.rows.len(), ROWS);
        assert!(table.rows_truncated);
        let wide = format!("{},{}\n", "🙂".repeat(100), ",".repeat(COLUMNS));
        let table = TablePreview::read(wide.as_bytes(), false).unwrap();
        assert_eq!(table.columns, COLUMNS);
        assert_eq!(table.rows[0][0].len(), CELL_BYTES);
        assert!(table.columns_truncated && table.cells_truncated);
        let large = format!("ok\n\"{}", "x".repeat(SCAN_BYTES as usize));
        let table = TablePreview::read(large.as_bytes(), false).unwrap();
        assert_eq!(table.rows, [vec!["ok"]]);
        assert!(table.rows_truncated);
    }
}
