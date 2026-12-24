//! 儲存後復原儲存格時，保留 OOXML 字串中每段文字及字型。輸入不接收 XML。
use super::{MAIN, Node};
use anyhow::{Context, Result, ensure};
use quick_xml::{
    XmlVersion,
    escape::{escape, unescape},
};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, HashSet};

const MAX_RUNS: usize = 256;
const MAX_FORMAT_BYTES: usize = 32 * 1024;
const UNSUPPORTED: &str = "此儲存格的多樣式文字無法安全復原";

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub(in crate::documents::spreadsheet) struct Run {
    text: String,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    font: Vec<Property>,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Property {
    name: String,
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    attrs: BTreeMap<String, String>,
}

fn xml_char(c: char) -> bool {
    matches!(c,'\t'|'\n'|'\r'|'\u{20}'..='\u{d7ff}'|'\u{e000}'..='\u{fffd}'|'\u{10000}'..='\u{10ffff}')
}

impl Property {
    fn valid(&self) -> bool {
        let boolean = |s: &str| matches!(s, "0" | "1" | "true" | "false");
        if self.name == "color" {
            return !self.attrs.is_empty()
                && self.attrs.iter().all(|(k, v)| match k.as_str() {
                    "rgb" => v.len() == 8 && v.bytes().all(|b| b.is_ascii_hexdigit()),
                    "indexed" | "theme" => v.parse::<u32>().is_ok(),
                    "auto" => boolean(v),
                    "tint" => v.parse::<f64>().is_ok_and(|n| (-1.0..=1.0).contains(&n)),
                    _ => false,
                });
        }
        let val = self.attrs.get("val").map(String::as_str);
        if self.attrs.len() != usize::from(val.is_some()) {
            return false;
        }
        match self.name.as_str() {
            "b" | "i" | "strike" | "outline" | "shadow" | "condense" | "extend" => {
                val.is_none_or(boolean)
            }
            "u" => val.is_none_or(|s| {
                matches!(
                    s,
                    "none" | "single" | "double" | "singleAccounting" | "doubleAccounting"
                )
            }),
            "rFont" => {
                val.is_some_and(|s| !s.is_empty() && s.len() <= 255 && s.chars().all(xml_char))
            }
            "sz" => val.is_some_and(|s| s.parse::<f64>().is_ok_and(|n| n.is_finite() && n > 0.0)),
            "charset" | "family" => val.is_some_and(|s| s.parse::<u8>().is_ok()),
            "scheme" => val.is_some_and(|s| matches!(s, "none" | "minor" | "major")),
            "vertAlign" => {
                val.is_some_and(|s| matches!(s, "baseline" | "subscript" | "superscript"))
            }
            _ => false,
        }
    }
}

pub(in crate::documents::spreadsheet) fn text(runs: &[Run]) -> Result<String> {
    ensure!(!runs.is_empty() && runs.len() <= MAX_RUNS, "{UNSUPPORTED}");
    let mut plain = String::new();
    for run in runs {
        let mut seen = HashSet::new();
        ensure!(
            run.font.len() <= 16 && run.font.iter().all(|p| seen.insert(&p.name) && p.valid()),
            "{UNSUPPORTED}"
        );
        ensure!(
            run.text.chars().all(xml_char)
                && plain.len() + run.text.len() <= super::super::CELL_LIMIT,
            "{UNSUPPORTED}"
        );
        plain.push_str(&run.text);
    }
    ensure!(
        serde_json::to_vec(runs)?.len() <= MAX_FORMAT_BYTES,
        "{UNSUPPORTED}"
    );
    Ok(plain)
}

fn attrs(node: &Node) -> Result<BTreeMap<String, String>> {
    node.tag
        .attributes()
        .filter_map(|a| match a {
            Ok(a) if a.key.into_inner() == "xmlns" || a.key.into_inner().starts_with("xmlns:") => {
                None
            }
            Ok(a) => Some(
                a.normalized_value(XmlVersion::Implicit1_0)
                    .map(|value| (a.key.into_inner().to_owned(), value.into_owned()))
                    .map_err(anyhow::Error::from),
            ),
            Err(e) => Some(Err(e.into())),
        })
        .collect()
}

fn only_children(node: &Node, xml: &str) -> bool {
    let mut at = node.inner;
    for child in &node.children {
        if !xml[at..child.start].trim().is_empty() {
            return false;
        }
        at = child.end;
    }
    xml[at..node.close].trim().is_empty()
}
fn text_attrs(node: &Node) -> Result<bool> {
    Ok(attrs(node)?
        .iter()
        .all(|(k, v)| k == "xml:space" && matches!(v.as_str(), "preserve" | "default")))
}

// 只取標準 run 文字與字型。注音、延伸標記或未辨識屬性會由呼叫端回報。
pub(super) fn extract(node: &Node, xml: &str) -> Result<Option<Vec<Run>>> {
    ensure!(
        attrs(node)?.is_empty() && only_children(node, xml),
        "{UNSUPPORTED}"
    );
    if node.children.is_empty() {
        return Ok(None);
    }
    // Excel 常在純文字後附加注音顯示設定。沒有 rPh 時不含讀音或字元範圍。
    if let [t, props] = node.children.as_slice()
        && t.named("t")
        && props.named("phoneticPr")
    {
        let settings = attrs(props)?;
        ensure!(
            t.children.is_empty()
                && text_attrs(t)?
                && props.children.is_empty()
                && xml[props.inner..props.close].trim().is_empty()
                && settings
                    .get("fontId")
                    .is_some_and(|v| v.parse::<u32>().is_ok())
                && settings.iter().all(|(key, value)| match key.as_str() {
                    "fontId" => true,
                    "type" => matches!(
                        value.as_str(),
                        "halfwidthKatakana" | "fullwidthKatakana" | "Hiragana" | "noConversion"
                    ),
                    "alignment" => matches!(
                        value.as_str(),
                        "noControl" | "left" | "center" | "distributed"
                    ),
                    _ => false,
                }),
            "{UNSUPPORTED}"
        );
        return Ok(None);
    }
    if node.children.len() == 1 && node.children[0].named("t") {
        let t = &node.children[0];
        ensure!(t.children.is_empty() && text_attrs(t)?, "{UNSUPPORTED}");
        return Ok(None);
    }
    ensure!(node.children.len() <= MAX_RUNS, "{UNSUPPORTED}");
    let mut runs = Vec::with_capacity(node.children.len());
    for run in &node.children {
        ensure!(
            run.named("r") && attrs(run)?.is_empty() && only_children(run, xml),
            "{UNSUPPORTED}"
        );
        let t = run.child("t").context(UNSUPPORTED)?;
        let props = run.child("rPr");
        ensure!(
            run.children.len() == 1 + usize::from(props.is_some())
                && t.children.is_empty()
                && text_attrs(t)?,
            "{UNSUPPORTED}"
        );
        let raw = &xml[t.inner..t.close];
        ensure!(!raw.contains('<'), "{UNSUPPORTED}");
        let mut font = Vec::new();
        if let Some(props) = props {
            ensure!(
                attrs(props)?.is_empty() && props.children.len() <= 16 && only_children(props, xml),
                "{UNSUPPORTED}"
            );
            for prop in &props.children {
                ensure!(
                    prop.standard
                        && prop.children.is_empty()
                        && xml[prop.inner..prop.close].trim().is_empty(),
                    "{UNSUPPORTED}"
                );
                font.push(Property {
                    name: prop.name().to_owned(),
                    attrs: attrs(prop)?,
                });
            }
        }
        runs.push(Run {
            text: unescape(raw)?.into_owned(),
            font,
        });
    }
    text(&runs)?;
    Ok(Some(runs))
}

// 所有名稱及屬性均已白名單驗證；文字與屬性值各自跳脫。
pub(super) fn inline_body(runs: &[Run]) -> Result<String> {
    use std::fmt::Write;
    text(runs)?;
    let mut out = format!("<is xmlns=\"{MAIN}\">");
    for run in runs {
        out.push_str("<r>");
        if !run.font.is_empty() {
            out.push_str("<rPr>");
            for p in &run.font {
                write!(out, "<{}", p.name)?;
                for (k, v) in &p.attrs {
                    write!(
                        out,
                        " {k}=\"{}\"",
                        escape(v)
                            .replace('\r', "&#13;")
                            .replace('\n', "&#10;")
                            .replace('\t', "&#9;")
                    )?;
                }
                out.push_str("/>");
            }
            out.push_str("</rPr>");
        }
        write!(
            out,
            "<t xml:space=\"preserve\">{}</t></r>",
            escape(&run.text).replace('\r', "&#13;")
        )?;
    }
    out.push_str("</is>");
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::super::parse;
    use super::*;

    #[test]
    fn plain_text_with_phonetic_preferences() -> Result<()> {
        for tag in ["si", "is"] {
            let xml = format!(
                r#"<{tag} xmlns="{MAIN}"><t>文字</t><phoneticPr fontId="2" type="noConversion" alignment="left"/></{tag}>"#
            );
            assert!(extract(&parse(&xml, MAIN)?, &xml)?.is_none());
            for invalid in [
                xml.replace(
                    "<phoneticPr",
                    r#"<rPh sb="0" eb="1"><t>も</t></rPh><phoneticPr"#,
                ),
                xml.replace("fontId", "unknown"),
                xml.replace("/>", "><t>extra</t></phoneticPr>"),
            ] {
                assert!(extract(&parse(&invalid, MAIN)?, &invalid).is_err());
            }
        }
        Ok(())
    }

    #[test]
    fn keeps_text_runs_and_rejects_unrecognized_format() -> Result<()> {
        let xml = format!(
            r#"<si xmlns="{MAIN}"><r><t>A&amp;B</t></r><r><rPr><rFont val="A&amp;B"/><b/><color rgb="FFFF0000"/></rPr><t>重點🖊</t></r><r><t xml:space="preserve">  結束</t></r></si>"#
        );
        let runs = extract(&parse(&xml, MAIN)?, &xml)?.unwrap();
        assert_eq!(text(&runs)?, "A&B重點🖊  結束");
        let safe = inline_body(&runs)?;
        let restored = extract(&parse(&safe, MAIN)?, &safe)?.unwrap();
        assert_eq!(
            serde_json::to_value(&runs)?,
            serde_json::to_value(restored)?
        );
        for invalid in [
            xml.replace("<b/>", "<b extra=\"?\"></b>"),
            xml.replace("<b/>", "<unknown/>"),
            xml.replace("<rPr>", "<rPr>unexpected"),
        ] {
            assert!(extract(&parse(&invalid, MAIN)?, &invalid).is_err());
        }
        let forged: Vec<Run> =
            serde_json::from_str(r#"[{"text":"x","font":[{"name":"f","attrs":{"val":"bad"}}]}]"#)?;
        assert!(inline_body(&forged).is_err());
        Ok(())
    }
}
