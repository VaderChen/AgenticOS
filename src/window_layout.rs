//! 桌面群組排列的 CLI、MCP 參數與回覆契約。視窗狀態與可用尺寸由桌面核對。
#[path = "workspace_name.rs"]
pub mod workspace_name;

// 前十六位為桌面身分，後八位為清單版本，與排序專用的 order 各自演進。
pub fn valid_workspace_revision(text: &str) -> bool {
    text.len() == 24 && text.bytes().all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase())
}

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

/// 每個工作階段最多八個桌面。識別碼與顯示編號分離，讓空桌面也能核對。
pub fn workspace_ids(order: &str) -> Option<Vec<&str>> {
    let mut ids = Vec::with_capacity(8);
    for id in order.split(',') {
        if ids.len() == 8 || id.len() != 16 || ids.contains(&id)
            || !id.bytes().all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase())
        {
            return None;
        }
        ids.push(id);
    }
    Some(ids)
}

/// 將來源插入指定的最終位置。先以舊順序計算結果，再與桌面一次回傳的清單核對。
pub fn reordered_workspaces(order: &str, source: &str, target: &str) -> Option<String> {
    let mut ids = workspace_ids(order)?;
    let index = |s: &str| {
        let n = s.parse::<usize>().ok()?;
        (s.len() == 1 && (1..=ids.len()).contains(&n)).then(|| n - 1)
    };
    let (from, to) = (index(source)?, index(target)?);
    let id = ids.remove(from);
    ids.insert(to, id);
    Some(ids.join(","))
}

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

pub const WINDOW_POSITIONS: [&str; 21] = [
    "floating","maximized","center","left","right","top","bottom",
    "top-left","top-right","bottom-left","bottom-right","left-third","center-third","right-third","left-two-thirds","right-two-thirds",
    "top-third","middle-third","bottom-third","top-two-thirds","bottom-two-thirds",
];

pub fn valid_swap(first: &str, second: &str) -> bool {
    first != second && [first, second].iter().all(|id| *id != "focused" && valid_id(id))
}

#[derive(serde::Serialize, serde::Deserialize)]
pub struct Geometry {
    pub id: String,
    pub placement: String,
    pub x: i32,
    pub y: i32,
    pub width: u32,
    pub height: u32,
}

impl Geometry {
    fn matches_slot(&self, source: &Self) -> bool {
        self.width > 0 && self.height > 0 && WINDOW_POSITIONS.contains(&self.placement.as_str())
            && self.placement == source.placement && self.x == source.x && self.y == source.y
            && self.width == source.width && self.height == source.height
    }
}

#[derive(serde::Serialize, serde::Deserialize)]
pub struct Swap {
    pub desktop: u8,
    pub before: [Geometry; 2],
    pub windows: [Geometry; 2],
}

impl Swap {
    pub fn verified(&self, first: &str, second: &str) -> bool {
        valid_swap(first, second) && (1..=8).contains(&self.desktop)
            && [first, second].iter().enumerate().all(|(i, id)| {
                self.before[i].id == *id && self.windows[i].id == *id
                    && self.windows[i].matches_slot(&self.before[1 - i])
            })
    }
}

#[derive(serde::Serialize, Debug)]
pub struct Direction<'a> {
    pub steps: u8,
    pub available: bool,
    pub ids: Vec<&'a str>,
}

#[derive(serde::Serialize, Debug)]
pub struct History<'a> {
    pub desktop: u8,
    pub limit: u8,
    pub undo: Direction<'a>,
    pub redo: Direction<'a>,
}

// 只有相鄰的一步可以執行。筆數包含更早的操作，不保證其尺寸目前仍適用。
pub fn history(body: &str) -> Option<History<'_>> {
    fn direction<'a>(line: &'a str, verb: &str) -> Option<Direction<'a>> {
        let mut fields = line.split('\t');
        if fields.next()? != verb { return None; }
        let steps = fields.next()?.parse().ok()?;
        let available = match fields.next()? {
            "1" => true,
            "0" => false,
            _ => return None,
        };
        let mut ids = Vec::new();
        for id in fields {
            if id == "focused" || !valid_id(id) || ids.contains(&id) { return None; }
            ids.push(id);
        }
        if (steps == 0) != ids.is_empty() || (available && ids.is_empty()) { return None; }
        Some(Direction { steps, available, ids })
    }
    let mut lines = body.lines();
    let header = lines.next()?.strip_prefix("history\t")?;
    let (desktop, limit) = header.split_once('\t')?;
    let desktop = desktop.parse().ok()?;
    let limit = limit.parse().ok()?;
    let undo = direction(lines.next()?, "undo")?;
    let redo = direction(lines.next()?, "redo")?;
    if lines.next().is_some() || !(1..=8).contains(&desktop) || limit == 0
        || undo.steps.checked_add(redo.steps)? > limit {
        return None;
    }
    Some(History { desktop, limit, undo, redo })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn order_requires_unique_ids_and_checks_both_positions() {
        let order = "000000000000001a,000000000000001b,000000000000001c";
        let shifted = reordered_workspaces(order, "1", "3").unwrap();
        assert_eq!(shifted, "000000000000001b,000000000000001c,000000000000001a");
        assert_eq!(reordered_workspaces(&shifted, "3", "1").unwrap(), order);
        for bad in ["0", "01", "4", "9", "new", "-1", "1\t2"] {
            assert!(reordered_workspaces(order, bad, "2").is_none());
            assert!(reordered_workspaces(order, "2", bad).is_none());
        }
        for bad in ["", "0", "000000000000001a,000000000000001a", "000000000000000Z", "0000000000000001,"] {
            assert!(workspace_ids(bad).is_none());
        }
    }

    #[test]
    fn history_checks_directions_and_members() {
        let body = "history\t3\t16\nundo\t7\t1\tclock\tterminal\nredo\t2\t0\tfiles\n";
        let state = history(body).unwrap();
        assert_eq!(state.desktop, 3);
        assert_eq!(state.undo.ids, ["clock", "terminal"]);
        assert!(state.undo.available && !state.redo.available);
        assert_eq!(state.redo.steps, 2);
        assert!(history("history\t1\t16\nundo\t0\t0\nredo\t0\t0\n").is_some());
        for (a, b) in [
            ("clock", "terminal"), ("clock", "focused"), ("3", "9"), ("16", "6"),
            ("7", "255"), ("undo", "redo"), ("2\t0\tfiles", "0\t1"),
            ("2\t0\tfiles", "2\t0"), ("files", "files\nmore"), ("7", "0"),
        ] {
            assert!(history(&body.replace(a,b)).is_none(), "{a} {b}");
        }
    }

    #[test]
    fn swap_checks_both_slots_and_requested_ids() {
        let row = |id: &str, placement: &str, x| Geometry {
            id: id.into(),
            placement: placement.into(),
            x,
            y: 10,
            width: 500,
            height: 640,
        };
        let mut swap = Swap {
            desktop: 2,
            before: [row("terminal", "left", 0), row("clock", "right", 506)],
            windows: [row("terminal", "right", 506), row("clock", "left", 0)],
        };
        assert!(swap.verified("terminal", "clock"));
        assert!(!swap.verified("clock", "terminal"));
        assert!(!valid_swap("terminal", "terminal"));
        assert!(!valid_swap("focused", "clock"));
        swap.windows[1].width += 1;
        assert!(!swap.verified("terminal", "clock"));
        swap.windows[1].width -= 1;
        swap.before[0].placement = "center".into();
        assert!(!swap.verified("terminal", "clock"));
    }
}
