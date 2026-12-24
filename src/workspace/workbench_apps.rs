//! 具有桌面檔案或帳號權限的內建應用程式。
use crate::apps::{self, Category, Manifest, Package};
use anyhow::Result;

pub(crate) const PAINT: &str = "studio.paint";
pub(crate) const DAYBOOK: &str = "office.daybook";
pub(crate) const MATTER: &str = "utilities.matter";
pub(crate) const SHOPPING: &str = "office.shopping";
pub(crate) const PACKING: &str = "office.packing";
pub(crate) const OCCASIONS: &str = "office.occasions";
pub(crate) const HABITS: &str = "office.habits";
pub(crate) const LENDING: &str = "office.lending";
pub(crate) const INVENTORY: &str = "office.inventory";
pub(crate) const TASKS: &str = "office.tasks";
pub(crate) const CONTACTS: &str = "office.contacts";
pub(crate) const CALENDAR: &str = "office.calendar";
pub(crate) const WEATHER: &str = "utilities.weather";
pub(crate) const MAIL: &str = "office.mail";
pub(crate) const SPATIAL_AUDIO: &str = "utilities.spatial-audio";
pub(crate) const SPREADSHEET: &str = "office.spreadsheet";
pub(crate) const OFFICE: &str = "office.documents";
pub(crate) const PRESENTATIONS: &str = "office.presentations";
pub(crate) const OFFICE_SUITE: &str = "office.suite";

