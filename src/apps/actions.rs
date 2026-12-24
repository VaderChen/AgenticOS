//! 與桌面共用宣告式動作。只呈現已安裝套件的公開欄位，不提供原生執行入口。
use super::{AppView, Desktop, Package, localized};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};

fn installed<'a>(d: &'a Desktop, id: &str) -> Result<&'a Package> {
    d.apps
        .get(id)
        .filter(|p| p.installed)
        .context("not_installed")
}

pub(crate) fn describe(d: &Desktop, id: &str) -> Result<Value> {
    let app = installed(d, crate::workspace::daily::resolve(d, id)?)?;
    let m = &app.manifest;
    let view = match &m.view {
        _ if app.native.is_some() => "native",
        Some(AppView::Web { .. }) => "web",
        Some(AppView::Vulkan { .. }) => "vulkan",
        Some(AppView::System { .. }) => "system",
        None => "form",
    };
    let fields = m
        .fields
        .iter()
        .filter(|_| app.native.is_none())
        .map(|f| json!({"id":f.id,"kind":f.kind,"label":localized(&f.label,&d.language)}))
        .collect::<Vec<_>>();
    let actions = m
        .actions
        .iter()
        .filter(|_| app.native.is_none())
        .map(|a| {
            json!({"id":a.id,"label":localized(&a.label,&d.language),"operation":a.op,
            "target":a.target,"requires_input":a.value=="$input"})
        })
        .collect::<Vec<_>>();
    Ok(
        json!({"id":id,"revision":m.revision,"name":localized(&m.name,&d.language),
              "view":view,"fields":fields,"actions":actions}),
    )
}

pub(crate) fn read(d: &Desktop, id: &str, field: &str, offset: &str) -> Result<Value> {
    let app = installed(d, id)?;
    ensure!(app.native.is_none(), "native_app");
    let f = app
        .manifest
        .fields
        .iter()
        .find(|f| f.id == field)
        .context("unknown_field")?;
    let offset = offset.parse::<usize>().context("invalid_offset")?;
    let default = super::FieldValue::default();
    let v = app.values.get(field).unwrap_or(&default);
    let mut result = json!({"id":id,"field":field,"kind":f.kind,"offset":offset});
    if f.kind == "list" {
        let rows = v.list.get(offset..).context("invalid_offset")?;
        let mut page = Vec::new();
        let mut bytes = 0;
        for row in rows.iter().take(32) {
            bytes += serde_json::to_string(row)?.len() + 1;
            if bytes > 1200 && !page.is_empty() {
                break;
            }
            page.push(row);
        }
        let next = offset + page.len();
        result["total"] = json!(v.list.len());
        if next < v.list.len() {
            result["next_offset"] = json!(next.to_string());
        }
        result["value"] = json!(page);
    } else {
        ensure!(offset == 0, "invalid_offset");
        result["value"] = if f.kind == "number" {
            json!(v.number)
        } else {
            json!(v.text)
        };
    }
    Ok(result)
}

pub(crate) fn invoke(
    d: &mut Desktop,
    id: &str,
    revision: &str,
    action: &str,
    input: &str,
) -> Result<Value> {
    let app = d
        .apps
        .get_mut(id)
        .filter(|p| p.installed)
        .context("not_installed")?;
    ensure!(app.native.is_none(), "native_app");
    ensure!(
        app.manifest.revision.to_string() == revision,
        "revision_changed"
    );
    let a = app
        .manifest
        .actions
        .iter()
        .find(|a| a.id == action)
        .context("unknown_action")?;
    ensure!(a.value == "$input" || input.is_empty(), "unexpected_input");
    let target = a.target.clone();
    app.invoke(action, input)?;
    Ok(json!({"id":id,"action":action,"field":target,"applied":true}))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::Store;
    #[test]
    fn app_actions_check_input_and_page_lists() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let mut store = Store::open(directory.path())?;
        let d = &mut store.desktop;
        let id = &d.design(crate::apps::parse(include_str!(
            "../../apps/notebook.aosapp"
        ))?)?;
        d.install(id, true)?;
        for input in ["  ", "a\0b", &"字".repeat(683)] {
            assert!(invoke(d, id, "1", "save", input).is_err());
        }
        assert!(d.apps[id].values.is_empty());
        let first = "文".repeat(682);
        invoke(d, id, "1", "save", &first)?;
        for i in 0..33 {
            invoke(d, id, "1", "save", &i.to_string())?;
        }
        let page = read(d, id, "entries", "0")?;
        assert_eq!(page["value"], json!([first]));
        assert_eq!(page["next_offset"], "1");
        assert_eq!(read(d, id, "entries", "1")?["next_offset"], "33");
        let last = read(d, id, "entries", "33")?;
        assert_eq!(last["value"], json!(["32"]));
        assert!(last.get("next_offset").is_none());
        assert!(read(d, id, "entries", "35").is_err());
        assert!(read(d, id, "other", "0").is_err());
        assert!(invoke(d, id, "1", "undo", "extra").is_err());
        for _ in 0..12 {
            invoke(d, id, "1", "save", &first)?;
        }
        let app = &d.apps[id];
        let preview = app.display(&app.manifest.fields[0]);
        assert!(preview.starts_with("…\n"));
        assert!(preview.ends_with(&format!("46. {first}")));
        assert!(preview.len() < crate::wire::payload_limit(b'w'));
        assert_eq!(read(d, id, "entries", "0")?["total"], 46);
        let id = &d.design(crate::apps::parse(include_str!(
            "../../apps/counter.aosapp"
        ))?)?;
        d.install(id, true)?;
        invoke(d, id, "1", "up", "")?;
        assert_eq!(read(d, id, "count", "0")?["value"], 1);
        assert!(read(d, id, "count", "1").is_err());
        d.apps.get_mut(id).unwrap().native = Some("dummy".into());
        assert_eq!(describe(d, id)?["actions"], json!([]));
        assert!(invoke(d, id, "1", "up", "").is_err());
        assert!(read(d, id, "count", "0").is_err());
        Ok(())
    }
}
