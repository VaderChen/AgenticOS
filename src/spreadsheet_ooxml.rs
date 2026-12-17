//! 保留原始活頁簿封裝，只更新編輯的儲存格、公式快取與重算設定。
#[path = "spreadsheet_date_styles.rs"]
mod date_styles;
#[path = "spreadsheet_rich.rs"]
pub(super) mod rich;
#[path = "spreadsheet_sheet_refs.rs"]
mod sheet_refs;
#[path = "spreadsheet_sheet_parts.rs"]
mod sheets;
use super::Edit;
use anyhow::{Context, Result, bail, ensure};
use quick_xml::{
    NsReader, XmlVersion,
    escape::{escape, unescape},
    events::{BytesStart, Event},
    name::ResolveResult,
};
pub(super) use sheets::{check_freeze, restructure, valid_sheet_name};
use std::{
    collections::{BTreeMap, HashMap, HashSet},
    io::{Cursor, Read, Write},
    path::{Component, Path},
};
use zip::{ZipArchive, ZipWriter, write::SimpleFileOptions};

type Package<'a> = ZipArchive<Cursor<&'a [u8]>>;
const MAIN: &str = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const RELS: &str = "http://schemas.openxmlformats.org/package/2006/relationships";
const XML_LIMIT: usize = 20 * 1024 * 1024;

struct Node<'a> {
    tag: BytesStart<'a>,
    standard: bool,
    start: usize,
    inner: usize,
    close: usize,
    end: usize,
    children: Vec<Node<'a>>,
}

impl Node<'_> {
    fn name(&self) -> &str {
        self.tag.local_name().into_inner()
    }
    fn named(&self, name: &str) -> bool {
        self.standard && self.name() == name
    }
    fn child(&self, name: &str) -> Option<&Self> {
        self.children.iter().find(|n| n.named(name))
    }
    fn attr(&self, name: &str) -> Result<Option<String>> {
        self.tag
            .try_get_attribute(name)?
            .map(|a| Ok(a.normalized_value(XmlVersion::Implicit1_0)?.into_owned()))
            .transpose()
    }
    fn required(&self, name: &str) -> Result<String> {
        self.attr(name)?
            .with_context(|| format!("XLSX 缺少 {name} 屬性"))
    }
    fn prefix(&self) -> String {
        self.tag
            .name()
            .prefix()
            .map_or(String::new(), |p| format!("{}:", p.into_inner()))
    }
    // 保留原有的前綴、屬性與命名空間宣告。
    fn wrap(&self, changes: &[(&str, Option<&str>)], body: &str) -> Result<String> {
        let name = self.tag.name();
        let mut tag = format!("<{}", name.into_inner());
        for attr in self.tag.attributes() {
            let attr = attr?;
            if !changes.iter().any(|(k, _)| *k == attr.key.into_inner()) {
                tag.push_str(&format!(
                    " {}=\"{}\"",
                    attr.key.into_inner(),
                    escape(attr.normalized_value(XmlVersion::Implicit1_0)?)
                ));
            }
        }
        for &(name, value) in changes {
            if let Some(value) = value {
                tag.push_str(&format!(" {name}=\"{}\"", escape(value)));
            }
        }
        if body.is_empty() {
            tag.push_str("/>");
        } else {
            tag.push_str(&format!(">{body}</{}>", name.into_inner()));
        }
        Ok(tag)
    }
}

fn parse<'a>(xml: &'a str, namespace: &str) -> Result<Node<'a>> {
    let mut reader = NsReader::from_str(xml);
    let mut stack: Vec<Node> = Vec::new();
    let mut root = None;
    let mut count = 0;
    loop {
        let start = reader.buffer_position() as usize;
        let (ns, event) = reader.read_resolved_event()?;
        let standard = matches!(ns, ResolveResult::Bound(bound) if bound.into_inner()==namespace);
        let end = reader.buffer_position() as usize;
        let empty = matches!(event, Event::Empty(_));
        let finished = match event {
            Event::Start(tag) | Event::Empty(tag) => {
                count += 1;
                ensure!(count <= 400_000 && stack.len() < 128, "XLSX 項目過大");
                let node = Node {
                    tag,
                    standard,
                    start,
                    inner: end,
                    close: end,
                    end,
                    children: vec![],
                };
                if !empty {
                    stack.push(node);
                    continue;
                }
                node
            }
            Event::End(_) => {
                let mut node = stack.pop().context("無效的 XML")?;
                node.close = start;
                node.end = end;
                node
            }
            Event::DocType(_) => bail!("不支援含 DTD 的 XLSX"),
            Event::Eof => break,
            _ => continue,
        };
        if let Some(parent) = stack.last_mut() {
            parent.children.push(finished);
        } else {
            ensure!(root.replace(finished).is_none(), "XML 有多個根元素");
        }
    }
    ensure!(stack.is_empty(), "XML 不完整");
    root.filter(|n| n.standard)
        .context("不支援的 Office XML 命名空間")
}

fn load_xml(archive: &mut Package, path: &str) -> Result<String> {
    let mut entry = archive.by_name(path)?;
    ensure!(entry.size() <= XML_LIMIT as u64, "XLSX XML 項目過大");
    let mut xml = String::new();
    Read::by_ref(&mut entry)
        .take(XML_LIMIT as u64 + 1)
        .read_to_string(&mut xml)?;
    ensure!(xml.len() <= XML_LIMIT, "XLSX XML 項目過大");
    Ok(xml)
}

// 直接讀活頁簿的名稱宣告。計算引擎的名稱清單不含 hidden，且可能改寫公式。
pub(super) struct DefinedName {
    pub name: String,
    pub scope: Option<u32>,
    pub target: Option<String>,
}

