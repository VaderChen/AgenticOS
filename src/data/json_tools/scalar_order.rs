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

pub(super) fn sort(text: &str, descending: bool, indices: bool) -> Result<String> {
    use std::fmt::Write;

    // 每筆只保留一種輸出，避免一般排序也必須攜帶索引。
    enum Output<'a> {
        Raw(&'a str),
        Index(usize),
    }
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
        items.push((key, if indices { Output::Index(index) } else { Output::Raw(raw) }));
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
    for (_, output) in items {
        if out.len() > 1 {
            out.push(',');
        }
        match output {
            Output::Raw(raw) => out.push_str(raw),
            Output::Index(index) => write!(out, "{index}")?,
        }
    }
    out.push(']');
    Ok(out)
}

// 逐層合併相鄰區間，避免反覆拿一個極長的指數與所有後續短數字比較。
pub(super) fn range(text: &str) -> Result<String> {
    let mut records = String::with_capacity(text.len());
    append_document(text, "to-jsonl", &mut records, 0)?;
    type Item<'a> = (usize, &'a str, Number<'a>);
    fn reduce<'a>(rows: &mut impl Iterator<Item = &'a str>, start: usize, len: usize)
        -> Result<(Item<'a>, Item<'a>)>
    {
        if len == 1 {
            let raw = rows.next().unwrap();
            if !matches!(raw.as_bytes()[0], b'-' | b'0'..=b'9') {
                bail!("第 {} 項不是數字", start + 1);
            }
            return Ok(((start, raw, Number::new(raw)), (start, raw, Number::new(raw))));
        }
        let half = len / 2;
        let (lo, hi) = reduce(rows, start, half)?;
        let (other_lo, other_hi) = reduce(rows, start + half, len - half)?;
        Ok((if other_lo.2 < lo.2 { other_lo } else { lo },
            if other_hi.2 > hi.2 { other_hi } else { hi }))
    }
    let count = records.lines().count();
    if count == 0 {
        bail!("請提供至少一個數字");
    }
    let ((i, min, _), (j, max, _)) = reduce(&mut records.lines(), 0, count)?;
    Ok(format!(r#"{{"count":{count},"min":{min},"min_index":{i},"max":{max},"max_index":{j}}}"#))
}

// 依最近名次取實際樣本，等值時按輸入順序排列，避免浮點數轉換。
pub(super) fn percentiles(text: &str) -> Result<String> {
    let mut records = String::with_capacity(text.len());
    append_document(text, "to-jsonl", &mut records, 0)?;
    let mut samples = Vec::new();
    for (i, raw) in records.lines().enumerate() {
        if !matches!(raw.as_bytes()[0], b'-' | b'0'..=b'9') {
            bail!("第 {} 項不是數字", i + 1);
        }
        samples.push((Number::new(raw), i, raw));
    }
    let count = samples.len();
    if count == 0 {
        bail!("請提供至少一個數字");
    }
    samples.sort_unstable();
    let at = |p: usize| samples[(count * p - 1) / 100].2;
    Ok(format!(
        r#"{{"count":{count},"p50":{},"p90":{},"p95":{},"p99":{}}}"#,
        at(50), at(90), at(95), at(99)
    ))
}
