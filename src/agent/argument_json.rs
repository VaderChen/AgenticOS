//! 只檢查工具明訂的內嵌 JSON，不讀檔、不啟動目標，也不將解析器原文帶入對話。
use super::Tool;
use serde::{Deserialize, Serialize};

// 預檢只保留各層物件的鍵，避免建立整棵值樹或讓後面的同名欄位覆寫前面的值。
#[derive(PartialEq)]
enum Shape {
    Object { operation: bool, revision: bool },
    Array,
    String { nonempty: bool },
    Scalar,
}

impl<'de> Deserialize<'de> for Shape {
    fn deserialize<D: serde::Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        deserializer.deserialize_any(ShapeVisitor)
    }
}

struct ShapeVisitor;

impl<'de> serde::de::Visitor<'de> for ShapeVisitor {
    type Value = Shape;

    fn expecting(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("JSON 值")
    }

    fn visit_map<M: serde::de::MapAccess<'de>>(self, mut map: M) -> Result<Shape, M::Error> {
        let mut keys = std::collections::HashSet::new();
        let mut revision = false;
        while let Some(key) = map.next_key::<String>()? {
            let is_revision = key == "revision";
            if !keys.insert(key) {
                return Err(serde::de::Error::custom("duplicate_key"));
            }
            let value = map.next_value::<Shape>()?;
            if is_revision {
                revision = matches!(value, Shape::String { nonempty: true });
            }
        }
        Ok(Shape::Object {
            operation: keys.contains("op"),
            revision,
        })
    }

    fn visit_seq<S: serde::de::SeqAccess<'de>>(self, mut seq: S) -> Result<Shape, S::Error> {
        while seq.next_element::<Shape>()?.is_some() {}
        Ok(Shape::Array)
    }

    fn visit_str<E>(self, value: &str) -> Result<Shape, E> {
        Ok(Shape::String {
            nonempty: !value.trim().is_empty(),
        })
    }

    fn visit_unit<E>(self) -> Result<Shape, E> {
        Ok(Shape::Scalar)
    }

    fn visit_bool<E>(self, _: bool) -> Result<Shape, E> {
        Ok(Shape::Scalar)
    }

    fn visit_u64<E>(self, _: u64) -> Result<Shape, E> {
        Ok(Shape::Scalar)
    }

    fn visit_i64<E>(self, _: i64) -> Result<Shape, E> {
        Ok(Shape::Scalar)
    }

    fn visit_f64<E>(self, _: f64) -> Result<Shape, E> {
        Ok(Shape::Scalar)
    }
}

#[derive(Clone, Copy)]
pub(super) enum Format {
    Object,
    Flow,
    Workspace { require_revision: bool },
    Office,
    Timesheet,
}

impl Format {
    pub(super) fn for_field(tool: &Tool, key: &str) -> Option<Self> {
        if tool.id() == ("desktop", "calculate_flow") && key == "request" {
            return Some(Self::Flow);
        }
        if tool.namespace != "cli" || key != "request" {
            return None;
        }
        if let Some(operation) = crate::workspace::daily_workspace::operation(tool.name()) {
            return Some(Self::Workspace { require_revision: operation.requires_revision() });
        }
        Some(match tool.name() {
            "timesheet_total" => Self::Timesheet,
            "office_read" | "office_save" | "office_update" | "office_pdf" | "spreadsheet_read"
            | "spreadsheet_save" | "spreadsheet_update" | "spreadsheet_pdf" => Self::Office,
            "mail_draft_link"
            | "desktop_mail_compose"
            | "rea_disassemble"
            | "regex_test"
            | "compare_lists"
            | "meal_plan"
            | "recipe_scale"
            | "percentage_calc"
            | "weighted_average"
            | "compare_unit_prices"
            | "trip_cost"
            | "disk_allocation"
            | "restock"
            | "expense_claim"
            | "sales_quote"
            | "team_plan"
            | "decision_matrix"
            | "shift_plan"
            | "purchase_plan"
            | "print_plan"
            | "tool_profile"
            | "local_ai_tokens"
            | "context_preview"
            | "usage_report"
            | "project_schedule"
            | "frame_report"
            | "budget_report" | "aging_report" | "reconcile_report" | "output_check" | "output_eval" | "env_compare" | "schema_migration" | "junit_report" | "test_stability" | "table_stack" | "trace_report" | "har_report" | "coverage_report" | "table_profile" | "cashflow_report" | "subscription_calendar" | "storage_report"
            | "mail_merge"
            | "table_compare"
            | "inference_report"
            | "log_query"
            | "compare_versions"
            | "raid_capacity"
            | "batch_plan"
            | "energy_cost"
            | "url_inspect"
            | "xml_inspect"
            | "table_mask"
            | "meeting_windows"
            | "meeting_poll"
            | "split_bill"
            | "workday_calc"
            | "document_read"
            | "document_create"
            | "document_update"
            | "local_image_generate"
            | "host_image_export"
            | "host_rename_preview"
            | "host_rename_apply"
            | "host_git_status_filter"
            | "host_git_history_filter"
            | "host_git_blame"
            | "host_git_file_history"
            | "host_git_diff" => Self::Object,
            _ => return None,
        })
    }