pub(super) fn defined_names(bytes: &[u8]) -> Result<Vec<DefinedName>> {
    let xml = load_xml(&mut Package::new(Cursor::new(bytes))?, "xl/workbook.xml")?;
    let root = parse(&xml, MAIN)?;
    let mut result = Vec::new();
    if let Some(names) = root.child("definedNames") {
        for node in names.children.iter().filter(|n| n.named("definedName")) {
            let name = node.required("name")?;
            if name.is_empty()
                || name.chars().count() > 255
                || name.to_lowercase().starts_with("_xlnm.")
            {
                continue;
            }
            let scope = node
                .attr("localSheetId")?
                .map(|value| value.parse())
                .transpose()?;
            // 不可定位的區域名稱仍遮蔽同名的活頁簿名稱。
            let target = if matches!(node.attr("hidden")?.as_deref(), None | Some("0" | "false"))
                && node.children.is_empty()
                && node.close - node.inner <= 2048
            {
                Some(unescape(&xml[node.inner..node.close])?.into_owned())
            } else {
                None
            };
            result.push(DefinedName {
                name,
                scope,
                target,
            });
        }
    }
    Ok(result)
}

fn relative(part: &str, target: &str) -> Result<String> {
    ensure!(
        !target.contains(['\\', '#', '?', '%']),
        "不支援此工作表連結"
    );
    let mut path = if target.starts_with('/') {
        Path::new("").to_path_buf()
    } else {
        Path::new(part).parent().context("無效封裝路徑")?.to_owned()
    };
    for segment in Path::new(target.trim_start_matches('/')).components() {
        match segment {
            Component::Normal(name) => path.push(name),
            Component::CurDir => (),
            Component::ParentDir => ensure!(path.pop(), "連結超出活頁簿範圍"),
            _ => bail!("無效封裝路徑"),
        }
    }
    Ok(path.to_str().context("檔名無效")?.to_owned())
}

fn relationships(archive: &mut Package, part: &str) -> Result<HashMap<String, (String, String)>> {
    let (dir, file) = part.rsplit_once('/').context("缺少關聯路徑")?;
    let xml = load_xml(archive, &format!("{dir}/_rels/{file}.rels"))?;
    let root = parse(&xml, RELS)?;
    let mut links = HashMap::new();
    for node in root.children.iter().filter(|n| n.named("Relationship")) {
        if node.attr("TargetMode")?.as_deref() == Some("External") {
            continue;
        }
        let target = node.required("Target")?;
        let kind = node
            .required("Type")?
            .rsplit('/')
            .next()
            .unwrap_or("")
            .to_owned();
        if !matches!(
            kind.as_str(),
            "worksheet" | "table" | "sharedStrings" | "styles"
        ) {
            continue;
        }
        let path = relative(part, &target)?;
        ensure!(
            links.insert(node.required("Id")?, (kind, path)).is_none(),
            "活頁簿連結重複"
        );
    }
    Ok(links)
}

pub(super) fn workbook_styles(archive: &mut ZipArchive<Cursor<&[u8]>>) -> Result<Option<String>> {
    let mut links = relationships(archive, "xl/workbook.xml")?
        .into_values()
        .filter(|(kind, _)| kind == "styles");
    let Some((_, path)) = links.next() else {
        return Ok(None);
    };
    ensure!(links.next().is_none(), "活頁簿含有多個樣式關聯");
    Ok(Some(load_xml(archive, &path)?))
}

fn sheet_paths(archive: &mut Package, workbook: &Node) -> Result<Vec<(String, String)>> {
    let links = relationships(archive, "xl/workbook.xml")?;
    let sheets = workbook.child("sheets").context("找不到工作表")?;
    let mut result = Vec::new();
    for sheet in &sheets.children {
        ensure!(sheet.named("sheet"), "不支援此工作表清單");
        // 關聯的 id 帶有關聯命名空間前綴，sheetId 則是工作表的數字識別碼。
        let mut id = None;
        for attr in sheet.tag.attributes() {
            let attr = attr?;
            if attr.key.local_name().into_inner() == "id" && attr.key.prefix().is_some() {
                ensure!(
                    id.replace(attr.normalized_value(XmlVersion::Implicit1_0)?.into_owned())
                        .is_none(),
                    "工作表連結不明確"
                );
            }
        }
        let (kind, path) = links
            .get(&id.context("缺少工作表連結")?)
            .context("不支援此工作表類型")?;
        ensure!(kind == "worksheet", "工作表關聯無效");
        result.push((sheet.required("name")?, path.clone()));
    }
    Ok(result)
}

pub(super) fn address(value: &str) -> Result<(i32, i32)> {
    let value = value.replace('$', "");
    let split = value
        .find(|ch: char| ch.is_ascii_digit())
        .context("無效的儲存格位址")?;
    let col = value[..split].bytes().try_fold(0i32, |n, ch| {
        ensure!(ch.is_ascii_uppercase() && n < 16385, "無效的儲存格欄");
        Ok::<_, anyhow::Error>(n * 26 + i32::from(ch - b'A') + 1)
    })?;
    let row = value[split..].parse()?;
    ensure!(super::coordinate(row, col), "儲存格位址超出範圍");
    Ok((row, col))
}

fn cell_name(row: i32, mut column: i32) -> String {
    let mut name = String::new();
    while column > 0 {
        column -= 1;
        name.insert(0, (b'A' + (column % 26) as u8) as char);
        column /= 26;
    }
    format!("{name}{row}")
}

fn bounds(range: &str) -> Result<((i32, i32), (i32, i32))> {
    let (a, b) = range.split_once(':').unwrap_or((range, range));
    let start = address(a)?;
    let end = address(b)?;
    ensure!(
        start.0 <= end.0 && start.1 <= end.1,
        "儲存格範圍起訖順序無效"
    );
    Ok((start, end))
}

