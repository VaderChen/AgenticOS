//! 各組試算共用一個切換選單，沿用原有的子頁與本機工具。
use crate::agent::local_tools;
use crate::apps::{AppView, Manifest, Package};
use anyhow::{Result, bail};
use std::sync::OnceLock;

pub(crate) const ID: &str = "utilities.daily";
pub(crate) const OFFICE: &str = "office.calculators";
pub(crate) const SYSTEM: &str = "utilities.system-calc";
pub(crate) const IMAGE: &str = "development.image-calc";
const PAGES: [&str; 6] = [
    crate::bill_split::ID,
    crate::unit_price::ID,
    crate::percentage::ID,
    crate::trip_cost::ID,
    crate::energy_cost::ID,
    crate::recipe::ID,
];

pub(crate) struct Group {
    pub id: &'static str,
    pub pages: &'static [&'static str],
    category: &'static str,
    revision: u32,
    labels: [&'static str; 4],
}

pub(crate) static GROUPS: &[Group] = &[
    Group {
        id: ID,
        pages: &PAGES,
        category: "utilities",
        revision: 7,
        labels: [
            "生活試算",
            "Everyday Calculators",
            "暮らしの計算",
            "생활 계산기",
        ],
    },
    Group {
        id: OFFICE,
        category: "productivity",
        revision: 2,
        labels: [
            "辦公試算",
            "Office Calculators",
            "業務用計算",
            "업무 계산기",
        ],
        pages: &[
            crate::workdays::ID,
            crate::timesheet::ID,
            crate::weighted_average::ID,
            crate::break_even::ID,
            crate::table_reports::STOCK,
            crate::table_reports::PRINT,
        ],
    },
    Group {
        id: SYSTEM,
        category: "utilities",
        revision: 3,
        labels: [
            "系統試算",
            "System Calculators",
            "システム計算",
            "시스템 계산기",
        ],
        pages: &[
            crate::subnet::ID,
            crate::permission_mode::ID,
            crate::table_reports::DISK,
            crate::raid_capacity::ID,
        ],
    },
    Group {
        id: IMAGE,
        category: "development",
        revision: 2,
        labels: [
            "影像試算",
            "Graphics Calculators",
            "画像計算",
            "이미지 계산기",
        ],
        pages: &[
            crate::image_size::ID,
            crate::image_size::FRAME_ID,
            crate::color_contrast::ID,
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
    let [zh, en, ja, ko] = group.labels;
    let labels = serde_json::json!({"en":en,"zh-TW":zh,"ja":ja,"ko":ko});
    let mut script = String::from(include_str!("../apps/daily/app.js"));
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
    crate::apps::parse(&serde_json::json!({"format":1,"revision":group.revision,"id":group.id,"category":group.category,
        "name":labels, "fields":[],"actions":[],"view":{"type":"web","html":include_str!("../apps/daily/index.html").replace("生活試算",zh),"script":script}
    }).to_string())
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
                    .filter_map(|id| local_tools::manifest(id).ok())
                    .flat_map(|page| page.name.into_values().chain([page.id]))
                    .map(|s| s.to_lowercase())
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

    #[test]
    fn independent_groups_keep_pins_and_custom_apps() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let custom = crate::table_reports::PRINT;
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
                crate::timesheet::ID,
                crate::subnet::ID,
                crate::workdays::ID,
                custom,
                crate::color_contrast::ID,
                crate::bill_split::ID,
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
            resolve(&store.desktop, crate::subnet::ID)?,
            crate::subnet::ID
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
        assert!(d.apps[crate::image_size::ID].installed);
        assert!(!d.apps.contains_key(crate::timesheet::ID));
        assert!(d.apps[OFFICE].installed);
        Ok(())
    }
}
