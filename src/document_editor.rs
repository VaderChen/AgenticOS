//! 可在系統 WebView 透過檔案選擇器編輯本機文件的內建 App。
use crate::apps::{self, Manifest, Package};
use anyhow::Result;
use serde_json::json;

pub(crate) const ID: &str = "studio.document-editor";

pub(crate) fn manifest() -> Result<Manifest> {
    apps::parse(&json!({
        "format": 1,
            "revision": 2,
            "id": ID,
        "category": "productivity",
        "name": {"en":"Document Editor","zh-TW":"文件編輯器","ja":"ドキュメントエディタ","ko":"문서 편집기"},
        "fields": [],
        "actions": [],
        "view": {
            "type": "web",
            "html": include_str!("../apps/document-editor/index.html"),
            "script": include_str!("../apps/document-editor/editor.js"),
        }
    }).to_string())
}

pub(crate) fn trusted(package: &Package) -> bool {
    package.installed
        && package.native.is_none()
        && package.rendered_view.is_none()
        && package.manifest.id == ID
        && manifest().is_ok_and(|manifest| manifest == package.manifest)
}