fn intersects(edits: &BTreeMap<(i32, i32), &Edit>, range: &str) -> Result<bool> {
    let ((r, c), (rr, cc)) = bounds(range)?;
    Ok(edits
        .range((r, 0)..=(rr, i32::MAX))
        .any(|((_, col), _)| (c..=cc).contains(col)))
}

fn strings(archive: &mut Package) -> Result<Vec<String>> {
    if archive.index_for_name("xl/sharedStrings.xml").is_none() {
        return Ok(vec![]);
    }
    let xml = load_xml(archive, "xl/sharedStrings.xml")?;
    let root = parse(&xml, MAIN)?;
    root.children
        .iter()
        .filter(|s| s.named("si"))
        .map(|s| {
            let node = s.child("t").context("不支援引擎輸出的多樣式共享字串")?;
            Ok(unescape(&xml[node.inner..node.close])?.into_owned())
        })
        .collect()
}

#[derive(Default)]
struct SavedFormats<'a> {
    originals: Option<&'a super::OriginalInputs>,
    values: Vec<serde_json::Value>,
    shared: BTreeMap<usize, Vec<(u32, i32, i32)>>,
    bytes: usize,
}

impl SavedFormats<'_> {
    fn remember(&mut self, position: (u32, i32, i32), runs: &[rich::Run]) -> Result<()> {
        let Some(originals) = self.originals else {
            return Ok(());
        };
        let expected = originals.get(&position).context("多樣式文字超出編輯上限")?;
        let text = rich::text(runs)?;
        ensure!(
            expected == &text
                || expected
                    .strip_prefix('\'')
                    .is_some_and(|unquoted| unquoted == text),
            "無法將多樣式文字與原儲存格核對"
        );
        let (sheet, row, column) = position;
        let value = serde_json::json!({"sheet":sheet,"row":row,"column":column,"rich_runs":runs});
        self.bytes += serde_json::to_vec(&value)?.len() + 1;
        ensure!(
            self.bytes <= super::REQUEST_LIMIT - 4096,
            "多樣式文字的復原資料過大，請分批儲存"
        );
        self.values.push(value);
        Ok(())
    }

    fn inspect(&mut self, edit: &Edit, cell: &Node, xml: &str) -> Result<()> {
        let position = (edit.sheet, edit.row, edit.column);
        match cell.attr("t")?.as_deref() {
            Some("inlineStr") => {
                let inner = cell.child("is").context("無效的行內字串")?;
                if let Some(runs) = rich::extract(inner, xml)?
                    && self.originals.is_some()
                {
                    self.remember(position, &runs)?;
                }
            }
            Some("s") => {
                let v = cell.child("v").context("缺少共用字串索引")?;
                let index = xml[v.inner..v.close].trim().parse()?;
                self.shared.entry(index).or_default().push(position);
            }
            _ => {}
        }
        Ok(())
    }

    fn read_shared(&mut self, sst: &Node, xml: &str) -> Result<()> {
        for (index, si) in sst.children.iter().filter(|n| n.named("si")).enumerate() {
            if let Some(positions) = self.shared.remove(&index)
                && let Some(runs) = rich::extract(si, xml)?
                && self.originals.is_some()
            {
                for position in positions {
                    self.remember(position, &runs)?;
                }
            }
            if self.shared.is_empty() {
                break;
            }
        }
        ensure!(self.shared.is_empty(), "共用字串索引無效");
        Ok(())
    }
}

fn render_cell(
    date_style: Option<String>,
    original: Option<&Node>,
    prefix: &str,
    address: &str,
    recalculated: Option<&Node>,
    xml: &str,
    shared: &[String],
    cache_only: Option<&str>,
    rich_runs: Option<&[rich::Run]>,
) -> Result<String> {
    let tag = format!("{prefix}c");
    let value = recalculated
        .and_then(|c| c.child("v"))
        .map(|v| &xml[v.inner..v.close]);
    let kind = recalculated.map(|c| c.attr("t")).transpose()?.flatten();
    let has_formula = recalculated.and_then(|c| c.child("f"));
    let mut body = String::new();
    let mut cell_type = kind.as_deref();
    if let Some(formula) = cache_only {
        // 沒有快取值時明示 OOXML 預設型別，避免引擎將公式誤判為空白格。
        if recalculated.is_none() {
            cell_type = Some("n");
        }
        body.push_str(formula);
    } else if let Some(f) = has_formula {
        ensure!(
            f.attr("t")?.is_none() && f.attr("ref")?.is_none(),
            "不支援建立陣列或共用公式"
        );
        body.push_str(&format!(
            "<{prefix}f>{}</{prefix}f>",
            &xml[f.inner..f.close]
        ));
    }
    if let Some(text) = value {
        if cell_type == Some("s") {
            let actual = shared
                .get(text.parse::<usize>()?)
                .context("共享字串索引無效")?;
            if cache_only.is_some() || has_formula.is_some() {
                cell_type = Some("str");
                body.push_str(&format!("<{prefix}v>{}</{prefix}v>", escape(actual)));
            } else {
                cell_type = Some("inlineStr");
                body.push_str(&format!(
                    "<{prefix}is><{prefix}t xml:space=\"preserve\">{}</{prefix}t></{prefix}is>",
                    escape(actual)
                ));
            }
        } else {
            ensure!(
                matches!(cell_type, None | Some("n" | "str" | "b" | "e")),
                "不支援此儲存格資料類型"
            );
            body.push_str(&format!("<{prefix}v>{text}</{prefix}v>"));
        }
    }
    if let Some(runs) = rich_runs {
        ensure!(has_formula.is_none(), "多樣式文字不可當成公式");
        cell_type = Some("inlineStr");
        body = rich::inline_body(runs)?;
    }
    if let Some(node) = original {
        if let Some(style) = date_style {
            return node.wrap(&[("t", cell_type), ("s", Some(&style))], &body);
        }
        return node.wrap(&[("t", cell_type)], &body);
    }
    let datatype = cell_type.map(|t| format!(" t=\"{t}\"")).unwrap_or_default();
    let style = date_style.map(|s| format!(" s=\"{s}\"")).unwrap_or_default();
    Ok(format!("<{tag}{style} r=\"{address}\"{datatype}>{body}</{tag}>"))
}

