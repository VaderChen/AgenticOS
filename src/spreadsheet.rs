//! 活頁簿共用本機入口。WebView、終端機和 Agent 經同一個 XLSX 引擎。
#[path = "spreadsheet_find.rs"]
mod find;
#[path = "spreadsheet_filter.rs"]
mod filter;
#[path = "spreadsheet_ooxml.rs"]
mod ooxml;
#[path = "spreadsheet_paste.rs"]
mod paste;
#[path = "spreadsheet_range.rs"]
mod range;
use crate::{file_checksum::revision_token, office_output::OfficeWrite};
use anyhow::{Context, Result, bail, ensure};
use ironcalc::{base::Model, export::save_xlsx_to_writer, import::load_from_xlsx_bytes};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashMap,
    ffi::OsString,
    fs::OpenOptions,
    io::{self, Cursor, Read, Seek, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};

pub const REQUEST_LIMIT: usize = 512 * 1024;
const FILE_LIMIT: usize = 16 * 1024 * 1024;
const EXPANDED_LIMIT: u64 = 80 * 1024 * 1024;
const ROW_LIMIT: i32 = 1_048_576;
const COLUMN_LIMIT: i32 = 16_384;
const PAGE_ROWS: i32 = 28;
const PAGE_COLUMNS: i32 = 12;
const CELL_LIMIT: usize = 8192;

// OOXML 允許省略樣式表。IronCalc 讀取時仍需一份預設樣式，僅加入記憶體中的解析副本。
const DEFAULT_STYLES: &str = r#"<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
<fonts count="1"><font><sz val="11"/><name val="Calibri"/></font></fonts>
<fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills>
<borders count="1"><border><left/><right/><top/><bottom/><diagonal/></border></borders>
<cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs>
<cellXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0" xfId="0"/></cellXfs>
<cellStyles count="1"><cellStyle name="Normal" xfId="0" builtinId="0"/></cellStyles></styleSheet>"#;

const RESPONSE_LIMIT: usize = 4 * 1024 * 1024 - 2048;

#[derive(Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
struct PagePosition {
    row: i32,
    column: i32,
}

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
struct Request {
    adjacent_pages: Vec<PagePosition>,
    pdf_pages: Option<String>,
    revision: Option<String>,
    sheet: Option<u32>,
    row: Option<i32>,
    column: Option<i32>,
    edits: Vec<Edit>,
    paste: Option<paste::Paste>,
    fill: Option<paste::Fill>,
    text_transform: Option<paste::TextTransform>,
    split_text: Option<paste::split::SplitText>,
    distinct_rows: Option<paste::distinct::DistinctRows>,
    copy_range: Option<range::Range>,
    summary_range: Option<range::Range>,
    filter_range: Option<filter::FilterRange>,
    sheet_ops: Vec<SheetOp>,
    capture_rich: bool,
    search: Option<find::Search>,
    go_to: Option<String>,
    navigate: Option<range::Direction>,
    include_names: bool,
    name_search: Option<range::NameSearch>,
    suggest_name: bool,
}

impl Request {
    fn block_count(&self) -> usize {
        [
            self.paste.is_some(),
            self.fill.is_some(),
            self.text_transform.is_some(),
            self.split_text.is_some(),
            self.distinct_rows.is_some(),
        ].into_iter().filter(|&present| present).count()
    }

    fn has_block(&self) -> bool {
        self.block_count() != 0
    }
}

#[derive(Deserialize, serde::Serialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum SheetOp {
    Freeze {
        sheet: u32,
        rows: i32,
        columns: i32,
        #[serde(default)]
        edits: Vec<Edit>,
    },
    CreateName {
        name: String,
        scope: Option<u32>,
        reference: String,
        #[serde(default)]
        edits: Vec<Edit>,
    },
    UpdateName {
        name: String,
        scope: Option<u32>,
        reference: String,
        #[serde(default)]
        edits: Vec<Edit>,
    },
    DeleteName {
        name: String,
        scope: Option<u32>,
        #[serde(default)]
        edits: Vec<Edit>,
    },
    Add {
        name: String,
        #[serde(default)]
        edits: Vec<Edit>,
    },
    Rename {
        sheet: u32,
        name: String,
        #[serde(default)]
        edits: Vec<Edit>,
    },
}

impl SheetOp {
    fn changes_names(&self) -> bool {
        matches!(self, Self::CreateName { .. } | Self::UpdateName { .. } | Self::DeleteName { .. })
    }

    fn changes_view(&self) -> bool {
        matches!(self, Self::Freeze { .. })
    }

    fn preceding_edits(&self) -> &[Edit] {
        match self {
            Self::Freeze { edits, .. } | Self::Add { edits, .. } | Self::Rename { edits, .. }
            | Self::CreateName { edits, .. } | Self::UpdateName { edits, .. }
            | Self::DeleteName { edits, .. } => edits,
        }
    }
}

#[derive(Deserialize, serde::Serialize)]
#[serde(deny_unknown_fields)]
struct Edit {
    sheet: u32,
    row: i32,
    column: i32,
    input: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    rich_runs: Option<Vec<ooxml::rich::Run>>,
}

struct Workbook {
    names_changed: bool,
    model: Model<'static>,
    source: Option<Vec<u8>>,
    name: String,
    revision: Option<String>,
}

