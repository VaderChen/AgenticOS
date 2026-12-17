//! 只更新新增工作表或更名所涉及的封裝項目，保留原工作表順序、識別碼及其他檔案。
use super::super::SheetOp;
#[path = "spreadsheet_name_parts.rs"]
mod defined;
use super::{
    MAIN, Node, Package, RELS, SimpleFileOptions, XML_LIMIT, ZipWriter, escape, load_xml, parse,
    sheet_refs,
};
use anyhow::{Context, Result, ensure};
use std::{
    collections::{BTreeMap, HashMap, HashSet},
    io::{Cursor, Write},
};

const BOOK: &str = "xl/workbook.xml";
const LINKS: &str = "xl/_rels/workbook.xml.rels";
const TYPES: &str = "[Content_Types].xml";
const TYPE_NS: &str = "http://schemas.openxmlformats.org/package/2006/content-types";
const OFFICE_REL: &str = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const SHEET_TYPE: &str =
    "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml";
const BLANK: &str = r#"<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><sheetData/></worksheet>"#;

pub(crate) fn same_sheet_name(a: &str, b: &str) -> bool {
    a.to_uppercase() == b.to_uppercase()
}

pub(crate) fn valid_sheet_name(name: &str) -> bool {
    !name.trim().is_empty()
        && name.encode_utf16().count() <= 31
        && !name.contains(['/', '\\', '?', '*', ':', '[', ']'])
        && !name.starts_with('\'')
        && !name.ends_with('\'')
        && !name
            .chars()
            .any(|ch| ch.is_control() || matches!(ch, '\u{fffe}' | '\u{ffff}'))
        && !same_sheet_name(name, "History")
}

fn updated_list(xml: &str, node: &Node, extra: &str) -> Result<String> {
    if extra.is_empty() {
        return Ok(xml.to_owned());
    }
    let mut out = xml.to_owned();
    if node.inner == node.end {
        out.replace_range(node.start..node.end, &node.wrap(&[], extra)?);
    } else {
        out.insert_str(node.close, extra);
    }
    Ok(out)
}

fn replace_ranges(source: &str, changes: &mut [(usize, usize, String)]) -> Result<String> {
    changes.sort_by_key(|c| c.0);
    let mut out = String::new();
    let mut previous = 0;
    for (start, end, new) in changes {
        ensure!(previous <= *start, "試算表修改範圍重疊");
        out.push_str(&source[previous..*start]);
        out.push_str(new);
        previous = *end;
    }
    out.push_str(&source[previous..]);
    Ok(out)
}

const APP_PROPERTIES: &str =
    "http://schemas.openxmlformats.org/officeDocument/2006/extended-properties";

// Excel 會將工作表名稱和其他物件的標題依 HeadingPairs 分組放在 TitlesOfParts。
// 只有原名稱與數量都對得上時才更新該組，保留命名範圍等其他標題。
fn updated_titles(xml: &str, old: &[String], new: &[String]) -> Result<Option<String>> {
    let props = parse(xml, APP_PROPERTIES)?;
    let Some(heads) = props.child("HeadingPairs").and_then(|n| n.children.first()) else {
        return Ok(None);
    };
    let Some(titles) = props
        .child("TitlesOfParts")
        .and_then(|n| n.children.first())
    else {
        return Ok(None);
    };
    if heads.name() != "vector" || titles.name() != "vector" || old.is_empty() {
        return Ok(None);
    }
    let mut start = 0usize;
    for pair in heads.children.chunks_exact(2) {
        let Some(count) = pair[1].children.first() else {
            return Ok(None);
        };
        let Ok(n) = xml[count.inner..count.close].trim().parse::<usize>() else {
            return Ok(None);
        };
        let Some(end) = start.checked_add(n) else {
            return Ok(None);
        };
        let Some(items) = titles.children.get(start..end) else {
            return Ok(None);
        };
        start = end;
        if n != old.len() {
            continue;
        }
        let mut matching = true;
        for (node, name) in items.iter().zip(old) {
            if !matches!(node.name(), "lpstr" | "lpwstr")
                || super::unescape(&xml[node.inner..node.close])?.as_ref() != name
            {
                matching = false;
                break;
            }
        }
        if !matching {
            continue;
        }
        let mut body = String::new();
        let mut previous = titles.inner;
        for ((node, from), to) in items.iter().zip(old).zip(new) {
            if from != to {
                body.push_str(&xml[previous..node.inner]);
                body.push_str(&escape(to));
                previous = node.close;
            }
        }
        let last = items.last().unwrap();
        body.push_str(&xml[previous..last.end]);
        for name in &new[n..] {
            let tag = last.tag.name();
            let tag = tag.into_inner();
            body.push_str(&format!("<{tag}>{}</{tag}>", escape(name)));
        }
        body.push_str(&xml[last.end..titles.close]);
        let size = (titles.children.len() + new.len() - old.len()).to_string();
        let vector = titles.wrap(&[("size", Some(&size))], &body)?;
        let mut edits = vec![
            (titles.start, titles.end, vector),
            (count.inner, count.close, new.len().to_string()),
        ];
        return Ok(Some(replace_ranges(xml, &mut edits)?));
    }
    Ok(None)
}