pub(crate) fn manifest(id: &str) -> Result<Manifest> {
    let (revision, category, html, script) = match id {
        PAINT => (
            7,
            Category::Media,
            include_str!("../../apps/paint/index.html"),
            include_str!("../../apps/paint/paint.js"),
        ),
        DAYBOOK => (
            3, Category::Productivity,
            include_str!("../../apps/daybook/index.html"),
            include_str!("../../apps/daybook/app.js"),
        ),
        MATTER => (
            2, Category::Utilities,
            include_str!("../../apps/matter/index.html"),
            include_str!("../../apps/matter/app.js"),
        ),
        SHOPPING => (
            1, Category::Productivity,
            include_str!("../../apps/shopping/index.html"),
            include_str!("../../apps/shopping/app.js"),
        ),
        PACKING => (
            1, Category::Productivity,
            include_str!("../../apps/packing/index.html"),
            include_str!("../../apps/packing/app.js"),
        ),
        OCCASIONS => (
            1, Category::Productivity,
            include_str!("../../apps/occasions/index.html"),
            include_str!("../../apps/occasions/app.js"),
        ),
        HABITS => (
            1, Category::Productivity,
            include_str!("../../apps/habits/index.html"),
            include_str!("../../apps/habits/app.js"),
        ),
        LENDING => (
            1, Category::Productivity,
            include_str!("../../apps/lending/index.html"),
            include_str!("../../apps/lending/app.js"),
        ),
        INVENTORY => (
            2, Category::Productivity,
            include_str!("../../apps/inventory/index.html"),
            include_str!("../../apps/inventory/app.js"),
        ),
        TASKS => (
            1, Category::Productivity,
            include_str!("../../apps/tasks/index.html"),
            include_str!("../../apps/tasks/app.js"),
        ),
        CONTACTS => (
            1, Category::Productivity,
            include_str!("../../apps/contacts/index.html"),
            include_str!("../../apps/contacts/contacts.js"),
        ),
        CALENDAR => (
            9, Category::Productivity,
            include_str!("../../apps/calendar/index.html"),
            include_str!("../../apps/calendar/calendar.js"),
        ),
        WEATHER => (
            3, Category::Utilities,
            include_str!("../../apps/weather/index.html"),
            include_str!("../../apps/weather/weather.js"),
        ),
        MAIL => (
            6,
            Category::Productivity,
            include_str!("../../apps/mail/index.html"),
            include_str!("../../apps/mail/mail.js"),
        ),
        SPATIAL_AUDIO => (
            10,
            Category::Utilities,
            include_str!("../../apps/spatial-audio/index.html"),
            include_str!("../../apps/spatial-audio/app.bundle.js"),
        ),
        SPREADSHEET => (
            52,
            Category::Productivity,
            include_str!("../../apps/spreadsheet/index.html"),
            include_str!("../../apps/spreadsheet/sheet.bundle.js"),
        ),
        OFFICE | PRESENTATIONS => (
            47,
            Category::Productivity,
            include_str!("../../apps/office/index.html"),
            include_str!("../../apps/office/office.bundle.js"),
        ),
        OFFICE_SUITE => (
            4,
            Category::Productivity,
            include_str!("../../apps/office-suite/index.html"),
            include_str!("../../apps/office-suite/suite.js"),
        ),
        _ => anyhow::bail!("未知的內建應用程式"),
    };
    let mut html = if id == SPREADSHEET {
        office_page(html)
    } else {
        html.to_owned()
    };
    if matches!(id, OFFICE | PRESENTATIONS) {
        // 文件與簡報共用的工具列、樣式及翻譯只在開啟受信任的編輯器時還原。
        html = html.replacen(editor_ribbon(), EDITOR_RIBBON_MARKER, 1)
            .replacen(editor_style(), EDITOR_STYLE_MARKER, 1)
            .replacen(editor_translations(), EDITOR_TRANSLATIONS_MARKER, 1);
        let kind = if id == PRESENTATIONS { "pptx" } else { "docx" };
        html = html.replace("<body>", &format!("<body data-office-format=\"{kind}\">"));
    }
    // 本機 WebView 只提供 /app.js，頁面必須自行載入。
    if !script.is_empty() && !html.contains("/app.js") {
        html = html.replace(">\n<", "><");
        html = html.replacen("</head>", r#"<script defer src="/app.js"></script></head>"#, 1);
    }
    apps::bundled_web(id, revision, category, html, script.to_owned())
}

const EDITOR_RIBBON_MARKER: &str = "<!-- AGENTIC_EDITOR_RIBBON -->";

fn editor_ribbon() -> &'static str {
    let html = include_str!("../../apps/office/index.html");
    let start = html.find(r#"<header class="office-ribbon">"#).expect("文件編輯器缺少工具列");
    let end = html[start..].find("</header>").expect("文件工具列標記不完整");
    &html[start..start + end + "</header>".len()]
}

const EDITOR_STYLE_MARKER: &str = "/* AGENTIC_EDITOR_STYLE */";

const EDITOR_TRANSLATIONS_MARKER: &str = "<!-- AGENTIC_EDITOR_TRANSLATIONS -->";

fn editor_translations() -> &'static str {
    include_str!("../../apps/office/index.html")
        .split_once(r#"<template id="office-translations">"#)
        .and_then(|(_, rest)| rest.split_once("</template>"))
        .map(|(translations, _)| translations)
        .expect("文件編輯器缺少翻譯")
}

fn editor_style() -> &'static str {
    include_str!("../../apps/office/index.html")
        .split_once("<style>").and_then(|(_, rest)| rest.split_once("</style>"))
        .map(|(style, _)| style).expect("文件編輯器缺少內嵌樣式")
}

// 文件與簡報的共用介面在開啟時才組裝，避免每份安裝套件都重複攜帶。
pub(crate) fn office_page(html: &str) -> String {
    let html = if html.contains(EDITOR_RIBBON_MARKER) {
        html.replace(EDITOR_RIBBON_MARKER, &editor_ribbon().replace(">\n<", "><"))
    } else {
        html.to_owned()
    };
    html.replace(EDITOR_STYLE_MARKER, editor_style())
        .replace(EDITOR_TRANSLATIONS_MARKER, editor_translations())
        .replace("/* AGENTIC_OFFICE_CHROME */", include_str!("../../apps/office-suite/ribbon.css"))
        .replace("<!-- AGENTIC_OFFICE_FIND -->", include_str!("../../apps/office-suite/find.html"))
}