fn xlsx_path(path: &Path) -> Result<()> {
    ensure!(
        path.is_absolute()
            && path
                .extension()
                .and_then(|ext| ext.to_str())
                .is_some_and(|ext| ext.eq_ignore_ascii_case("xlsx")),
        "請指定絕對路徑的 XLSX 檔案"
    );
    Ok(())
}

fn local_workbook(path: &Path, retain_source: bool) -> Result<Workbook> {
    if path == Path::new("-") {
        return Ok(Workbook {
            names_changed: false,
            model: Model::new_empty("Workbook", "en", "UTC", "en").map_err(anyhow::Error::msg)?,
            source: None,
            name: String::new(),
            revision: None,
        });
    }
    xlsx_path(path)?;
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    let meta = file.metadata()?;
    ensure!(
        meta.is_file() && meta.len() <= FILE_LIMIT as u64,
        "XLSX 檔案超出大小限制或無法讀取"
    );
    let snapshot = revision_token(&meta);
    let mut bytes = Vec::new();
    (&file)
        .take(FILE_LIMIT as u64 + 1)
        .read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= FILE_LIMIT, "XLSX 檔案超出大小限制");
    ensure!(
        snapshot == revision_token(&file.metadata()?)
            && snapshot == revision_token(&path.symlink_metadata()?),
        "讀取期間檔案已變更"
    );
    let name = path
        .file_name()
        .context("缺少檔名")?
        .to_string_lossy()
        .into_owned();
    let model = model_from_bytes(&bytes, &name)?;
    let retain_source = retain_source || !model.workbook.defined_names.is_empty();
    Ok(Workbook {
        names_changed: false,
        model,
        name,
        revision: Some(snapshot),
        source: retain_source.then_some(bytes),
    })
}

fn model_from_bytes(bytes: &[u8], name: &str) -> Result<Model<'static>> {
    ensure!(bytes.len() <= FILE_LIMIT, "XLSX 檔案超出大小限制");
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    ensure!(zip.len() <= 2048, "XLSX 包含過多項目");
    let mut expanded = 0u64;
    for i in 0..zip.len() {
        let entry = zip.by_index_raw(i)?;
        expanded = expanded.saturating_add(entry.size());
        ensure!(expanded <= EXPANDED_LIMIT, "XLSX 解壓後超出大小限制");
    }
    let parser_copy = if zip.index_for_name("xl/styles.xml").is_none() {
        let styles = ooxml::workbook_styles(&mut zip)?;
        let mut copy = zip::ZipWriter::new_append(Cursor::new(bytes.to_vec()))?;
        copy.start_file("xl/styles.xml", zip::write::SimpleFileOptions::default())?;
        copy.write_all(styles.as_deref().unwrap_or(DEFAULT_STYLES).as_bytes())?;
        Some(copy.finish()?.into_inner())
    } else {
        None
    };
    drop(zip);
    let extracted =
        load_from_xlsx_bytes(parser_copy.as_deref().unwrap_or(bytes), name, "en", "UTC")?;
    Model::from_workbook(extracted, "en").map_err(anyhow::Error::msg)
}

fn coordinate(row: i32, column: i32) -> bool {
    (1..=ROW_LIMIT).contains(&row) && (1..=COLUMN_LIMIT).contains(&column)
}

type OriginalInputs = HashMap<(u32, i32, i32), String>;

fn edit_cells(workbook: &mut Workbook, edits: &[Edit], capture: bool) -> Result<OriginalInputs> {
    let mut original_inputs = OriginalInputs::new();
    for edit in edits {
        ensure!(coordinate(edit.row, edit.column), "儲存格位置超出範圍");
        ensure!(
            edit.input.len() <= CELL_LIMIT && !edit.input.contains('\0'),
            "儲存格內容無效或過長"
        );
        if capture
            && workbook.source.is_some()
            && let std::collections::hash_map::Entry::Vacant(cell) =
                original_inputs.entry((edit.sheet, edit.row, edit.column))
        {
            let input = workbook
                .model
                .get_localized_cell_content(edit.sheet, edit.row, edit.column)
                .map_err(anyhow::Error::msg)?;
            if input.len() <= CELL_LIMIT {
                cell.insert(input);
            }
        }
        // 新活頁簿在新增或改名工作表後也需定點寫回，直接保存字串以免新增 quotePrefix 樣式。
        let quoted = edit.input.strip_prefix('\'');
        let literal = if let Some(runs) = &edit.rich_runs {
            ensure!(workbook.revision.is_some(), "多樣式復原須指定既有活頁簿");
            Some(ooxml::rich::text(runs)?)
        } else if workbook.source.is_some() || workbook.revision.is_some() {
            quoted.map(str::to_owned)
        } else {
            None
        };
        if let Some(text) = literal {
            let model = &mut workbook.model;
            let style = model
                .get_cell_style_index(edit.sheet, edit.row, edit.column)
                .map_err(anyhow::Error::msg)?;
            model
                .update_cell_with_text(edit.sheet, edit.row, edit.column, &text)
                .map_err(anyhow::Error::msg)?;
            model
                .workbook
                .worksheet_mut(edit.sheet)
                .and_then(|s| s.set_cell_style(edit.row, edit.column, style))
                .map_err(anyhow::Error::msg)?;
            let input = model
                .get_localized_cell_content(edit.sheet, edit.row, edit.column)
                .map_err(anyhow::Error::msg)?;
            ensure!(
                input == edit.input || (input == text && quoted == Some(text.as_str())),
                "多樣式復原文字與儲存格內容不符"
            );
        } else {
            // 定點寫回既有 XLSX 時沿用目標格式，避免日期相減的天數繼承來源日期格式。
            let model = &mut workbook.model;
            // 以真正的數值更新文字儲存格，避免再經過日期或公式辨識。
            let numeric_text = workbook.revision.is_some()
                && paste::decimal_input(&edit.input).is_some()
                && model.get_cell_type(edit.sheet, edit.row, edit.column)
                    .map_err(anyhow::Error::msg)? == ironcalc::base::types::CellType::Text;
            let original_style = (workbook.revision.is_some() && edit.input.starts_with('='))
                .then(|| model.get_cell_style_index(edit.sheet, edit.row, edit.column))
                .transpose()
                .map_err(anyhow::Error::msg)?;
            if numeric_text {
                model.update_cell_with_number(edit.sheet, edit.row, edit.column, edit.input.trim().parse()?)
            } else {
                model.set_user_input(edit.sheet, edit.row, edit.column, edit.input.clone())
            }.map_err(anyhow::Error::msg)?;
            if let Some(style) = original_style {
                model.workbook.worksheet_mut(edit.sheet)
                    .and_then(|s| s.set_cell_style(edit.row, edit.column, style))
                    .map_err(anyhow::Error::msg)?;
            }
        }
    }
    workbook.model.evaluate();
    Ok(original_inputs)
}

