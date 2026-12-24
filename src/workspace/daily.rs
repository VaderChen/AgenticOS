//! 各組試算共用一個切換選單，沿用原有的子頁與本機工具。
use crate::agent::local_tools;
use crate::apps::{AppView, Category, Manifest, Package};
use anyhow::{Result, bail};
use std::sync::OnceLock;

pub(crate) const ID: &str = "utilities.daily";
pub(crate) const OFFICE: &str = "office.calculators";
pub(crate) const SYSTEM: &str = "utilities.system-calc";
pub(crate) const IMAGE: &str = "development.image-calc";
const PAGES: [&str; 7] = [
    crate::calc::bill_split::ID,
    crate::calc::unit_price::ID,
    crate::calc::percentage::ID,
    crate::calc::trip_cost::ID,
    crate::calc::energy_cost::ID,
    crate::calc::recipe::ID,
    crate::workspace::meal_plan::ID,
];

pub(crate) struct Group {
    pub id: &'static str,
    pub pages: &'static [&'static str],
    category: Category,
    revision: u32,
}

pub(crate) static GROUPS: &[Group] = &[
    Group {
        id: ID,
        pages: &PAGES,
        category: Category::Utilities,
        revision: 8,
    },
    Group {
        id: OFFICE,
        category: Category::Productivity,
        revision: 2,
        pages: &[
            crate::calc::workdays::ID,
            crate::calc::timesheet::ID,
            crate::calc::weighted_average::ID,
            crate::calc::break_even::ID,
            crate::data::table_reports::STOCK,
            crate::data::table_reports::PRINT,
        ],
    },
    Group {
        id: SYSTEM,
        category: Category::Utilities,
        revision: 3,
        pages: &[
            crate::calc::subnet::ID,
            crate::calc::permission_mode::ID,
            crate::data::table_reports::DISK,
            crate::calc::raid_capacity::ID,
        ],
    },
    Group {
        id: IMAGE,
        category: Category::Development,
        revision: 2,
        pages: &[
            crate::calc::image_size::ID,
            crate::calc::image_size::FRAME_ID,
            crate::calc::color_contrast::ID,
        ],
    },
];

pub(crate) fn group(id: &str) -> Option<&'static Group> {
    GROUPS.iter().find(|g| g.id == id)
}

pub(crate) fn parent(id: &str) -> Option<&'static Group> {
    GROUPS.iter().find(|g| g.pages.contains(&id))
}

// 舊連結只轉到原版群組。仍存在的自訂子頁（包括已停用的套件）一律優先。
pub(crate) fn resolve<'a>(d: &crate::store::Desktop, id: &'a str) -> Result<&'a str> {
    if !d.apps.contains_key(id)
        && let Some(g) = parent(id)
        && let Some(p) = d.apps.get(g.id)
        && p.installed
        && p.native.is_none()
        && p.rendered_view.is_none()
        && p.manifest == manifest(g)?
    {
        return Ok(g.id);
    }
    Ok(id)
}

