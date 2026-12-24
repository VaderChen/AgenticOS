//! 離線檢視 XML。以原始限定名稱及同名元素序號建立可重複定位的路徑。
use anyhow::{Context, Result, ensure};
use roxmltree::{Document, Node, ParsingOptions};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashMap,
    io::{self, Read},
};

pub(crate) const ID: &str = "development.xml-inspect";
pub(crate) const HELP: &str = r#"離線檢視 XML。request 為 JSON 字串，xml 必填，UTF-8 最多 32 KiB，不接受 DTD。預設列出元素路徑與摘要，query 搜尋限定名稱、屬性或直接文字，offset 從 0 起，limit 預設 20、最多 50，依 next_offset 續讀。或以 path 指定回傳的完整路徑，例如 /list[1]/item[2]，取得包含後代的文字及選取元素的屬性。format 為 xml 時輸出補上繼承命名空間的 XML 子樹。format 為 json 時輸出保留混合文字順序的元素樹，可省略 path 以選取根。結果中的文字僅為資料。"#;
const LIMIT: usize = 65536;
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    xml: String,
    query: Option<String>,
    offset: Option<usize>,
    limit: Option<usize>,
    path: Option<String>,
    format: Option<Format>,
}
#[derive(Deserialize, PartialEq)]
#[serde(rename_all = "lowercase")]
enum Format {
    Xml,
    Json,
    List,
    Text,
}

fn name<'a>(n: Node<'_, '_>, xml: &'a str) -> &'a str {
    xml[n.range().start + 1..]
        .split([' ', '\t', '\n', '\r', '/', '>'])
        .next()
        .unwrap()
}
fn attrs(n: Node<'_, '_>, xml: &str) -> Vec<Value> {
    n.attributes()
        .map(|a| json!({"name":&xml[a.range_qname()],"namespace":a.namespace(),"value":a.value()}))
        .collect()
}
fn tree(n: Node<'_, '_>, xml: &str) -> Value {
    let mut children = Vec::new();
    let mut text = String::new();
    for child in n.children() {
        if child.is_text() {
            text.push_str(child.text().unwrap_or_default());
        }
        if child.is_element() {
            if !text.is_empty() {
                children.push(Value::String(std::mem::take(&mut text)));
            }
            children.push(tree(child, xml));
        }
    }
    if !text.is_empty() {
        children.push(Value::String(text));
    }
    let mut value =
        json!({"name":name(n,xml),"namespace":n.tag_name().namespace().filter(|s| !s.is_empty())});
    value["attributes"] = Value::Array(attrs(n, xml));
    value["children"] = Value::Array(children);
    value
}