// 只有有編輯的既有檔案才以計算器匯出更新值，再定點寫回原有部件。
fn write_cells(
    workbook: &Workbook,
    edits: &[Edit],
    originals: Option<&OriginalInputs>,
    out: &mut (impl Write + Seek),
) -> Result<Vec<Value>> {
    if let Some(original) = &workbook.source {
        if edits.is_empty() && !workbook.names_changed {
            out.write_all(original)?;
        } else {
            let updated =
                save_xlsx_to_writer(&workbook.model, Cursor::new(Vec::new()))?.into_inner();
            ensure!(updated.len() <= FILE_LIMIT, "輸出的活頁簿超出大小限制");
            return ooxml::save(original, &updated, edits, out, originals, workbook.names_changed);
        }
    } else {
        save_xlsx_to_writer(&workbook.model, out)?;
    }
    Ok(Vec::new())
}

#[cfg(test)]
fn apply(workbook: &mut Workbook, request: &Request) -> Result<OriginalInputs> {
    apply_request(workbook, request, false)
}

fn apply_request(workbook: &mut Workbook, request: &Request, preview: bool) -> Result<OriginalInputs> {
    if request.has_block()
        || request.revision.is_some()
        || !request.edits.is_empty()
        || !request.sheet_ops.is_empty()
    {
        ensure!(
            request.revision == workbook.revision,
            "檔案版本已變更，請重新開啟"
        );
    }
    ensure!(
        request.sheet_ops.len() <= 64,
        "一次最多可套用 64 筆工作表操作"
    );
    let mut edit_count = request.edits.len();
    for op in &request.sheet_ops {
        if let SheetOp::Add { name, .. } | SheetOp::Rename { name, .. } = op {
            ensure!(ooxml::valid_sheet_name(name), "工作表名稱無效");
        }
        if let SheetOp::Freeze { rows, columns, .. } = op {
            ensure!((0..ROW_LIMIT).contains(rows) && (0..COLUMN_LIMIT).contains(columns),
                "凍結列欄數超出工作表範圍");
        }
        edit_count += op.preceding_edits().len();
    }
    ensure!(edit_count <= 2048, "一次最多可套用 2048 筆編輯");

    // 單純凍結只影響檢視。保留原封裝檢查，略過壓縮與重新載入。
    if preview && !request.sheet_ops.is_empty()
        && request.sheet_ops.iter().all(|op| op.changes_view() && op.preceding_edits().is_empty())
        && let Some(source) = workbook.source.as_deref()
    {
        ooxml::check_freeze(source, &request.sheet_ops)?;
        for op in &request.sheet_ops {
            if let SheetOp::Freeze { sheet, rows, columns, .. } = op {
                let ws = workbook.model.workbook.worksheet_mut(*sheet).map_err(anyhow::Error::msg)?;
                ws.frozen_rows = *rows;
                ws.frozen_columns = *columns;
            }
        }
        return edit_cells(workbook, &request.edits, request.capture_rich);
    }

    // 其餘草稿依照編輯順序重建封裝。
    // 工作表異動與命名範圍異動分批套用，讓名稱參照依照當下的工作表名稱解析。
    let mut remaining = request.sheet_ops.as_slice();
    while let Some(first) = remaining.first() {
        let end = remaining[1..]
            .iter()
            .position(|op| op.changes_view() != first.changes_view() || op.changes_names() != first.changes_names() || !op.preceding_edits().is_empty())
            .map_or(remaining.len(), |index| index + 1);
        let (ops, next) = remaining.split_at(end);
        let edits = first.preceding_edits();
        let source = if edits.is_empty()
            && let Some(bytes) = workbook.source.take()
        {
            bytes
        } else {
            edit_cells(workbook, edits, false)?;
            let mut buffer = Cursor::new(Vec::new());
            write_cells(workbook, edits, None, &mut buffer)?;
            buffer.into_inner()
        };
        let updated = ooxml::restructure(&source, ops)?;
        workbook.names_changed |= first.changes_names();
        workbook.model = model_from_bytes(&updated, &workbook.name)?;
        workbook.source = Some(updated);
        remaining = next;
    }
    edit_cells(workbook, &request.edits, request.capture_rich)
}

