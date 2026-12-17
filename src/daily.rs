//! 生活試算共用原有工具的視圖與腳本，桌面只安裝一個入口。
use crate::agent::local_tools;
use crate::apps::{AppView, Manifest, Package};
use anyhow::{Result, bail};
use std::sync::OnceLock;

pub(crate) const ID: &str = "utilities.daily";
pub(crate) const PAGES: [&str; 6] = [
    crate::bill_split::ID,
    crate::unit_price::ID,
    crate::percentage::ID,
    crate::trip_cost::ID,
    crate::energy_cost::ID,
    crate::recipe::ID,
];

pub(crate) fn manifest() -> Result<Manifest> {
    let mut script = String::from(include_str!("../apps/daily/app.js"));
    script.push_str("\ndailyCalculators([\n");
    for id in PAGES {
        let page = local_tools::manifest(id)?;
        let Some(AppView::Web {
            html,
            script: source,
        }) = page.view
        else {
            bail!("生活試算缺少子頁")
        };
        script.push_str(&format!(
            "{{id:{},labels:{},html:{},mount(document){{\n",
            serde_json::to_string(id)?,
            serde_json::to_string(&page.name)?,
            serde_json::to_string(&html)?
        ));
        script.push_str(&source);
        script.push_str("\n}},\n");
    }
    script.push_str("]);\n");
    crate::apps::parse(&serde_json::json!({"format":1,"revision":5,"id":ID,"category":"utilities",
        "name":{"en":"Everyday Calculators","zh-TW":"生活試算","ja":"暮らしの計算","ko":"생활 계산기"},
        "fields":[],"actions":[],"view":{"type":"web","html":include_str!("../apps/daily/index.html"),"script":script}
    }).to_string())
}

pub(crate) fn aliases() -> &'static [String] {
    static TERMS: OnceLock<Vec<String>> = OnceLock::new();
    TERMS.get_or_init(|| {
        PAGES
            .into_iter()
            .filter_map(|id| local_tools::manifest(id).ok())
            .flat_map(|page| page.name.into_values().chain([page.id]))
            .map(|s| s.to_lowercase())
            .collect()
    })
}

// 只收合已知內建版本，不覆蓋自訂套件或已儲存的欄位。
pub(crate) fn stock(old: &Package, new: &Manifest) -> Result<bool> {
    // 合併前仍須比對完整內容或已登錄的舊視圖，保留較新的自訂版。
    if old.manifest.revision > new.revision {
        return Ok(false);
    }
    let mut compatible = new.clone();
    compatible.revision = old.manifest.revision;
    let new = &compatible;
    Ok(old.native.is_none()
        && old.rendered_view.is_none()
        && old.values.is_empty()
        && (old.manifest == *new
            || new.extends_translations(&old.manifest)
            || new.updates_bundled_view(&old.manifest)?))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::Store;
    #[test]
    fn daily_migration() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        store.update(|d| {
            for id in PAGES {
                let mut m = local_tools::manifest(id)?;
                if m.revision > 1 {
                    m.revision -= 1;
                }
                if id == crate::recipe::ID {
                    m.name.insert("en".into(), "Custom recipe".into());
                }
                d.design(m)?;
                d.install(id, true)?;
            }
            d.set_dock_pin(PAGES[1], true)?;
            d.set_dock_pin(crate::recipe::ID, true)?;
            d.set_dock_pin(PAGES[0], true)?;
            Ok(())
        })?;
        let root = std::path::Path::new(".");
        store.seed(root)?;
        assert!(store.desktop.apps[ID].installed);
        assert_eq!(store.desktop.dock_apps, [ID, crate::recipe::ID]);
        assert_eq!(
            store.desktop.apps[crate::recipe::ID].manifest.name["en"],
            "Custom recipe"
        );
        for id in PAGES {
            assert_eq!(store.desktop.apps.contains_key(id), id == crate::recipe::ID);
        }
        store.update(|d| d.install(ID, false))?;
        store.seed(root)?;
        assert!(!store.desktop.apps[ID].installed);
        assert!(!store.desktop.apps.contains_key(PAGES[0]));
        Ok(())
    }
}
