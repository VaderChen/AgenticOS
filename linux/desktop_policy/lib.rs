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
