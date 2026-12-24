//! 可在系統 WebView 透過檔案選擇器編輯本機文件的內建 App。
use crate::apps::{Manifest, Package};
use anyhow::Result;

pub(crate) const ID: &str = "studio.document-editor";

pub(crate) fn manifest() -> Result<Manifest> {
    crate::apps::bundled_web(
        ID,
        4,
        crate::apps::Category::Productivity,
        include_str!("../../apps/document-editor/index.html").to_owned(),
        include_str!("../../apps/document-editor/editor.js").to_owned(),
    )
}

pub(crate) fn trusted(package: &Package) -> bool {
    package.installed
        && package.native.is_none()
        && package.rendered_view.is_none()
        && package.manifest.id == ID
        && manifest().is_ok_and(|manifest| manifest == package.manifest)
}
