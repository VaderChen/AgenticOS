//! 本機表格轉換。所有儲存格保持文字，不執行公式或推測型別。
use anyhow::{Context, Result, bail, ensure};
use serde_json::json;
use std::{
    collections::{HashMap, HashSet},
    io::{Read, Write},
};

pub(crate) const ID: &str = "development.table";
pub(crate) const FORMATS: [&str; 4] = ["csv", "tsv", "json", "records"];
pub(crate) const ACTIONS: [&str; 3] = ["convert", "transpose", "unique"];
pub const MAX_BYTES: usize = 256 * 1024;
const MAX_CELLS: usize = 32768;
const HELP: &str =
    "agenticos --table 來源格式 目標格式 [--action convert|transpose|unique | --query 查詢JSON] [檔案|-]
格式可選 csv、tsv、json、records。records 為 JSON 物件陣列，查詢固定使用標題列，缺值及 null 轉空字串，輸出值皆為字串。JSON 為二維字串陣列。所有列必須等寬，一般操作會處理首列。
查詢欄號從 1 開始，順序為篩選、分組計數與加總、排序、選欄。group_by 如 [2,1]，分組後以指定欄加上 count 重新編號。sum 如 [3,4] 在 count 後加上 sum_3、sum_4，省略 group_by 則統計全表。空白略過，非十進位文字會報錯。
filter 可用 equals、contains 或 number。數值條件可選 eq、gt、gte、lt、lte 或含上下限的 between，數字須用字串，例如 {\"column\":2,\"number\":{\"between\":[\"-1.5\",\"20\"]}}。非數值格不符合條件。
sort.numeric 設為 true 可依十進位數值排序，空白與非數值置後。
範例  --query '{\"header\":true,\"filter\":{\"column\":2,\"contains\":\"甲\"},\"sort\":{\"column\":1},\"columns\":[2,1]}'
預設從標準輸入讀取 UTF-8，最多 256 KiB、32768 個儲存格。unique 保留首次出現的列。";

pub(crate) fn manifest() -> Result<crate::apps::Manifest> {
    crate::apps::parse(&json!({
 "format":1,"revision":1,"id":ID,"category":"development",
 "name":{"en":"Table Tools","zh-TW":"表格工具","ja":"表ツール","ko":"표 도구"},
 "fields":[],"actions":[],
 "view":{"type":"web","html":include_str!("../apps/table-tools/index.html"),"script":include_str!("../apps/table-tools/table.js")}
 }).to_string())
}

pub(crate) fn trusted(package: &crate::apps::Package) -> bool {
    package.installed
        && package.native.is_none()
        && package.rendered_view.is_none()
        && package.manifest.id == ID
        && manifest().is_ok_and(|manifest| manifest == package.manifest)
}

type Rows = Vec<Vec<String>>;
fn delimited(input: &str, separator: char) -> Result<Rows> {
    let mut rows = Rows::new();
    let mut chars = input.chars().peekable();
    let mut cells = 0;
    while chars.peek().is_some() {
        let mut row = Vec::new();
        loop {
            cells += 1;
            ensure!(cells <= MAX_CELLS, "超過 {MAX_CELLS} 格");
            let mut cell = String::new();
            let line = rows.len() + 1;
            let col = row.len() + 1;
            if chars.next_if_eq(&'"').is_some() {
                loop {
                    match chars.next() {
                        Some('"') if chars.next_if_eq(&'"').is_some() => cell.push('"'),
                        Some('"') => break,
                        Some(c) => cell.push(c),
                        None => bail!("第 {line} 列第 {col} 欄缺少結尾引號"),
                    }
                }
            } else {
                while let Some(c) = chars.next_if(|&c| c != separator && c != '\r' && c != '\n') {
                    ensure!(c != '"', "第 {line} 列第 {col} 欄有未跳脫的引號");
                    cell.push(c);
                }
            }
            row.push(cell);
            match chars.next() {
                Some(c) if c == separator => continue,
                Some('\r') => {
                    chars.next_if_eq(&'\n');
                }
                None | Some('\n') => {}
                _ => bail!("第 {line} 列第 {col} 欄引號後有多餘文字"),
            }
            break;
        }
        rows.push(row);
    }
    Ok(rows)
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Query {
    #[serde(default)]
    header: bool,
    filter: Option<Filter>,
    group_by: Option<Vec<usize>>,
    sum: Option<Vec<usize>>,
    sort: Option<Sort>,
    columns: Option<Vec<usize>>,
}
#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Filter {
    column: usize,
    equals: Option<String>,
    contains: Option<String>,
    number: Option<NumberFilter>,
}

#[derive(serde::Deserialize)]
#[serde(rename_all = "lowercase")]
enum NumberFilter {
    Eq(String),
    Gt(String),
    Gte(String),
    Lt(String),
    Lte(String),
    Between([String; 2]),
}

impl NumberFilter {
    // 門檻只解析一次。數值排序與篩選採用相同的正負號、精度與空白規則。
    fn bounds(&self) -> Result<(std::ops::Bound<Decimal>, std::ops::Bound<Decimal>)> {
        use std::ops::Bound::{Excluded, Included, Unbounded};
        let parse = |text: &str| decimal(text).context("請輸入有效的十進位篩選值");
        Ok(match self {
            Self::Eq(s) => {
                let n = parse(s)?;
                (Included(n.clone()), Included(n))
            }
            Self::Gt(s) => (Excluded(parse(s)?), Unbounded),
            Self::Gte(s) => (Included(parse(s)?), Unbounded),
            Self::Lt(s) => (Unbounded, Excluded(parse(s)?)),
            Self::Lte(s) => (Unbounded, Included(parse(s)?)),
            Self::Between([a, b]) => {
                let (lo, hi) = (parse(a)?, parse(b)?);
                ensure!(lo <= hi, "下限不能大於上限");
                (Included(lo), Included(hi))
            }
        })
    }
}
#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Sort {
    column: usize,
    #[serde(default)]
    descending: bool,
    #[serde(default)]
    numeric: bool,
}