fn page(workbook: &Workbook, request: &Request) -> Result<Value> {
    let row = request.row.unwrap_or(1);
    let column = request.column.unwrap_or(1);
    let sheets = workbook.model.get_worksheets_properties();
    let sheet = request
        .sheet
        .or_else(|| {
            sheets
                .iter()
                .position(|item| item.state == "visible")
                .map(|index| index as u32)
        })
        .context("活頁簿沒有可顯示的工作表")?;
    ensure!(coordinate(row, column), "儲存格位置超出範圍");
    let worksheet = workbook
        .model
        .workbook
        .worksheet(sheet)
        .map_err(anyhow::Error::msg)?;
    let extent = worksheet.dimension();
    // 切換資料頁時僅補傳頁面外的標題，不按活頁簿內指定的任意數量配置記憶體。
    let frozen_rows = worksheet.frozen_rows.clamp(0, ROW_LIMIT-1);
    let frozen_columns = worksheet.frozen_columns.clamp(0, COLUMN_LIMIT-1);
    let top = frozen_rows.min(row-1).min(8);
    let left = frozen_columns.min(column-1).min(4);
    let mut headers = Vec::new();
    for r in (1..=top).chain(row..=ROW_LIMIT.min(row+PAGE_ROWS-1)) {
        if r > top && left == 0 { break; }
        let mut values = Vec::new();
        let end = if r <= top { COLUMN_LIMIT.min(column+PAGE_COLUMNS-1) } else { column-1 };
        for c in (1..=left).chain(column..=end) {
            let display = workbook.model.get_formatted_cell_value(sheet, r, c).map_err(anyhow::Error::msg)?;
            values.push(display[..display.floor_char_boundary(display.len().min(768))].to_owned());
        }
        headers.push(values);
    }
    let mut cells = Vec::new();
    for r in row..=(ROW_LIMIT.min(row + PAGE_ROWS - 1)) {
        let mut record = Vec::new();
        for c in column..=(COLUMN_LIMIT.min(column + PAGE_COLUMNS - 1)) {
            let input = workbook
                .model
                .get_localized_cell_content(sheet, r, c)
                .map_err(anyhow::Error::msg)?;
            let display = workbook
                .model
                .get_formatted_cell_value(sheet, r, c)
                .map_err(anyhow::Error::msg)?;
            let truncated = input.len() > CELL_LIMIT;
            let display = &display[..display.floor_char_boundary(display.len().min(768))];
            let input = if truncated { "" } else { &input };
            let mut cell = json!({"input":input,"display":display,"truncated":truncated});
            if input.starts_with('=') {
                cell["formula"] = json!(
                    worksheet
                        .cell(r, c)
                        .is_some_and(|v| v.get_formula().is_some())
                );
            }
            record.push(cell);
        }
        cells.push(record);
    }
    Ok(
        json!({"name":workbook.name,"revision":workbook.revision,"sheets":sheets,"sheet":sheet,
        "frozen":{"rows":frozen_rows,"columns":frozen_columns,"top":top,"left":left,"headers":headers},
        "row":row,"column":column,"used_rows":extent.max_row,"used_columns":extent.max_column,"cells":cells}),
    )
}

fn read_request() -> Result<Request> {
    let mut encoded = Vec::new();
    io::stdin()
        .lock()
        .take(REQUEST_LIMIT as u64 + 1)
        .read_to_end(&mut encoded)?;
    ensure!(encoded.len() <= REQUEST_LIMIT, "試算表操作超出大小限制");
    if encoded.is_empty() {
        Ok(Request::default())
    } else {
        Ok(serde_json::from_slice(&encoded)?)
    }
}

// CLI 與本機工具共用寫入條件和欄位名稱。
macro_rules! block_help {
    ($details:literal) => {
        concat!(
            "不重複清單用 distinct_rows，指定 sheet、row、column、bottom、right，最多 2048 格。",
            "columns 為比對欄的絕對欄號陣列，預設全部。keep 可選 first（預設）、last、single（只出現一次）。",
            "可選 header、trim、ignore_case，預設 false。整列空白略過。輸出值至右鄰或 destination {row,column}，不得與來源重疊。",
            "以 revision 預覽 distinct.source_rows 和 distinct.changes，覆寫須明確指定 overwrite:true。\n",
            $details
        )
    };
}
pub(crate) use block_help;

