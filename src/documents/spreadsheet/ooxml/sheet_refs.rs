//! 更新 Excel 公式內實際的本機工作表限定詞。字串、結構化參照及外部活頁簿各有自己的引號規則。
use super::{MAIN, Node, escape, unescape};
use anyhow::{Context, Result, bail, ensure};
use quick_xml::{NsReader, events::Event, name::ResolveResult};
use std::collections::{HashMap, HashSet};

pub(super) struct Names {
    pub(super) before: HashSet<String>,
    pub(super) renamed: HashMap<String, String>,
}

fn bare(ch: char) -> bool {
    ch.is_alphanumeric()
        || matches!(ch, '_' | '.' | '$' | '\\')
        || (!ch.is_ascii() && !ch.is_whitespace())
}

fn quoted_end(input: &str, quote: char) -> Option<usize> {
    let bytes = input.as_bytes();
    let mut pos = 1;
    while pos < bytes.len() {
        let index = pos + input.get(pos..)?.find(quote)?;
        pos = index + 1;
        if bytes.get(pos) != Some(&(quote as u8)) {
            return Some(pos);
        }
        pos += 1;
    }
    None
}

fn bracket_end(input: &str) -> Option<usize> {
    let mut depth = 0usize;
    let mut chars = input.char_indices().peekable();
    while let Some((index, ch)) = chars.next() {
        match ch {
            '[' => depth += 1,
            ']' => {
                depth -= 1;
                if depth == 0 {
                    return Some(index + 1);
                }
            }
            '\'' if chars
                .peek()
                .is_some_and(|(_, c)| matches!(c, '[' | ']' | '\'' | '#' | '@')) =>
            {
                chars.next();
            }
            _ => {}
        }
    }
    None
}

fn atom_end(input: &str) -> Option<usize> {
    if input.starts_with('\'') {
        return quoted_end(input, '\'');
    }
    let end = input.find(|ch| !bare(ch)).unwrap_or(input.len());
    (end > 0).then_some(end)
}

fn unquote(atom: &str) -> String {
    atom.strip_prefix('\'')
        .and_then(|s| s.strip_suffix('\''))
        .map_or_else(|| atom.to_owned(), |s| s.replace("''", "'"))
}

impl Names {
    /// 僅在有需要時產生新公式。Excel 的三維範圍可以將兩個工作表名稱放在一對引號中。
    pub(super) fn formula(&self, input: &str) -> Result<Option<String>> {
        if self.renamed.is_empty() || !input.contains('!') {
            return Ok(None);
        }
        let mut result = String::new();
        let mut last = 0;
        let mut pos = 0;
        while pos < input.len() {
            let rest = &input[pos..];
            if rest.starts_with('#') {
                const ERRORS: &[&str] = &[
                    "#REF!",
                    "#VALUE!",
                    "#NUM!",
                    "#NULL!",
                    "#DIV/0!",
                    "#SPILL!",
                    "#CALC!",
                    "#BLOCKED!",
                    "#BUSY!",
                    "#CONNECT!",
                    "#UNKNOWN!",
                    "#FIELD!",
                    "#PYTHON!",
                    "#TIMEOUT!",
                ];
                if let Some(error) = ERRORS.iter().find(|e| {
                    rest.get(..e.len())
                        .is_some_and(|part| part.eq_ignore_ascii_case(e))
                }) {
                    pos += error.len();
                    continue;
                }
            }
            if rest.starts_with('"') {
                pos += quoted_end(rest, '"').context("公式的字串引號不完整")?;
                continue;
            }
            if rest.starts_with('[') {
                pos += bracket_end(rest).context("公式的方括號不完整")?;
                // [外部檔案]Sheet! 與 [1]Start:End! 的名稱皆屬於其他活頁簿。
                if let Some(len) = atom_end(&input[pos..]) {
                    let mut end = pos + len;
                    if input[end..].starts_with(':') {
                        end += 1 + atom_end(&input[end + 1..]).unwrap_or(0);
                    }
                    if input[end..].starts_with('!') {
                        pos = end + 1;
                    }
                }
                continue;
            }
            let Some(len) = atom_end(rest) else {
                pos += rest.chars().next().unwrap().len_utf8();
                continue;
            };
            let mut end = pos + len;
            let first = unquote(&input[pos..end]);
            let mut names = first.split(':').map(str::to_owned).collect::<Vec<_>>();
            // A!A1:B!B2 包含兩個分開限定的位址。這裡的 A1 不屬於工作表範圍。
            if names.len() == 1
                && input[end..].starts_with(':')
                && !input[..pos].ends_with('!')
                && (self.before.contains(&first.to_uppercase()) || first.contains('['))
                && let Some(second) = atom_end(&input[end + 1..])
            {
                let next = end + 1 + second;
                if input[next..].starts_with('!') {
                    names.push(unquote(&input[end + 1..next]));
                    end = next;
                }
            }
            if input[end..].starts_with('!') && !first.contains(['[', ']']) && names.len() <= 2 {
                let mut changed = false;
                for name in &mut names {
                    if let Some(replacement) = self.renamed.get(&name.to_uppercase()) {
                        name.clone_from(replacement);
                        changed = true;
                    }
                }
                if changed {
                    result.push_str(&input[last..pos]);
                    result.push('\'');
                    result.push_str(&names.join(":").replace('\'', "''"));
                    result.push('\'');
                    ensure!(result.len() <= super::XML_LIMIT, "公式超出大小限制");
                    last = end;
                }
            }
            pos = end;
        }
        if result.is_empty() {
            return Ok(None);
        }
        result.push_str(&input[last..]);
        Ok(Some(result))
    }
}