// 整數位數優先，移除小數尾零後可直接比較字串，避免浮點數捨入。
#[derive(Clone, PartialEq, Eq, PartialOrd, Ord)]
enum Decimal {
    Negative(std::cmp::Reverse<(usize, String, String)>),
    Positive((usize, String, String)),
}

fn decimal(text: &str) -> Option<Decimal> {
    let text = text.trim_matches([' ', '\t', '\n', '\r']);
    let unsigned = text.strip_prefix(['+', '-']).unwrap_or(text);
    let (whole, fraction) = unsigned.split_once('.').unwrap_or((unsigned, ""));
    if (whole.is_empty() && fraction.is_empty())
        || !whole
            .bytes()
            .chain(fraction.bytes())
            .all(|b| b.is_ascii_digit())
    {
        return None;
    }
    let whole = whole.trim_start_matches('0');
    let fraction = fraction.trim_end_matches('0');
    let magnitude = (whole.len(), whole.to_owned(), fraction.to_owned());
    Some(
        if text.starts_with('-') && !(whole.is_empty() && fraction.is_empty()) {
            Decimal::Negative(std::cmp::Reverse(magnitude))
        } else {
            Decimal::Positive(magnitude)
        },
    )
}

fn column(n: usize, width: usize) -> Result<usize> {
    ensure!(
        (1..=width).contains(&n),
        "欄號 {n} 超出 1 到 {width} 的範圍"
    );
    Ok(n - 1)
}

fn indices(columns: &[usize], width: usize) -> Result<Vec<usize>> {
    ensure!(!columns.is_empty(), "至少指定一欄");
    let mut seen = HashSet::new();
    columns
        .iter()
        .map(|&n| {
            ensure!(seen.insert(n), "欄號 {n} 重複");
            column(n, width)
        })
        .collect()
}

// 每格最多貢獻 9，32768 格的同位數總和可放進 i32。最後才進位，避免反覆補齊長小數。
#[derive(Default)]
struct Sum {
    whole: Vec<i32>,
    fraction: Vec<i32>,
}