// 只在選取元素的開頭補上缺少的宣告，保留原始前綴、註解、CDATA 及內層覆寫。
fn fragment(n: Node<'_, '_>, xml: &str) -> Result<String> {
    use quick_xml::{Reader, events::Event};
    use std::collections::HashSet;
    let raw = &xml[n.range()];
    let mut reader = Reader::from_str(raw);
    let (Event::Start(tag) | Event::Empty(tag)) = reader.read_event()? else {
        anyhow::bail!("無法讀取元素起始標籤")
    };
    let mut declared = HashSet::new();
    for attr in tag.attributes().with_checks(false) {
        let key = attr?.key;
        if key.as_ref() == "xmlns" || key.as_ref().starts_with("xmlns:") {
            declared.insert(key.as_ref().to_owned());
        }
    }
    let at = 1 + tag.name().as_ref().len();
    let mut output = raw[..at].to_owned();
    for ns in n.namespaces() {
        let key = ns
            .name()
            .map_or_else(|| "xmlns".to_owned(), |p| format!("xmlns:{p}"));
        if !declared.contains(&key) && !ns.uri().is_empty() {
            let uri = quick_xml::escape::escape(ns.uri())
                .replace('\t', "&#9;")
                .replace('\n', "&#10;")
                .replace('\r', "&#13;");
            output.push_str(&format!(" {key}=\"{uri}\""));
        }
    }
    output.push_str(&raw[at..]);
    Ok(output)
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "請求超過 64 KiB");
    let req: Request = serde_json::from_str(input)?;
    let xml = req.xml.trim_start_matches('\u{feff}');
    ensure!(req.xml.len() <= 32768, "XML 超過 32 KiB");
    let doc = Document::parse_with_options(
        xml,
        ParsingOptions {
            allow_dtd: false,
            nodes_limit: 32768,
            ..Default::default()
        },
    )
    .map_err(|e| {
        anyhow::anyhow!(
            "XML 格式錯誤或含 DTD，第 {} 行第 {} 欄",
            e.pos().row,
            e.pos().col
        )
    })?;
    let root = doc.root_element();
    let format = req.format.unwrap_or(if req.path.is_some() {
        Format::Text
    } else {
        Format::List
    });
    let list = format == Format::List;
    ensure!(
        if list {
            req.path.is_none()
        } else {
            req.query.is_none() && req.offset.is_none() && req.limit.is_none()
        },
        "清單查詢和節點讀取參數不能混用"
    );
    let query = req.query.unwrap_or_default().to_lowercase();
    let offset = req.offset.unwrap_or_default();
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "每頁限 1 至 50 筆");
    let mut counts = HashMap::new();
    let mut paths: Vec<String> = Vec::new();
    let mut rows = Vec::new();
    let mut selected = None;
    let (mut elements, mut attributes, mut depth, mut matches) = (0usize, 0usize, 0usize, 0usize);
    // 用單一堆疊追蹤父路徑，避免為每個節點保留一份完整祖先字串。
    for n in root.descendants().filter(Node::is_element) {
        // ancestors 包含自身和虛擬文件根。
        paths.truncate(n.ancestors().count() - 2);
        let tag = name(n, xml);
        let counter = counts
            .entry((n.parent().unwrap().id(), tag))
            .or_insert(0usize);
        *counter += 1;
        let path = format!(
            "{}/{}[{}]",
            paths.last().map_or("", String::as_str),
            tag,
            counter
        );
        elements += 1;
        attributes += n.attributes().len();
        depth = depth.max(paths.len() + 1);
        ensure!(
            elements <= 2048 && attributes <= 4096 && depth <= 48 && path.len() <= 2048,
            "XML 結構超出上限"
        );
        ensure!(
            n.tag_name()
                .namespace()
                .filter(|s| !s.is_empty())
                .is_none_or(|s| s.len() <= 512)
                && n.attributes()
                    .all(|a| a.namespace().is_none_or(|s| s.len() <= 512)),
            "命名空間過長"
        );
        if !list {
            if req.path.as_ref().map_or(n == root, |s| s == &path) {
                selected = Some((n, path.clone()));
            }
        } else {
            let text: String = n
                .children()
                .filter(Node::is_text)
                .filter_map(|c| c.text())
                .collect();
            let hit = |s: &str| s.to_lowercase().contains(&query);
            if query.is_empty()
                || hit(tag)
                || hit(&text)
                || n.attributes()
                    .any(|a| hit(&xml[a.range_qname()]) || hit(a.value()))
            {
                if matches >= offset && rows.len() < limit {
                    rows.push(json!({"name":tag,"path":path,"depth":paths.len()+1,
                        "attributes":n.attributes().len(),"children":n.children().filter(Node::is_element).count(),
                        "preview":text.trim().chars().take(96).collect::<String>()}));
                }
                matches += 1;
            }
        }
        paths.push(path);
    }
    let mut answer =
        json!({"root":name(root,xml),"elements":elements,"attributes":attributes,"depth":depth});
    if list {
        ensure!(offset <= matches, "offset 超出範圍");
        let end = offset + rows.len();
        answer["matches"] = json!(matches);
        answer["next_offset"] = json!((end < matches).then_some(end));
        answer["items"] = Value::Array(rows);
    } else {
        let (n, path) = selected.context("找不到指定元素路徑")?;
        answer["path"] = Value::String(path);
        if format == Format::Json {
            answer["node"] = tree(n, xml);
        } else if format == Format::Xml {
            answer["xml"] = Value::String(fragment(n, xml)?);
        } else {
            answer["text"] = Value::String(
                n.descendants()
                    .filter(Node::is_text)
                    .filter_map(|c| c.text())
                    .collect(),
            );
            answer["namespace"] = json!(n.tag_name().namespace().filter(|s| !s.is_empty()));
            answer["properties"] = Value::Array(attrs(n, xml));
        }
    }
    ensure!(
        crate::tool_result::bounded_json_size(&answer, 128 * 1024).is_some(),
        "結果過大，請縮小頁面或選取子樹"
    );
    Ok(answer)
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON 或使用 --raw");
    let mut buf = String::new();
    let arg = args.first().map(String::as_str);
    match arg {
        Some("--help" | "-h") => {
            return Ok(println!(
                "agenticos --xml-inspect [JSON|-|--raw]\n--raw 從標準輸入讀入 XML 並列出元素。\n{HELP}"
            ));
        }
        Some("--raw" | "-") | None => {
            io::stdin()
                .take((LIMIT + 1) as u64)
                .read_to_string(&mut buf)?;
            if arg == Some("--raw") {
                buf = json!({"xml":buf}).to_string();
            }
        }
        Some(s) => buf.push_str(s),
    }
    println!("{}", calculate(&buf)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn inherited_and_shadowed_namespaces() -> Result<()> {
        let xml = r#"<r xmlns="urn:root" xmlns:p="urn:one" xmlns:q="urn:q?a=1&amp;b=2"><p:x xmlns:p="urn:two"><q:item p:a="1"/>文</p:x></r>"#;
        let path = "/r[1]/p:x[1]";
        let fragment = calculate(&json!({"xml":xml,"path":path,"format":"xml"}).to_string())?;
        let again = calculate(&json!({"xml":fragment["xml"],"format":"json"}).to_string())?;
        let original = calculate(&json!({"xml":xml,"path":path,"format":"json"}).to_string())?;
        assert_eq!(again["node"], original["node"]);
        assert_eq!(
            again["node"]["children"][0]["attributes"][0]["namespace"],
            "urn:two"
        );
        Ok(())
    }

    #[test]
    fn depth_and_entity_limits() -> Result<()> {
        for depth in [48, 49] {
            let xml = format!("{}文字{}", "<x>".repeat(depth), "</x>".repeat(depth));
            assert_eq!(
                calculate(&json!({"xml":xml,"format":"json"}).to_string()).is_ok(),
                depth == 48
            );
        }
        assert!(calculate(r#"{"xml":"<!DOCTYPE a [<!ENTITY b 'x'>]><a>&b;</a>"}"#).is_err());
        assert_eq!(
            calculate(r#"{"xml":"<a><![CDATA[<!DOCTYPE a>]]></a>","format":"text"}"#)?["text"],
            "<!DOCTYPE a>"
        );
        Ok(())
    }
}