const DRAWING_CHART: &str = "http://schemas.openxmlformats.org/drawingml/2006/chart";
const SHEET_EXT: &str = "http://schemas.microsoft.com/office/excel/2006/main";
const SHEET_2009: &str = "http://schemas.microsoft.com/office/spreadsheetml/2009/9/main";
const CHART_EXT: &str = "http://schemas.microsoft.com/office/drawing/2014/chartex";

fn formula_element(namespace: &str, name: &str) -> bool {
    if namespace == MAIN {
        return matches!(
            name,
            "f" | "formula"
                | "formula1"
                | "formula2"
                | "definedName"
                | "calculatedColumnFormula"
                | "totalsRowFormula"
        );
    }
    matches!(
        namespace,
        DRAWING_CHART | SHEET_EXT | SHEET_2009 | CHART_EXT
    ) && name == "f"
}

// 套件內指向同一活頁簿的超連結可以採用 URI 片段，其他檔案或網頁由各自的目的地管理。
fn fragment(target: &str, names: &Names) -> Result<Option<String>> {
    let Some(raw) = target.strip_prefix('#') else {
        return Ok(None);
    };
    if !raw.contains('%') {
        return Ok(names.formula(raw)?.map(|s| format!("#{s}")));
    }
    let mut decoded = Vec::new();
    let mut bytes = raw.bytes();
    while let Some(b) = bytes.next() {
        if b != b'%' {
            decoded.push(b);
            continue;
        }
        let mut nibble = || {
            bytes
                .next()
                .and_then(|b| (b as char).to_digit(16))
                .context("超連結的百分比編碼無效")
        };
        decoded.push((16 * nibble()? + nibble()?) as u8);
    }
    let text = String::from_utf8(decoded)?;
    let Some(new) = names.formula(&text)? else {
        return Ok(None);
    };
    let mut encoded = String::from("#");
    for b in new.bytes() {
        if b.is_ascii_alphanumeric() || b"-._~!'$:,()".contains(&b) {
            encoded.push(b as char);
        } else {
            use std::fmt::Write;
            write!(&mut encoded, "%{b:02X}")?;
        }
    }
    Ok(Some(encoded))
}

