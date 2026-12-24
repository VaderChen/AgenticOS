//! 已解鎖桌面的版面資料。與主題設定共用同一份 Widget ID 清單。
use anyhow::{Context, Result, ensure};
use serde::Serialize;

pub const CLIPBOARD_PAUSES: [&str; 4] = ["manual", "5m", "15m", "60m"];

#[derive(Debug, Serialize)]
pub struct ClipboardHistoryStatus {
    pub enabled: bool,
    pub count: u8,
    pub pinned: u8,
    pub limit: u8,
    pub recording: bool,
    pub paused: bool,
    pub pause: Option<&'static str>,
    pub remaining_seconds: Option<u16>,
}

impl ClipboardHistoryStatus {
    pub fn decode(bytes: &[u8]) -> Result<Self> {
        let invalid = "剪貼簿記錄狀態無效";
        let (mode, seconds) = match bytes {
            [0, 1, _, _, _, _] => (0, 0),
            [0, 2, _, _, _, _, mode, hi, lo] => (*mode, u16::from_be_bytes([*hi, *lo])),
            _ => anyhow::bail!(invalid),
        };
        let (enabled, count, pinned, limit) = (bytes[2], bytes[3], bytes[4], bytes[5]);
        ensure!(enabled <= 1 && limit > 0 && pinned <= count && count <= limit
            && (enabled == 1 || (count == 0 && mode == 0)), invalid);
        let pause = if mode == 0 {
            None
        } else {
            Some(*CLIPBOARD_PAUSES.get(usize::from(mode - 1)).context(invalid)?)
        };
        let remaining_seconds = match pause {
            None | Some("manual") => {
                ensure!(seconds == 0, invalid);
                None
            }
            Some(period) => {
                let minutes = period.strip_suffix('m').context(invalid)?.parse::<u16>()?;
                ensure!((1..=minutes * 60).contains(&seconds), invalid);
                Some(seconds)
            }
        };
        Ok(Self { enabled: enabled == 1, count, pinned, limit, recording: enabled == 1 && mode == 0,
                  paused: mode != 0, pause, remaining_seconds })
    }
}

#[cfg(test)]
#[test]
fn clipboard_pause_status_requires_a_consistent_duration() {
    let read = ClipboardHistoryStatus::decode;
    assert!(read(&[0, 1, 1, 4, 1, 20]).unwrap().recording);
    assert_eq!(read(&[0, 2, 1, 4, 1, 20, 1, 0, 0]).unwrap().pause, Some("manual"));
    let timed = read(&[0, 2, 1, 4, 1, 20, 2, 1, 44]).unwrap();
    assert!(!timed.recording && timed.paused && timed.remaining_seconds == Some(300));
    for bad in [
        &[0, 2, 1, 1, 1, 20, 2, 1, 45][..], &[0, 2, 0, 0, 0, 20, 1, 0, 0],
        &[0, 2, 1, 1, 1, 20, 1, 0, 1], &[0, 2, 1, 0, 1, 20, 2, 0, 3],
        &[0, 2, 1, 0, 0, 20, 3, 0, 0], &[0, 2, 1, 0, 0, 20, 5, 0, 0],
        &[0, 2, 1, 1, 0, 20, 0, 0, 0, 0], &[0, 1, 1, 2, 1], &[4], &[],
    ] {
        assert!(read(bad).is_err());
    }
}

pub const CLIPBOARD_VIEWS: [&str; 3] = ["all", "pinned", "unpinned"];
pub const CLIPBOARD_SEPARATORS: [(&str, &str); 6] = [
    ("line", "\n"),
    ("paragraph", "\n\n"),
    ("tab", "\t"),
    ("space", " "),
    ("comma", ", "),
    ("none", ""),
];

pub fn clipboard_separator(name: &str) -> Result<&'static str> {
    CLIPBOARD_SEPARATORS
        .iter()
        .find_map(|&(id, text)| (id == name).then_some(text))
        .context("請選擇 line、paragraph、tab、space、comma 或 none")
}