impl Sum {
    fn add(&mut self, raw: &str) -> Result<()> {
        if raw.trim_matches([' ', '\t', '\n', '\r']).is_empty() {
            return Ok(());
        }
        let (sign, whole, fraction) = match decimal(raw).context("加總欄需填十進位數字或留空")?
        {
            Decimal::Negative(std::cmp::Reverse((_, w, f))) => (-1, w, f),
            Decimal::Positive((_, w, f)) => (1, w, f),
        };
        self.whole
            .resize(self.whole.len().max(whole.len()).max(1), 0);
        self.fraction
            .resize(self.fraction.len().max(fraction.len()), 0);
        for (slot, digit) in self.whole.iter_mut().zip(whole.bytes().rev()) {
            *slot += sign * i32::from(digit - b'0');
        }
        for (slot, digit) in self.fraction.iter_mut().zip(fraction.bytes()) {
            *slot += sign * i32::from(digit - b'0');
        }
        Ok(())
    }

    fn text(self) -> String {
        if self.whole.is_empty() {
            return String::new();
        }
        let positions = self.fraction.iter().rev().chain(&self.whole);
        let negative = positions
            .clone()
            .fold(0i32, |carry, d| (carry + d).div_euclid(10))
            < 0;
        let mut carry = 0;
        let mut digits = Vec::new();
        for &d in positions {
            let value: i32 = carry + if negative { -d } else { d };
            digits.push(b'0' + value.rem_euclid(10) as u8);
            carry = value.div_euclid(10);
        }
        while carry > 0 {
            digits.push(b'0' + (carry % 10) as u8);
            carry /= 10;
        }
        digits.reverse();
        let (whole, fraction) = digits.split_at(digits.len() - self.fraction.len());
        let whole = std::str::from_utf8(whole).unwrap().trim_start_matches('0');
        let fraction = std::str::from_utf8(fraction).unwrap().trim_end_matches('0');
        let mut result = String::new();
        if negative {
            result.push('-');
        }
        result.push_str(if whole.is_empty() { "0" } else { whole });
        if !fraction.is_empty() {
            result.push('.');
            result.push_str(fraction);
        }
        result
    }
}

#[derive(Default)]
struct Group {
    count: usize,
    sums: Vec<Sum>,
}

impl Group {
    fn new(n: usize) -> Self {
        Self {
            count: 0,
            sums: (0..n).map(|_| Sum::default()).collect(),
        }
    }
}

// 以欄位組合為鍵，不串接分隔符號。輸出順序由第一次出現的位置決定。
fn grouped(rows: &Rows, start: usize, keys: &[usize], sums: &[usize]) -> Result<Rows> {
    let mut slots = HashMap::new();
    let mut groups = Vec::new();
    let mut output = Vec::new();
    let width = keys.len() + 1 + sums.len();
    let project = |row: &Vec<String>| keys.iter().map(|&k| row[k].clone()).collect::<Vec<_>>();
    if start != 0 {
        let mut title = project(&rows[0]);
        title.push("count".into());
        title.extend(sums.iter().map(|k| format!("sum_{}", k + 1)));
        output.push(title);
    }
    if keys.is_empty() {
        slots.insert(Vec::new(), 0);
        groups.push((Vec::new(), Group::new(sums.len())));
    }
    for row in &rows[start..] {
        let key: Vec<_> = keys.iter().map(|&k| row[k].as_str()).collect();
        let slot = *slots.entry(key).or_insert_with(|| {
            groups.push((project(row), Group::new(sums.len())));
            groups.len() - 1
        });
        let group = &mut groups[slot].1;
        group.count += 1;
        for (sum, &col) in group.sums.iter_mut().zip(sums) {
            sum.add(&row[col])
                .with_context(|| format!("第 {} 欄含無效的十進位數字", col + 1))?;
        }
    }
    ensure!(
        (groups.len() + start) * width <= MAX_CELLS,
        "分組結果超過 {MAX_CELLS} 格"
    );
    for (mut row, group) in groups {
        row.push(group.count.to_string());
        row.extend(group.sums.into_iter().map(Sum::text));
        output.push(row);
    }
    Ok(output)
}

