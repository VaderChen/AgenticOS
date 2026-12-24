//! 純計算結果的條件檢查。路徑、預期值及實際值僅留在本機。
use crate::data::json_tools::schema::{self, Schema, numeric_order};
use serde_json::{Number, Value, json};

pub(super) const LIMIT: usize = 16;
const BYTES: usize = 4096;
const MAX_EACH: usize = 4096;
pub(super) fn capabilities() -> Value {
    json!({"maxItems":LIMIT,"maxBytes":BYTES,"operators":["equals","type","exists","length","lt","lte","gt","gte","contains","schema"],"schema":schema::capabilities(),
           "each":{"pointer":"JSON Pointer","maxItems":MAX_EACH,"requireNonEmpty":true},"requiresCheckValues":true})
}

pub(super) struct Expect<'a> {
    path: &'a str,
    each: Option<&'a str>,
    test: Test<'a>,
}
enum Test<'a> {
    Schema(Schema<'a>),
    Equals(&'a Value),
    Contains(&'a Value),
    Type(&'a str),
    Exists(bool),
    Length(u64),
    Bound {
        limit: &'a Number,
        lower: bool,
        inclusive: bool,
    },
}
fn parse_one(item: &Value) -> Result<Expect<'_>, &'static str> {
    let spec = item.as_object().ok_or("expected_object")?;
    let path = spec
        .get("pointer")
        .and_then(Value::as_str)
        .ok_or("invalid_pointer")?;
    if crate::tool_result::validate_pointer(path).is_err() || path.matches('/').count() > 32 {
        return Err("invalid_pointer");
    }
    let each = match spec.get("each") {
        None => None,
        Some(Value::String(p))
            if crate::tool_result::validate_pointer(p).is_ok() && p.matches('/').count() <= 32 =>
        {
            Some(p.as_str())
        }
        _ => return Err("invalid_each"),
    };
    if spec.len() != 2 + usize::from(each.is_some()) {
        return Err("expected_one_operator");
    }
    let test = if let Some(v) = spec.get("schema") {
        Test::Schema(Schema::new(v).map_err(|_| "invalid_schema")?)
    } else if let Some(v) = spec.get("equals") {
        Test::Equals(v)
    } else if let Some(v) = spec.get("contains") {
        Test::Contains(v)
    } else if let Some(v) = spec.get("exists") {
        Test::Exists(v.as_bool().ok_or("invalid_exists")?)
    } else if let Some(v) = spec.get("length") {
        Test::Length(v.as_u64().ok_or("invalid_length")?)
    } else if let Some(op) = ["lt", "lte", "gt", "gte"]
        .into_iter()
        .find(|op| spec.contains_key(*op))
    {
        Test::Bound {
            limit: spec[op].as_number().ok_or("invalid_bound")?,
            lower: op.starts_with('g'),
            inclusive: op.ends_with('e'),
        }
    } else if let Some(v) = spec.get("type") {
        match v.as_str() {
            Some(t @ ("null" | "boolean" | "number" | "string" | "array" | "object")) => {
                Test::Type(t)
            }
            _ => return Err("invalid_type"),
        }
    } else {
        return Err("unknown_operator");
    };
    Ok(Expect { path, each, test })
}
pub(super) fn parse(spec: &Value) -> Result<Vec<Expect<'_>>, Value> {
    let list = spec
        .as_array()
        .ok_or_else(|| json!({"reason":"expected_array"}))?;
    if !(1..=LIMIT).contains(&list.len()) {
        return Err(json!({"reason":"expect_count","min":1,"max":LIMIT}));
    }
    if crate::tool_result::bounded_json_size(spec, BYTES).is_none() {
        return Err(json!({"reason":"too_large","max_bytes":BYTES}));
    }
    let mut issues = Vec::new();
    let mut checks = Vec::with_capacity(list.len());
    for (index, item) in list.iter().enumerate() {
        match parse_one(item) {
            Ok(check) => checks.push(check),
            Err(reason) => issues.push(json!({"index":index,"reason":reason})),
        }
    }
    if issues.is_empty() {
        Ok(checks)
    } else {
        Err(json!({"reason":"invalid_expectations","details":issues}))
    }
}
fn kind(value: &Value) -> &'static str {
    match value {
        Value::Null => "null",
        Value::Bool(_) => "boolean",
        Value::Number(_) => "number",
        Value::String(_) => "string",
        Value::Array(_) => "array",
        Value::Object(_) => "object",
    }
}
impl Expect<'_> {
    fn failure(
        &self,
        actual: Option<&Value>,
        budget: Option<&mut schema::MatchBudget>,
    ) -> Option<&'static str> {
        if let Test::Exists(wanted) = self.test {
            return (actual.is_some() != wanted).then_some(if wanted {
                "missing"
            } else {
                "unexpected"
            });
        }
        let Some(actual) = actual else {
            return Some("missing");
        };
        match self.test {
            Test::Schema(ref schema) => {
                match budget.map_or_else(|| schema.matches(actual), |b| b.matches(schema, actual)) {
                    Ok(true) => None,
                    Ok(false) => Some("schema_mismatch"),
                    Err(_) => Some("schema_limit"),
                }
            }
            Test::Equals(wanted) => (actual != wanted).then_some("value_mismatch"),
            Test::Contains(wanted) => match actual {
                Value::Array(a) => (!a.contains(wanted)).then_some("not_contained"),
                Value::String(s) => match wanted.as_str() {
                    Some(part) => (!s.contains(part)).then_some("not_contained"),
                    None => Some("type_mismatch"),
                },
                _ => Some("not_searchable"),
            },
            Test::Type(wanted) => (kind(actual) != wanted).then_some("type_mismatch"),
            Test::Bound {
                limit,
                lower,
                inclusive,
            } => {
                let Some(number) = actual.as_number() else {
                    return Some("not_number");
                };
                let order = numeric_order(number, limit);
                let valid = if order.is_eq() {
                    inclusive
                } else {
                    order.is_gt() == lower
                };
                (!valid).then_some(if lower {
                    "lower_bound_failed"
                } else {
                    "upper_bound_failed"
                })
            }
            Test::Length(wanted) => {
                let count = match actual {
                    Value::Array(a) => a.len(),
                    Value::Object(o) => o.len(),
                    Value::String(s) => s.chars().count(),
                    _ => return Some("no_length"),
                };
                (count as u64 != wanted).then_some("length_mismatch")
            }
            Test::Exists(_) => unreachable!(),
        }
    }
    // 逐筆檢查不建立投影陣列，錯誤只回報第一筆失敗的相對位置。
    pub(super) fn check(
        &self,
        index: usize,
        result: &Value,
        mut budget: Option<&mut schema::MatchBudget>,
    ) -> Option<Value> {
        let actual = result.pointer(self.path);
        let issue = |reason: &str| json!({"index":index,"reason":reason});
        let Some(path) = self.each else {
            return self.failure(actual, budget).map(issue);
        };
        let Some(Value::Array(rows)) = actual else {
            return Some(issue(if actual.is_none() {
                "missing"
            } else {
                "not_array"
            }));
        };
        if rows.is_empty() || rows.len() > MAX_EACH {
            return Some(issue(if rows.is_empty() {
                "empty_array"
            } else {
                "too_many_items"
            }));
        }
        rows.iter().enumerate().find_map(|(item, row)| {
            self.failure(row.pointer(path), budget.as_deref_mut())
                .map(|reason| json!({"index":index,"item_index":item,"reason":reason}))
        })
    }
}
pub(super) fn verify(result: &Value, checks: &[Expect<'_>]) -> Value {
    if checks.is_empty() {
        return json!({"status":"valid"});
    }
    let failed: Vec<_> = checks
        .iter()
        .enumerate()
        .filter_map(|(index, c)| c.check(index, result, None))
        .collect();
    if failed.is_empty() {
        json!({"status":"valid","expectations_checked":checks.len()})
    } else {
        json!({"status":"expectation_failed","expectations_checked":checks.len(),"failures":failed})
    }
}
