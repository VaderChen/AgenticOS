//! 只改動指定名稱的 XML，保留其他宣告、屬性、內建名稱與各自的作用域。
use super::super::{
    super::range::{SheetIndex, valid_name},
    unescape,
};
use super::*;

pub(super) fn patch(
    xml: &str,
    root: &Node,
    list: &Node,
    sheets: &[String],
    ops: &[SheetOp],
    archive: &mut Package,
    overrides: &HashMap<String, String>,
) -> Result<(usize, usize, String)> {
    let mut visible = HashMap::new();
    for (i, node) in list.children.iter().enumerate() {
        if matches!(node.attr("state")?.as_deref(), None | Some("visible")) {
            visible.insert(sheets[i].to_lowercase(), i as u32);
        }
    }
    let index = SheetIndex {
        visible,
        current: None,
    };
    let mut tables = HashSet::new();
    if ops
        .iter()
        .any(|op| matches!(op, SheetOp::CreateName { .. }))
    {
        for (path, kind) in overrides {
            if kind.ends_with("spreadsheetml.table+xml") {
                let body = load_xml(archive, path)?;
                let table = parse(&body, MAIN)?;
                for key in ["name", "displayName"] {
                    if let Some(value) = table.attr(key)? {
                        tables.insert(value.to_lowercase());
                    }
                }
            }
        }
    }

    let group = root.child("definedNames");
    let prefix = group.unwrap_or(root).prefix();
    let mut existing = HashMap::new();
    if let Some(group) = group {
        for node in group.children.iter().filter(|n| n.named("definedName")) {
            let scope = node
                .attr("localSheetId")?
                .map(|v| v.parse::<u32>())
                .transpose()?;
            let key = (scope, node.required("name")?.to_lowercase());
            ensure!(existing.insert(key, node).is_none(), "活頁簿含有重複名稱");
        }
    }
    // 先按作用域與名稱分組。同一批內可依序建立、更新或移除同一名稱。
    let mut edits = BTreeMap::new();
    for op in ops {
        let (name, scope) = match op {
            SheetOp::CreateName { name, scope, .. }
            | SheetOp::UpdateName { name, scope, .. }
            | SheetOp::DeleteName { name, scope, .. } => (name, *scope),
            _ => anyhow::bail!("名稱與工作表操作須分批"),
        };
        ensure!(
            scope.is_none_or(|id| index.visible.values().any(|s| *s == id)),
            "名稱作用域須為可見工作表"
        );
        ensure!(
            !name.to_lowercase().starts_with("_xlnm."),
            "無法修改內建名稱"
        );
        edits
            .entry((scope, name.to_lowercase()))
            .or_insert_with(Vec::new)
            .push(op);
    }
    let mut changes = Vec::new();
    let mut added = String::new();
    for (key, steps) in edits {
        let old = existing.get(&key).copied();
        if let Some(node) = old {
            ensure!(
                node.children.is_empty()
                    && matches!(node.attr("hidden")?.as_deref(), None | Some("0" | "false"))
                    && matches!(
                        node.attr("function")?.as_deref(),
                        None | Some("0" | "false")
                    )
                    && matches!(
                        node.attr("vbProcedure")?.as_deref(),
                        None | Some("0" | "false")
                    ),
                "僅可編輯可見的一般命名範圍"
            );
            let raw = unescape(&xml[node.inner..node.close])?;
            index
                .canonical(
                    sheets,
                    raw.trim().strip_prefix('=').unwrap_or(raw.trim()),
                    true,
                )
                .context("僅可編輯單一絕對命名範圍")?;
        }
        let mut present = old.is_some();
        let mut created = None;
        let mut value = String::new();
        for op in steps {
            let reference = match op {
                SheetOp::CreateName {
                    name, reference, ..
                } => {
                    ensure!(valid_name(name), "名稱無效，請勿使用儲存格位址或空格");
                    ensure!(!present && !tables.contains(&key.1), "名稱已存在");
                    created = Some(name);
                    present = true;
                    reference
                }
                SheetOp::UpdateName { reference, .. } => {
                    ensure!(present, "找不到要修改的名稱");
                    reference
                }
                SheetOp::DeleteName { .. } => {
                    ensure!(present, "找不到要刪除的名稱");
                    present = false;
                    continue;
                }
                _ => unreachable!(),
            };
            value = escape(&index.canonical(sheets, reference, false)?).into_owned();
        }
        let replacement = if !present {
            String::new()
        } else if let Some(name) = created {
            let scope = key
                .0
                .map(|i| format!(r#" localSheetId="{i}""#))
                .unwrap_or_default();
            format!(
                r#"<{prefix}definedName name="{}"{scope}>{value}</{prefix}definedName>"#,
                escape(name)
            )
        } else {
            old.context("缺少原始名稱")?.wrap(&[], &value)?
        };
        if let Some(node) = old {
            changes.push((node.start, node.end, replacement));
        } else {
            added.push_str(&replacement);
        }
    }
    if let Some(group) = group {
        let mut body = String::new();
        let mut cursor = group.inner;
        changes.sort_by_key(|item| item.0);
        for (start, end, text) in changes {
            body.push_str(&xml[cursor..start]);
            body.push_str(&text);
            cursor = end;
        }
        body.push_str(&xml[cursor..group.close]);
        body.push_str(&added);
        let replacement = if body.trim().is_empty() {
            String::new()
        } else {
            group.wrap(&[], &body)?
        };
        Ok((group.start, group.end, replacement))
    } else {
        let at = root
            .children
            .iter()
            .find(|n| {
                n.start >= list.end && !matches!(n.name(), "functionGroups" | "externalReferences")
            })
            .map_or(root.close, |n| n.start);
        let block = if added.is_empty() {
            String::new()
        } else {
            format!("<{prefix}definedNames>{added}</{prefix}definedNames>")
        };
        Ok((at, at, block))
    }
}