    pub(super) fn description(self) -> &'static str {
        match self {
            Self::Object => "將 JSON 物件序列化一次，傳入字串。",
            Self::Flow => "將流程 JSON 物件序列化一次，傳入字串。請勿重複欄位，長編號請用字串。",
            Self::Workspace { require_revision: false } => {
                "傳入 JSON 物件字串，省略頂層 op。續頁時沿用查詢的 revision。"
            }
            Self::Workspace { require_revision: true } => {
                "傳入 JSON 物件字串，省略頂層 op，必須包含查詢取得的 revision 字串。"
            }
            Self::Office => "傳入 JSON 物件字串，空字串沿用預設參數。",
            Self::Timesheet => "傳入 TSV 文字、班次 JSON 陣列字串或報表 JSON 物件字串。",
        }
    }

    pub(super) fn issue(self, raw: &str) -> Option<Issue> {
        match self {
            Self::Office if raw.is_empty() => return None,
            Self::Timesheet if !raw.trim_start().starts_with(['{', '[']) => return None,
            _ => {}
        }
        match serde_json::from_str::<Shape>(raw) {
            Ok(Shape::Object {
                operation: true, ..
            }) if matches!(self, Self::Workspace { .. }) => Some(Issue::ReservedOperation),
            Ok(Shape::Object {
                revision: false, ..
            }) if matches!(self, Self::Workspace { require_revision: true }) => Some(Issue::RevisionRequired),
            Ok(Shape::Object { .. }) if matches!(self, Self::Flow) => {
                crate::data::json_tools::schema::exact_numbers(raw)
                    .err()
                    .map(|_| Issue::NumberPrecision)
            }
            Ok(Shape::Object { .. }) => None,
            Ok(Shape::Array) if matches!(self, Self::Timesheet) => None,
            Ok(Shape::String { .. }) => Some(Issue::StringInsteadOfObject),
            Ok(_) => Some(Issue::ExpectedObject),
            // 所有合法 JSON 型別都有對應的訪問方法，唯一的資料錯誤是重複鍵。
            Err(error) if error.is_data() => Some(Issue::DuplicateKey {
                line: error.line(),
                column: error.column(),
            }),
            Err(error) => Some(Issue::InvalidSyntax {
                line: error.line(),
                column: error.column(),
            }),
        }
    }
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(tag = "reason", rename_all = "snake_case")]
pub(super) enum Issue {
    DuplicateKey { line: usize, column: usize },
    InvalidSyntax { line: usize, column: usize },
    ReservedOperation,
    RevisionRequired,
    ExpectedObject,
    StringInsteadOfObject,
    NumberPrecision,
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::collections::BTreeMap;