pub fn widget_ids() -> impl Iterator<Item = &'static str> {
    include_str!("../../linux/theme-widgets.def")
        .lines()
        .filter_map(|line| line.split('"').nth(1))
}
const INVALID: &str = "桌面版面回覆格式不符";
fn flag(field: &str) -> Result<bool> {
    match field {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => anyhow::bail!(INVALID),
    }
}
#[derive(Serialize, Debug, PartialEq)]
pub struct Bounds {
    pub x: u32,
    pub y: u32,
    pub width: u32,
    pub height: u32,
}
fn bounds(x: &str, y: &str, width: &str, height: &str) -> Result<Option<Bounds>> {
    let r = Bounds {
        x: x.parse()?,
        y: y.parse()?,
        width: width.parse()?,
        height: height.parse()?,
    };
    if r.width == 0 && r.height == 0 && r.x == 0 && r.y == 0 {
        return Ok(None);
    }
    ensure!(
        r.width > 0
            && r.height > 0
            && r.x.checked_add(r.width).is_some()
            && r.y.checked_add(r.height).is_some(),
        INVALID
    );
    Ok(Some(r))
}
#[derive(Serialize, Debug)]
pub struct Keyboard<'a> {
    pub shown: bool,
    pub frame: Option<Bounds>,
    pub input_method: &'a str,
}
pub fn keyboard(s: &str) -> Result<Keyboard<'_>> {
    let fields: Vec<_> = s.strip_suffix('\n').context(INVALID)?.split('\t').collect();
    let ["v1", state, x, y, w, h, id] = fields[..] else {
        anyhow::bail!(INVALID)
    };
    let shown = flag(state)?;
    let frame = bounds(x, y, w, h)?;
    ensure!(
        shown == frame.is_some()
            && !id.is_empty()
            && id.bytes().all(|c| c.is_ascii_lowercase() || c == b'-'),
        INVALID
    );
    Ok(Keyboard {
        shown,
        frame,
        input_method: id,
    })
}

#[derive(Serialize, Debug)]
pub struct Grid {
    pub x: u32,
    pub y: u32,
    pub cols: u32,
    pub rows: u32,
}

#[derive(Serialize, Debug, Copy, Clone, PartialEq)]
pub struct Placement {
    pub col: u32,
    pub row: u32,
    pub cols: u32,
    pub rows: u32,
}
impl Placement {
    pub fn parse(fields: [&str; 4]) -> Result<Self> {
        let mut numbers = [0u32; 4];
        for (dest, field) in numbers.iter_mut().zip(fields) {
            ensure!(
                field.bytes().all(|c| c.is_ascii_digit()),
                "格位須為非負整數"
            );
            *dest = field.parse()?;
            ensure!(*dest <= 1024, "格位超出範圍");
        }
        let [col, row, cols, rows] = numbers;
        ensure!(cols > 0 && rows > 0, "寬高至少各一格");
        Ok(Self {
            col,
            row,
            cols,
            rows,
        })
    }
    pub fn args(self) -> [String; 4] {
        [self.col, self.row, self.cols, self.rows].map(|n| n.to_string())
    }
}
impl Grid {
    fn placement(&self, r: &Bounds, unit: u32) -> Result<Placement> {
        let x = r.x.checked_sub(self.x).context(INVALID)?;
        let y = r.y.checked_sub(self.y).context(INVALID)?;
        ensure!(
            x % unit == 0
                && y % unit == 0
                && (x + r.width) / unit <= self.cols
                && (y + r.height) / unit <= self.rows,
            INVALID
        );
        Ok(Placement {
            col: x / unit,
            row: y / unit,
            cols: r.width / unit,
            rows: r.height / unit,
        })
    }
}