impl Query {
    pub(crate) fn parse(raw: &str) -> Result<Self> {
        ensure!(raw.len() <= 32768, "查詢條件超過 32 KiB");
        serde_json::from_str(raw).context("查詢條件須為有效的表格查詢 JSON")
    }
    fn apply(&self, rows: &mut Rows, width: usize, force_header: bool) -> Result<usize> {
        let header = self.header || force_header;
        let start = usize::from(header);
        if let Some(filter) = &self.filter {
            let col = column(filter.column, width)?;
            use std::ops::RangeBounds;
            let mut first = header;
            let mut retain = |test: &dyn Fn(&str) -> bool| {
                rows.retain(|row| std::mem::take(&mut first) || test(&row[col]));
            };
            match (&filter.equals, &filter.contains, &filter.number) {
                (Some(v), None, None) => retain(&|s| s == v),
                (None, Some(v), None) => retain(&|s| s.contains(v)),
                (None, None, Some(filter)) => {
                    let range = filter.bounds()?;
                    retain(&|s| decimal(s).is_some_and(|n| range.contains(&n)));
                }
                _ => bail!("篩選須擇一指定 equals、contains 或 number"),
            }
        }
        let width = if self.group_by.is_some() || self.sum.is_some() {
            let fields =
                |list: &Option<Vec<usize>>| list.as_ref().map(|v| indices(v, width)).transpose();
            let keys = fields(&self.group_by)?.unwrap_or_default();
            let sums = fields(&self.sum)?.unwrap_or_default();
            *rows = grouped(rows, start, &keys, &sums)?;
            keys.len() + 1 + sums.len()
        } else {
            width
        };
        if let Some(sort) = &self.sort {
            let col = column(sort.column, width)?;
            if sort.numeric {
                let key = |row: &Vec<String>| decimal(&row[col]);
                if sort.descending {
                    rows[start..].sort_by_cached_key(|row| std::cmp::Reverse(key(row)));
                } else {
                    rows[start..].sort_by_cached_key(|row| {
                        let value = key(row);
                        (value.is_none(), value)
                    });
                }
            } else {
                rows[start..].sort_by(|a, b| {
                    let cmp = a[col].cmp(&b[col]);
                    if sort.descending { cmp.reverse() } else { cmp }
                });
            }
        }
        let Some(columns) = &self.columns else {
            return Ok(width);
        };
        let indices = indices(columns, width)?;
        for row in rows {
            *row = indices
                .iter()
                .map(|&i| std::mem::take(&mut row[i]))
                .collect();
        }
        Ok(indices.len())
    }
}

pub(crate) struct Output {
    pub text: String,
    pub rows: usize,
    pub columns: usize,
}
pub(crate) fn convert(input: &str, from: &str, to: &str, action: &str) -> Result<Output> {
    process(input, from, to, action, None)
}
pub(crate) fn query(input: &str, from: &str, to: &str, query: &Query) -> Result<Output> {
    process(input, from, to, "convert", Some(query))
}
// 逐欄讀取保留原始欄序與數字精度，避免 Map 覆蓋重複欄名。
struct Record(Vec<(String, String)>);
impl<'de> serde::Deserialize<'de> for Record {
    fn deserialize<D: serde::Deserializer<'de>>(d: D) -> Result<Self, D::Error> {
        struct Fields;
        impl<'de> serde::de::Visitor<'de> for Fields {
            type Value = Record;
            fn expecting(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
                f.write_str("JSON 物件")
            }
            fn visit_map<A: serde::de::MapAccess<'de>>(
                self,
                mut map: A,
            ) -> Result<Record, A::Error> {
                use serde::de::Error;
                let mut fields = Vec::new();
                while let Some((key, raw)) =
                    map.next_entry::<String, &'de serde_json::value::RawValue>()?
                {
                    let raw = raw.get();
                    let value = match raw {
                        "null" => String::new(),
                        s if s.starts_with('"') => {
                            serde_json::from_str::<String>(s).map_err(A::Error::custom)?
                        }
                        _ => raw.to_owned(),
                    };
                    fields.push((key, value));
                }
                Ok(Record(fields))
            }
        }
        d.deserialize_map(Fields)
    }
}

