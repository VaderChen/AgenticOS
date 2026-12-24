//! 文字編輯器的行欄格式由終端機與 Agent 共用。
use anyhow::{Result, ensure};
use std::{fmt, str::FromStr};

/// 簡報放映的 CLI 與 MCP 共用動作。
pub const SHOW_ACTIONS: [&str; 43] = ["start", "current", "next", "previous", "first", "last", "pause", "resume", "black", "reveal", "loop", "once", "manual", "3s", "5s", "10s", "15s", "30s", "60s", "end", "white", "laser", "pointer", "pen", "undoink", "clearink", "pen-red", "pen-blue", "pen-green", "pen-yellow", "pen-white", "pen-black", "highlighter", "back", "forward", "shuffle", "ordered", "redoink", "bookmark", "unbookmark", "nextmark", "prevmark", "reverse"];

/// 前景編輯器的行操作。命令列驗證和 MCP 選項共用這份清單。
pub const LINE_ACTIONS: [&str; 20] = [
    "join", "delete", "move-up", "move-down", "copy-up", "copy-down",
    "insert-above", "insert-below", "indent", "outdent", "toggle-comment", "trim-end",
    "sort-asc", "sort-desc", "natural-asc", "natural-desc", "reverse", "unique", "undo", "redo",
];

#[derive(Clone, Copy)]
pub struct EditorLocation {
    pub line: usize,
    pub column: usize,
    pub last_line: Option<usize>,
}

impl FromStr for EditorLocation {
    type Err = anyhow::Error;

    fn from_str(value: &str) -> Result<Self> {
        let (line, column) = value.split_once(':').unwrap_or((value, "1"));
        let number = |part: &str| -> Result<usize> {
            ensure!(
                !part.is_empty() && part.bytes().all(|byte| byte.is_ascii_digit()),
                "請輸入行號、行號:欄號或起始行-結束行"
            );
            let value = part.parse()?;
            ensure!(
                (1..=65_537).contains(&value),
                "行號或欄號超出文字編輯器上限"
            );
            Ok(value)
        };
        ensure!(value.len() <= 11, "行欄格式過長");
        if let Some((first, last)) = value.split_once('-') {
            let line = number(first)?;
            let end = number(last)?;
            ensure!(end >= line, "結束行不可小於起始行");
            return Ok(Self {
                line,
                column: 1,
                last_line: Some(end),
            });
        }
        Ok(Self {
            line: number(line)?,
            last_line: None,
            column: number(column)?,
        })
    }
}

impl fmt::Display for EditorLocation {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self.last_line {
            Some(end) => write!(f, "{}-{}", self.line, end),
            None => write!(f, "{}:{}", self.line, self.column),
        }
    }
}

#[test]
fn editor_location_supports_inclusive_lines() {
    for (input, expected) in [
        ("12", "12:1"),
        ("12:9", "12:9"),
        ("008-10", "8-10"),
        ("9-9", "9-9"),
        ("1-65537", "1-65537"),
    ] {
        assert_eq!(
            input.parse::<EditorLocation>().unwrap().to_string(),
            expected
        );
    }
    for bad in [
        "0-1",
        "2-1",
        "2-0",
        "-2",
        "1-",
        "1:2-3",
        "1-2:3",
        "1-2-3",
        "1-65538",
        "1 -2",
        "0000000000-2",
    ] {
        assert!(bad.parse::<EditorLocation>().is_err(), "{bad}");
    }
}