// 依序插入新項目，並直接從原 XML 複製沒有改動的區段。
fn merge(
    xml: &str,
    parent: &Node,
    child: &str,
    mut changes: BTreeMap<i32, String>,
    key: impl Fn(&Node) -> Result<i32>,
) -> Result<String> {
    if changes.is_empty() {
        return Ok(xml[parent.start..parent.end].to_owned());
    }
    let mut body = String::new();
    let mut last = parent.inner;
    let mut ordinal = 0;
    for node in &parent.children {
        if !node.named(child) {
            continue;
        }
        let next = key(node)?;
        ensure!(next > ordinal, "儲存格或資料列順序不符");
        ordinal = next;
        body.push_str(&xml[last..node.start]);
        while changes.first_key_value().is_some_and(|(&k, _)| k < next) {
            body.push_str(&changes.pop_first().unwrap().1);
        }
        if let Some(new) = changes.remove(&next) {
            body.push_str(&new);
        } else {
            body.push_str(&xml[node.start..node.end]);
        }
        last = node.end;
    }
    for value in changes.into_values() {
        body.push_str(&value);
    }
    body.push_str(&xml[last..parent.close]);
    parent.wrap(&[], &body)
}

fn protect_tables(
    archive: &mut Package,
    path: &str,
    root: &Node,
    edits: &BTreeMap<(i32, i32), &Edit>,
) -> Result<()> {
    if edits.is_empty() || root.child("tableParts").is_none() {
        return Ok(());
    }
    for (kind, table) in relationships(archive, path)?.into_values() {
        if kind != "table" {
            continue;
        }
        let xml = load_xml(archive, &table)?;
        let table = parse(&xml, MAIN)?;
        let range = table.required("ref")?;
        if !intersects(edits, &range)? {
            continue;
        }
        // 表格欄名、公式或總計列也存在獨立的 Table XML。
        let ((top, left), (bottom, right)) = bounds(&range)?;
        let headers = table
            .attr("headerRowCount")?
            .unwrap_or_else(|| "1".to_owned())
            .parse::<i32>()?;
        let totals = table
            .attr("totalsRowCount")?
            .unwrap_or_else(|| "0".to_owned())
            .parse::<i32>()?;
        let cols = table.child("tableColumns").context("無效表格")?;
        for &(row, col) in edits.keys() {
            if (top..=bottom).contains(&row) && (left..=right).contains(&col) {
                ensure!(
                    row - top >= headers && bottom - row >= totals,
                    "無法修改表格欄名或總計列"
                );
                let column = cols
                    .children
                    .get((col - left) as usize)
                    .context("表格欄位無效")?;
                ensure!(
                    column.child("calculatedColumnFormula").is_none(),
                    "無法修改整欄表格公式"
                );
            }
        }
    }
    Ok(())
}
fn group_edits(
    edits: &[Edit],
    sheet_count: usize,
) -> Result<HashMap<u32, BTreeMap<(i32, i32), &Edit>>> {
    let mut grouped: HashMap<u32, BTreeMap<(i32, i32), &Edit>> = HashMap::new();
    for edit in edits {
        ensure!((edit.sheet as usize) < sheet_count, "指定的工作表不存在");
        grouped
            .entry(edit.sheet)
            .or_default()
            .insert((edit.row, edit.column), edit);
    }
    Ok(grouped)
}

// 取代預覽只解開有命中的工作表，與儲存共用相同的儲存格保護規則。
pub(super) fn validate_replacements(original: &[u8], edits: &[Edit]) -> Result<()> {
    if edits.is_empty() {
        return Ok(());
    }
    let mut src = Package::new(Cursor::new(original))?;
    let book = load_xml(&mut src, "xl/workbook.xml")?;
    let paths = sheet_paths(&mut src, &parse(&book, MAIN)?)?;
    for (index, cells) in group_edits(edits, paths.len())? {
        let path = &paths[index as usize].1;
        let xml = load_xml(&mut src, path)?;
        validate_cells(&mut src, path, &parse(&xml, MAIN)?, &cells)?;
    }
    Ok(())
}

fn validate_cells(
    archive: &mut Package,
    path: &str,
    root: &Node,
    edits: &BTreeMap<(i32, i32), &Edit>,
) -> Result<()> {
    ensure!(root.named("worksheet"), "不支援此類型的工作表");
    if !edits.is_empty() {
        ensure!(root.child("sheetProtection").is_none(), "工作表已受保護");
        if let Some(merged) = root.child("mergeCells") {
            for range in merged.children.iter().filter(|n| n.named("mergeCell")) {
                let reference = range.required("ref")?;
                if intersects(edits, &reference)? {
                    let (top, bottom) = bounds(&reference)?;
                    ensure!(
                        !edits.keys().any(|&(r, c)| (top.0..=bottom.0).contains(&r)
                            && (top.1..=bottom.1).contains(&c)
                            && (r, c) != top),
                        "無法修改合併儲存格的非首格位置"
                    );
                }
            }
        }
        protect_tables(archive, path, root, edits)?;
    }
    Ok(())
}