#[derive(Serialize, Debug)]
pub struct Layout<'a> {
    pub desktop_mode: bool,
    pub cell_px: u32,
    pub grid: Option<Grid>,
    pub widgets: Vec<Widget<'a>>,
}
#[derive(Serialize, Debug)]
pub struct Widget<'a> {
    pub id: &'a str,
    pub title: &'a str,
    pub enabled: bool,
    pub pending: bool,
    pub default_cols: u32,
    pub default_rows: u32,
    pub slot: Option<Bounds>,
    pub placement: Option<Placement>,
}
pub fn layout(s: &str) -> Result<Layout<'_>> {
    ensure!(s.ends_with('\n'), INVALID);
    let mut lines = s.lines();
    let header: Vec<_> = lines.next().context(INVALID)?.split('\t').collect();
    let (mode, unit, count, grid) = match header[..] {
        ["v1", mode, unit, count] => (mode, unit, count, None),
        ["v2", mode, unit, count, x, y, cols, rows] => (
            mode,
            unit,
            count,
            Some(Grid {
                x: x.parse()?,
                y: y.parse()?,
                cols: cols.parse()?,
                rows: rows.parse()?,
            }),
        ),
        _ => anyhow::bail!(INVALID),
    };
    let desktop_mode = flag(mode)?;
    let cell_px: u32 = unit.parse()?;
    let count: usize = count.parse()?;
    ensure!(cell_px > 0 && count == widget_ids().count(), INVALID);
    let mut widgets: Vec<Widget<'_>> = Vec::with_capacity(count);
    for line in lines {
        let fields: Vec<_> = line.split('\t').collect();
        let [id, state, waiting, cols, rows, x, y, w, h, title] = fields[..] else {
            anyhow::bail!(INVALID)
        };
        ensure!(
            widget_ids().any(|v| v == id) && widgets.iter().all(|item| item.id != id),
            INVALID
        );
        let enabled = flag(state)?;
        let slot = bounds(x, y, w, h)?;
        let (default_cols, default_rows) = (cols.parse()?, rows.parse()?);
        ensure!(
            default_cols > 0
                && default_rows > 0
                && !title.is_empty()
                && !title.chars().any(char::is_control),
            INVALID
        );
        if let Some(r) = &slot {
            ensure!(
                enabled && r.width % cell_px == 0 && r.height % cell_px == 0,
                INVALID
            );
        }
        widgets.push(Widget {
            id,
            title,
            enabled,
            pending: flag(waiting)?,
            default_cols,
            default_rows,
            placement: grid
                .as_ref()
                .zip(slot.as_ref())
                .map(|(g, r)| g.placement(r, cell_px))
                .transpose()?,
            slot,
        });
    }
    ensure!(widgets.len() == count, INVALID);
    Ok(Layout {
        desktop_mode,
        cell_px,
        grid,
        widgets,
    })
}

