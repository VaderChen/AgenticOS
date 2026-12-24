//! 從兩份 JSON 建立可依序套用的操作，所有數值沿用原始字面值。
use super::{OUTPUT_LIMIT, transform};
use anyhow::{Context, Result, ensure};
use serde_json::value::RawValue;
use std::collections::HashMap;
use std::fmt::Write;

type Object<'a> = HashMap<String, &'a RawValue>;
type Array<'a> = Vec<&'a RawValue>;

#[derive(Default)]
struct Patch {
    text: String,
    count: usize,
}

impl Patch {
    fn emit(&mut self, path: &str, op: &str, value: Option<&str>) -> Result<()> {
        ensure!(self.count < 4096, "差異超過 4096 筆");
        if self.count > 0 {
            self.text.push_str(",\n");
        }
        write!(
            self.text,
            r#"{{"op":"{op}","path":{}"#,
            serde_json::to_string(path)?
        )?;
        if let Some(raw) = value {
            write!(self.text, r#","value":{raw}"#)?;
        }
        self.text.push('}');
        self.count += 1;
        ensure!(self.text.len() < OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        Ok(())
    }

    fn walk(&mut self, path: &mut String, a: &str, b: &str) -> Result<()> {
        if a == b {
            return Ok(());
        }
        let base = path.len();
        match (a.as_bytes()[0], b.as_bytes()[0]) {
            (b'{', b'{') => {
                let left: Object = serde_json::from_str(a)?;
                let right: Object = serde_json::from_str(b)?;
                let mut names: Vec<_> = left.keys().chain(right.keys()).collect();
                names.sort_unstable_by(|x, y| x.encode_utf16().cmp(y.encode_utf16()));
                names.dedup();
                for key in names {
                    path.push('/');
                    path.push_str(&key.replace('~', "~0").replace('/', "~1"));
                    match (left.get(key), right.get(key)) {
                        (Some(x), Some(y)) => self.walk(path, x.get(), y.get())?,
                        (None, Some(y)) => self.emit(path, "add", Some(y.get()))?,
                        _ => self.emit(path, "remove", None)?,
                    }
                    path.truncate(base);
                }
            }
            (b'[', b'[') => {
                let left: Array = serde_json::from_str(a)?;
                let right: Array = serde_json::from_str(b)?;
                for (i, y) in right.iter().enumerate() {
                    write!(path, "/{i}")?;
                    if let Some(x) = left.get(i) {
                        self.walk(path, x.get(), y.get())?;
                    } else {
                        self.emit(path, "add", Some(y.get()))?;
                    }
                    path.truncate(base);
                }
                for i in (right.len()..left.len()).rev() {
                    write!(path, "/{i}")?;
                    self.emit(path, "remove", None)?;
                    path.truncate(base);
                }
            }
            (b'"', b'"')
                if serde_json::from_str::<String>(a)? == serde_json::from_str::<String>(b)? => {}
            _ => self.emit(path, "replace", Some(b))?,
        }
        Ok(())
    }
}

pub(crate) fn patch(before: &str, after: &str) -> Result<(String, usize)> {
    let prepare = |text: &str| super::sort::sorted(&transform(text, "compact")?, true);
    let left = prepare(before).context("原始 JSON")?;
    let right = prepare(after).context("目標 JSON")?;
    let mut patch = Patch {
        text: "[".into(),
        count: 0,
    };
    patch.walk(&mut String::new(), &left, &right)?;
    patch.text.push(']');
    Ok((patch.text, patch.count))
}

#[test]
fn preserves_numbers_and_paths() -> Result<()> {
    let (out, n) = patch(
        r#"{"~/":[1,2,3]}"#,
        r#"{"~/":[9007199254740993],"new":1e9999}"#,
    )?;
    assert_eq!(n, 4);
    assert_eq!(
        out,
        r#"[{"op":"add","path":"/new","value":1e9999},
{"op":"replace","path":"/~0~1/0","value":9007199254740993},
{"op":"remove","path":"/~0~1/2"},
{"op":"remove","path":"/~0~1/1"}]"#
    );
    assert_eq!(
        patch(r#"{"a":"\u0062","c":2}"#, r#"{"c":2,"a":"b"}"#)?.0,
        "[]"
    );
    assert!(patch("null", r#"[{"a":1,"\u0061":2}]"#).is_err());
    assert!(patch("[]", &format!("[{}0]", "0,".repeat(4096))).is_err());
    Ok(())
}