fn worksheet(
    archive: &mut Package,
    path: &str,
    orig: &str,
    calculated: &str,
    edits: &BTreeMap<(i32, i32), &Edit>,
    shared: &[String],
    names_changed: bool,
    formula_edited: &mut bool,
    formats: &mut SavedFormats,
    dates: &mut date_styles::DateStyles,
) -> Result<Option<(String, bool)>> {
    let root = parse(orig, MAIN)?;
    validate_cells(archive, path, &root, edits)?;
    let data = root.child("sheetData").context("缺少工作表資料")?;
    let exported = parse(calculated, MAIN)?;
    let mut results = HashMap::new();
    for row in &exported
        .child("sheetData")
        .context("缺少計算結果")?
        .children
    {
        if !row.named("row") {
            continue;
        }
        for c in row.children.iter().filter(|c| c.named("c")) {
            results.insert(address(&c.required("r")?)?, c);
        }
    }
    *formula_edited |= edits.keys().any(|coord| {
        results
            .get(coord)
            .is_some_and(|cell| cell.child("f").is_some())
    });
    let prefix = data.prefix();
    let inserted_cell = |coord: (i32, i32), prefix: &str, dates: &mut date_styles::DateStyles| -> Result<String> {
        let result = results.get(&coord).copied().context("缺少新增儲存格資料")?;
        render_cell(
            dates.cell(None, result, edits[&coord])?,
            None,
            prefix,
            &cell_name(coord.0, coord.1),
            Some(result),
            calculated,
            shared,
            None,
            edits.get(&coord).and_then(|edit| edit.rich_runs.as_deref()),
        )
    };
    let mut rows = BTreeMap::new();
    let mut new_cells: BTreeMap<i32, BTreeMap<i32, String>> = BTreeMap::new();
    let mut seen = HashSet::new();
    let mut replaced_shared_string = false;
    for row in data.children.iter().filter(|r| r.named("row")) {
        let number: i32 = row.required("r")?.parse()?;
        let mut changes = BTreeMap::new();
        for cell in row.children.iter().filter(|c| c.named("c")) {
            let loc = cell.required("r")?;
            let coord = address(&loc)?;
            ensure!(coord.0 == number, "工作表資料列位址不符");
            let edit = edits.get(&coord);
            let formula = cell.child("f");
            if let Some(f) = formula
                && let Some(range) = f.attr("ref")?
            {
                ensure!(!intersects(edits, &range)?, "無法修改陣列或共用公式範圍");
            }
            if edit.is_none() && formula.is_none() {
                continue;
            }
            let result = results.get(&coord).copied();
            if let Some(edit) = edit {
                formats.inspect(edit, cell, orig)?;
                seen.insert(coord);
                replaced_shared_string |= cell.attr("t")?.as_deref() == Some("s");
                ensure!(
                    result.is_some() || edit.input.is_empty(),
                    "缺少編輯後的儲存格"
                );
                ensure!(
                    cell.children
                        .iter()
                        .all(|n| n.named("v") || n.named("is") || n.named("f"))
                        && cell.attr("cm")?.is_none()
                        && cell.attr("vm")?.is_none(),
                    "無法修改含延伸資料的儲存格"
                );
                if let Some(f) = formula {
                    ensure!(f.attr("t")?.is_none(), "不支援此公式種類");
                }
                *formula_edited |= formula.is_some();
                let style = result.map(|c| dates.cell(Some(cell), c, edit)).transpose()?.flatten();
                changes.insert(
                    coord.1,
                    render_cell(
                        style,
                        Some(cell),
                        &cell.prefix(),
                        &loc,
                        result,
                        calculated,
                        shared,
                        None,
                        edit.rich_runs.as_deref(),
                    )?,
                );
            } else if let (Some(f), Some(result)) = (formula, result) {
                // 只有一般公式的快取交由本機引擎更新。特殊或無法計算的公式由 Excel 重算。
                if f.attr("t")?.is_some()
                    || result.child("f").is_none()
                    || cell.children.iter().any(|n| !n.named("v") && !n.named("f"))
                {
                    continue;
                }
                // 名稱改動後，參照它的公式或其下游可能失效。移除過期值，
                // 讓 Excel 開啟時重算，不把本機引擎不支援的函式寫成永久錯誤。
                let cache = if result.attr("t")?.as_deref() == Some("e") {
                    if !names_changed || cell.child("v").is_none() {
                        continue;
                    }
                    None
                } else {
                    Some(result)
                };
                let updated = render_cell(
                    None,
                    Some(cell),
                    &cell.prefix(),
                    &loc,
                    cache,
                    calculated,
                    shared,
                    Some(&orig[f.start..f.end]),
                    None,
                )?;
                if updated != orig[cell.start..cell.end] {
                    changes.insert(coord.1, updated);
                }
            }
        }
        for (coord, edit) in edits.range((number, 0)..=(number, i32::MAX)) {
            if !seen.insert(*coord) || edit.input.is_empty() {
                continue;
            }
            changes.insert(coord.1, inserted_cell(*coord, &row.prefix(), dates)?);
        }
        if !changes.is_empty() {
            rows.insert(
                number,
                merge(orig, row, "c", changes, |c| {
                    Ok(address(&c.required("r")?)?.1)
                })?,
            );
        }
    }
    for (coord, edit) in edits {
        if seen.contains(coord) || edit.input.is_empty() {
            continue;
        }
        let xml = inserted_cell(*coord, &prefix, dates)?;
        new_cells.entry(coord.0).or_default().insert(coord.1, xml);
    }
    for (row, cells) in new_cells {
        rows.insert(
            row,
            format!(
                "<{prefix}row r=\"{row}\">{}</{prefix}row>",
                cells.into_values().collect::<String>()
            ),
        );
    }
    if rows.is_empty() {
        return Ok(None);
    }
    let new_data = merge(orig, data, "row", rows, |r| Ok(r.required("r")?.parse()?))?;
    let mut output = orig.to_owned();
    output.replace_range(data.start..data.end, &new_data);
    if let Some(dim) = root.child("dimension")
        && !edits.is_empty()
    {
        ensure!(dim.end <= data.start, "工作表範圍位置無效");
        let (mut a, mut b) = bounds(&dim.required("ref")?)?;
        for &(row, col) in edits.keys() {
            a = (a.0.min(row), a.1.min(col));
            b = (b.0.max(row), b.1.max(col));
        }
        let value = if a == b {
            cell_name(a.0, a.1)
        } else {
            format!("{}:{}", cell_name(a.0, a.1), cell_name(b.0, b.1))
        };
        output.replace_range(dim.start..dim.end, &dim.wrap(&[("ref", Some(&value))], "")?);
    }
    Ok(Some((output, replaced_shared_string)))
}