fn records(input: &str) -> Result<Rows> {
    let records: Vec<Record> = serde_json::from_str(input).context("請提供 JSON 物件陣列")?;
    let mut names = Vec::new();
    let mut columns = HashMap::new();
    let mut rows = vec![vec![]];
    for Record(fields) in records {
        let mut row = Vec::new();
        let mut seen = HashSet::new();
        for (key, value) in fields {
            let col = *columns.entry(key.clone()).or_insert_with(|| {
                names.push(key);
                names.len() - 1
            });
            ensure!(seen.insert(col), "第 {} 筆物件有重複欄名", rows.len());
            ensure!(
                names.len() <= MAX_CELLS / (rows.len() + 1),
                "超過 {MAX_CELLS} 格"
            );
            if row.len() <= col {
                row.resize(col + 1, String::new());
            }
            row[col] = value;
        }
        rows.push(row);
    }
    ensure!(!names.is_empty(), "至少需要一個欄名");
    ensure!(rows.len() <= MAX_CELLS / names.len(), "超過 {MAX_CELLS} 格");
    for row in &mut rows[1..] {
        row.resize(names.len(), String::new());
    }
    rows[0] = names;
    Ok(rows)
}

fn write_records(rows: &Rows) -> Result<String> {
    let (names, data) = rows.split_first().context("需要標題列")?;
    let mut seen = HashSet::new();
    ensure!(
        names.iter().all(|k| !k.trim().is_empty() && seen.insert(k)),
        "欄名不可空白或重複"
    );
    let keys = names
        .iter()
        .map(serde_json::to_string)
        .collect::<Result<Vec<_>, _>>()?;
    let mut out = String::from("[");
    for row in data {
        if out.len() > 1 {
            out.push(',');
        }
        out.push('{');
        for (i, (key, value)) in keys.iter().zip(row).enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push_str(key);
            out.push(':');
            out.push_str(&serde_json::to_string(value)?);
            ensure!(out.len() + 2 <= 4 * 1024 * 1024, "物件陣列輸出超過 4 MiB");
        }
        out.push('}');
    }
    out.push(']');
    Ok(out)
}