pub(super) fn part(xml: &str, names: &Names) -> Result<Option<String>> {
    let mut reader = NsReader::from_str(xml);
    let mut previous = 0;
    let mut output = String::new();
    let mut formula_start = None;
    loop {
        ensure!(output.len() <= super::XML_LIMIT, "試算表 XML 超出大小限制");
        let start = reader.buffer_position() as usize;
        let (namespace, event) = reader.read_resolved_event()?;
        let ns = match namespace {
            ResolveResult::Bound(ns) => ns.into_inner(),
            _ => "",
        };
        match event {
            Event::Start(ref tag) | Event::Empty(ref tag) => {
                let local = tag.local_name();
                let name = local.into_inner();
                ensure!(
                    formula_start.is_none(),
                    "無法安全更新含巢狀標記的工作表公式"
                );
                let is_internal_link = ns == super::RELS && name == "Relationship";
                let is_sheet_namespace = ns == MAIN;
                if matches!(event, Event::Start(_)) && formula_element(ns, name) {
                    formula_start = Some(reader.buffer_position() as usize);
                }
                if !is_sheet_namespace && !is_internal_link {
                    continue;
                }
                let end = reader.buffer_position() as usize;
                let node = Node {
                    tag: tag.clone(),
                    standard: true,
                    start,
                    inner: end,
                    close: end,
                    end,
                    children: vec![],
                };
                let attr = match name {
                    "Relationship"
                        if is_internal_link
                            && node
                                .attr("Type")?
                                .is_some_and(|s| s.ends_with("/hyperlink")) =>
                    {
                        "Target"
                    }
                    "hyperlink" => "location",
                    "worksheetSource" | "rangeSet" => "sheet",
                    "cfvo" if node.attr("type")?.as_deref() == Some("formula") => "val",
                    "calculatedItem" | "calculatedMember" | "cacheField" => "formula",
                    _ => continue,
                };
                if name == "hyperlink" || name == "worksheetSource" || name == "rangeSet" {
                    // 有外部關聯的超連結及資料來源，其目的地名稱屬於另一份檔案。
                    if tag.attributes().any(|a| {
                        a.is_ok_and(|a| {
                            a.key.prefix().is_some() && a.key.local_name().into_inner() == "id"
                        })
                    }) {
                        continue;
                    }
                }
                if let Some(value) = node.attr(attr)? {
                    let replaced = if attr == "sheet" {
                        names.renamed.get(&value.to_uppercase()).cloned()
                    } else if attr == "Target" {
                        fragment(&value, names)?
                    } else {
                        names.formula(&value)?
                    };
                    if let Some(new) = replaced {
                        output.push_str(&xml[previous..start]);
                        let wrapped = node.wrap(&[(attr, Some(&new))], "")?;
                        if matches!(event, Event::Empty(_)) {
                            output.push_str(&wrapped);
                        } else {
                            output.push_str(&wrapped[..wrapped.len() - 2]);
                            output.push('>');
                        }
                        previous = end;
                    }
                }
            }
            Event::End(_) => {
                if let Some(at) = formula_start.take() {
                    let raw = &xml[at..start];
                    let text = if let Some(cdata) = raw
                        .strip_prefix("<![CDATA[")
                        .and_then(|s| s.strip_suffix("]]>"))
                    {
                        std::borrow::Cow::Borrowed(cdata)
                    } else {
                        ensure!(!raw.contains('<'), "無法安全更新含標記的公式");
                        unescape(raw)?
                    };
                    if let Some(new) = names.formula(&text)? {
                        output.push_str(&xml[previous..at]);
                        output.push_str(&escape(new));
                        previous = start;
                    }
                }
            }
            Event::DocType(_) => bail!("不支援含 DTD 的 XLSX"),
            Event::Eof => break,
            _ => {}
        }
    }
    if output.is_empty() {
        return Ok(None);
    }
    output.push_str(&xml[previous..]);
    Ok(Some(output))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn changes() -> Names {
        let before = ["Old", "O'Brien", "ref", "0", "A1", "With space"];
        Names {
            before: before.iter().map(|s| s.to_uppercase()).collect(),
            renamed: [
                ("Old", "新 '頁'"),
                ("O'Brien", "After"),
                ("REF", "X"),
                ("0", "Zero"),
            ]
            .into_iter()
            .map(|(old, new)| (old.to_uppercase(), new.to_owned()))
            .collect(),
        }
    }

    #[test]
    fn rename_updates_qualified_refs_without_touching_literals_and_external_books() -> Result<()> {
        let cases = [
            ("=oLd!A1+'O''Brien'!A1", "='新 ''頁'''!A1+'After'!A1"),
            (
                "=SUM(Old:'With space'!B2)",
                "=SUM('新 ''頁'':With space'!B2)",
            ),
            ("='O''Brien:Old'!B2", "='After:新 ''頁'''!B2"),
            ("=Old!A1:Old!B4", "='新 ''頁'''!A1:'新 ''頁'''!B4"),
            ("=A2:Old!B4", "=A2:'新 ''頁'''!B4"),
            (
                r#"="Old!A1"&"a""Old!B3"&[1]Old!$B$3+'Old'!$C$2"#,
                r#"="Old!A1"&"a""Old!B3"&[1]Old!$B$3+'新 ''頁'''!$C$2"#,
            ),
            (
                "=SUM(Table1[[#Headers],[Old!]],'[/other.xlsx]Old'!A1,Old!A1)",
                "=SUM(Table1[[#Headers],[Old!]],'[/other.xlsx]Old'!A1,'新 ''頁'''!A1)",
            ),
            (
                "=IFERROR(#REF!+#DIV/0!,REF!A1)",
                "=IFERROR(#REF!+#DIV/0!,'X'!A1)",
            ),
        ];
        for (formula, expected) in cases {
            assert_eq!(
                changes().formula(formula)?.as_deref(),
                Some(expected),
                "{formula}"
            );
        }
        assert!(
            changes()
                .formula(r#"=SUM([1]Old:REF!A1,INDIRECT("Old!X1"),#REF!)"#)?
                .is_none()
        );
        Ok(())
    }

    #[test]
    fn hyperlinks_use_local_fragments_and_preserve_external_targets() -> Result<()> {
        let local = r##"<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" Target="#%27Old%27!A1" TargetMode="External"/><Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" Target="other.xlsx#Old!A1" TargetMode="External"/></Relationships>"##;
        let output = part(local, &changes())?.unwrap();
        assert!(output.contains("%E6%96%B0") && output.contains("other.xlsx#Old!A1"));
        Ok(())
    }
}
