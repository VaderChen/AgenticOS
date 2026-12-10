//! 文字編輯器的行欄格式由終端機與 Agent 共用。
use anyhow::{Result, ensure};
use std::{fmt, str::FromStr};

#[derive(Clone, Copy)]
pub struct EditorLocation {
    pub line: usize,
    pub column: usize,
}

impl FromStr for EditorLocation {
    type Err = anyhow::Error;

    fn from_str(value: &str) -> Result<Self> {
        let (line, column) = value.split_once(':').unwrap_or((value, "1"));
        let number = |part: &str| -> Result<usize> {
            ensure!(
                !part.is_empty() && part.bytes().all(|byte| byte.is_ascii_digit()),
                "請輸入行號或行號:欄號"
            );
            let value = part.parse()?;
            ensure!(
                (1..=65_537).contains(&value),
                "行號或欄號超出文字編輯器上限"
            );
            Ok(value)
        };
        ensure!(value.len() <= 11, "行欄格式過長");
        Ok(Self {
            line: number(line)?,
            column: number(column)?,
        })
    }
}

impl fmt::Display for EditorLocation {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}:{}", self.line, self.column)
    }
}