// 計算鏈是可省略的衍生部件。異動公式後移除其關聯及專屬型別，交由 Excel 依新依賴順序重建。
fn invalidate_calculation_chain(
    archive: &mut Package,
    changed: &mut HashMap<String, String>,
) -> Result<Option<String>> {
    const REL: &str =
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships/calcChain";
    const REL_FILE: &str = "xl/_rels/workbook.xml.rels";
    const TYPES: &str = "[Content_Types].xml";
    const CONTENT: &str =
        "application/vnd.openxmlformats-officedocument.spreadsheetml.calcChain+xml";
    let rels = load_xml(archive, REL_FILE)?;
    let root = parse(&rels, RELS)?;
    let mut chain = None;
    for rel in root.children.iter().filter(|n| n.named("Relationship")) {
        if rel.attr("Type")?.as_deref() == Some(REL) {
            ensure!(
                chain.is_none()
                    && rel.attr("TargetMode")?.as_deref().unwrap_or("Internal") == "Internal",
                "計算鏈關聯不明確"
            );
            let path = relative("xl/workbook.xml", &rel.required("Target")?)?;
            chain = Some((path, rel.start..rel.end));
        }
    }
    let Some((path, rel_span)) = chain else {
        return Ok(None);
    };
    let (dir, file) = path.rsplit_once('/').unwrap_or(("", path.as_str()));
    let chain_rels = Path::new(dir).join("_rels").join(format!("{file}.rels"));
    ensure!(
        archive
            .index_for_name(chain_rels.to_str().context("計算鏈路徑無效")?)
            .is_none(),
        "計算鏈含額外關聯，無法安全重建"
    );
    let chain_xml = load_xml(archive, &path)?;
    ensure!(
        parse(&chain_xml, MAIN)?.named("calcChain"),
        "計算鏈內容無效"
    );
    let types = load_xml(archive, TYPES)?;
    let types_root = parse(
        &types,
        "http://schemas.openxmlformats.org/package/2006/content-types",
    )?;
    let part = format!("/{path}");
    let mut override_span = None;
    let mut default_type = None;
    let extension = Path::new(&path)
        .extension()
        .and_then(|ext| ext.to_str())
        .unwrap_or("");
    for kind in &types_root.children {
        let mime = kind.required("ContentType")?;
        ensure!(
            !mime.to_ascii_lowercase().contains("digital-signature"),
            "無法修改數位簽署的活頁簿"
        );
        if kind.named("Override") && kind.required("PartName")? == part {
            ensure!(
                override_span.is_none() && mime == CONTENT,
                "計算鏈內容類型無效"
            );
            override_span = Some(kind.start..kind.end);
        } else if kind.named("Default")
            && kind.required("Extension")?.eq_ignore_ascii_case(extension)
        {
            default_type = Some(mime);
        }
    }
    ensure!(
        override_span.is_some() || default_type.as_deref() == Some(CONTENT),
        "計算鏈缺少內容類型"
    );
    if let Some(span) = override_span {
        let mut types = types;
        types.replace_range(span, "");
        changed.insert(TYPES.to_owned(), types);
    }
    let mut rels = rels;
    rels.replace_range(rel_span, "");
    changed.insert(REL_FILE.to_owned(), rels);
    Ok(Some(path))
}

// 表名、工作表總數或儲存格公式改變時，沿用同一組 Excel 完整重算旗標。
fn recalculation_patch(xml: &str, book: &Node) -> Result<(usize, usize, String)> {
    if let Some(pr) = book.child("calcPr") {
        Ok((
            pr.start,
            pr.end,
            pr.wrap(
                &[("fullCalcOnLoad", Some("1")), ("forceFullCalc", Some("1"))],
                &xml[pr.inner..pr.close],
            )?,
        ))
    } else {
        let at = book
            .children
            .iter()
            .find(|n| {
                matches!(
                    n.name(),
                    "oleSize"
                        | "customWorkbookViews"
                        | "pivotCaches"
                        | "smartTagPr"
                        | "smartTagTypes"
                        | "webPublishing"
                        | "fileRecoveryPr"
                        | "webPublishObjects"
                        | "extLst"
                )
            })
            .map_or(book.close, |n| n.start);
        Ok((
            at,
            at,
            format!(
                "<{}calcPr fullCalcOnLoad=\"1\" forceFullCalc=\"1\"/>",
                book.prefix()
            ),
        ))
    }
}