pub fn run(args: &[OsString], ui: bool) -> Result<()> {
    const USAGE: &str = block_help!("文字分欄用 split_text，指定 sheet、row、bottom、column 與單字元 delimiter。destination 為 {row,column}，預設右鄰，輸出文字。可選 trim、merge_delimiters、overwrite，預設皆 false。先用 read 和 revision 預覽 split.changes。\n讀取時可用 adjacent_pages 陣列附加同表最多三個不同的 row、column 起點，回覆容量不足時依序截短附加頁。篩選檢視使用 filter_range，指定 sheet、row、column、bottom、right、criteria（column、values，可設 exclude 為 true 排除所列顯示值，空字串代表空白），rank 可指定 column、mode（top 最高或 bottom 最低）及 count（1 至 100000 筆）或 percent（1 至 100 的整數百分比）擇一，在其他條件與次數篩選後以有效數值筆數計算，無條件進位，保留含同分的數值列，排序另用 sort，不能和 choices 共用。frequency 可指定 column 及 mode（duplicate 重複值、unique 僅出現一次，略過空白），sort 陣列按優先順序指定 column 和 descending。\n凍結窗格可用 sheet_ops 的 freeze，指定 sheet、rows 及 columns。兩個數量皆為 0 時取消凍結。\n用法  agenticos --spreadsheet read 來源.xlsx [--stdin]\n      agenticos --spreadsheet save 來源.xlsx|- 新檔.xlsx --stdin\n      agenticos --spreadsheet update 來源.xlsx --stdin\n      agenticos --spreadsheet pdf 來源.xlsx|- 新檔.pdf [--stdin]\n請由標準輸入提供 JSON。匯出 PDF 可用 pdf_pages 指定單頁或多段頁碼，例如 1,3-5,8，依序排列且不可重複。讀取用 sheet、row、column，或改用 go_to（例如 B7、報表!A1:C3、整欄 B:D 或整列 2:5）讀取左上角所在頁與 selection。起點 sheet、row、column 可搭配 navigate（up、down、left、right、home、end）跳至資料邊界。go_to 也接受命名範圍，可用 suggest_name 要求未定義的候選名稱回傳 suggested_name，include_names 設為 true 可列出本頁工作表可用的前 256 個名稱。單獨查詢請用 name_search.query，續頁帶回 revision 並將 next_name 填入 name_search.after。統計結果的 formulas 可貼至來源範圍外，保留工作表與絕對座標。可單獨傳入 summary_range（sheet、row、column、bottom、right）取得計數、數值筆數、總和、平均、極值、百分位數（percentiles.p90、percentiles.p95、percentiles.p99）、含端點四分位數（quartiles.q1、quartiles.median、quartiles.q3）、全距及四分位距（spread.range、spread.iqr）、離群值判斷界線（spread.lower_fence、spread.upper_fence）、嚴格低於與高於界線的筆數（outliers.below、outliers.above，附公式）與前 32 格位置及數值（outliers.cells，超過時 truncated 為 true）及母體與樣本標準差（deviation.population、deviation.sample）及變異數（variance.population、variance.sample）。可傳入 copy_range，指定 sheet、row、column、bottom、right，設定 display 為 true 可取得顯示值。設定 include_values 為 true 可將回傳的 values.tsv 與 values.origin 作為 paste 的 tsv 與 origin，只貼上計算結果。搜尋用 search.query，可設定 case_sensitive、whole_cell、only_sheet。用 search.replace_all 或 search.replace_one（sheet、row、column、text）預覽取代，公式需指定 search.include_formulas。核對後傳 revision 與 edits 儲存，續頁沿用搜尋條件、revision、sheet_ops 與 edits，並傳回 search.cursor。sheet_ops 可用 add、rename 或 create_name、update_name、delete_name，名稱操作指定 name、scope（省略為活頁簿，工作表索引從 0 起算），新增和修改另傳 reference（例如 報表!B2:D8），每項可附上先套用的 edits，再套用外層 edits。最後可傳入 paste，包含 sheet、row、column、tsv，一次貼上矩形資料。可用 paste.bottom、paste.right 指定整數倍的末列與末欄。paste.operation 可選 add、subtract、multiply、divide，目的值在左，tsv 提供數值快照，空白視為零。目的格公式保留。設定 paste.skip_blanks 為 true 可略過空欄，保留目的格。指定 paste.transpose 為 true 可交換列與欄。外部 TSV 可指定 paste.values_only 為 true，避免執行公式並保留文字編號。複製公式時可將 copy_range 回傳的 origin 放入 paste，依目的地調整相對參照。也可改傳 fill，指定 sheet、row、column、bottom、right 與 direction（down、up、right 或 left）。fill.trend=true 用每列或欄至少兩個數值常數擬合直線，補選區內空格並可外推，文字與公式分段。fill.nearest=true 僅補空格，依方向在選區同欄或同列取最近的非空格，同距取先遇到者，公式調整相對參照，沿方向至少兩格。fill.interpolate=true 按列或欄在相鄰數值常數間線性內插，只補中間空白，遇文字或公式即分段，不外推。fill.growth=true 以沿填滿方向的前兩格數值常數推算公比，首格不可為零，僅接受可精確保留的有限小數。fill.date_step 可選 day、weekday（只排週一至週五）、week、month、quarter、year、month_start（月初）、first_weekday（月初平日）、quarter_start（季初）、quarter_end（季末）、month_end（月底）或 last_weekday（每月最後一個週一至週五）。從日期常數或 YYYY-MM-DD 文字起算，月季年以原日為準，短月截短，月初與月底從次月開始，季初與季末從下個曆季開始，平日只跳過週末。填滿模式互斥。fill.serial=true 沿指定方向逐格遞增文字常數最末段半形數字，保留前導零及前後文字，不可與其他填滿模式併用。fill.cycle 指定循環格數，依方向重複前 N 格，N 至少為 2 且小於選取長度。空白會清除目標，公式會調整相對參照，不可與等差數列或只填空白併用。text_transform 指定 sheet、row、column、bottom、right 與 mode（trim 去首尾空白、compact 合併空白、upper 大寫、lower 小寫、proper 單字首字母大寫、clean 移除 ASCII 控制字元 0 至 31、halfwidth 英數半形、fullwidth 英數全形、number 將十進位文字轉為數值，略過前導零料號及超過 15 位的數字）。僅修改文字常數，最多 2048 格，預覽回傳 transformed.changes。fill.blanks_only 設為 true 時沿指定方向只填空白格，保留既有值及公式，遇到非空格就換用該格為來源，不能與數列併用。fill.series 設為 true 時，每列或欄依前兩格數值常數延伸等差數列，沿填滿方向至少選三格。預覽填滿或儲存既有活頁簿請帶入 revision。有數值時 signs.positive 與 signs.negative 分別提供正負數的 count、sum 及對應 COUNTIF、SUMIF 公式。summary_range 回傳的 blanks 包含空字串公式，formulas.blanks 提供 COUNTBLANK 公式。");
    if matches!(args,[help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let operation = || -> Result<Value> {
        let (source, target, changes) = match args {
            [command, source] if command == "read" => (source, None, false),
            [command, source, flag] if command == "read" && flag == "--stdin" => {
                (source, None, true)
            }
            [command, source, flag] if command == "update" && flag == "--stdin" => {
                (source, Some(OfficeWrite::Update), true)
            }
            [command, source, target] if command == "pdf" => {
                (source, Some(OfficeWrite::Pdf(Path::new(target))), false)
            }
            [command, source, target, flag] if command == "pdf" && flag == "--stdin" => {
                (source, Some(OfficeWrite::Pdf(Path::new(target))), true)
            }
            [command, source, target, flag] if command == "save" && flag == "--stdin" => {
                (source, Some(OfficeWrite::SaveAs(Path::new(target))), true)
            }
            _ => bail!("{USAGE}"),
        };
        let mut request = if changes {
            read_request()?
        } else {
            Request::default()
        };
        if !request.adjacent_pages.is_empty() {
            ensure!(target.is_none() && request.adjacent_pages.len() <= 3
                && request.navigate.is_none() && request.go_to.is_none() && request.search.is_none()
                && request.name_search.is_none() && request.filter_range.is_none()
                && request.summary_range.is_none() && request.copy_range.is_none()
                && !request.has_block(),
                "僅限讀取同一工作表，最多附加三頁");
            let primary = (request.row.unwrap_or(1), request.column.unwrap_or(1));
            for (i, pos) in request.adjacent_pages.iter().enumerate() {
                ensure!(coordinate(pos.row, pos.column) && (pos.row, pos.column) != primary
                    && !request.adjacent_pages[..i].contains(pos), "附加頁位置重複或超出範圍");
            }
        }
        let pdf = matches!(target, Some(OfficeWrite::Pdf(_)));
        let pages = request.pdf_pages.take();
        ensure!(pdf || pages.is_none(), "pdf_pages 僅適用於匯出 PDF");
        if request.navigate.is_some() {
            ensure!(target.is_none() && request.go_to.is_none() && request.summary_range.is_none()
                && request.name_search.is_none() && request.search.is_none()
                && !request.has_block() && request.copy_range.is_none(),
                "資料邊界定位只適用於單獨讀取");
        }
        if let Some(area) = &request.filter_range {
            ensure!(
                target.is_none() && !request.include_names && request.go_to.is_none()
                    && request.name_search.is_none() && request.sheet.is_none_or(|s| s == area.sheet)
                    && request.row.is_none() && request.column.is_none() && request.navigate.is_none()
                    && !request.has_block()
                    && request.search.is_none() && request.copy_range.is_none() && request.summary_range.is_none(),
                "篩選檢視僅供單獨讀取"
            );
        }
        if let Some(area) = &request.summary_range {
            ensure!(
                target.is_none() && !request.include_names && request.go_to.is_none()
                    && request.name_search.is_none() && request.sheet.is_none_or(|s| s == area.sheet)
                    && request.row.is_none() && request.column.is_none()
                    && !request.has_block()
                    && request.search.is_none() && request.copy_range.is_none(),
                "範圍統計只適用於單獨讀取"
            );
        }
        if request.name_search.is_some() {
            ensure!(
                target.is_none() && !request.include_names && request.go_to.is_none()
                    && request.row.is_none() && request.column.is_none()
                    && !request.has_block()
                    && request.search.is_none() && request.copy_range.is_none(),
                "名稱搜尋只適用於單獨讀取清單"
            );
        }
        if request.include_names {
            ensure!(target.is_none() && request.search.is_none() && request.copy_range.is_none(),
                "命名範圍清單僅適用於頁面讀取");
        }
        ensure!(!request.suggest_name || request.go_to.is_some(), "suggest_name 需搭配 go_to");
        if request.go_to.is_some() {
            ensure!(
                target.is_none() && request.row.is_none() && request.column.is_none()
                    && !request.has_block()
                    && request.copy_range.is_none() && request.search.is_none(),
                "移至只適用於讀取，請勿同時指定列欄、搜尋或範圍操作"
            );
        }
        let block_key = if request.distinct_rows.is_some() {
            "distinct"
        } else if request.split_text.is_some() {
            "split"
        } else if request.text_transform.is_some() {
            "transformed"
        } else if request.fill.is_some() {
            "filled"
        } else {
            "pasted"
        };
        if request.has_block() {
            ensure!(
                request.search.is_none() && request.copy_range.is_none(),
                "請分開執行範圍修改與搜尋或複製"
            );
        }
        if request.copy_range.is_some() {
            ensure!(
                target.is_none() && request.search.is_none() && request.paste.is_none(),
                "複製範圍只適用於讀取，無法與搜尋或貼上合併"
            );
        }
        let source = Path::new(source);
        let revision = request.revision.clone();
        let target = if let Some(write) = target {
            ensure!(request.search.is_none(), "搜尋只能用於讀取活頁簿");
            if !pdf { xlsx_path(write.path(source))?; }
            let output = write.prepare(source, revision.as_deref())?;
            if request.edits.is_empty()
                && !request.has_block()
                && request.sheet_ops.is_empty()
                && let Some(value) = output.unchanged()?
            {
                return Ok(value);
            }
            Some(output)
        } else {
            None
        };
        let retain = target.is_some()
            || !request.sheet_ops.is_empty()
            || request.search.as_ref().is_some_and(find::Search::replacing);
        let mut workbook = local_workbook(source, retain)?;
        let mut original_inputs = apply_request(&mut workbook, &request, target.is_none())?;
        if let Some(area) = &request.filter_range {
            return area.read(&workbook);
        }
        if let Some(area) = &request.summary_range {
            let mut result = area.summary(&workbook)?;
            if ui {
                range::Range::editor_metrics(&mut result);
            }
            return Ok(result);
        }
        if let Some(search) = &request.name_search {
            let mut result = json!({"revision":workbook.revision});
            range::names(&workbook, request.sheet, search, &mut result)?;
            return Ok(result);
        }
        let include_names = request.include_names;
        let with_names = |workbook: &Workbook, mut result: Value| -> Result<Value> {
            if ui || include_names {
                let sheet = result["sheet"].as_u64().context("缺少工作表位置")? as u32;
                range::names(workbook, Some(sheet), &Default::default(), &mut result)?;
            }
            Ok(result)
        };
        if let Some(direction) = request.navigate {
            let area = range::navigate(&workbook, &request, direction)?;
            return with_names(&workbook, area.page(&workbook)?);
        }
        if let Some(reference) = &request.go_to {
            let Some(area) = range::resolve(&workbook, request.sheet, reference, request.suggest_name)? else {
                return Ok(json!({"suggested_name":reference.trim()}));
            };
            return with_names(&workbook, area.page(&workbook)?);
        }
        if let Some(range) = &request.copy_range {
            return range.read(&workbook);
        }
        let block = paste::apply_block(&mut workbook, &mut request, &mut original_inputs)?;
        match target {
            Some(write) if pdf => crate::office::sheet_pdf(write, pages.as_deref(), |output| {
                write_cells(&workbook, &request.edits, None, output)?;
                ensure!(output.metadata()?.len() <= FILE_LIMIT as u64, "活頁簿超出大小限制");
                Ok(())
            }),
            Some(write) => {
                let mut formats = Vec::new();
                let mut saved = write.publish(|output| {
                    formats = write_cells(
                        &workbook,
                        &request.edits,
                        request.capture_rich.then_some(&original_inputs),
                        output,
                    )?;
                    ensure!(
                        output.metadata()?.len() <= FILE_LIMIT as u64,
                        "輸出的活頁簿超出大小限制"
                    );
                    Ok(())
                })?;
                if !formats.is_empty() {
                    saved["previous_rich"] = Value::Array(formats);
                }
                Ok(saved)
            }
            None => match &request.search {
                Some(search) => {
                    find::matches(&workbook, search, &request.edits, &request.sheet_ops)
                }
                None => {
                    let mut result = with_names(&workbook, page(&workbook, &request)?)?;
                    if !request.adjacent_pages.is_empty() {
                        let mut remaining = RESPONSE_LIMIT.saturating_sub(serde_json::to_vec(&result)?.len() + 32);
                        let mut pages = Vec::new();
                        for pos in &request.adjacent_pages {
                            let next = Request {
                                sheet: request.sheet,
                                row: Some(pos.row),
                                column: Some(pos.column),
                                ..Default::default()
                            };
                            let item = with_names(&workbook, page(&workbook, &next)?)?;
                            let size = serde_json::to_vec(&item)?.len() + 1;
                            if size > remaining { break; }
                            remaining -= size;
                            pages.push(item);
                        }
                        result["adjacent_pages"] = Value::Array(pages);
                    }
                    if let Some(block) = block {
                        result[block_key] = block;
                    }
                    Ok(result)
                }
            },
        }
    };
    let response = match operation() {
        Ok(value) => value,
        Err(error) if ui => json!({"error":format!("{error:#}")}),
        Err(error) => return Err(error),
    };
    let json = serde_json::to_vec(&response)?;
    ensure!(
        json.len() <= RESPONSE_LIMIT,
        "回傳的活頁簿頁面超出大小限制"
    );
    io::stdout().lock().write_all(&json)?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn edits_follow_the_sheet_names_in_use_when_entered() -> Result<()> {
        let mut workbook = local_workbook(Path::new("-"), false)?;
        let request: Request = serde_json::from_value(json!({
            "sheet_ops": [
                {"op":"add", "name":"Costs"},
                {"op":"rename", "sheet":1, "name":"Old Costs", "edits":[
                    {"sheet":1,"row":1,"column":1,"input":"6"},
                    {"sheet":0,"row":1,"column":1,"input":"=Costs!A1*7"}
                ]},
                {"op":"add", "name":"Costs"}
            ],
            "edits":[
                {"sheet":2,"row":1,"column":1,"input":"8"},
                {"sheet":0,"row":2,"column":1,"input":"=Costs!A1*7"}
            ]
        }))?;
        apply(&mut workbook, &request)?;
        let verify = |book: &Workbook| -> Result<()> {
            let result = page(book, &Request::default())?;
            assert_eq!(result["sheets"][1]["name"], "Old Costs");
            assert_eq!(result["sheets"][2]["name"], "Costs");
            assert_eq!(result["cells"][0][0]["display"], "42");
            assert_eq!(result["cells"][1][0]["display"], "56");
            Ok(())
        };
        verify(&workbook)?;
        let mut output = Cursor::new(Vec::new());
        write_cells(&workbook, &request.edits, None, &mut output)?;
        workbook.model = model_from_bytes(&output.into_inner(), "測試")?;
        workbook.model.evaluate();
        verify(&workbook)
    }

    #[test]
    fn preserves_post_rename_rich_text_for_cell_undo() -> Result<()> {
        let mut workbook = local_workbook(Path::new("-"), true)?;
        workbook.source =
            Some(save_xlsx_to_writer(&workbook.model, Cursor::new(Vec::new()))?.into_inner());
        workbook.revision = Some("測試版本".to_owned());
        let runs = json!([{"text":"粗體","font":[{"name":"b"}]},{"text":"文"}]);
        let request: Request = serde_json::from_value(json!({
            "revision":"測試版本", "capture_rich":true,
            "sheet_ops":[{"op":"rename","sheet":0,"name":"試算", "edits":[
                {"sheet":0,"row":1,"column":1,"input":"粗體文","rich_runs":runs}
            ]}],
            "edits":[{"sheet":0,"row":1,"column":1,"input":"新文字"}]
        }))?;
        let originals = apply(&mut workbook, &request)?;
        let mut output = Cursor::new(Vec::new());
        let snapshot = write_cells(&workbook, &request.edits, Some(&originals), &mut output)?;
        assert_eq!(snapshot.len(), 1);
        assert_eq!(snapshot[0]["rich_runs"], runs);
        Ok(())
    }

    #[test]
    fn structural_drafts_require_the_opened_revision_and_validate_the_total_edit_count()
    -> Result<()> {
        let mut workbook = local_workbook(Path::new("-"), false)?;
        workbook.revision = Some("原版本".to_owned());
        for revision in [Value::Null, json!("其他版本")] {
            let request: Request = serde_json::from_value(json!({
                "sheet_ops":[{"op":"add","name":"第二張"}],"revision":revision
            }))?;
            assert!(apply(&mut workbook, &request).is_err());
        }
        let edit = json!({"sheet":0,"row":1,"column":1,"input":"1"});
        let request: Request = serde_json::from_value(json!({
            "revision":"原版本", "sheet_ops":[{"op":"add","name":"第二張","edits":[edit]}],
            "edits":vec![edit;2048]
        }))?;
        assert!(apply(&mut workbook, &request).is_err());
        assert_eq!(workbook.model.workbook.worksheets.len(), 1);
        Ok(())
    }

    #[test]
    fn opens_workbook_without_optional_styles_and_keeps_source_package() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("報表.xlsx");
        let mut package = zip::ZipWriter::new(std::fs::File::create(&path)?);
        let main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
        let rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
        let pkg = "http://schemas.openxmlformats.org/package/2006/relationships";
        for (name, xml) in [
            (
                "[Content_Types].xml",
                String::from(
                    r#"<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/></Types>"#,
                ),
            ),
            (
                "_rels/.rels",
                format!(
                    r#"<Relationships xmlns="{pkg}"><Relationship Id="r1" Type="{rel}/officeDocument" Target="xl/workbook.xml"/></Relationships>"#
                ),
            ),
            (
                "xl/workbook.xml",
                format!(
                    r#"<workbook xmlns="{main}" xmlns:r="{rel}"><sheets><sheet name="報表" sheetId="1" r:id="r1"/></sheets></workbook>"#
                ),
            ),
            (
                "xl/_rels/workbook.xml.rels",
                format!(
                    r#"<Relationships xmlns="{pkg}"><Relationship Id="r1" Type="{rel}/worksheet" Target="worksheets/sheet1.xml"/></Relationships>"#
                ),
            ),
            (
                "xl/worksheets/sheet1.xml",
                format!(
                    r#"<worksheet xmlns="{main}"><sheetData><row r="1"><c r="A1"><v>42</v></c></row></sheetData></worksheet>"#
                ),
            ),
        ] {
            package.start_file(name, zip::write::SimpleFileOptions::default())?;
            package.write_all(xml.as_bytes())?;
        }
        package.finish()?;
        let original = std::fs::read(&path)?;
        let workbook = local_workbook(&path, true)?;
        assert_eq!(
            page(&workbook, &Request::default())?["cells"][0][0]["input"],
            "42"
        );
        assert_eq!(workbook.source.as_ref(), Some(&original));
        assert_eq!(std::fs::read(path)?, original);
        Ok(())
    }
}
