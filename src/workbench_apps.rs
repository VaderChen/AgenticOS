//! 具有桌面檔案或帳號權限的內建應用程式。
use crate::apps::{self, Manifest, Package};
use anyhow::Result;
use serde_json::json;

pub(crate) const PAINT: &str = "studio.paint";
pub(crate) const CALENDAR: &str = "office.calendar";
pub(crate) const WEATHER: &str = "utilities.weather";
pub(crate) const MAIL: &str = "office.mail";

pub(crate) fn manifest(id: &str) -> Result<Manifest> {
    let (revision, category, names, html, script) = match id {
        PAINT => (
            4,
            "media",
            json!({"en":"Paint","zh-TW":"小畫家","ja":"ペイント","ko":"그림판"}),
            include_str!("../apps/paint/index.html"),
            include_str!("../apps/paint/paint.js"),
        ),
        CALENDAR => (
            2, "productivity",
            json!({"en":"Calendar","zh-TW":"日曆","ja":"カレンダー","ko":"달력"}),
            include_str!("../apps/calendar/index.html"),
            include_str!("../apps/calendar/calendar.js"),
        ),
        WEATHER => (
            3, "utilities",
            json!({"en":"Weather","zh-TW":"天氣","ja":"天気","ko":"날씨"}),
            include_str!("../apps/weather/index.html"),
            include_str!("../apps/weather/weather.js"),
        ),
        MAIL => (
            4,
            "productivity",
            json!({"en":"Mail","zh-TW":"郵件","ja":"メール","ko":"메일"}),
            include_str!("../apps/mail/index.html"),
            include_str!("../apps/mail/mail.js"),
        ),
        _ => anyhow::bail!("未知的內建應用程式"),
    };
    apps::parse(
        &json!({
            "format":1,"revision":revision,"id":id,"category":category,"name":names,"fields":[],"actions":[],
            "view":{"type":"web","html":html,"script":script}
        })
        .to_string(),
    )
}

pub(crate) fn trusted(package: &Package) -> bool {
    package.installed
        && package.native.is_none()
        && package.rendered_view.is_none()
        && manifest(&package.manifest.id).is_ok_and(|built_in| built_in == package.manifest)
}