#[test]
fn table_records_roundtrip() -> Result<()> {
    let input = r#"[{"b":9007199254740993,"a":null},{"a":true,"2":[1, 2],"b":1e999},{}]"#;
    let csv = convert(input, "records", "csv", "convert")?.text;
    assert_eq!(csv, "b,a,2\n9007199254740993,,\n1e999,true,\"[1, 2]\"\n,,");
    let q = Query::parse(r#"{"filter":{"column":2,"equals":"true"},"columns":[3,1]}"#)?;
    assert_eq!(
        query(&csv, "csv", "records", &q)?.text,
        r#"[{"2":"[1, 2]","b":"1e999"}]"#
    );
    for bad in [r#"[{"a":1,"\u0061":2}]"#, "[{},null]", "[{}]", "[]", "{}"] {
        assert!(convert(bad, "records", "csv", "convert").is_err());
    }
    for bad in [
        "x,x\n1,2",
        " ,b\n1,2",
        &format!("{}\n{}", "a".repeat(8192), "1\n".repeat(520)),
    ] {
        assert!(convert(bad, "csv", "records", "convert").is_err());
    }
    let sparse = (0..181)
        .map(|i| json!({i.to_string():1}))
        .collect::<Vec<_>>();
    assert!(convert(&json!(sparse).to_string(), "records", "csv", "convert").is_err());
    Ok(())
}

fn process(
    input: &str,
    from: &str,
    to: &str,
    action: &str,
    query: Option<&Query>,
) -> Result<Output> {
    ensure!(input.len() <= MAX_BYTES, "輸入超過 256 KiB");
    ensure!(
        FORMATS.contains(&from) && FORMATS.contains(&to) && ACTIONS.contains(&action),
        "{HELP}"
    );
    let input = input.strip_prefix('\u{feff}').unwrap_or(input);
    let mut rows: Rows = match from {
        "records" => records(input)?,
        "json" => serde_json::from_str(input).context("JSON 須為二維字串陣列")?,
        _ => delimited(input, if from == "csv" { ',' } else { '\t' })?,
    };
    let width = rows.first().context("請提供表格資料")?.len();
    ensure!(width > 0, "表格至少須有一欄");
    ensure!(rows.len() <= MAX_CELLS / width, "超過 {MAX_CELLS} 格");
    for (i, row) in rows.iter().enumerate() {
        ensure!(
            row.len() == width,
            "第 {} 列有 {} 欄，應為 {width} 欄",
            i + 1,
            row.len()
        );
    }
    match action {
        "transpose" => {
            let mut cols: Rows = (0..width).map(|_| Vec::with_capacity(rows.len())).collect();
            for row in rows {
                for (col, value) in cols.iter_mut().zip(row) {
                    col.push(value);
                }
            }
            rows = cols;
        }
        "unique" => {
            let mut seen = HashSet::new();
            let keep: Vec<_> = rows.iter().map(|r| seen.insert(r)).collect();
            drop(seen);
            rows = rows
                .into_iter()
                .zip(keep)
                .filter_map(|(r, first)| first.then_some(r))
                .collect();
        }
        _ => {}
    }
    let columns = match query {
        Some(q) => q.apply(&mut rows, width, from == "records" || to == "records")?,
        None => rows[0].len(),
    };
    let text = if to == "records" {
        write_records(&rows)?
    } else if to == "json" {
        serde_json::to_string(&rows)?
    } else {
        let sep = if to == "csv" { ',' } else { '\t' };
        let mut out = String::new();
        for (i, row) in rows.iter().enumerate() {
            if i > 0 {
                out.push('\n');
            }
            for (j, v) in row.iter().enumerate() {
                if j > 0 {
                    out.push(sep);
                }
                if (v.is_empty() && row.len() == 1)
                    || v.starts_with('\u{feff}')
                    || v.contains([sep, '"', '\r', '\n'])
                {
                    out.push('"');
                    out.push_str(&v.replace('"', "\"\""));
                    out.push('"');
                } else {
                    out.push_str(v);
                }
            }
        }
        out
    };
    Ok(Output {
        text,
        rows: rows.len(),
        columns,
    })
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[s] if s=="--help"||s=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    let [from, to, tail @ ..] = args else {
        bail!("{HELP}")
    };
    let (action, request, files) = match tail {
        [flag, action, files @ ..] if flag == "--action" => (action.as_str(), None, files),
        [flag, raw, files @ ..] if flag == "--query" => {
            ("convert", Some(Query::parse(raw)?), files)
        }
        _ => ("convert", None, tail),
    };
    let reader: Box<dyn Read> = match files {
        [] => Box::new(std::io::stdin().lock()),
        [file] if file == "-" => Box::new(std::io::stdin().lock()),
        [file] if !file.starts_with("--") => Box::new(std::fs::File::open(file)?),
        _ => bail!("{HELP}"),
    };
    let mut input = String::new();
    reader
        .take(MAX_BYTES as u64 + 1)
        .read_to_string(&mut input)?;
    let result = process(&input, from, to, action, request.as_ref())?;
    std::io::stdout().lock().write_all(result.text.as_bytes())?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn table_sum_is_exact_and_validates_filtered_rows() -> Result<()> {
        let run = |text: &str, spec: &str| query(text, "csv", "csv", &Query::parse(spec)?);
        let spec =
            r#"{"header":true,"group_by":[1],"sum":[3,2],"sort":{"column":4,"numeric":true}}"#;
        let input =
            "部門,金額,退款\n甲,9007199254740993.1,-0.9\n乙,-1.25,\n甲,.2,+.1\n乙,1.249, \n丙,0,-0";
        assert_eq!(
            run(input, spec)?.text,
            "部門,count,sum_3,sum_2\n乙,2,,-0.001\n丙,1,0,0\n甲,2,-0.8,9007199254740993.3"
        );
        let all = r#"{"sum":[1]}"#;
        assert_eq!(run("0.1\n0.2\n-0.30", all)?.text, "3,0");
        assert_eq!(run("9.99\n.01", all)?.text, "2,10");
        assert_eq!(run(" \n\t", all)?.text, "2,");
        assert_eq!(
            run(
                "A,1\nB,bad",
                r#"{"sum":[2],"filter":{"column":1,"equals":"A"}}"#
            )?
            .text,
            "1,1"
        );
        assert_eq!(
            run("x", r#"{"header":true,"sum":[1]}"#)?.text,
            "count,sum_1\n0,"
        );
        for v in ["1e3", "=1+2", "NaN", "-.", ".", "１"] {
            assert!(run(v, all).is_err());
        }
        for bad in [r#"{"sum":[]}"#, r#"{"sum":[2]}"#, r#"{"sum":[1,1]}"#] {
            assert!(run("1", bad).is_err());
        }
        Ok(())
    }

    #[test]
    fn table_grouping_filters_before_counting_and_preserves_exact_keys() -> Result<()> {
        let run = |spec: &str| {
            query(
                "代碼,區,類\n01,甲,x\n1,甲,x\n01,乙,x\n1,甲,y\n1,甲,x\n,甲,x",
                "csv",
                "csv",
                &Query::parse(spec)?,
            )
        };
        let result = run(
            r#"{"header":true,"filter":{"column":3,"equals":"x"},"group_by":[2,1],"sort":{"column":3,"descending":true,"numeric":true},"columns":[2,3,1]}"#,
        )?;
        assert_eq!(
            result.text,
            "代碼,count,區\n1,2,甲\n01,1,甲\n01,1,乙\n,1,甲"
        );
        let empty = run(r#"{"header":true,"filter":{"column":2,"equals":"無"},"group_by":[2]}"#)?;
        assert_eq!(empty.text, "區,count");
        let empty = run(r#"{"filter":{"column":2,"equals":"無"},"group_by":[2]}"#)?;
        assert_eq!((empty.rows, empty.columns), (0, 2));
        for raw in [
            r#"{"group_by":[]}"#,
            r#"{"group_by":[0]}"#,
            r#"{"group_by":[1,1]}"#,
            r#"{"group_by":[1],"sort":{"column":3}}"#,
            r#"{"group_by":[1],"columns":[3]}"#,
        ] {
            assert!(run(raw).is_err(), "{raw}");
        }
        Ok(())
    }

    #[test]
    fn table_numeric_filters_keep_original_cells_and_run_before_totals() -> Result<()> {
        let input = "值\n-.50\n-0\n+0.00\n001\n9007199254740992\n9007199254740993\n1e3\n未定\n\"\"";
        let run = |condition: &str| -> Result<String> {
            let spec = Query::parse(&format!(
                r#"{{"header":true,"filter":{{"column":1,"number":{condition}}}}}"#
            ))?;
            Ok(query(input, "csv", "csv", &spec)?.text)
        };
        assert_eq!(run(r#"{"eq":"0"}"#)?, "值\n-0\n+0.00");
        assert_eq!(run(r#"{"gt":"9007199254740992"}"#)?, "值\n9007199254740993");
        assert_eq!(
            run(r#"{"gte":"9007199254740992"}"#)?,
            "值\n9007199254740992\n9007199254740993"
        );
        assert_eq!(run(r#"{"lt":"0"}"#)?, "值\n-.50");
        assert_eq!(run(r#"{"lte":"0"}"#)?, "值\n-.50\n-0\n+0.00");
        assert_eq!(
            run(r#"{"between":["-.5","1.00"]}"#)?,
            "值\n-.50\n-0\n+0.00\n001"
        );
        for bad in [
            r#"{"gt":"1e3"}"#,
            r#"{"eq":1}"#,
            r#"{"lt":""}"#,
            r#"{"between":["2","1"]}"#,
            r#"{"between":["1"]}"#,
            r#"{"gt":"1","lt":"5"}"#,
        ] {
            assert!(run(bad).is_err(), "{bad}");
        }
        let spec =
            Query::parse(r#"{"header":true,"filter":{"column":1,"number":{"lt":"2"}},"sum":[1]}"#)?;
        assert_eq!(
            query(input, "csv", "csv", &spec)?.text,
            "count,sum_1\n4,0.5"
        );
        Ok(())
    }

    #[test]
    fn decimal_sort_is_stable_and_exact() -> Result<()> {
        let input = "值\n10\n未定\n-0\n02.00\n-.05\n2\n+0.0\n-10\n.5\n9007199254740993\n9007199254740992\n1e3";
        let spec = Query::parse(r#"{"header":true,"sort":{"column":1,"numeric":true}}"#)?;
        assert_eq!(
            query(input, "csv", "csv", &spec)?.text,
            "值\n-10\n-.05\n-0\n+0.0\n.5\n02.00\n2\n10\n9007199254740992\n9007199254740993\n未定\n1e3"
        );
        Ok(())
    }

    #[test]
    fn table_query_preserves_headers_order_and_empty_shapes() -> Result<()> {
        let run = |spec: &str| {
            query(
                "編號,組別,內容\n001,乙,空\n002,甲,二\n003,甲,一\n004,甲,一",
                "csv",
                "csv",
                &Query::parse(spec)?,
            )
        };
        let filtered = run(
            r#"{"header":true,"filter":{"column":2,"equals":"甲"},"sort":{"column":3},"columns":[3,1]}"#,
        )?;
        assert_eq!(filtered.text, "內容,編號\n一,003\n一,004\n二,002");
        let empty =
            run(r#"{"filter":{"column":1,"contains":"無"},"sort":{"column":2},"columns":[1]}"#)?;
        assert_eq!(
            (empty.rows, empty.columns, empty.text),
            (0, 1, String::new())
        );
        for bad in [
            r#"{"columns":[]}"#,
            r#"{"columns":[2,2]}"#,
            r#"{"sort":{"column":0}}"#,
            r#"{"filter":{"column":2}}"#,
            r#"{"filter":{"column":2,"contains":"a","equals":"a"}}"#,
            r#"{"header":true,"order":1}"#,
        ] {
            assert!(run(bad).is_err(), "{bad}");
        }
        Ok(())
    }
    #[test]
    fn table_roundtrip() -> Result<()> {
        let data = "\u{feff}品名,代碼,備註\r\n\"一,二\",001,\"a\"\"b\r\nc\"\r\n,=2+2,\r\n";
        let expected = json!([
            ["品名", "代碼", "備註"],
            ["一,二", "001", "a\"b\r\nc"],
            ["", "=2+2", ""]
        ])
        .to_string();
        for format in FORMATS {
            let out = convert(data, "csv", format, "convert")?;
            assert_eq!(
                convert(&out.text, format, "json", "convert")?.text,
                expected
            );
        }
        let empty = convert("\n\n", "csv", "tsv", "convert")?;
        assert_eq!(empty.text, "\"\"\n\"\"");
        Ok(())
    }
    #[test]
    fn table_shape_and_limits() -> Result<()> {
        for bad in ["", "1,2\n3", "\"x", "x\"y", "\"x\"y"] {
            assert!(convert(bad, "csv", "tsv", "convert").is_err());
        }
        for bad in ["[]", "[[]]", "[[1]]", "[[null]]", "[[\"a\"],[]]"] {
            assert!(convert(bad, "json", "csv", "convert").is_err());
        }
        assert!(convert(&",".repeat(MAX_CELLS), "csv", "json", "convert").is_err());
        assert!(convert(&"a".repeat(MAX_BYTES + 1), "csv", "tsv", "convert").is_err());
        let out = convert("a,b\nc,d\na,b", "csv", "tsv", "unique")?;
        assert_eq!(out.text, "a\tb\nc\td");
        let out = convert("a,b\nc,d\ne,f", "csv", "csv", "transpose")?;
        assert_eq!(
            (out.rows, out.columns, out.text),
            (2, 3, "a,c,e\nb,d,f".into())
        );
        Ok(())
    }
}
