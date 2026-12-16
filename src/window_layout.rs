//! 桌面群組排列的 CLI、MCP 參數與回覆契約。視窗狀態與可用尺寸由桌面核對。
pub const LAYOUTS: [&str; 11] = [
    "left-main",
    "right-main",
    "top-main",
    "bottom-main",
    "thirds",
    "rows",
    "left-stack",
    "right-stack",
    "top-stack",
    "bottom-stack",
    "grid",
];

pub fn valid_id(id: &str) -> bool {
    matches!(id, "app2" | "app3" | "app4")
        || (!id.is_empty() && id.len() <= 32
            && id.bytes().all(|b| b.is_ascii_lowercase() || b == b'-'))
}

pub fn placements(layout: &str, ids: &str) -> Option<&'static [&'static str]> {
    let slots: &[&str] = match layout {
        "left-main" => &["left-two-thirds", "right-third"],
        "right-main" => &["right-two-thirds", "left-third"],
        "top-main" => &["top-two-thirds", "bottom-third"],
        "bottom-main" => &["bottom-two-thirds", "top-third"],
        "rows" => &["top-third", "middle-third", "bottom-third"],
        "thirds" => &["left-third", "center-third", "right-third"],
        "left-stack" => &["left", "top-right", "bottom-right"],
        "right-stack" => &["right", "top-left", "bottom-left"],
        "top-stack" => &["top", "bottom-left", "bottom-right"],
        "bottom-stack" => &["bottom", "top-left", "top-right"],
        "grid" => &["top-left", "top-right", "bottom-left", "bottom-right"],
        _ => return None,
    };
    let mut seen = Vec::with_capacity(slots.len());
    for id in ids.split(',') {
        if seen.len() == slots.len()
            || !valid_id(id)
            || id == "focused"
            || seen.contains(&id)
        {
            return None;
        }
        seen.push(id);
    }
    (seen.len() == slots.len()).then_some(slots)
}