fn reference_part(kind: &str) -> bool {
    matches!(
        kind.strip_prefix("application/vnd.openxmlformats-officedocument."),
        Some(
            "spreadsheetml.worksheet+xml"
                | "spreadsheetml.chartsheet+xml"
                | "spreadsheetml.table+xml"
                | "spreadsheetml.pivotCacheDefinition+xml"
                | "spreadsheetml.pivotTable+xml"
                | "spreadsheetml.dialogsheet+xml"
                | "drawingml.chart+xml"
        )
    ) || kind == "application/vnd.ms-office.chartex+xml"
}

// 凍結屬於工作表檢視，不改動資料、公式快取或其他活頁簿視窗。
fn freeze_view(xml: &str, rows: i32, columns: i32) -> Result<String> {
    let root = parse(xml, MAIN)?;
    ensure!(root.named("worksheet"), "工作表格式無效");
    ensure!(root.child("sheetProtection").is_none(), "工作表受到保護");
    let views = root.child("sheetViews");
    let view = views.and_then(|v| v.child("sheetView"));
    let prefix = view.or(views).unwrap_or(&root).prefix();
    let pane = match (rows > 0, columns > 0) {
        (true, true) => "bottomRight",
        (true, false) => "bottomLeft",
        (false, true) => "topRight",
        _ => "",
    };
    let mut body = String::new();
    if !pane.is_empty() {
        let cell = super::cell_name(rows + 1, columns + 1);
        let mut split = String::new();
        if columns > 0 { split.push_str(&format!(r#" xSplit="{columns}""#)); }
        if rows > 0 { split.push_str(&format!(r#" ySplit="{rows}""#)); }
        body = format!(r#"<{prefix}pane{split} topLeftCell="{cell}" activePane="{pane}" state="frozen"/><{prefix}selection pane="{pane}" activeCell="{cell}" sqref="{cell}"/>"#);
    }
    if let Some(v) = view {
        if let Some(old) = v.child("pane") {
            ensure!(matches!(old.attr("state")?.as_deref(), Some("frozen" | "frozenSplit")), "請先取消分割視窗");
        } else if pane.is_empty() {
            return Ok(xml.to_owned());
        }
        for child in &v.children {
            if !child.named("pane") && !child.named("selection") {
                body.push_str(&xml[child.start..child.end]);
            }
        }
        let updated = v.wrap(&[("topLeftCell", None)], &body)?;
        return replace_ranges(xml, &mut [(v.start, v.end, updated)]);
    }
    if pane.is_empty() { return Ok(xml.to_owned()); }
    let entry = format!(r#"<{prefix}sheetView workbookViewId="0">{body}</{prefix}sheetView>"#);
    if let Some(parent) = views {
        ensure!(parent.children.is_empty(), "工作表檢視結構不支援");
        return updated_list(xml, parent, &entry);
    }
    let at = root.children.iter().find(|n| !n.named("sheetPr") && !n.named("dimension"))
        .context("缺少工作表資料")?.start;
    let mut out = xml.to_owned();
    out.insert_str(at, &format!("<{prefix}sheetViews>{entry}</{prefix}sheetViews>"));
    Ok(out)
}

pub(crate) fn check_freeze(source: &[u8], ops: &[SheetOp]) -> Result<()> {
    ensure!(!ops.is_empty() && ops.iter().all(SheetOp::changes_view), "僅支援凍結窗格預覽");
    restructure_inner(source, ops, true).map(|_| ())
}

pub(crate) fn restructure(source: &[u8], ops: &[SheetOp]) -> Result<Vec<u8>> {
    restructure_inner(source, ops, false)
}

fn restructure_inner(source: &[u8], ops: &[SheetOp], preview: bool) -> Result<Vec<u8>> {
    let mut archive = Package::new(Cursor::new(source))?;
    let mut occupied: HashSet<_> = archive.file_names().map(str::to_lowercase).collect();
    ensure!(archive.len() == occupied.len(), "活頁簿含有重複檔名");
    ensure!(
        !occupied.iter().any(|n| n.starts_with("_xmlsignatures/")),
        "無法修改數位簽署的活頁簿"
    );
    let book = load_xml(&mut archive, BOOK)?;
    let root = parse(&book, MAIN)?;
    let list = root.child("sheets").context("缺少工作表清單")?;
    let original = list
        .children
        .iter()
        .map(|sheet| {
            ensure!(sheet.named("sheet"), "無法辨認工作表");
            sheet.required("name")
        })
        .collect::<Result<Vec<_>>>()?;
    let mut names = original.clone();
    for op in ops {
        let (requested, position) = match op {
            SheetOp::Add { name, .. } => (name, None),
            SheetOp::Rename { sheet, name, .. } => (name, Some(*sheet as usize)),
            _ => continue,
        };
        ensure!(valid_sheet_name(requested), "工作表名稱無效");
        ensure!(
            names
                .iter()
                .enumerate()
                .all(|(i, n)| position == Some(i) || !same_sheet_name(n, requested)),
            "工作表名稱重複"
        );
        if let Some(i) = position {
            let old = names.get_mut(i).context("指定的工作表不存在")?;
            old.clone_from(requested);
        } else {
            names.push(requested.clone());
        }
    }
    let editing_names = ops.iter().any(SheetOp::changes_names);
    let freezing = ops.iter().any(SheetOp::changes_view);
    if names == original && !editing_names && !freezing {
        return Ok(source.to_vec());
    }
    if let Some(protection) = root.child("workbookProtection") {
        ensure!(
            matches!(
                protection.attr("lockStructure")?.as_deref(),
                None | Some("false" | "0")
            ),
            "活頁簿結構受到保護"
        );
    }
    let renames = sheet_refs::Names {
        before: original.iter().map(|s| s.to_uppercase()).collect(),
        renamed: original
            .iter()
            .zip(&names)
            .filter(|(a, b)| a != b)
            .map(|(a, b)| (a.to_uppercase(), b.clone()))
            .collect(),
    };
    let rels = load_xml(&mut archive, LINKS)?;
    let rel_root = parse(&rels, RELS)?;
    let types = load_xml(&mut archive, TYPES)?;
    let type_root = parse(&types, TYPE_NS)?;
    let mut overrides = HashMap::new();
    let mut defaults = HashMap::new();
    for n in &type_root.children {
        let kind = n.required("ContentType")?;
        ensure!(
            !kind.to_ascii_lowercase().contains("digital-signature"),
            "無法修改數位簽署的活頁簿"
        );
        if n.named("Override") {
            let path = n.required("PartName")?;
            let path = path
                .strip_prefix('/')
                .context("活頁簿部件名稱無效")?
                .to_owned();
            occupied.insert(path.to_lowercase());
            overrides.insert(path, kind);
        } else if n.named("Default") {
            defaults.insert(n.required("Extension")?.to_lowercase(), kind);
        }
    }
    if freezing {
        let paths = super::sheet_paths(&mut archive, &root)?;
        let mut places = BTreeMap::new();
        for op in ops {
            let SheetOp::Freeze { sheet, rows, columns, .. } = op else {
                anyhow::bail!("凍結窗格需分批處理");
            };
            let (_, path) = paths.get(*sheet as usize).context("找不到工作表")?;
            places.insert(path, (*rows, *columns));
        }
        let mut replaced = BTreeMap::new();
        for (path, (rows, columns)) in places {
            let xml = load_xml(&mut archive, path)?;
            let updated = freeze_view(&xml, rows, columns)?;
            if !preview {
                replaced.insert(path.clone(), updated);
            }
        }
        if preview {
            return Ok(Vec::new());
        }
        return write_parts(archive, replaced, BTreeMap::new(), None);
    }
    let mut changes = Vec::new();
    if editing_names {
        changes.push(defined::patch(
            &book,
            &root,
            list,
            &original,
            ops,
            &mut archive,
            &overrides,
        )?);
    }
    for (node, (old, new)) in list.children.iter().zip(original.iter().zip(&names)) {
        if old != new {
            changes.push((
                node.start,
                node.end,
                node.wrap(&[("name", Some(new))], &book[node.inner..node.close])?,
            ));
        }
    }
    let mut replaced = BTreeMap::new();
    let mut added = BTreeMap::new();
    if names.len() > original.len() {
        let mut ids = list
            .children
            .iter()
            .map(|n| -> Result<u32> { Ok(n.required("sheetId")?.parse()?) })
            .collect::<Result<HashSet<_>>>()?;
        let mut rel_ids = rel_root
            .children
            .iter()
            .map(|n| n.required("Id"))
            .collect::<Result<HashSet<_>>>()?;
        let mut sheet_no = 1u32;
        let mut rel_no = 1u32;
        let mut id = 1u32;
        let mut rows = String::new();
        let mut links = String::new();
        let mut entries = String::new();
        for name in &names[original.len()..] {
            while !ids.insert(id) {
                id += 1;
            }
            while !rel_ids.insert(format!("rId{rel_no}")) {
                rel_no += 1;
            }
            let path = loop {
                let path = format!("xl/worksheets/sheet{sheet_no}.xml");
                if !occupied.contains(&format!("xl/worksheets/_rels/sheet{sheet_no}.xml.rels"))
                    && occupied.insert(path.clone())
                {
                    break path;
                }
                sheet_no += 1;
            };
            rows.push_str(&format!(
                r#"<{}sheet xmlns:r="{OFFICE_REL}" sheetId="{id}" name="{}" r:id="rId{rel_no}"/>"#,
                list.prefix(),
                escape(name)
            ));
            links.push_str(&format!(r#"<{}Relationship Id="rId{rel_no}" Type="{OFFICE_REL}/worksheet" Target="worksheets/sheet{sheet_no}.xml"/>"#,rel_root.prefix()));
            entries.push_str(&format!(
                r#"<{}Override PartName="/{path}" ContentType="{SHEET_TYPE}"/>"#,
                type_root.prefix()
            ));
            added.insert(path, BLANK.to_owned());
        }
        ensure!(list.inner != list.end, "工作表清單無效");
        changes.push((list.close, list.close, rows));
        replaced.insert(LINKS.to_owned(), updated_list(&rels, &rel_root, &links)?);
        replaced.insert(
            TYPES.to_owned(),
            updated_list(&types, &type_root, &entries)?,
        );
    }
    changes.push(super::recalculation_patch(&book, &root)?);
    let mut workbook = replace_ranges(&book, &mut changes)?;
    if !renames.renamed.is_empty() {
        if let Some(xml) = sheet_refs::part(&workbook, &renames)? {
            workbook = xml;
        }
        let parts: Vec<String> = archive
            .file_names()
            .filter(|name| {
                let kind = overrides.get(*name).or_else(|| {
                    name.rsplit_once('.')
                        .and_then(|(_, ext)| defaults.get(&ext.to_lowercase()))
                });
                kind.is_some_and(|k| reference_part(k))
                    || (name.ends_with(".rels") && *name != LINKS)
            })
            .map(str::to_owned)
            .collect();
        for path in parts {
            let xml = load_xml(&mut archive, &path)?;
            if path.ends_with(".rels") && !xml.contains('#') {
                continue;
            }
            if let Some(value) = sheet_refs::part(&xml, &renames)? {
                replaced.insert(path, value);
            }
        }
    }
    for (path, kind) in &overrides {
        if kind == "application/vnd.openxmlformats-officedocument.extended-properties+xml" {
            let xml = load_xml(&mut archive, path)?;
            if let Some(next) = updated_titles(&xml, &original, &names)? {
                replaced.insert(path.clone(), next);
            }
        }
    }
    let removed = if editing_names {
        let mut invalidated = HashMap::new();
        let path = super::invalidate_calculation_chain(&mut archive, &mut invalidated)?;
        replaced.extend(invalidated);
        path
    } else {
        None
    };
    replaced.insert(BOOK.to_owned(), workbook);
    write_parts(archive, replaced, added, removed)
}

fn write_parts(
    mut archive: Package,
    mut replaced: BTreeMap<String, String>,
    added: BTreeMap<String, String>,
    removed: Option<String>,
) -> Result<Vec<u8>> {
    ensure!(
        archive.len() + added.len() <= 2048 && replaced.values().all(|s| s.len() <= XML_LIMIT),
        "活頁簿超出大小限制"
    );
    let mut writer = ZipWriter::new(Cursor::new(Vec::new()));
    writer.set_raw_comment(archive.comment().into());
    for i in 0..archive.len() {
        let entry = archive.by_index_raw(i)?;
        if removed.as_deref() == Some(entry.name()) {
            continue;
        }
        if let Some(xml) = replaced.remove(entry.name()) {
            let options = entry.options();
            writer.start_file(entry.name(), options)?;
            writer.write_all(xml.as_bytes())?;
        } else {
            writer.raw_copy_file(entry)?;
        }
    }
    for (path, xml) in added {
        writer.start_file(
            path,
            SimpleFileOptions::default().compression_method(zip::CompressionMethod::Deflated),
        )?;
        writer.write_all(xml.as_bytes())?;
    }
    Ok(writer.finish()?.into_inner())
}