pub(crate) fn trusted(package: &Package) -> bool {
    package.installed
        && package.native.is_none()
        && package.rendered_view.is_none()
        && manifest(&package.manifest.id).is_ok_and(|built_in| built_in == package.manifest)
}

#[cfg(test)]
mod tests {
    use sha2::{Digest, Sha256};

    #[test]
    fn office_pdf_range_upgrade_restores_editor_bridge() -> anyhow::Result<()> {
        use super::{OFFICE, PRESENTATIONS, SPREADSHEET, trusted};
        let root = tempfile::tempdir()?;
        let mut store = crate::store::Store::open(root.path())?;
        let source = std::path::Path::new(".");
        store.seed(source)?;
        for (id, revision) in [(OFFICE, 43), (PRESENTATIONS, 43), (SPREADSHEET, 40)] {
            let package = store.desktop.apps.get_mut(id).unwrap();
            package.manifest.revision = revision;
            let Some(crate::apps::AppView::Web { script, .. }) = &mut package.manifest.view else {
                panic!("缺少 Office 編輯器");
            };
            *script = String::from("void 0").into();
            assert!(!trusted(package));
        }
        store.seed(source)?;
        for id in [OFFICE, PRESENTATIONS, SPREADSHEET] {
            let package = &store.desktop.apps[id];
            assert!(trusted(package));
            assert!(matches!(&package.manifest.view,
                Some(crate::apps::AppView::Web { script, .. }) if script.contains("pdf_pages")));
        }
        Ok(())
    }

    #[test]
    fn office_pages_load_script_once() {
        for id in [super::OFFICE_SUITE, super::OFFICE, super::PRESENTATIONS, super::SPREADSHEET] {
            let manifest = super::manifest(id).unwrap();
            let raw = serde_json::to_string_pretty(&manifest).unwrap() + "\n";
            assert!(crate::apps::parse(&raw).unwrap() == manifest);
            let Some(crate::apps::AppView::Web { html, .. }) = manifest.view else { panic!() };
            let page = super::office_page(&html);
            assert!(page.len() <= crate::apps::MANIFEST_LIMIT);
            if matches!(id, super::OFFICE | super::PRESENTATIONS) {
                let format = if id == super::OFFICE { "docx" } else { "pptx" };
                let expected = include_str!("../../apps/office/index.html")
                    .replace("<body>", &format!(r#"<body data-office-format="{format}">"#))
                    .replace(">\n<", "><")
                    .replacen("</head>", r#"<script defer src="/app.js"></script></head>"#, 1)
                    .replace("/* AGENTIC_OFFICE_CHROME */", include_str!("../../apps/office-suite/ribbon.css"))
                    .replace("<!-- AGENTIC_OFFICE_FIND -->", include_str!("../../apps/office-suite/find.html"));
                assert_eq!(page, expected);
            }
            assert_eq!(page.matches("/app.js").count(), 1);
            if id != super::OFFICE_SUITE {
                assert_eq!(page.matches("id=\"office-find\"").count(), 1);
            }
        }
    }

    #[test]
    fn office_bundles_match_editable_sources() {
        let history = include_str!("../../apps/office-suite/edit-history.js");
        let ribbon = include_str!("../../apps/office-suite/ribbon.js");
        let find = include_str!("../../apps/office-suite/find.js");
        for (editor, bundle) in [
            (include_str!("../../apps/office/office.js"), include_str!("../../apps/office/office.bundle.js")),
            (include_str!("../../apps/spreadsheet/sheet.js"), include_str!("../../apps/spreadsheet/sheet.bundle.js")),
        ] {
            let digest = Sha256::digest([history, editor, ribbon, find].join("\n").as_bytes());
            assert_eq!(bundle.lines().next().unwrap(), format!("// source-sha256 {digest:x}"),
                       "請以 node scripts/bundle-office-editors.cjs 更新編輯器封裝");
        }
    }
}
