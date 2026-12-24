//! 原生桌面共用的配置規則。所有座標均為客體的邏輯像素。
#![cfg_attr(not(test), no_std)]
#[path = "../../kernel/messages.rs"]
mod messages;
mod network;
mod widgets;
mod windows;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Rect {
    x: i32,
    y: i32,
    w: i32,
    h: i32,
}

#[path = "../../src/desktop/media_speed/time.rs"]
mod media_time;

/// # Safety
/// data 必須指向至少 len 個可讀位元組。
#[unsafe(no_mangle)]
pub unsafe extern "C" fn desktop_parse_timecode(data: *const u8, len: usize) -> i64 {
    if data.is_null() || len > 16 {
        return -1;
    }
    media_time::parse_timecode_bytes(unsafe { core::slice::from_raw_parts(data, len) })
        .map_or(-1, i64::from)
}

#[path = "../../src/desktop/single_line.rs"]
mod single_line;
#[path = "../../src/desktop/terminal_draft.rs"]
mod terminal_draft;

/// # Safety
/// data 必須指向至少 len 個可讀位元組。
#[unsafe(no_mangle)]
pub unsafe extern "C" fn desktop_valid_terminal_draft(data: *const u8, len: usize) -> bool {
    !data.is_null() && len <= 1024 &&
        terminal_draft::valid(unsafe { core::slice::from_raw_parts(data, len) })
}

#[path = "../../src/desktop/workspace_name.rs"]
mod workspace_name;

/// # Safety
/// data 必須指向至少 len 個可讀位元組。
#[unsafe(no_mangle)]
pub unsafe extern "C" fn desktop_valid_workspace_name(data: *const u8, len: usize) -> bool {
    !data.is_null() && len <= workspace_name::MAX_BYTES &&
        workspace_name::valid(unsafe { core::slice::from_raw_parts(data, len) })
}
