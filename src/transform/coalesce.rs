//! 所有路徑只編譯一次。直接借用第一個可用的 JSON 片段，保留原始數值精度。
use super::{RowAction, RowSource, Rows, lookup_optional, pointer_path};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::value::RawValue;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Options {
    pointers: Vec<String>,
    #[serde(default)]
    skip_empty: bool,
    default_json: Option<String>,
    from: Option<RowSource>,
    rows_pointer: Option<String>,
}

// 在按需 MCP 執行來源工具之前驗證整個步驟，避免錯誤設定觸發查詢。
#[derive(Deserialize)]
#[serde(try_from = "Options")]
pub(super) struct Choice {
    source: Option<(RowSource, String)>,
    paths: Vec<Vec<String>>,
    skip_empty: bool,
    fallback: Option<Box<RawValue>>,
}

impl TryFrom<Options> for Choice {
    type Error = anyhow::Error;

    fn try_from(options: Options) -> Result<Self> {
        let Options {
            pointers,
            skip_empty,
            default_json,
            from,
            rows_pointer,
        } = options;
        ensure!(
            from.is_some() || rows_pointer.is_none(),
            "指定 rows_pointer 時須指定 from"
        );
        if let Some(pointer) = &rows_pointer {
            pointer_path(pointer)?;
        }
        ensure!(
            (1..=16).contains(&pointers.len()),
            "請指定 1 至 16 個備選路徑"
        );
        let paths = pointers
            .iter()
            .map(|p| pointer_path(p))
            .collect::<Result<_>>()?;
        let fallback = default_json
            .as_deref()
            .map(serde_json::from_str)
            .transpose()
            .context("default_json 須為有效的 JSON 文字")?;
        Ok(Self {
            source: from.map(|source| (source, rows_pointer.unwrap_or_default())),
            paths,
            skip_empty,
            fallback,
        })
    }
}

impl Choice {
    pub(super) fn apply(mut self, input: &str) -> Result<String> {
        match self.source.take() {
            Some((from, path)) => Rows::scan(input, from, &path, RowAction::Coalesce(self)),
            None => Ok(self.pick(serde_json::from_str(input)?)?.to_owned()),
        }
    }

    pub(super) fn pick<'a>(&'a self, row: &'a RawValue) -> Result<&'a str> {
        for path in &self.paths {
            let Some(raw) = lookup_optional(row, path, true)? else {
                continue;
            };
            if raw == "null" {
                continue;
            }
            if self.skip_empty
                && (raw == "\"\""
                    || (raw.starts_with(['[', '{']) && raw[1..raw.len() - 1].trim().is_empty()))
            {
                continue;
            }
            return Ok(raw);
        }
        self.fallback
            .as_deref()
            .map(RawValue::get)
            .context("沒有可用的備選欄位")
    }
}

// 單一路徑保留 null，只有明確指定 pointers 才啟用備選規則。
// 在解析步驟時編譯路徑，避免逐列重建。
#[derive(Deserialize)]
#[serde(untagged, deny_unknown_fields)]
enum FieldInput {
    Exact {
        pointer: String,
    },
    Alternatives {
        pointers: Vec<String>,
        #[serde(default)]
        skip_empty: bool,
        default_json: Option<String>,
    },
}

#[derive(Deserialize)]
#[serde(try_from = "FieldInput")]
pub(super) enum Selector {
    Exact(Vec<String>),
    Alternatives(Choice),
}

impl TryFrom<FieldInput> for Selector {
    type Error = anyhow::Error;

    fn try_from(input: FieldInput) -> Result<Self> {
        match input {
            FieldInput::Exact { pointer } => Ok(Self::Exact(pointer_path(&pointer)?)),
            FieldInput::Alternatives {
                pointers,
                skip_empty,
                default_json,
            } => Ok(Self::Alternatives(Choice::try_from(Options {
                pointers,
                skip_empty,
                default_json,
                from: None,
                rows_pointer: None,
            })?)),
        }
    }
}

impl Selector {
    pub(super) fn pick<'a>(&'a self, row: &'a RawValue) -> Result<&'a str> {
        match self {
            Self::Exact(path) => super::lookup(row, path),
            Self::Alternatives(choice) => choice.pick(row),
        }
    }
}

#[test]
fn coalesce_preflights_before_reading_input() {
    for step in [
        r#"[{"op":"coalesce","pointers":[]}]"#,
        r#"[{"op":"coalesce","pointers":["/ok","/~invalid"]}]"#,
        r#"[{"op":"coalesce","pointers":["/ok"],"default_json":"bad"}]"#,
        r#"[{"op":"coalesce","pointers":["/ok"],"rows_pointer":"/items"}]"#,
        r#"[{"op":"coalesce","pointers":["/ok"],"from":"array","rows_pointer":"bad"}]"#,
    ] {
        assert!(super::Pipeline::parse(step).is_err(), "{step}");
    }
}