    #[test]
    fn workspace_operations_are_fixed_before_dispatch() {
        for name in [
            "shopping_query", "shopping_list_create", "shopping_list_update", "shopping_list_delete", "shopping_add", "shopping_update", "shopping_mark", "shopping_delete",
            "packing_query", "packing_trip_create", "packing_trip_update", "packing_trip_delete", "packing_add", "packing_update", "packing_mark", "packing_delete",
            "occasion_query", "occasion_create", "occasion_update", "occasion_delete",
            "habit_query", "habit_create", "habit_mark", "habit_update", "habit_delete",
            "daybook_query", "lending_query", "lending_history", "lending_create", "lending_update", "lending_return", "lending_undo_return", "lending_delete",
            "inventory_query", "inventory_create", "inventory_update", "inventory_count_preview", "inventory_count", "inventory_pick", "inventory_withdraw", "inventory_delete",
            "task_query", "task_create", "task_update", "task_delete",
            "contacts_query",
            "calendar_query",
            "calendar_availability",
            "calendar_import_preview",
            "calendar_import",
            "contacts_create",
            "contacts_update",
            "contacts_delete",
            "contacts_merge_preview",
            "contacts_merge",
            "calendar_create",
            "calendar_update",
            "calendar_delete",
        ] {
            let tool = Tool::new("cli", name, "", &["request"]);
            let format = Format::for_field(&tool, "request").unwrap();
            assert!(matches!(
                format.issue(r#"{"o\u0070":"private"}"#),
                Some(Issue::ReservedOperation)
            ));
            assert!(
                format
                    .issue(r#"{"revision":"v","nested":{"op":"ok"}}"#)
                    .is_none()
            );
            let require_revision = !matches!(
                name,
                "shopping_query" | "packing_query" | "occasion_query" | "habit_query" | "daybook_query" | "lending_query" | "inventory_query" | "task_query" | "contacts_query"
                    | "calendar_query" | "calendar_availability" | "calendar_import_preview"
            );
            for raw in [
                r#"{"revision":" "}"#,
                r#"{"revision":1}"#,
                r#"{"nested":{"revision":"v"}}"#,
            ] {
                assert_eq!(
                    matches!(format.issue(raw), Some(Issue::RevisionRequired)),
                    require_revision
                );
            }
        }
        assert!(Format::Object.issue(r#"{"op":"ok"}"#).is_none());
    }

    #[test]
    fn embedded_json_preserves_non_json_paths_and_scopes() {
        let accepts = |ns, name, text: &str| {
            Tool::new(ns, name, "", &["request"])
                .accepts(&BTreeMap::from([("request".into(), text.to_owned())]))
        };
        assert!(accepts("system", "calendar_create", "raw"));
        assert!(accepts(
            "cli",
            "timesheet_total",
            "2026-12-16\t09:00\t17:00"
        ));
        assert!(accepts("cli", "timesheet_total", " [] "));
        assert!(accepts(
            "cli",
            "timesheet_total",
            r#"[{"x":1},{"x":[null,true,-2,1.5,"a"]}]"#
        ));
        assert!(!accepts(
            "cli",
            "timesheet_total",
            r#"[{"x":1,"\u0078":2}]"#
        ));
        assert!(!accepts("cli", "document_update", r#"{"a":1,"a":2}"#));
        assert!(!accepts("cli", "timesheet_total", " [{"));
        assert!(accepts("cli", "spreadsheet_read", ""));
        assert!(accepts("cli", "office_read", ""));
        assert!(!accepts("cli", "calendar_create", ""));
        assert!(!accepts("cli", "document_update", "null"));
        assert!(!accepts("cli", "host_rename_apply", "{} {}"));
        for tool in super::super::cli::tools() {
            if tool.params.contains_key("request") {
                assert!(
                    Format::for_field(tool, "request").is_some(),
                    "請核對 {} 的輸入格式",
                    tool.name()
                );
            }
        }
    }

    #[test]
    fn embedded_json_diagnostics_are_structured_and_private() {
        let tool = Tool::new("cli", "workday_calc", "", &["request"]);
        for (raw, reason) in [
            ("{\n  \"confidential\":}", "invalid_syntax"),
            (
                r#"{"list":[{"confidential":1,"confidentia\u006c":2}]}"#,
                "duplicate_key",
            ),
            ("[1]", "expected_object"),
            (r#""{\"confidential\":1}""#, "string_instead_of_object"),
        ] {
            let args = BTreeMap::from([("request".into(), raw.into())]);
            assert!(!tool.accepts(&args));
            let report = json!(tool.argument_issues(&args));
            assert!(!report.to_string().contains("confidential"));
            let value = &report["invalid_json"]["request"];
            assert_eq!(value["reason"], reason);
            if reason == "invalid_syntax" {
                assert_eq!(value["line"], 2);
                assert!(value["column"].as_u64().unwrap() > 1);
            }
        }
    }
}
