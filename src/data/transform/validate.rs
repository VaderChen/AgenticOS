//! 僅核對不依賴工具回傳值的設定。正式派送和預檢均在建立 Pipeline 時執行。
use super::{Field, Operand, Step, check_path, setting, text_lines};
use crate::{data::codec, data::json_tools, data::table_tools};
use anyhow::{Result, ensure};

fn columns(fields: &[Field]) -> Result<()> {
    ensure!((1..=16).contains(&fields.len()), "請指定 1 到 16 個欄位");
    for (i, field) in fields.iter().enumerate() {
        ensure!(!field.name.trim().is_empty(), "輸出欄名不可空白");
        ensure!(
            !fields[..i].iter().any(|f| f.name == field.name),
            "輸出欄名不可重複"
        );
    }
    Ok(())
}

fn table_format(format: &str) -> Result<()> {
    ensure!(table_tools::FORMATS.contains(&format), "不支援此表格格式");
    Ok(())
}

impl Step {
    pub(super) fn validate(&self) -> Result<()> {
        use Step::*;
        match self {
            Select { pointer } => setting("pointer", check_path(pointer))?,
            Lines(lines) => lines.validate()?,
            Slice(slice) => slice.validate()?,
            TextLines { mode } => ensure!(
                text_lines::MODES.contains(&mode.as_str()),
                super::InvalidSetting("mode", "不支援此文字整理模式".into())
            ),
            Rank {
                limit,
                group_pointer,
                rows_pointer,
                pointer,
                ..
            } => {
                ensure!(
                    (1..=4096).contains(limit),
                    super::InvalidSetting("limit", "排名筆數須介於 1 到 4096".into())
                );
                setting("rows_pointer", check_path(rows_pointer))?;
                setting("pointer", check_path(pointer))?;
                if let Some(path) = group_pointer {
                    setting("group_pointer", check_path(path))?;
                }
            }
            Filter {
                rows_pointer,
                pointer,
                test,
                value,
                ..
            } => {
                setting("rows_pointer", check_path(rows_pointer))?;
                setting("pointer", check_path(pointer))?;
                setting("value", test.number(value))?;
            }
            Pluck {
                rows_pointer,
                pointer,
                ..
            } => {
                setting("rows_pointer", check_path(rows_pointer))?;
                setting("pointer", check_path(pointer))?;
            }
            Project {
                rows_pointer,
                fields,
                ..
            }
            | Dedup {
                rows_pointer,
                fields,
                ..
            } => {
                setting("rows_pointer", check_path(rows_pointer))?;
                setting("fields", columns(fields))?;
            }
            GroupCount {
                rows_pointer,
                fields,
                include_rows,
                distinct_pointer,
                stats_pointer,
                ..
            } => {
                setting("rows_pointer", check_path(rows_pointer))?;
                setting("fields", columns(fields))?;
                if let Some(path) = stats_pointer {
                    setting("stats_pointer", check_path(path))?;
                    ensure!(
                        fields.iter().all(|field| field.name != "stats"),
                        super::InvalidSetting("fields", "統計數值時分組欄名不可使用 stats".into())
                    );
                }
                if let Some(path) = distinct_pointer {
                    setting("distinct_pointer", check_path(path))?;
                }
                for field in fields {
                    ensure!(
                        field.name != "count",
                        super::InvalidSetting("fields", "分組欄名不可使用 count".into())
                    );
                    ensure!(
                        !include_rows || field.name != "rows",
                        super::InvalidSetting("fields", "保留明細時分組欄名不可使用 rows".into())
                    );
                    ensure!(
                        distinct_pointer.is_none() || field.name != "distinct_count",
                        super::InvalidSetting(
                            "fields",
                            "統計不同值時分組欄名不可使用 distinct_count".into()
                        )
                    );
                }
            }
            Json { mode } => ensure!(
                json_tools::MODES.contains(&mode.as_str()),
                super::InvalidSetting("mode", "不支援此 JSON 模式".into())
            ),
            Codec { from, to } => {
                for (key, value) in [("from", from), ("to", to)] {
                    ensure!(
                        codec::FORMATS.contains(&value.as_str()),
                        super::InvalidSetting(key, "不支援此編解碼格式".into())
                    );
                }
            }
            Table { from, to, action } => {
                setting("from", table_format(from))?;
                setting("to", table_format(to))?;
                ensure!(
                    table_tools::ACTIONS.contains(&action.as_str()),
                    super::InvalidSetting("action", "不支援此表格操作".into())
                );
            }
            TableMask { policy } => setting("policy", policy.validate())?,
            TableQuery { from, to, .. } => {
                setting("from", table_format(from))?;
                setting("to", table_format(to))?;
            }
            TableJoin {
                from,
                to,
                lookup_format,
                ..
            } => {
                setting("from", table_format(from))?;
                setting("to", table_format(to))?;
                setting("lookup_format", table_format(lookup_format))?;
            }
            JsonSet { mode, .. } => ensure!(
                json_tools::SET_MODES.contains(&mode.as_str()),
                super::InvalidSetting("mode", "不支援此集合運算".into())
            ),
            _ => {}
        }
        Ok(())
    }
}

pub(super) fn operands(pointer: Option<&str>, other: &Operand) -> Result<()> {
    if let Some(path) = pointer {
        check_path(path)?;
    }
    if let Operand::Field { pointer, .. } = other {
        check_path(pointer)?;
    }
    Ok(())
}