pub(crate) fn manifest(group: &Group) -> Result<Manifest> {
    let [en, zh, ja, ko] = crate::apps::titles::get(group.id)?;
    let labels = serde_json::json!({"en":en,"zh-TW":zh,"ja":ja,"ko":ko});
    let mut script = String::from(include_str!("../../apps/daily/app.js"));
    script.push_str("\ndailyCalculators([\n");
    for &id in group.pages {
        let page = local_tools::manifest(id)?;
        let Some(AppView::Web {
            html,
            script: source,
        }) = page.view
        else {
            bail!("{} 缺少試算子頁 {id}", group.id)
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
    script.push_str(&format!("],{labels});\n"));
    crate::apps::bundled_web(
        group.id,
        group.revision,
        group.category,
        include_str!("../../apps/daily/index.html").replace("生活試算", zh),
        script,
    )
}

pub(crate) fn matches_alias(id: &str, word: &str) -> bool {
    static TERMS: OnceLock<std::collections::BTreeMap<&str, Vec<String>>> = OnceLock::new();
    if group(id).is_none() {
        return false;
    }
    let index = TERMS.get_or_init(|| {
        GROUPS
            .iter()
            .map(|g| {
                let names = g
                    .pages
                    .iter()
                    .flat_map(|&id| {
                        crate::apps::titles::get(id)
                            .into_iter()
                            .flatten()
                            .chain([id])
                    })
                    .map(str::to_lowercase)
                    .collect();
                (g.id, names)
            })
            .collect()
    });
    index[id].iter().any(|s| s.contains(word))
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
                if id == crate::calc::recipe::ID {
                    m.name.insert("en".into(), "Custom recipe".into());
                }
                d.design(m)?;
                d.install(id, true)?;
            }
            d.set_dock_pin(PAGES[1], true)?;
            d.set_dock_pin(crate::calc::recipe::ID, true)?;
            d.set_dock_pin(PAGES[0], true)?;
            Ok(())
        })?;
        let root = std::path::Path::new(".");
        store.seed(root)?;
        assert!(store.desktop.apps[ID].installed);
        assert_eq!(store.desktop.dock_apps, [ID, crate::calc::recipe::ID]);
        assert_eq!(
            store.desktop.apps[crate::calc::recipe::ID].manifest.name["en"],
            "Custom recipe"
        );
        for id in PAGES {
            assert_eq!(
                store.desktop.apps.contains_key(id),
                id == crate::calc::recipe::ID
            );
        }
        store.update(|d| d.install(ID, false))?;
        store.seed(root)?;
        assert!(!store.desktop.apps[ID].installed);
        assert!(!store.desktop.apps.contains_key(PAGES[0]));
        Ok(())
    }

    #[test]
    fn independent_groups_keep_pins_and_custom_apps() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let custom = crate::data::table_reports::PRINT;
        store.update(|d| {
            for g in GROUPS {
                for &id in g.pages {
                    let mut m = local_tools::manifest(id)?;
                    if id == custom {
                        m.name.insert("en".into(), "自訂列印".into());
                        m.revision = 1;
                    }
                    d.design(m)?;
                    d.install(id, true)?;
                }
            }
            for id in [
                crate::calc::timesheet::ID,
                crate::calc::subnet::ID,
                crate::calc::workdays::ID,
                custom,
                crate::calc::color_contrast::ID,
                crate::calc::bill_split::ID,
            ] {
                d.set_dock_pin(id, true)?;
            }
            Ok(())
        })?;
        let root = std::path::Path::new(".");
        for _ in 0..2 {
            store.seed(root)?;
            let d = &store.desktop;
            assert_eq!(d.dock_apps, [OFFICE, SYSTEM, custom, IMAGE, ID]);
            assert_eq!(d.apps[custom].manifest.name["en"], "自訂列印");
            for g in GROUPS {
                assert!(d.apps[g.id].installed);
                for &id in g.pages {
                    assert_eq!(d.apps.contains_key(id), id == custom);
                    assert_eq!(resolve(d, id)?, if id == custom { id } else { g.id });
                    assert!(matches_alias(g.id, id));
                }
            }
        }
        store.update(|d| d.install(SYSTEM, false))?;
        store.seed(root)?;
        assert!(!store.desktop.apps[SYSTEM].installed);
        assert_eq!(
            resolve(&store.desktop, crate::calc::subnet::ID)?,
            crate::calc::subnet::ID
        );
        Ok(())
    }

    #[test]
    fn custom_group_does_not_absorb_pages() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        store.update(|d| {
            let mut m = local_tools::manifest(IMAGE)?;
            m.name.insert("en".into(), "自訂影像".into());
            d.design(m)?;
            d.install(IMAGE, true)
        })?;
        store.seed(std::path::Path::new("."))?;
        let d = &store.desktop;
        assert_eq!(d.apps[IMAGE].manifest.name["en"], "自訂影像");
        assert!(d.apps[crate::calc::image_size::ID].installed);
        assert!(!d.apps.contains_key(crate::calc::timesheet::ID));
        assert!(d.apps[OFFICE].installed);
        Ok(())
    }
}
