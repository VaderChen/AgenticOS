//! 保留原始列內容，不把整份工具結果解成 JSON 樹。
use super::{scalar, pointer_path};
use crate::data::table_tools::{Decimal, decimal};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::value::RawValue;

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
pub(super) enum Test {
    Eq,
    Ne,
    Contains,
    StartsWith,
    EndsWith,
    NumEq,
    NumNe,
    Gt,
    Gte,
    Lt,
    Lte,
}

pub(super) struct Predicate {
    path: Vec<String>,
    test: Test,
    value: String,
    number: Option<Decimal>,
}

impl Test {
    pub(super) fn number(&self, value: &str) -> Result<Option<Decimal>> {
        use Test::*;
        Ok(match self {
            Eq | Ne => None,
            Contains | StartsWith | EndsWith => {
                ensure!(!value.is_empty(), "搜尋文字不可為空");
                None
            }
            _ => Some(decimal(value).context("篩選值須為十進位數字，不支援指數")?),
        })
    }
}

impl Predicate {
    pub(super) fn new(pointer: &str, test: Test, value: String) -> Result<Self> {
        let number = test.number(&value)?;
        Ok(Self {
            path: pointer_path(pointer)?,
            test,
            value,
            number,
        })
    }

    pub(super) fn matches(&self, row: &RawValue) -> Result<bool> {
        use Test::*;
        let field = scalar(row, &self.path)?;
        let compare = || -> Result<std::cmp::Ordering> {
            let n = decimal(&field).context("欄位須為十進位數字，不支援指數")?;
            Ok(n.cmp(self.number.as_ref().context("缺少數值條件")?))
        };
        Ok(match self.test {
            Eq => field == self.value,
            Ne => field != self.value,
            Contains => field.contains(&self.value),
            StartsWith => field.starts_with(&self.value),
            EndsWith => field.ends_with(&self.value),
            NumEq => compare()?.is_eq(),
            NumNe => compare()?.is_ne(),
            Gt => compare()?.is_gt(),
            Gte => compare()?.is_ge(),
            Lt => compare()?.is_lt(),
            Lte => compare()?.is_le(),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::super::run;
    use anyhow::Result;

    #[test]
    fn filter_keeps_raw_rows_and_exact_decimal_order() -> Result<()> {
        let input = r#"{"rows":[{"a/b":-2},{"a/b":9007199254740992},{"a/b":9007199254740993.0001,"x":1e200}]}"#;
        let steps = r#"[{"op":"filter","rows_pointer":"/rows","pointer":"/a~1b","test":"gt","value":"9007199254740993"}]"#;
        assert_eq!(
            run(input, steps)?,
            r#"[{"a/b":9007199254740993.0001,"x":1e200}]"#
        );
        let lines = "{\"rows\":[{\"a/b\":1}]}\n\n".to_owned() + input;
        let jsonl = steps.replace("\"test\"", "\"from\":\"jsonl\",\"test\"");
        assert_eq!(run(&lines, &jsonl)?, run(input, steps)?);
        Ok(())
    }

    #[test]
    fn filter_rejects_missing_ambiguous_and_invalid_inputs() {
        let step = r#"[{"op":"filter","pointer":"/a","test":"gte","value":"0"}]"#;
        for input in [
            r#"[{"a":1},{}]"#,
            r#"[{"a":1,"a":1}]"#,
            r#"[{"a":{}}]"#,
            r#"[{"a":null}]"#,
            r#"[{"a":1e2}]"#,
            r#"[{"a":2}] trailing"#,
        ] {
            assert!(run(input, step).is_err(), "{input}");
        }
        for invalid in [
            step.replace("gte", "unknown"),
            step.replace("/a", "bad"),
            step.replace("\"0\"", "0"),
            step.replace("\"0\"", "\"NaN\""),
        ] {
            assert!(run("[]", &invalid).is_err());
        }
    }
}
