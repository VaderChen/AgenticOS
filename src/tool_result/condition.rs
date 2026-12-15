//! 計畫驗收與工具紀錄篩選共用同一套純量比較規則。
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Number, Value};
use std::cmp::Ordering;

#[derive(Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum CheckOperator {
    Eq,
    Ne,
    Gt,
    Lt,
    Gte,
    Lte,
}

fn integer(value: &Number) -> Option<i128> {
    value
        .as_i64()
        .map(i128::from)
        .or_else(|| value.as_u64().map(i128::from))
}

fn compare_numbers(left: &Number, right: &Number) -> Option<Ordering> {
    if let (Some(left), Some(right)) = (integer(left), integer(right)) {
        return Some(left.cmp(&right));
    }
    // 整數轉成浮點數時，只有可精確表示的範圍可以安全地和小數比較。
    let decimal = |number: &Number| {
        if integer(number).is_some_and(|value| value.abs() > (1_i128 << 53)) {
            None
        } else {
            number.as_f64()
        }
    };
    decimal(left)?.partial_cmp(&decimal(right)?)
}

impl CheckOperator {
    pub(crate) fn accepts(self, actual: &Value, expected: &Value) -> bool {
        match (actual.as_number(), expected.as_number()) {
            (Some(actual), Some(expected)) => {
                let Some(order) = compare_numbers(actual, expected) else {
                    return false;
                };
                match self {
                    CheckOperator::Eq => order.is_eq(),
                    CheckOperator::Ne => !order.is_eq(),
                    CheckOperator::Gt => order.is_gt(),
                    CheckOperator::Lt => order.is_lt(),
                    CheckOperator::Gte => !order.is_lt(),
                    CheckOperator::Lte => !order.is_gt(),
                }
            }
            // 不同型別或未知值不能當成「不等於」的成功證據。
            _ if (actual.is_boolean() && expected.is_boolean())
                || (actual.is_string() && expected.is_string()) =>
            {
                match self {
                    CheckOperator::Eq => actual == expected,
                    CheckOperator::Ne => actual != expected,
                    _ => false,
                }
            }
            _ => false,
        }
    }
}

pub(super) enum Condition {
    Exact(Value),
    Compare(CheckOperator, Value),
    Contains(String),
}

impl Condition {
    pub(super) fn parse(text: &str) -> Result<Self> {
        use CheckOperator::*;
        ensure!(
            text.len() <= super::FIELD_VALUE_BYTES,
            "比對條件最多 {} 位元組",
            super::FIELD_VALUE_BYTES
        );
        let text = text.trim_start_matches([' ', '\n', '\r', '\t']);
        // 運算符不是合法 JSON 開頭。原有 JSON 值（包括內含運算符的字串）仍精確比對。
        if let Some(raw) = text.strip_prefix('~') {
            let fragment: String = serde_json::from_str(raw).context("包含條件須使用 JSON 字串")?;
            ensure!(!fragment.is_empty(), "搜尋片段不可為空");
            return Ok(Self::Contains(fragment));
        }
        for (prefix, op) in [(">=", Gte), ("<=", Lte), ("!=", Ne), (">", Gt), ("<", Lt)] {
            if let Some(raw) = text.strip_prefix(prefix) {
                let value: Value =
                    serde_json::from_str(raw).context("比對條件缺少有效的 JSON 值")?;
                ensure!(
                    value.is_number() || (op == Ne && (value.is_string() || value.is_boolean())),
                    "大小比較只接受數字，不等於也可比較文字與布林值"
                );
                return Ok(Self::Compare(op, value));
            }
        }
        Ok(Self::Exact(
            serde_json::from_str(text).context("比對值須為有效的 JSON")?,
        ))
    }

    pub(super) fn matches(&self, actual: &Value) -> bool {
        match self {
            Self::Exact(value) => value == actual,
            Self::Compare(op, value) => op.accepts(actual, value),
            Self::Contains(fragment) => actual.as_str().is_some_and(|s| s.contains(fragment)),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn history_condition_distinguishes_thresholds_and_literals() -> Result<()> {
        for (input, yes, no) in [
            (">=80", json!(80), json!("80")),
            (" > 80", json!(80.01), json!(80)),
            ("<-1.5", json!(-2), json!(-1.5)),
            ("<= 0", json!(0.0), Value::Null),
            ("!=false", json!(true), json!("true")),
            ("!=\"ok\"", json!("failed"), Value::Null),
            ("!=0", json!(1), json!(0.0)),
            (
                ">9007199254740992",
                json!(9007199254740993u64),
                json!(9007199254740992u64),
            ),
            (r#"~"字\u6bb5""#, json!("包含字段"), json!(["字段"])),
            (r#"~"OOM""#, json!("GPU OOM"), json!("oom")),
            (r#"">=80""#, json!(">=80"), json!(90)),
            (r#"{"x":1}"#, json!({"x":1}), json!({"x":1,"y":2})),
        ] {
            let condition = Condition::parse(input)?;
            assert!(condition.matches(&yes), "{input}");
            assert!(!condition.matches(&no), "{input}");
        }
        for invalid in [
            "", ">", ">false", "!=null", "!=[]", "<\"8\"", "~\"\"", "~42", "=>2",
        ] {
            assert!(Condition::parse(invalid).is_err(), "{invalid}");
        }
        assert!(!Condition::parse(">1.5")?.matches(&json!(u64::MAX)));
        Ok(())
    }
}
