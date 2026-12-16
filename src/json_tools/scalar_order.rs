//! 以數字的符號、最高位次、有效數字比較。輸出使用原詞元，保留等值資料的順序。
use super::append_document;
use anyhow::{Result, bail};
use std::{borrow::Cow, cmp::Ordering};

pub(super) struct Number<'a> {
    sign: i8,
    digits: Cow<'a, str>,
    shift: i64,
    exponent: &'a str,
}

impl<'a> Number<'a> {
    // 僅接收已驗證的 JSON 數字。
    pub(super) fn new(raw: &'a str) -> Self {
        let (base, exponent) = raw.split_once(['e', 'E']).unwrap_or((raw, ""));
        let fraction = base.split_once('.').map_or(0, |(_, digits)| digits.len());
        let base = base.trim_start_matches('-');
        if fraction == 0 {
            return Self {
                sign: if base == "0" {
                    0
                } else if raw.starts_with('-') {
                    -1
                } else {
                    1
                },
                digits: Cow::Borrowed(base.trim_end_matches('0')),
                shift: base.len() as i64,
                exponent,
            };
        }
        let digits = base.replace('.', "");
        let significant = digits.trim_start_matches('0');
        let sign = if significant.is_empty() {
            0
        } else if raw.starts_with('-') {
            -1
        } else {
            1
        };
        Self {
            sign,
            shift: significant.len() as i64 - fraction as i64,
            digits: Cow::Owned(significant.trim_end_matches('0').to_owned()),
            exponent,
        }
    }

    fn magnitude(&self, other: &Self) -> Ordering {
        // 指數可能超過整數範圍。由低位相減，保留最高非零位的符號，不展開次方。
        fn digits(exp: &str) -> impl Iterator<Item = i64> + '_ {
            let sign = if exp.starts_with('-') { -1 } else { 1 };
            exp.trim_start_matches(['-', '+'])
                .bytes()
                .rev()
                .map(move |d| sign * i64::from(d - b'0'))
        }
        let mut a = digits(self.exponent);
        let mut b = digits(other.exponent);
        let mut carry = self.shift - other.shift;
        let mut order = Ordering::Equal;
        for _ in 0..self.exponent.len().max(other.exponent.len()) {
            carry += a.next().unwrap_or(0) - b.next().unwrap_or(0);
            if carry % 10 != 0 {
                order = carry.cmp(&0);
            }
            carry /= 10;
        }
        carry
            .cmp(&0)
            .then(order)
            .then_with(|| self.digits.cmp(&other.digits))
    }
}

impl Ord for Number<'_> {
    fn cmp(&self, other: &Self) -> Ordering {
        self.sign.cmp(&other.sign).then_with(|| match self.sign {
            0 => Ordering::Equal,
            -1 => other.magnitude(self),
            _ => self.magnitude(other),
        })
    }
}
impl PartialOrd for Number<'_> {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}
impl PartialEq for Number<'_> {
    fn eq(&self, other: &Self) -> bool {
        self.cmp(other).is_eq()
    }
}
impl Eq for Number<'_> {}

#[derive(PartialEq, Eq, PartialOrd, Ord)]
enum Key<'a> {
    Null,
    Bool(bool),
    Numeric(Number<'a>),
    Text(String),
}

pub(super) fn sort(text: &str, descending: bool) -> Result<String> {
    let mut records = String::with_capacity(text.len());
    append_document(text, "to-jsonl", &mut records, 0)?;
    let mut items = Vec::new();
    for (index, raw) in records.lines().enumerate() {
        let key = match raw.as_bytes()[0] {
            b'[' | b'{' => bail!("第 {} 項為陣列或物件，請改用純量陣列", index + 1),
            b'n' => Key::Null,
            b't' | b'f' => Key::Bool(raw == "true"),
            b'"' => Key::Text(serde_json::from_str(raw)?),
            _ => Key::Numeric(Number::new(raw)),
        };
        items.push((key, raw));
    }
    items.sort_by(|a, b| {
        if descending {
            b.0.cmp(&a.0)
        } else {
            a.0.cmp(&b.0)
        }
    });
    let mut out = String::with_capacity(text.len());
    out.push('[');
    for (_, raw) in items {
        if out.len() > 1 {
            out.push(',');
        }
        out.push_str(raw);
    }
    out.push(']');
    Ok(out)
}