// 工具子程序結束並不代表桌面已生效，確認回報的是指定目標。
#[cfg(any(target_os = "linux", test))]
pub(crate) fn confirmed(
    value: &serde_json::Value,
    widgets: bool,
    action: Option<&str>,
    id: Option<&str>,
) -> bool {
    let target = match action {
        None => None,
        Some("show") => Some(true),
        Some("hide") => Some(false),
        _ => return false,
    };
    if !widgets {
        return id.is_none()
            && value["shown"].as_bool().is_some_and(|shown| {
                target.is_none_or(|wanted| shown == wanted)
                    && value.get("frame").is_some_and(|frame| {
                        if shown {
                            frame.is_object()
                        } else {
                            frame.is_null()
                        }
                    })
            });
    }
    let Some(list) = value["widgets"].as_array() else {
        return false;
    };
    if list.len() != widget_ids().count() || !value["desktop_mode"].is_boolean() {
        return false;
    }
    let Some(wanted) = target else {
        return id.is_none();
    };
    let Some(id) = id else { return false };
    list.iter().any(|item| {
        item["id"] == id
            && item["enabled"] == wanted
            && item["pending"] == false
            && item.get("slot").is_some_and(|slot| {
                if wanted {
                    slot.is_object()
                } else {
                    slot.is_null()
                }
            })
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn ignores_unconfirmed_or_mismatched_controls() {
        let shown = serde_json::json!({"shown":true,"frame":{"width":960}});
        assert!(confirmed(&shown, false, Some("show"), None));
        assert!(!confirmed(&shown, false, Some("hide"), None));
        assert!(!confirmed(
            &serde_json::json!({"shown":false}),
            false,
            Some("hide"),
            None
        ));
        let list: Vec<_> = widget_ids()
            .map(|id| serde_json::json!({"id":id,"pending":false,"enabled":false,"slot":null}))
            .collect();
        let mut value = serde_json::json!({"desktop_mode":true,"widgets":list});
        assert!(confirmed(&value, true, Some("hide"), Some("weather")));
        assert!(!confirmed(&value, true, Some("show"), Some("weather")));
        let i = widget_ids().position(|id| id == "weather").unwrap();
        value["widgets"][i]["pending"] = true.into();
        assert!(!confirmed(&value, true, Some("hide"), Some("weather")));
    }
    #[test]
    fn checks_keyboard_reply() {
        assert!(keyboard("v1\t1\t0\t12\t320\t310\tabc\n").unwrap().shown);
        assert!(
            keyboard("v1\t0\t0\t0\t0\t0\tsmart-zhuyin\n")
                .unwrap()
                .frame
                .is_none()
        );
        assert!(keyboard("v1\t0\t0\t0\t320\t310\tabc\n").is_err());
        assert!(keyboard("v1\t1\t0\t0\t320\t310\tabc").is_err());
    }
    #[test]
    fn requires_complete_unique_grid() {
        let mut s = format!("v1\t1\t64\t{}\n", widget_ids().count());
        for id in widget_ids() {
            s.push_str(&format!("{id}\t0\t0\t2\t1\t0\t0\t0\t0\t測試\n"));
        }
        let sample = s.replace(
            "clock\t0\t0\t2\t1\t0\t0\t0\t0",
            "clock\t1\t0\t2\t1\t8\t12\t128\t64",
        );
        let v2 = sample
            .replacen("v1", "v2", 1)
            .replacen('\n', "\t8\t12\t5\t3\n", 1);
        let current = layout(&v2).unwrap();
        let r = current
            .widgets
            .iter()
            .find(|w| w.id == "clock")
            .unwrap()
            .placement
            .unwrap();
        assert_eq!(r, Placement::parse(["0", "0", "2", "1"]).unwrap());
        assert!(layout(&v2.replace("128", "384")).is_err());
        assert!(layout(&v2.replace("12\t128", "13\t128")).is_err());
        assert!(Placement::parse(["-1", "0", "2", "1"]).is_err());
        assert!(Placement::parse(["0", "0", "0", "1"]).is_err());
        let snapshot = layout(&sample).unwrap();
        assert!(
            snapshot
                .widgets
                .iter()
                .find(|w| w.id == "clock")
                .unwrap()
                .slot
                .is_some()
        );
        assert!(layout(&sample.replace("128", "127")).is_err());
        assert!(layout(&sample.replace("clock", "agent")).is_err());
        assert!(layout(sample.trim_end()).is_err());
        assert!(layout(&s.replace("clock\t0", "clock\t2")).is_err());
    }
}

mod focus;
pub use focus::{FOCUS_ACTIONS, decode_focus, focus_confirmed};

pub fn file_tab_id(id: &str) -> bool {
    id.len() == 16
        && id
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

pub fn file_tab_request(action: &str, id: &str, position: &str) -> Option<String> {
    if action == "focus" && position == "0" && matches!(id, "first" | "last" | "previous" | "next" | "recent") {
        return Some(format!("j{id}"));
    }
    if !file_tab_id(id) {
        return None;
    }
    let code = match (action, position.as_bytes()) {
        ("focus", b"0") => 'f',
        ("pin-id", b"0") => 'p',
        ("unpin-id", b"0") => 'u',
        ("close-id", b"0") => 'c',
        ("reopen-id", b"0") => 'r',
        ("duplicate-id", b"0") => 'd',
        ("move-id", [b'1'..=b'8']) => 'm',
        ("move-id", b"left") => 'L',
        ("move-id", b"right") => 'R',
        ("move-id", b"first") => 'F',
        ("move-id", b"last") => 'E',
        _ => return None,
    };
    let slot = if code.is_ascii_uppercase() { "0" } else { position };
    Some(format!("i{code}{slot}{id}"))
}

pub fn file_tab_confirmed(
    value: &serde_json::Value,
    action: &str,
    id: &str,
    position: &str,
) -> bool {
    let Some(actual) = value["tab_id"].as_str() else {
        return false;
    };
    let Some(slot @ 1..=8) = value["position"].as_u64() else {
        return false;
    };
    if !file_tab_id(actual) || !value["active"].is_boolean() {
        return false;
    }
    match action {
        "focus" if !file_tab_id(id) => {
            let Some(count @ 1..=8) = value["tab_count"].as_u64() else { return false };
            let Some(before @ 1..=8) = value["previous_position"].as_u64() else { return false };
            value["active"] == true && value["selector"] == id && before <= count && slot <= count &&
                match id {
                    "first" => slot == 1,
                    "last" => slot == count,
                    "next" => slot == before % count + 1,
                    "previous" => slot == (before + count - 2) % count + 1,
                    "recent" => slot != before,
                    _ => false,
                }
        }
        "focus" => actual == id && value["active"] == true,
        "pin-id" | "unpin-id" => actual == id && value["pinned"] == (action == "pin-id"),
        "close-id" => actual != id && value["closed_tab_id"] == id && value["active"] == true,
        "duplicate-id" | "reopen-id" => actual != id && value["source_tab_id"] == id && value["active"] == true,
        "move-id" if actual == id && matches!(position, "left" | "right" | "first" | "last") => {
            let Some(count @ 2..=8) = value["tab_count"].as_u64() else { return false };
            let Some(before @ 1..=8) = value["previous_position"].as_u64() else { return false };
            before <= count && slot <= count && before != slot && match position {
                "left" => slot + 1 == before,
                "right" => slot == before + 1,
                "first" => slot == 1,
                _ => slot == count,
            }
        }
        "move-id" => actual == id && position == slot.to_string(),
        _ => false,
    }
}
