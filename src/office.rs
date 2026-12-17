//! 以 LibreOffice 的本機文件引擎提供 Word、PowerPoint 預覽與文字修改。
mod preview_cache;
use crate::{
    file_checksum::{read_unchanged, revision_token},
    office_output::{OfficeOutput, OfficeWrite},
    pdf_preview, process,
};
use anyhow::{Context, Result, bail, ensure};
use base64::{Engine as _, engine::general_purpose::STANDARD};
use image::ImageEncoder;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    ffi::OsString,
    fs::File,
    io::{self, Read, Write},
    path::Path,
    process::{Command, Stdio},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    time::{Duration, Instant},
};

pub const REQUEST_LIMIT: usize = 512 * 1024;
const FILE_LIMIT: u64 = 64 * 1024 * 1024;
const RESPONSE_LIMIT: u64 = 4 * 1024 * 1024 - 2048;
const INSTALL: &str = include!("../linux/office/install.inc");
const ENGINE: &str = include_str!("../linux/office/engine.py");

#[derive(Serialize, Deserialize)]
#[serde(default, deny_unknown_fields)]
struct Request {
    #[serde(skip)]
    desktop_read: bool,
    pdf_pages: Option<String>,
    revision: Option<String>,
    part: u32,
    offset: u32,
    page: u32,
    preview: bool,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    prefetch_blocks: bool,
    preview_only: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    preview_max_edge: Option<u32>,
    preview_pages: Vec<u32>,
    #[serde(skip_deserializing)]
    initial_preview: bool,
    statistics: bool,
    outline: bool,
    search: Option<Search>,
    focus: Option<Focus>,
    edits: Vec<Edit>,
    append: Vec<String>,
    slide_objects: Vec<SlideObject>,
    slide_layers: Vec<SlideLayers>,
    slide_grid: Option<SlideGrid>,
    slide_align: Option<SlideAlignment>,
    slide_center: Option<SlideAxisLayout>,
    slide_mirror: Option<SlideAxisLayout>,
    slide_spread: Option<SlideAxisLayout>,
    slide_order: Vec<u32>,
    slide_move: Option<RangeMove>,
    slide_reverse: Option<SlideRange>,
    slide_sort: Option<RangeSort>,
    slide_step: Option<SlideStep>,
    paragraph_sort: Option<ParagraphSort>,
    paragraph_move: Option<RangeMove>,
    select_last: bool,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideAlignment {
    part: u32,
    ids: Vec<u32>,
    anchor: String,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideAxisLayout {
    part: u32,
    ids: Vec<u32>,
    axis: String,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideGrid {
    part: u32,
    ids: Vec<u32>,
    columns: usize,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    gap_emu: Option<u32>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    column_gap_emu: Option<u32>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    row_gap_emu: Option<u32>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideLayers {
    part: u32,
    ids: Vec<u32>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideObject {
    part: u32,
    id: u32,
    x: u32,
    y: u32,
    w: u32,
    h: u32,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    insert_text: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    insert_shape: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    fill: Option<String>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct RangeMove {
    start: u32,
    count: u32,
    to: u32,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct ParagraphSort {
    start: u32,
    count: u32,
    #[serde(default)]
    descending: bool,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    reverse: bool,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct RangeSort {
    start: u32,
    count: u32,
    #[serde(default)]
    descending: bool,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideStep {
    pages: Vec<u32>,
    direction: String,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct SlideRange {
    start: u32,
    count: u32,
}

impl Default for Request {
    fn default() -> Self {
        Self {
            desktop_read: false,
            pdf_pages: None,
            revision: None,
            part: 1,
            offset: 0,
            page: 1,
            preview: false,
            prefetch_blocks: false,
            preview_only: false,
            preview_max_edge: None,
            preview_pages: Vec::new(),
            initial_preview: false,
            statistics: false,
            outline: false,
            search: None,
            focus: None,
            edits: Vec::new(),
            append: Vec::new(),
            slide_objects: Vec::new(),
            slide_layers: Vec::new(),
            slide_grid: None,
            slide_align: None,
            slide_center: None,
            slide_mirror: None,
            slide_spread: None,
            slide_order: Vec::new(),
            slide_move: None,
            slide_reverse: None,
            slide_sort: None,
            slide_step: None,
            paragraph_sort: None,
            paragraph_move: None,
            select_last: false,
        }
    }
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Search {
    query: String,
    #[serde(default)]
    case_sensitive: bool,
    #[serde(default)]
    whole_word: bool,
    #[serde(default)]
    ignore_width: bool,
    #[serde(default)]
    flexible_spaces: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    replace_all: Option<String>,
    limit: Option<u32>,
    cursor: Option<String>,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Focus {
    id: String,
    start: u32,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Replacement {
    start: usize,
    end: usize,
    matched: String,
    text: String,
}

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Alignment {
    Inherit,
    Start,
    End,
    Left,
    Center,
    Right,
    Justify,
}

#[derive(Serialize, Deserialize)]
enum LineSpacing {
    #[serde(rename = "1")]
    Single,
    #[serde(rename = "1.15")]
    Standard,
    #[serde(rename = "1.5")]
    OneAndHalf,
    #[serde(rename = "2")]
    Double,
    #[serde(rename = "inherit")]
    Inherit,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct EditInput {
    part: u32,
    id: String,
    before: String,
    text: Option<String>,
    replace: Option<Replacement>,
    width: Option<String>,
    #[serde(rename = "runLengths")]
    run_lengths: Option<Vec<u16>>,
    #[serde(default)]
    marks: Vec<CharacterMark>,
    #[serde(skip_serializing_if = "Option::is_none")]
    alignment: Option<Alignment>,
    #[serde(rename = "lineSpacing", skip_serializing_if = "Option::is_none")]
    line_spacing: Option<LineSpacing>,
    #[serde(rename = "spaceBefore", skip_serializing_if = "Option::is_none")]
    space_before: Option<String>,
    #[serde(rename = "spaceAfter", skip_serializing_if = "Option::is_none")]
    space_after: Option<String>,
    #[serde(rename = "indentLeft", skip_serializing_if = "Option::is_none")]
    indent_left: Option<String>,
    #[serde(rename = "indentRight", skip_serializing_if = "Option::is_none")]
    indent_right: Option<String>,
    #[serde(rename = "indentFirst", skip_serializing_if = "Option::is_none")]
    indent_first: Option<String>,
    #[serde(rename = "outlineLevel", skip_serializing_if = "Option::is_none")]
    outline_level: Option<String>,
    #[serde(rename = "keepNext", skip_serializing_if = "Option::is_none")]
    keep_next: Option<String>,
    #[serde(rename = "keepLines", skip_serializing_if = "Option::is_none")]
    keep_lines: Option<String>,
    #[serde(rename = "pageBreakBefore", skip_serializing_if = "Option::is_none")]
    page_break_before: Option<String>,
    #[serde(rename = "widowControl", skip_serializing_if = "Option::is_none")]
    widow_control: Option<String>,
}

#[derive(Serialize, Deserialize)]
#[serde(try_from = "EditInput")]
struct Edit {
    #[serde(skip_serializing_if = "Option::is_none")]
    replacement_span: Option<(usize, usize)>,
    preserve_width_runs: bool,
    part: u32,
    id: String,
    before: String,
    text: String,
    #[serde(rename = "runLengths", skip_serializing_if = "Option::is_none")]
    run_lengths: Option<Vec<u16>>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    marks: Vec<CharacterMark>,
    #[serde(skip_serializing_if = "Option::is_none")]
    alignment: Option<Alignment>,
    #[serde(rename = "lineSpacing", skip_serializing_if = "Option::is_none")]
    line_spacing: Option<LineSpacing>,
    #[serde(rename = "spaceBefore", skip_serializing_if = "Option::is_none")]
    space_before: Option<String>,
    #[serde(rename = "spaceAfter", skip_serializing_if = "Option::is_none")]
    space_after: Option<String>,
    #[serde(rename = "indentLeft", skip_serializing_if = "Option::is_none")]
    indent_left: Option<String>,
    #[serde(rename = "indentRight", skip_serializing_if = "Option::is_none")]
    indent_right: Option<String>,
    #[serde(rename = "indentFirst", skip_serializing_if = "Option::is_none")]
    indent_first: Option<String>,
    #[serde(rename = "outlineLevel", skip_serializing_if = "Option::is_none")]
    outline_level: Option<String>,
    #[serde(rename = "keepNext", skip_serializing_if = "Option::is_none")]
    keep_next: Option<String>,
    #[serde(rename = "keepLines", skip_serializing_if = "Option::is_none")]
    keep_lines: Option<String>,
    #[serde(rename = "pageBreakBefore", skip_serializing_if = "Option::is_none")]
    page_break_before: Option<String>,
    #[serde(rename = "widowControl", skip_serializing_if = "Option::is_none")]
    widow_control: Option<String>,
}

impl TryFrom<EditInput> for Edit {
    type Error = &'static str;

    fn try_from(input: EditInput) -> Result<Self, Self::Error> {
        let EditInput {
            part,
            id,
            before,
            text,
            replace,
            width,
            run_lengths,
            marks,
            alignment,
            line_spacing,
            space_before,
            space_after,
            indent_left,
            indent_right,
            indent_first,
            outline_level,
            keep_next,
            keep_lines,
            page_break_before,
            widow_control,
        } = input;
        if [keep_next.as_deref(), keep_lines.as_deref(), page_break_before.as_deref(), widow_control.as_deref()]
            .into_iter().flatten().any(|value| {
                !matches!(value, "on" | "off" | "inherit")
                    || !id.starts_with("body/") || id.matches('/').count() != 1
            })
        {
            return Err("正文段落的分頁設定請填 on、off 或 inherit");
        }
        if let Some(level) = outline_level.as_deref() {
            if !(level == "body" || level == "inherit" || matches!(level.as_bytes(), [b'1'..=b'9']))
                || !id.starts_with("body/") || id.matches('/').count() != 1
            {
                return Err("正文段落的大綱層級請填 1 到 9 的字串、body 或 inherit");
            }
        }
        if let Some(first) = indent_first.as_deref() {
            if first != "inherit" && !first.parse::<i8>().is_ok_and(|n| (-72..=72).contains(&n) && n.to_string() == first) {
                return Err("首行縮排需為 -72 到 72 的整數點數字串或 inherit");
            }
        }
        for gap in [space_before.as_deref(), space_after.as_deref(), indent_left.as_deref(), indent_right.as_deref()].into_iter().flatten() {
            if gap != "inherit" && !gap.parse::<u8>().is_ok_and(|n| n <= 72 && n.to_string() == gap) {
                return Err("左右縮排及段前與段後間距需為 0 到 72 的整數點數字串或 inherit");
            }
        }
        let preserve_width_runs = width.is_some();
        let text = match width.as_deref() {
            None => text,
            Some(mode @ ("halfwidth" | "fullwidth"))
                if text.is_none() && replace.is_none() && run_lengths.is_none() =>
                Some(crate::table_tools::alphanumeric_width(&before, mode == "halfwidth")),
            _ => return Err("width 請用 halfwidth 或 fullwidth，不可同時指定 text、replace 或 runLengths"),
        };
        let (text, replacement_span) = match (text, replace) {
            (Some(text), None) => (text, None),
            (None, Some(change)) if run_lengths.is_none() => {
                // 搜尋結果採 UTF-16，寫入 OOXML 時使用 Unicode 碼點。拒絕切開代理對的索引。
                let mut units = 0;
                let mut first = None;
                let mut last = None;
                for (index, (byte, c)) in before
                    .char_indices()
                    .chain([(before.len(), '\0')])
                    .enumerate()
                {
                    if units == change.start {
                        first = Some((byte, index));
                    }
                    if units == change.end {
                        last = Some((byte, index));
                        break;
                    }
                    units += c.len_utf16();
                }
                let (Some((a, start)), Some((b, end))) = (first, last) else {
                    return Err("取代位置無效");
                };
                if a >= b || before[a..b] != change.matched {
                    return Err("取代範圍與搜尋文字不符");
                }
                let mut result = before.clone();
                result.replace_range(a..b, &change.text);
                (result, Some((start, end)))
            }
            _ => return Err("請指定 text 或 replace，取代時不需傳入 runLengths"),
        };
        Ok(Self {
            part,
            id,
            before,
            text,
            run_lengths,
            marks,
            alignment,
            line_spacing,
            space_before,
            space_after,
            indent_left,
            indent_right,
            indent_first,
            outline_level,
            keep_next,
            keep_lines,
            page_break_before,
            widow_control,
            replacement_span,
            preserve_width_runs,
        })
    }
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct CharacterMark {
    start: usize,
    end: usize,
    #[serde(skip_serializing_if = "Option::is_none")]
    bold: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    italic: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    underline: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    strike: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    baseline: Option<Baseline>,
    #[serde(rename = "fontSize", skip_serializing_if = "Option::is_none")]
    font_size: Option<f64>,
    #[serde(rename = "fontColor", skip_serializing_if = "Option::is_none")]
    font_color: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    highlight: Option<String>,
}

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Baseline {
    Normal,
    Superscript,
    Subscript,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Document {
    Word,
    Slides,
}

impl Document {
    fn kind(kind: &str) -> Result<Self> {
        match kind.to_ascii_lowercase().as_str() {
            "docx" => Ok(Self::Word),
            "pptx" => Ok(Self::Slides),
            _ => bail!("僅支援 DOCX 或 PPTX"),
        }
    }
    fn path(path: &Path) -> Result<Self> {
        ensure!(path.is_absolute(), "請指定文件的絕對路徑");
        Self::kind(path.extension().and_then(|ext| ext.to_str()).unwrap_or(""))
    }
    fn extension(self) -> &'static str {
        match self {
            Self::Word => "docx",
            Self::Slides => "pptx",
        }
    }
    fn available(self) -> bool {
        let module = match self {
            Self::Word => "libswlo.so",
            Self::Slides => "libsdlo.so",
        };
        Path::new("/usr/bin/libreoffice").is_file()
            && Path::new("/usr/bin/python3").is_file()
            && Path::new("/usr/lib/libreoffice/program")
                .join(module)
                .is_file()
    }
}

fn read_request(open_in_editor: bool) -> Result<Request> {
    let mut bytes = Vec::new();
    io::stdin()
        .lock()
        .take(REQUEST_LIMIT as u64 + 1)
        .read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= REQUEST_LIMIT, "Office 操作超出大小限制");
    let request: Request = if bytes.is_empty() {
        // 桌面開檔與新增的空請求可共用本次文件引擎輸出首頁。
        Request {
            preview: open_in_editor,
            initial_preview: open_in_editor,
            ..Request::default()
        }
    } else {
        serde_json::from_slice(&bytes)?
    };
    ensure!(
        request.part > 0 && request.page > 0 && request.offset <= 100_000,
        "頁碼或段落位置無效"
    );
    ensure!(
        request.edits.len() <= 256
            && request.edits.iter().all(|edit| edit.part != 0
                && !edit.id.is_empty()
                && edit.id.len() <= 96
                && [&edit.before, &edit.text]
                    .into_iter()
                    .all(|text| text.len() <= 8192 && !text.contains(['\0', '\r', '\n']))),
        "文字修改的範圍或大小無效"
    );
    ensure!(
        request.append.len() <= 256
            && request.append.iter().all(|text| text.len() <= 8192
                && text
                    .chars()
                    .all(|c| c == '\t' || (c >= ' ' && c != '\u{fffe}' && c != '\u{ffff}'))),
        "新增段落或投影片的數量、文字或大小無效"
    );
    ensure!(
        !request.select_last || (request.focus.is_none() && request.search.is_none()),
        "請選擇單一定位方式"
    );
    ensure!(
        request.edits.iter().all(|edit| edit
            .run_lengths
            .as_ref()
            .is_none_or(|lengths| (2..=8192).contains(&lengths.len())
                && lengths.iter().map(|&n| usize::from(n)).sum::<usize>()
                    == edit.text.chars().count())),
        "文字樣式長度與內容不符"
    );
    ensure!(
        request.edits.iter().all(|edit| {
            let length = edit.text.chars().count();
            edit.marks.iter().all(|mark| {
                mark.start < mark.end
                    && mark.end <= length
                    && mark.font_color.as_deref().is_none_or(|color| {
                        color == "inherit" || color.strip_prefix('#').is_some_and(|rgb| {
                            rgb.len() == 6 && rgb.bytes().all(|v| v.is_ascii_hexdigit())
                        })
                    })
                    && mark.highlight.as_deref().is_none_or(|color| {
                        color == "inherit" || (color.len() == 7 && matches!(
                            color.to_ascii_uppercase().as_str(),
                            "#FFFF00" | "#00FF00" | "#00FFFF" | "#FF00FF" | "#0000FF" | "#FF0000"
                            | "#000080" | "#008080" | "#008000" | "#800080" | "#800000" | "#808000"
                            | "#808080" | "#C0C0C0" | "#000000" | "#FFFFFF"
                        ))
                    })
                    && mark.font_size.is_none_or(|pt| {
                        pt == 0.0 || ((1.0..=400.0).contains(&pt) && (pt * 100.0).round() / 100.0 == pt)
                    })
                    && (mark.bold.is_some()
                        || mark.italic.is_some()
                        || mark.underline.is_some()
                        || mark.strike.is_some()
                        || mark.baseline.is_some()
                        || mark.font_size.is_some()
                        || mark.font_color.is_some()
                        || mark.highlight.is_some())
            })
        }),
        "字元格式須指定有效的文字範圍及粗體、斜體、底線、刪除線、上下標、字級、文字顏色或螢光筆設定"
    );
    if let Some(search) = &request.search {
        if let Some(text) = &search.replace_all {
            ensure!(
                search.limit.is_none()
                    && search.cursor.is_none()
                    && text.len() <= 8192
                    && text
                        .chars()
                        .all(|c| c == '\t' || (c >= ' ' && c != '\u{fffe}' && c != '\u{ffff}')),
                "全部取代須使用單行文字，且不可指定分頁條件"
            );
        }
        ensure!(
            (1..=256).contains(&search.query.chars().count())
                && !search.query.contains(['\0', '\r', '\n'])
                && (1..=100).contains(&search.limit.unwrap_or(32))
                && search
                    .cursor
                    .as_ref()
                    .is_none_or(|s| !s.is_empty() && s.len() <= 160)
                && request.focus.is_none()
                && !request.preview,
            "搜尋條件或分頁游標無效"
        );
    }
    if let Some(focus) = &request.focus {
        ensure!(!focus.id.is_empty() && focus.id.len() <= 96, "搜尋位置無效");
    }
    Ok(request)
}

fn snapshot(source: &Path, copy: &Path, revision: Option<&str>) -> Result<String> {
    Ok(read_unchanged(source, None, |file, metadata| {
        if metadata.len() > FILE_LIMIT {
            return Err(io::Error::other("Office 文件超出 64 MiB"));
        }
        let old = revision_token(metadata);
        if revision.is_some_and(|expected| expected != old) {
            return Err(io::Error::other("檔案版本已變更，請重新開啟"));
        }
        let mut target = File::create(copy)?;
        let size = io::copy(&mut file.take(FILE_LIMIT + 1), &mut target)?;
        if size != metadata.len() {
            return Err(crate::file_checksum::changed());
        }
        Ok(old)
    })?)
}

fn encode_preview(page: u32, output: pdf_preview::Page) -> io::Result<Value> {
    let (width, height) = output.pixels.dimensions();
    let mut png = Vec::new();
    image::codecs::png::PngEncoder::new(&mut png).write_image(
        output.pixels.as_raw(),
        width,
        height,
        image::ExtendedColorType::Rgb8,
    ).map_err(io::Error::other)?;
    Ok(
        json!({"page":page,"pages":output.count,"width":width,"height":height,"png":STANDARD.encode(png)}),
    )
}

fn cancellation() -> Result<Arc<AtomicBool>> {
    let cancelled = Arc::new(AtomicBool::new(false));
    for signal in [libc::SIGINT, libc::SIGTERM] {
        signal_hook::flag::register(signal, Arc::clone(&cancelled))?;
    }
    Ok(cancelled)
}

fn run_engine(path: &Path, kind: &str, action: &str, request: &impl Serialize, cancelled: &AtomicBool) -> Result<Value> {
    std::fs::write(path.join("engine.py"), ENGINE)?;
    std::fs::write(
        path.join("batch.py"),
        include_bytes!("../linux/office/batch.py"),
    )?;
    let mut command = Command::new("/usr/bin/python3");
    command
        .arg("-I")
        .arg(path.join("engine.py"))
        .arg(path)
        .arg(kind)
        .arg(action)
        .env_clear()
        .env("PATH", "/usr/bin:/bin")
        .env("LANG", "C.UTF-8")
        .env("HOME", path)
        .env("TMPDIR", path)
        .stderr(Stdio::null());
    process::stop_with_parent(&mut command);
    let (status, reply) = process::bounded_output(
        &mut command,
        &serde_json::to_vec(&request)?,
        Some(cancelled),
        RESPONSE_LIMIT,
        Some(Instant::now() + Duration::from_secs(28)),
    )?;
    ensure!(status.success(), "Office 文件程序無法完成");
    let response: Value = serde_json::from_slice(&reply)?;
    if let Some(error) = response["error"].as_str() {
        bail!(
            "{}",
            match error {
                "unsupported_document" => "無法讀取文件，請確認格式及加密設定",
                "office_start_failed" => "無法啟動 LibreOffice 文件引擎",
                "paragraph_changed" => "文字已變更，請重新讀取核對",
                "invalid_edit" | "invalid_part" => "找不到指定的段落或投影片",
                "invalid_cursor" => "搜尋條件或文件內容已變更，請重新搜尋",
                "replace_limit" => "全部取代超出編輯容量，請縮小搜尋範圍",
                "replace_readonly" => "搜尋結果含唯讀文字，未套用任何取代",
                "document_limit" => "文件段落數超出限制",
                "package_limit" => "Office 封裝大小或項目數超出限制",
                "text_style_boundary" => "無法在目前的文字格式邊界安全套用修改",
                _ => "無法處理 Office 文件",
            }
        );
    }
    Ok(response)
}

// 僅接受單頁或遞增的連續範圍，避免引擎忽略無效選項而輸出整份文件。
fn pdf_selection(pages: Option<&str>) -> Result<(Option<String>, Option<u32>)> {
    let Some(spec) = pages else { return Ok((None, None)) };
    let page = |text: &str| -> Result<u32> {
        let text = text.trim();
        ensure!(
            (1..=5).contains(&text.len()) && !text.starts_with('0')
                && text.bytes().all(|c| c.is_ascii_digit()),
            "頁碼請填 1 至 99999 的整數，例如 1,3-5,8"
        );
        Ok(text.parse()?)
    };
    let mut ranges = Vec::new();
    let mut previous = 0;
    let mut count = 0;
    for item in spec.split([',', '，', '、']) {
        let (first, last) = item.split_once('-').unwrap_or((item, item));
        let (first, last) = (page(first)?, page(last)?);
        ensure!(first <= last, "結束頁碼不可小於起始頁碼");
        ensure!(first > previous, "頁碼須由小到大排列且不可重複");
        previous = last;
        count += last - first + 1;
        ranges.push(if first == last { first.to_string() } else { format!("{first}-{last}") });
    }
    Ok((Some(ranges.join(",")), Some(count)))
}

fn publish_pdf(destination: OfficeOutput<'_>, expected_pages: Option<u32>, path: &Path, response: &Value, cancelled: &AtomicBool) -> Result<Value> {
    ensure!(response["exported"] == true, "引擎未確認 PDF 匯出");
    let mut result = destination.publish(|output| {
        let mut input = File::open(path.join("render.pdf"))?;
        if let Some(expected) = expected_pages {
            ensure!(input.metadata()?.len() <= FILE_LIMIT, "PDF 超過 64 MiB");
            let actual = pdf_preview::page_count(&input, Instant::now() + Duration::from_secs(10))
                .context("無法驗證 PDF 頁數，請檢查頁碼及 Poppler 工具")?;
            ensure!(actual == expected, "指定的頁碼超出可匯出範圍");
        }
        let mut header = [0; 5];
        input.read_exact(&mut header)?;
        ensure!(&header == b"%PDF-", "PDF 匯出內容無效");
        output.write_all(&header)?;
        let bytes = io::copy(&mut input.take(FILE_LIMIT), output)?;
        ensure!(bytes > 0 && bytes + 5 <= FILE_LIMIT, "PDF 空白或超過 64 MiB");
        ensure!(!cancelled.load(Ordering::Acquire), "已停止 PDF 匯出");
        Ok(())
    })?;
    // 匯出不切換目前文件，避免將 PDF 的版本當成編輯來源。
    result.as_object_mut().unwrap().remove("saved");
    result["exported"] = json!(true);
    result["format"] = json!("pdf");
    Ok(result)
}

pub(crate) fn sheet_pdf(destination: OfficeOutput<'_>, pages: Option<&str>, stage: impl FnOnce(&mut File) -> Result<()>) -> Result<Value> {
    ensure!(unsafe { libc::geteuid() } != 0, "請從一般桌面帳號匯出 PDF");
    ensure!(Path::new("/usr/lib/libreoffice/program/libsclo.so").is_file(), "試算表匯出需要 LibreOffice Calc。{INSTALL}");
    let cancelled = cancellation()?;
    let work = tempfile::tempdir_in("/tmp")?;
    let path = work.path();
    let (pages, expected_pages) = pdf_selection(pages)?;
    let mut source = File::create(path.join("source.xlsx"))?;
    stage(&mut source)?;
    source.flush()?;
    drop(source);
    let response = run_engine(path, "xlsx", "pdf", &json!({"pdf_pages": pages}), &cancelled)?;
    publish_pdf(destination, expected_pages, path, &response, &cancelled)
}

fn execute(
    source: &Path,
    destination: Option<OfficeWrite<'_>>,
    mut request: Request,
) -> Result<Value> {
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "請從一般桌面帳號開啟 Office 文件"
    );
    let (kind, existing) = if source.is_absolute() {
        (Document::path(source)?, true)
    } else {
        (Document::kind(source.to_str().unwrap_or_default())?, false)
    };
    ensure!(
        destination.is_none()
            || (request.search.is_none() && request.focus.is_none() && !request.select_last),
        "搜尋與定位僅可用於讀取文件"
    );
    if request.prefetch_blocks {
        ensure!(
            kind == Document::Word && destination.is_none() && !request.preview
                && !request.select_last && request.focus.is_none() && request.search.is_none()
                && !request.statistics && !request.outline,
            "prefetch_blocks 僅供 DOCX 讀取段落，請與預覽、搜尋或統計分開"
        );
    }
    if let Some(edge) = request.preview_max_edge {
        ensure!(
            destination.is_none() && request.preview && (96..=920).contains(&edge),
            "preview_max_edge 僅適用於讀取預覽，最長邊須為 96 至 920 像素"
        );
    }
    if request.preview_only {
        ensure!(
            destination.is_none() && request.preview
                && request.part == (if kind == Document::Word { 1 } else { request.page })
                && !request.select_last && request.focus.is_none()
                && request.search.is_none() && !request.statistics && !request.outline
                && (!existing || request.revision.is_some()),
            "純預覽須指定 DOCX 的 part 為 1 或 PPTX 的 part 等於 page，讀取既有檔案須提供版本"
        );
    }
    if !request.preview_pages.is_empty() {
        let pages = &request.preview_pages;
        ensure!(
            destination.is_none() && request.preview
                && request.part == (if kind == Document::Word { 1 } else { request.page })
                && !request.select_last
                && request.search.is_none() && request.focus.is_none()
                && pages.len() <= 3 && pages.iter().enumerate().all(|(i, &n)|
                    n > 0 && n != request.page && !pages[..i].contains(&n)),
            "批次預覽限讀取，DOCX 的 part 須為 1，PPTX 的 part 須等於 page，另可指定最多三個不同頁碼"
        );
    }
    ensure!(
        !request.statistics || (destination.is_none() && request.search.is_none()
            && request.focus.is_none() && !request.preview && !request.select_last),
        "字數統計僅供讀取，請與搜尋、定位或預覽分開要求"
    );
    ensure!(
        !request.outline || (kind == Document::Word && destination.is_none()
            && request.search.is_none() && request.focus.is_none() && !request.preview
            && !request.select_last && !request.statistics
            && (!existing || request.offset == 0 || request.revision.is_some())),
        "文件大綱僅可單獨讀取 DOCX，接續讀取時請提供 revision"
    );
    ensure!(
        kind == Document::Word || request.edits.iter().all(|edit| {
            edit.outline_level.is_none() && edit.keep_next.is_none() && edit.keep_lines.is_none()
                && edit.page_break_before.is_none() && edit.widow_control.is_none()
        }),
        "大綱層級與分頁設定僅適用於 DOCX 正文"
    );
    if let Some(align) = &request.slide_align {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && align.part > 0 && (2..=256).contains(&align.ids.len())
                && matches!(align.anchor.as_str(), "left" | "right" | "top" | "bottom" | "center"
                    | "top-left" | "top-right" | "bottom-left" | "bottom-right")
                && align.ids.iter().collect::<std::collections::BTreeSet<_>>().len() == align.ids.len()
                && request.slide_objects.is_empty() && request.slide_grid.is_none()
                && request.slide_center.is_none() && request.slide_mirror.is_none()
                && request.slide_spread.is_none(),
            "整組對齊需提供既有 PPTX 的 revision、頁碼、2 至 256 個不同物件及有效的 anchor，不可混用其他位置操作"
        );
    }
    if let Some(spread) = &request.slide_spread {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && spread.part > 0 && (2..=256).contains(&spread.ids.len())
                && matches!(spread.axis.as_str(), "x" | "y")
                && spread.ids.iter().collect::<std::collections::BTreeSet<_>>().len() == spread.ids.len()
                && request.slide_objects.is_empty() && request.slide_grid.is_none() && request.slide_mirror.is_none(),
            "整頁等距需提供既有 PPTX 的 revision、頁碼、2 至 256 個不同物件及方向 x 或 y，不可同時指定座標、格線或鏡射"
        );
    }
    ensure!(
        request.slide_center.is_none() || (request.slide_mirror.is_none() && request.slide_spread.is_none()),
        "整組置中不可與鏡射或等距排列同時使用"
    );
    if let Some(mirror) = request.slide_mirror.as_ref().or(request.slide_center.as_ref()) {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && mirror.part > 0 && (2..=256).contains(&mirror.ids.len())
                && matches!(mirror.axis.as_str(), "x" | "y" | "both")
                && mirror.ids.iter().collect::<std::collections::BTreeSet<_>>().len() == mirror.ids.len()
                && request.slide_objects.is_empty() && request.slide_grid.is_none(),
            "整組置中或鏡射位置需提供既有 PPTX 的 revision、頁碼、2 至 256 個不同物件及方向 x、y 或 both，不可同時設定座標或格線"
        );
    }
    if let Some(grid) = &request.slide_grid {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && grid.part > 0 && (2..=256).contains(&grid.ids.len())
                && (1..=grid.ids.len()).contains(&grid.columns)
                && grid.ids.iter().collect::<std::collections::BTreeSet<_>>().len() == grid.ids.len()
                && request.slide_objects.is_empty(),
            "格線排列需提供既有 PPTX 的 revision、頁碼、2 至 256 個不同物件及有效欄數，不能同時指定 slide_objects"
        );
    }
    if !request.slide_layers.is_empty() {
        ensure!(
            kind == Document::Slides && (!existing || request.revision.is_some())
                && request.slide_layers.len() <= 256
                && request.slide_layers.iter().all(|layer| layer.part > 0 && (2..=256).contains(&layer.ids.len())),
            "投影片圖層需提供頁碼及由後至前的 2 至 256 個物件 ID，既有檔案需提供 revision"
        );
    }
    if !request.slide_objects.is_empty() {
        ensure!(
            kind == Document::Slides && (!existing || request.revision.is_some())
                && request.slide_objects.len() <= 256
                && request.slide_objects.iter().all(|item| item.part > 0 && item.w > 0 && item.h > 0
                    && item.insert_shape.as_deref().is_none_or(|shape| item.id > 0 && matches!(
                        shape, "rect" | "roundRect" | "ellipse" | "triangle" | "diamond" | "rightArrow" | "star5"))
                    && item.fill.as_deref().is_none_or(|color| item.insert_shape.is_some()
                        && color.len() == 7 && color.starts_with('#')
                        && color[1..].bytes().all(|c| c.is_ascii_hexdigit()))
                    && item.insert_text.as_ref().is_none_or(|text| item.id > 0 && text.len() <= 8192
                        && !text.trim().is_empty()
                        && text.chars().all(|c| c == '\t' || (c >= ' ' && c != '\u{fffe}' && c != '\u{ffff}')))),
            "投影片物件需指定 PPTX、正確頁碼及尺寸，既有檔案需提供 revision，每次最多 256 個物件"
        );
    }
    if let Some(group) = &request.paragraph_move {
        ensure!(
            existing && kind == Document::Word && request.revision.is_some()
                && request.paragraph_sort.is_none() && group.start > 0 && group.to > 0
                && group.start != group.to && (1..=10_000).contains(&group.count)
                && group.start.max(group.to) <= 100_001 - group.count
                && group.start.abs_diff(group.to) <= 10_000 - group.count,
            "移動正文須提供既有 DOCX 版本、起始段、段數與移動後首段位置，涵蓋範圍最多一萬段，不可與排序合用"
        );
    }
    if let Some(sort) = &request.paragraph_sort {
        ensure!(!(sort.reverse && sort.descending), "反轉段落順序不可同時指定降冪排序");
        ensure!(
            existing && kind == Document::Word && request.revision.is_some()
                && sort.start > 0 && (2..=10_000).contains(&sort.count)
                && sort.start <= 100_001 - sort.count,
            "段落排序須提供既有 DOCX 的 revision、起始段落及 2 到 10000 段的範圍"
        );
    }
    if let Some(step) = &request.slide_step {
        let mut pages = step.pages.clone();
        pages.sort_unstable();
        pages.dedup();
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && request.slide_reverse.is_none() && request.slide_move.is_none()
                && request.slide_sort.is_none()
                && (matches!(step.direction.as_str(), "up" | "down")
                    || (matches!(step.direction.as_str(), "reverse" | "title_asc" | "title_desc") && pages.len() >= 2))
                && (1..=10_000).contains(&pages.len()) && pages.len() == step.pages.len()
                && pages[0] > 0,
            "請提供既有 PPTX 版本、1 至 10000 個不重複的正頁碼和方向 up、down、reverse、title_asc 或 title_desc。反轉或標題排序至少選兩頁，不可與其他排序合用"
        );
    }
    if let Some(sort) = &request.slide_sort {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && request.slide_reverse.is_none() && request.slide_move.is_none()
                && sort.start > 0 && (2..=10_000).contains(&sort.count),
            "投影片標題排序須提供既有 PPTX 版本、起始頁及 2 到 10000 張投影片，不可與反轉或搬移合用"
        );
    }
    if let Some(group) = &request.slide_reverse {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && request.slide_order.is_empty() && request.slide_move.is_none()
                && group.start > 0 && group.count >= 2,
            "反轉投影片須提供既有 PPTX 版本、起始頁及至少兩張投影片，不可同時指定其他排序"
        );
    }
    if let Some(group) = &request.slide_move {
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && request.slide_order.is_empty()
                && group.start > 0 && group.count > 0 && group.to > 0,
            "移動投影片須提供既有 PPTX 版本和正整數 start、count、to，不能同時指定 slide_order"
        );
    }
    if !request.slide_order.is_empty() {
        let mut numbers = request.slide_order.clone();
        numbers.sort_unstable();
        ensure!(
            existing && kind == Document::Slides && request.revision.is_some()
                && numbers.iter().enumerate().all(|(i, &n)| n as usize == i + 1),
            "請提供既有 PPTX 版本及從 1 開始、不重複的完整投影片順序"
        );
    }
    let pdf = matches!(destination, Some(OfficeWrite::Pdf(_)));
    ensure!(pdf || request.pdf_pages.is_none(), "pdf_pages 僅適用於匯出 PDF");
    let (pages, expected_pages) = pdf_selection(request.pdf_pages.as_deref())?;
    request.pdf_pages = pages;
    let write_revision = request.revision.clone();
    let destination = if let Some(write) = destination {
        ensure!(
            pdf || Document::path(write.path(source))? == kind,
            "輸出格式必須和原本文件相同"
        );
        let output = write.prepare(source, write_revision.as_deref())?;
        if request.edits.is_empty()
            && request.append.is_empty()
            && request.slide_objects.is_empty()
            && request.slide_grid.is_none()
            && request.slide_align.is_none()
            && request.slide_center.is_none()
            && request.slide_mirror.is_none()
            && request.slide_spread.is_none()
            && request.slide_layers.is_empty()
            && request.slide_order.is_empty()
            && request.slide_move.is_none()
            && request.slide_reverse.is_none()
            && request.slide_sort.is_none()
            && request.slide_step.is_none()
            && request.paragraph_sort.is_none()
            && request.paragraph_move.is_none()
            && let Some(value) = output.unchanged()?
        {
            return Ok(value);
        }
        Some(output)
    } else {
        None
    };
    ensure!(kind.available(), "尚未安裝此 Office 元件。{INSTALL}");
    ensure!(
        !existing
            || (request.edits.is_empty() && request.append.is_empty())
            || request.revision.is_some(),
        "修改既有文件時請提供讀取的版本"
    );
    ensure!(existing || request.revision.is_none(), "新文件沒有來源版本");
    ensure!(
        existing || request.edits.iter().all(|edit| edit.run_lengths.is_none()),
        "新文件沒有可供指定的既存文字樣式"
    );
    let cancelled = cancellation()?;
    let work = tempfile::tempdir_in("/tmp")?;
    let path = work.path();
    std::fs::write(
        path.join("preserve.py"),
        include_bytes!("../linux/office/preserve.py"),
    )?;
    std::fs::write(
        path.join("slide_append.py"),
        include_bytes!("../linux/office/slide_append.py"),
    )?;
    let revision = if existing {
        let input = path.join(format!("source.{}", kind.extension()));
        let revision = snapshot(source, &input, request.revision.as_deref())?;
        let mut archive = zip::ZipArchive::new(File::open(input)?)?;
        ensure!(archive.len() <= 4096, "Office 文件含有過多封裝項目");
        let main = if kind == Document::Word {
            "word/document.xml"
        } else {
            "ppt/presentation.xml"
        };
        ensure!(
            archive.index_for_name(main).is_some(),
            "Office 封裝的內容與副檔名不符"
        );
        let mut expanded = 0u64;
        for index in 0..archive.len() {
            expanded = expanded.saturating_add(archive.by_index_raw(index)?.size());
            ensure!(
                expanded <= 256 * 1024 * 1024,
                "Office 文件解壓後超出 256 MiB"
            );
        }
        Some(revision)
    } else {
        None
    };
    if let Some(search) = &request.search {
        ensure!(
            !existing || search.cursor.is_none() || request.revision.is_some(),
            "繼續搜尋時請提供先前讀取的檔案版本"
        );
        request.revision.clone_from(&revision);
    }
    let action = if pdf { "pdf" } else if destination.is_some() { "save" } else { "read" };
    let cache = if request.desktop_read && destination.is_none() {
        revision.as_deref().and_then(|rev| preview_cache::Cache::open(path, kind.extension(), rev, &request))
    } else {
        None
    };
    // 桌面首次開啟時，利用已載入的簡報取得側欄前三個相鄰頁。
    if request.initial_preview && kind == Document::Slides && cache.is_some() {
        request.preview_pages = vec![2, 3, 4];
    }
    let reused = cache.as_ref().is_some_and(|c| c.restore(path).unwrap_or(false));
    let mut response = if reused && request.preview_only {
        json!({"part": request.part})
    } else if reused {
        // 編輯仍讀取段落與物件，但相同草稿不用再匯出整份 PDF。
        let mut body = serde_json::to_value(&request)?;
        body["reuse_render"] = json!(true);
        run_engine(path, kind.extension(), action, &body, &cancelled)?
    } else {
        run_engine(path, kind.extension(), action, &request, &cancelled)?
    };
    if let Some(destination) = destination {
        if pdf {
            return publish_pdf(destination, expected_pages, path, &response, &cancelled);
        }
        ensure!(!cancelled.load(Ordering::Acquire), "已停止 Office 儲存");
        ensure!(response["saved"] == true, "Office 引擎尚未確認儲存");
        return destination.publish(|output| {
            let input = File::open(path.join(format!("result.{}", kind.extension())))?;
            let size = io::copy(&mut input.take(FILE_LIMIT + 1), output)?;
            ensure!(
                size != 0 && size <= FILE_LIMIT,
                "Office 輸出檔案空白或超出 64 MiB"
            );
            ensure!(!cancelled.load(Ordering::Acquire), "已停止 Office 儲存");
            Ok(())
        });
    }
    response["format"] = json!(kind.extension());
    response["name"] = if existing {
        json!(source.file_name().unwrap_or_default().to_string_lossy())
    } else {
        json!("")
    };
    response["revision"] = json!(revision);
    if request.preview {
        let page = if request.select_last && kind == Document::Slides {
            u32::try_from(response["part"].as_u64().context("找不到最後一張投影片")?)?
        } else {
            request.page
        };
        let mut numbers = vec![page];
        if kind == Document::Word || request.preview_only {
            numbers.extend_from_slice(&request.preview_pages);
        } else if let Some(items) = response["preview_pages"].as_array() {
            numbers.extend(items.iter().filter_map(|item| u32::try_from(item["part"].as_u64()?).ok()));
        }
        let fit = request.preview_max_edge.map_or((920, 740), |edge| (edge, edge));
        let mut previews = match pdf_preview::render_batch(
            &path.join("render.pdf"), &numbers, fit, None,
            || cancelled.load(Ordering::Acquire), encode_preview,
        ) {
            Ok(mut pages) => {
                response["preview"] = pages.remove(0);
                pages
            }
            Err(_) if request.initial_preview => {
                response["preview_unavailable"] = json!(true);
                Vec::new()
            }
            Err(error) => return Err(error.into()),
        };
        if !reused && response["preview"].is_object() && let Some(cache) = cache {
            let _ = cache.store(path);
        }
        // Word 的頁碼是排版後的 PDF 頁碼，所有頁共用同一批文字段落。
        if (kind == Document::Word || request.preview_only) && !request.preview_pages.is_empty() {
            let count = response["preview"]["pages"].as_u64().unwrap_or(0);
            response["preview_pages"] = Value::Array(request.preview_pages.iter()
                .filter(|&&n| u64::from(n) <= count)
                .map(|&n| json!({"part":if kind == Document::Word { 1 } else { n },"page":n}))
                .collect());
        }
        if let Some(extras) = response.get_mut("preview_pages").and_then(Value::as_array_mut) {
            let extras = std::mem::take(extras);
            let mut accepted = Vec::new();
            let mut used = serde_json::to_vec(&response)?.len() as u64;
            for mut item in extras {
                if cancelled.load(Ordering::Acquire) || used >= RESPONSE_LIMIT {
                    break;
                }
                let Some(number) = item[if kind == Document::Word { "page" } else { "part" }].as_u64() else { continue };
                let Some(index) = previews.iter().position(|p| p["page"].as_u64() == Some(number)) else { continue };
                let preview = previews.swap_remove(index);
                for field in ["format", "revision", "name"] {
                    item[field] = response[field].clone();
                }
                item["preview"] = preview;
                let bytes = serde_json::to_vec(&item)?.len() as u64 + 1;
                if used + bytes <= RESPONSE_LIMIT {
                    used += bytes;
                    accepted.push(item);
                }
            }
            response["preview_pages"] = Value::Array(accepted);
        }
    }
    Ok(response)
}

pub fn run(args: &[OsString], ui: bool) -> Result<()> {
    let result = match args {
        [action] if action == "status" => Ok(
            json!({"prefetch_blocks":true,"docx_preview_only":true,"pptx_preview_only":true,"preview_max_edge":true,"docx":Document::Word.available(), "pptx":Document::Slides.available(),"install":INSTALL,
                "python3":Path::new("/usr/bin/python3").is_file(),
                "calc":Path::new("/usr/lib/libreoffice/program/libsclo.so").is_file(),
                "pdf":Path::new("/usr/bin/pdftoppm").is_file()}),
        ),
        [action, source] if action == "read" => {
            execute(Path::new(source), None, Request::default())
        }
        [action, source, flag] if action == "read" && flag == "--stdin" => {
            read_request(ui).and_then(|mut request| {
                request.desktop_read = ui;
                execute(Path::new(source), None, request)
            })
        }
        [action, source, flag] if action == "update" && flag == "--stdin" => read_request(false)
            .and_then(|request| execute(Path::new(source), Some(OfficeWrite::Update), request)),
        [action, source, target] if action == "pdf" =>
            execute(Path::new(source), Some(OfficeWrite::Pdf(Path::new(target))), Request::default()),
        [action, source, target, flag] if action == "pdf" && flag == "--stdin" => read_request(false)
            .and_then(|request| execute(Path::new(source), Some(OfficeWrite::Pdf(Path::new(target))), request)),
        [action, source, target, flag] if action == "save" && flag == "--stdin" => read_request(false)
            .and_then(|request| {
                execute(
                    Path::new(source),
                    Some(OfficeWrite::SaveAs(Path::new(target))),
                    request,
                )
            }),
        _ => {
            let usage = "DOCX 讀取段落可加 prefetch_blocks=true，block_batches 最多附帶三批後續段落，以各批 next_offset 接續。讀取預覽用 preview=true 和 page，DOCX 設 part=1，PPTX 設 part=page。preview_pages 可另指定 1 到 3 個不同頁碼。純預覽加 preview_only=true 和原檔 revision。縮圖可指定 preview_max_edge=256（最長邊 96 至 920 像素，省略時維持 920 × 740 範圍）。\nPPTX 可傳 revision 與 slide_spread（part 頁碼、ids 為 2 至 256 個不同物件 ID、axis 為 x 水平或 y 垂直）依原位置整頁等距，含兩端留白。PPTX 可用 revision 和 slide_align（part、ids 為 2 至 256 個不同物件 ID、anchor 為 left、right、top、bottom、top-left、top-right、bottom-left、bottom-right 或 center），保留間距整組靠邊、靠角或置中，不能混用其他位置操作。PPTX 使用 revision 與 slide_center（part、ids 為 2 至 256 個不同物件 ID、axis 為 x 水平、y 垂直或 both 雙軸），保留間距整組置中至投影片，不可合併其他位置操作。PPTX 可用 revision 與 slide_mirror（part、ids、axis 為 x 左右、y 上下或 both 雙軸）鏡射選取物件位置，保留內容方向。可用 revision 與 slide_grid（part、ids、columns，可選 gap_emu 統一間距，column_gap_emu、row_gap_emu 分別覆寫欄距、列距，1 mm 為 36000 EMU）按選取順序排成格線。讀取 slide_geometry 後可傳 slide_objects（part、id、x、y、w、h，單位 EMU），新增文字方塊使用 next_id 和 insert_text，新增圖案使用 next_id、insert_shape 及選填的 fill（#RRGGBB），既有檔案需 revision。\nPPTX 可用 slide_layers（part、ids 由後至前）調整物件順序。\nPPTX 可用 revision 及 slide_step（pages 為目前排列中的頁碼陣列，direction 用 up 或 down 逐段移動一頁，或用 reverse 反轉、title_asc 或 title_desc 依標題升降冪排序至少兩張所選投影片，未選位置不動）。\nPPTX 可用 revision 及 slide_sort 依標題自然排序。start 從 1 起算，count 為 2 至 10000，descending 預設 false。\nDOCX 可用 revision 及 paragraph_move 移動正文。start 從 1 起算，count 是段數，to 是移動後的首段位置，整個範圍最多一萬段。不可同時排序。\nDOCX 可用 revision 及 paragraph_sort 指定正文排序。reverse=true 反轉原段落順序，不能搭配 descending=true。start 從 1 起算，count 為 2 至 10000，descending 預設 false。\n匯出 PDF 可用 pdf_pages 指定單頁或多段頁碼，例如 1,3-5,8，依序排列且不可重複。\n螢光筆使用 marks[].highlight，填標準色碼（例如 #FFFF00）或 inherit。\n文字顏色使用 marks[].fontColor，填 #RRGGBB 或 inherit。\n字級使用 marks[].fontSize，1 至 400 點，DOCX 以半點為單位，0 恢復繼承。\n首行縮排 indentFirst 為 -72 到 72 的整數點數字串，負值為懸掛縮排，inherit 恢復繼承。左縮排 indentLeft、右縮排 indentRight、段前 spaceBefore、段後 spaceAfter 可填 0 到 72 的整數點數字串或 inherit。段落行距 lineSpacing 可填字串 1、1.15、1.5、2 或 inherit。段落修改可指定 alignment（left、center、right、justify、inherit）。\nDOCX 正文 edits[] 可設定 keepNext（與下段同頁）、keepLines（段落不分頁）、pageBreakBefore（段前分頁）、widowControl（孤行控制），值為 on、off 或 inherit。DOCX 正文可用 edits[].outlineLevel 設定大綱層級（字串 1 到 9、body、inherit）。文件大綱可在 read 傳入 outline=true，接續讀取需 offset 及 revision。\n字數統計可在 read 傳入 statistics=true。\n用法  agenticos --office status\n      agenticos --office read DOCX或PPTX絕對路徑 [--stdin]\n      agenticos --office save 來源或docx|pptx 輸出路徑 --stdin\n      agenticos --office update 原檔絕對路徑 --stdin\n      agenticos --office pdf 來源或docx|pptx 新檔.pdf [--stdin]";
            if matches!(args,[help] if help == "--help" || help == "-h") {
                println!("{usage}");
                return Ok(());
            }
            bail!("{usage}");
        }
    };
    let response = match result {
        Ok(value) => value,
        Err(error) if ui => json!({"error":format!("{error:#}")}),
        Err(error) => return Err(error),
    };
    let bytes = serde_json::to_vec(&response)?;
    ensure!(
        bytes.len() as u64 <= RESPONSE_LIMIT,
        "Office 回覆超出大小限制"
    );
    io::stdout().lock().write_all(&bytes)?;
    Ok(())
}