pub(super) fn save(
    original: &[u8],
    recalculated: &[u8],
    edits: &[Edit],
    target: &mut (impl Write + std::io::Seek),
    originals: Option<&super::OriginalInputs>,
    names_changed: bool,
) -> Result<Vec<serde_json::Value>> {
    // 僅改動命名範圍時也要重算一般公式快取。
    let mut src = Package::new(Cursor::new(original))?;
    let mut calc = Package::new(Cursor::new(recalculated))?;
    ensure!(
        !src.file_names()
            .any(|n| n.to_ascii_lowercase().starts_with("_xmlsignatures/")),
        "無法修改數位簽署的活頁簿"
    );
    let mut formula_edited = false;
    let original_book = load_xml(&mut src, "xl/workbook.xml")?;
    let book = parse(&original_book, MAIN)?;
    let calc_patch = recalculation_patch(&original_book, &book)?;
    let paths = sheet_paths(&mut src, &book)?;
    let generated_book = load_xml(&mut calc, "xl/workbook.xml")?;
    let generated = sheet_paths(&mut calc, &parse(&generated_book, MAIN)?)?;
    ensure!(paths.len() == generated.len(), "引擎未能讀取全部工作表");
    let shared = strings(&mut calc)?;
    let grouped = group_edits(edits, paths.len())?;
    let mut dates = date_styles::DateStyles::new(&mut src, &book, edits)?;
    let mut formats = SavedFormats {
        originals,
        ..Default::default()
    };
    let mut changed = HashMap::new();
    let mut replaced_shared_string = false;
    let empty = BTreeMap::new();
    for (index, ((name, path), (new_name, new_path))) in paths.iter().zip(generated).enumerate() {
        ensure!(name == &new_name, "工作表順序不符");
        let orig = load_xml(&mut src, path)?;
        let calculated = load_xml(&mut calc, &new_path)?;
        if let Some((body, replaced)) = worksheet(
            &mut src,
            path,
            &orig,
            &calculated,
            grouped.get(&(index as u32)).unwrap_or(&empty),
            &shared,
            names_changed,
            &mut formula_edited,
            &mut formats,
            &mut dates,
        )? {
            changed.insert(path.clone(), body);
            replaced_shared_string |= replaced;
        }
    }
    dates.save(&mut changed)?;
    // 新內容使用 inlineStr，舊共用字串仍可能被其他儲存格引用。保留索引並移除選用的統計數。
    if replaced_shared_string {
        let (_, path) = relationships(&mut src, "xl/workbook.xml")?
            .into_values()
            .find(|(kind, _)| kind == "sharedStrings")
            .context("缺少共用字串關聯")?;
        let xml = load_xml(&mut src, &path)?;
        let sst = parse(&xml, MAIN)?;
        formats.read_shared(&sst, &xml)?;
        if sst.attr("count")?.is_some() || sst.attr("uniqueCount")?.is_some() {
            let mut data = xml.clone();
            data.replace_range(
                sst.start..sst.end,
                &sst.wrap(
                    &[("count", None), ("uniqueCount", None)],
                    &xml[sst.inner..sst.close],
                )?,
            );
            changed.insert(path, data);
        }
    }
    let mut workbook = original_book;
    let (lo, hi, xml) = calc_patch;
    workbook.replace_range(lo..hi, &xml);
    changed.insert("xl/workbook.xml".to_owned(), workbook);
    let chain = if formula_edited {
        invalidate_calculation_chain(&mut src, &mut changed)?
    } else {
        None
    };
    let mut writer = ZipWriter::new(target);
    writer.set_raw_comment(src.comment().into());
    for i in 0..src.len() {
        let entry = src.by_index(i)?;
        if chain.as_deref() == Some(entry.name()) {
            continue;
        }
        if let Some(xml) = changed.remove(entry.name()) {
            let options = SimpleFileOptions::default().compression_method(entry.compression());
            writer.start_file(entry.name(), options)?;
            writer.write_all(xml.as_bytes())?;
        } else {
            writer.raw_copy_file(entry)?;
        }
    }
    writer.finish()?;
    Ok(formats.values)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Seek, SeekFrom};

    // 工作表與樣式使用非預設檔名，確認讀取時遵照封裝關聯。
    fn sample(source: bool) -> Result<Vec<u8>> {
        let book = format!(
            r#"<workbook xmlns="{MAIN}" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name="A" sheetId="7" r:id="r1"/></sheets></workbook>"#
        );
        let relations = format!(
            r#"<Relationships xmlns="{RELS}"><Relationship Id="r1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/data.xml"/><Relationship Id="r2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings" Target="sharedStrings.xml"/><Relationship Id="r3" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="themes/style.xml"/></Relationships>"#
        );
        let refs = if source {
            r#"<c r="A1" t="s"><v>0</v></c><c r="B1" t="s"><v>0</v></c>"#
        } else {
            r#"<c r="A1" t="s"><v>1</v></c><c r="B1" t="s"><v>0</v></c>"#
        };
        let sheet = format!(
            r#"<worksheet xmlns="{MAIN}"><sheetData><row r="1">{refs}</row></sheetData><drawing xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" r:id="drawing"/></worksheet>"#
        );
        let sst = if source {
            format!(r#"<sst xmlns="{MAIN}" count="2" uniqueCount="1"><si><t>原文字</t></si></sst>"#)
        } else {
            format!(
                r#"<sst xmlns="{MAIN}"><si><t>原文字</t></si><si><t>修改 &amp; 中文</t></si></sst>"#
            )
        };
        let mut writer = ZipWriter::new(Cursor::new(vec![]));
        for (name, content) in [
            ("xl/workbook.xml", book.as_str()),
            ("xl/_rels/workbook.xml.rels", &relations),
            ("xl/worksheets/data.xml", &sheet),
            ("xl/sharedStrings.xml", &sst),
            ("xl/themes/style.xml", "<styleSheet/>"),
            ("xl/charts/chart1.xml", "<chart/>"),
            ("xl/tables/table1.xml", "<table/>"),
        ] {
            writer.start_file(name, SimpleFileOptions::default())?;
            writer.write_all(content.as_bytes())?;
        }
        Ok(writer.finish()?.into_inner())
    }

    #[test]
    fn formula_edits_invalidate_the_relationship_targeted_calculation_chain() -> Result<()> {
        use crate::spreadsheet::{Request, apply, local_workbook, write_cells};
        let chain_path = "xl/chains/sequence.xml";
        let mut workbook = local_workbook(Path::new("-"), true)?;
        workbook
            .model
            .set_user_input(0, 1, 1, "=1+2".to_owned())
            .map_err(anyhow::Error::msg)?;
        workbook.model.evaluate();
        let bytes =
            ironcalc::export::save_xlsx_to_writer(&workbook.model, Cursor::new(Vec::new()))?
                .into_inner();
        let mut seed = Package::new(Cursor::new(&bytes))?;
        let mut fixture = ZipWriter::new(Cursor::new(Vec::new()));
        for i in 0..seed.len() {
            let mut entry = seed.by_index(i)?;
            let patch = match entry.name() {
                "xl/_rels/workbook.xml.rels" => Some((
                    "</Relationships>",
                    r#"<Relationship Id="calcOrder" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/calcChain" Target="chains/sequence.xml"/>"#,
                )),
                "[Content_Types].xml" => Some((
                    "</Types>",
                    r#"<Override PartName="/xl/chains/sequence.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.calcChain+xml"/>"#,
                )),
                _ => None,
            };
            if let Some((end, extra)) = patch {
                let mut xml = String::new();
                entry.read_to_string(&mut xml)?;
                let pos = xml.rfind(end).context("測試來源缺少封裝根節點")?;
                xml.insert_str(pos, extra);
                fixture.start_file(entry.name(), SimpleFileOptions::default())?;
                fixture.write_all(xml.as_bytes())?;
            } else {
                fixture.raw_copy_file(entry)?;
            }
        }
        fixture.start_file(chain_path, SimpleFileOptions::default())?;
        fixture.write_all(
            format!(r#"<calcChain xmlns="{MAIN}"><c r="A1" i="1"/></calcChain>"#).as_bytes(),
        )?;
        workbook.source = Some(fixture.finish()?.into_inner());
        let request: Request = serde_json::from_value(
            serde_json::json!({"edits":[{"sheet":0,"row":2,"column":1,"input":"4"}]}),
        )?;
        apply(&mut workbook, &request)?;
        let mut out = Cursor::new(Vec::new());
        write_cells(&workbook, &request.edits, None, &mut out)?;
        assert!(
            Package::new(Cursor::new(out.get_ref()))?
                .index_for_name(chain_path)
                .is_some()
        );
        workbook.source = Some(out.into_inner());
        let request: Request = serde_json::from_value(serde_json::json!({
            "sheet_ops":[{"op":"add", "name":"報表"}],
            "edits":[{"sheet":1,"row":1,"column":1,"input":"=Sheet1!A2*10"}]
        }))?;
        apply(&mut workbook, &request)?;
        let mut out = Cursor::new(Vec::new());
        write_cells(&workbook, &request.edits, None, &mut out)?;
        let mut zip = Package::new(Cursor::new(out.get_ref()))?;
        assert!(zip.index_for_name(chain_path).is_none());
        assert!(!load_xml(&mut zip, "xl/_rels/workbook.xml.rels")?.contains("calcOrder"));
        assert!(!load_xml(&mut zip, "[Content_Types].xml")?.contains("sequence.xml"));
        assert!(load_xml(&mut zip, "xl/workbook.xml")?.contains("fullCalcOnLoad=\"1\""));
        let mut saved = crate::spreadsheet::model_from_bytes(out.get_ref(), "驗證")?;
        saved.evaluate();
        assert_eq!(
            saved
                .get_formatted_cell_value(1, 1, 1)
                .map_err(anyhow::Error::msg)?,
            "40"
        );
        Ok(())
    }

    #[test]
    fn preserves_original_objects_and_shared_references() -> Result<()> {
        let orig = sample(true)?;
        let calculated = sample(false)?;
        let edits = [Edit {
            sheet: 0,
            row: 1,
            column: 1,
            input: "修改 & 中文".to_owned(),
            rich_runs: None,
        }];
        let mut output = tempfile::tempfile()?;
        save(&orig, &calculated, &edits, &mut output, None, false)?;
        output.seek(SeekFrom::Start(0))?;
        let mut bytes = vec![];
        output.read_to_end(&mut bytes)?;
        let mut saved = Package::new(Cursor::new(bytes.as_slice()))?;
        assert_eq!(
            workbook_styles(&mut saved)?.as_deref(),
            Some("<styleSheet/>")
        );
        assert_eq!(load_xml(&mut saved, "xl/charts/chart1.xml")?, "<chart/>");
        assert_eq!(load_xml(&mut saved, "xl/tables/table1.xml")?, "<table/>");
        let sheet = load_xml(&mut saved, "xl/worksheets/data.xml")?;
        assert!(sheet.contains(
            r#"<c r="A1" t="inlineStr"><is><t xml:space="preserve">修改 &amp; 中文</t></is></c>"#
        ));
        assert!(
            sheet.contains(r#"<c r="B1" t="s"><v>0</v></c>"#)
                && sheet.contains(r#"r:id="drawing""#)
        );
        let shared = load_xml(&mut saved, "xl/sharedStrings.xml")?;
        assert!(shared.contains("<si><t>原文字</t></si>") && !shared.contains("count="));
        Ok(())
    }
}
