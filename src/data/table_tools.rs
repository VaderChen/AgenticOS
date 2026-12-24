//! 本機表格轉換。所有儲存格保持文字，不執行公式或推測型別。
mod join;
mod pivot;
mod read;
pub(crate) use read::ReadTable;
use anyhow::{Context, Result, bail, ensure};
pub(crate) use join::{Join, join, join_with};
#[cfg(test)]
use serde_json::json;
use std::{
    collections::{HashMap, HashSet, VecDeque},
    hash::{Hash, Hasher},
    io::{Read, Write},
};

pub(crate) const ID: &str = "development.table";
pub(crate) const FORMATS: [&str; 5] = ["csv", "tsv", "json", "records", "jsonl"];
pub(crate) const ACTIONS: [&str; 16] = [
    "convert", "transpose", "unique", "fill_down", "fill_up", "fill_right", "fill_left",
    "trim", "drop_blank_rows", "drop_blank_columns", "clean", "halfwidth", "fullwidth",
    "uppercase", "lowercase", "compact",
];
pub const MAX_BYTES: usize = 256 * 1024;
const MAX_CELLS: usize = 32768;
const QUERY_BYTES: usize = 32 * 1024;
const HELP: &str =
    "agenticos --table 來源格式 目標格式 [--action convert|transpose|unique|fill_down|fill_up|fill_right|fill_left|trim|drop_blank_rows|drop_blank_columns|clean|halfwidth|fullwidth|uppercase|lowercase|compact | --query 查詢JSON | --query-file 設定檔.json] [檔案|-]
agenticos --table 來源格式 目標格式 --join 對照格式 對照檔案 '{\"left\":[1],\"right\":[1],\"mode\":\"left\"}' [主表檔案|-]
兩表首列為欄名，依欄號配對。left 保留主表、inner 只留配對列、anti 只留主表未配對列。full 保留兩表所有列、right 保留對照表全部列、unmatched 只留雙方未配對列。source 設為 true 可附加 _source 欄（left、right、both）。
格式可選 csv、tsv、json、records、jsonl。records 為 JSON 物件陣列，jsonl 每行一個 JSON 物件，略過空白行。這兩種格式查詢固定使用標題列，缺值及 null 轉空字串，輸出值皆為字串。JSON 為二維字串陣列。所有列必須等寬，填滿操作保留首列欄名，其餘操作會處理首列。fill_down 向下、fill_up 向上，沿同欄填滿。fill_right 向右、fill_left 向左，沿同列填滿。使用指定方向最近的非空白資料補空白格，新增文字合計最多 256 KiB。
uppercase、lowercase 轉換每格大小寫，compact 去除首尾空白並把連續空白（含換行）合為單一空格，包含欄名。halfwidth 將全形英數轉為半形，fullwidth 將半形英數轉為全形。含欄名，不改空格與標點。
trim 去除每格首尾的半形空格、Tab 和換行。drop_blank_rows 移除全空列，drop_blank_columns 移除全空欄，clean 一次執行三項。判斷包含欄名，輸入或輸出 records 或 jsonl 時不移除首列。
blank 和 duplicates 為欄號陣列，分別計算空白格數及非空白文字扣除每種值首次出現後的重複筆數。查詢欄號從 1 開始，順序為篩選、分組統計、排序、依欄去重、分頁、選欄。排序後、分頁前可用 dedup 依指定欄位文字比對，例如 {\"dedup\":{\"columns\":[1,2],\"keep\":\"last\"}}。keep 可選 first（預設首筆）、last（末筆）、single（僅出現一次）、repeated（所有重複列）。offset 略過資料列（預設 0），limit 限制資料列數（預設全部），皆為 0 至 32768，標題列不計。group_by 如 [2,1]，分組後以指定欄加上 count 重新編號。sum 如 [3,4] 在 count 後加上 sum_3、sum_4，省略 group_by 則統計全表。nonblank 和 distinct 為欄號陣列，分別計算非空白筆數及不重複非空白文字數，區分大小寫及前導零，接在數值統計後。mode 為眾數欄號陣列，依原文統計最常出現的非空白值，同票取首見值，全空留空。first_nonblank、last_nonblank 為欄號陣列，各取篩選後依輸入順序首筆、末筆非空白原文，接在 mode 後，排序只影響輸出。數值統計也可同時指定 avg、min、max、median（中位數）、q1、q3（含端點四分位數）、iqr（四分位距）、range（全距，最大值減最小值）欄號陣列，依此順序列在加總後。空白略過，平均四捨五入到小數第六位，非十進位文字會報錯。
欄轉列用 header 為 true、unpivot 如 [2,3]，保留其餘欄，依序產生 variable、value 兩欄，空值保留。篩選在轉換前，排序、去重、分頁及選欄在轉換後，不可同時分組、統計或做樞紐分析。
pivot_column_totals:true 會在非空白結果各頁末尾加上 total 列，依篩選後全部明細重算各欄統計，同時開啟 pivot_totals 則包含全表統計。總計不參與排序、去重、逐筆統計及分頁。
樞紐分析需 header 為 true、group_by 指定列鍵、pivot 如 [2] 將第二欄值展開成欄名。預設計數，可同時指定多項統計，如 sum 和 avg 都用 [3]，各類別並排列出 02_sum_3、02_avg_3 等欄。加上 pivot_totals:true 會從篩選後明細重算每列跨類別的統計，附加 total_count 或 total_sum_3、total_avg_3 等欄。
filter 每項指定一種條件。文字可用 equals、not_equals、contains、not_contains、starts_with（開頭）、ends_with（結尾），區分大小寫，保留空白。one_of（在清單中）與 none_of（不在清單中）接受非空字串陣列，逐格精確比對。另可用 number 或 blank。blank 為 true 選空白，false 選非空白，空字串或僅含半形空格、Tab、換行均算空白。數值條件可選 eq、gt、gte、lt、lte 或含上下限的 between，數字須用字串，例如 {\"column\":2,\"number\":{\"between\":[\"-1.5\",\"20\"]}}。非數值格不符合條件。
filter 和 sort 皆可使用 1 至 8 個物件的陣列。filter_mode 為 all（預設）或 any。排序依陣列先後決定優先順序，排序欄不可重複。
lag、lead 如 [3] 取同區前、後 shift 列的原文，附加 lag_3、lead_3，越界留空。shift 預設 1，可選 1 至 32768，空白也計入列數。排序去重後、分頁前計算。
保留明細時也可指定 partition_median、partition_q1、partition_q3、partition_iqr、partition_nonblank、partition_distinct、partition_blank、partition_duplicates、partition_mode、partition_first_nonblank、partition_last_nonblank，例如 partition_median:[3]。與分組統計的同名運算規則相同，依排序、去重後的分區計算。
partition_sum、partition_avg、partition_min、partition_max、partition_range 如 [3] 在各筆明細附加分區合計、平均、最小值、最大值與全距（最大值減最小值）。partition_by 可省略，忽略空白，全部空白留空，分頁前計算。
frequency、occurrence 如 [2] 分別附加同值總次數和本列為第幾次出現。依原文比較，包含空值，支援 partition_by，排序去重後分頁前計算。
rank、dense_rank 如 [3] 由大至小計算一般與密集名次，rank_asc、dense_rank_asc 則由小至大，支援 partition_by。並列如 1、1、3 或 1、1、2，略過空白並保持列序，先排名再分頁。
moving_distinct、moving_duplicates 如 [3] 計算最近 window 列非空白原文的相異值數、重複筆數。空白占列，每種值的第一次不算重複。可用 partition_by 分區。
moving_nonblank、moving_blank 如 [3] 按分區計算最近 window 列非空白與空白格數，含本列，文字與零皆為非空白。
moving_min、moving_max、moving_range 如 [3] 按分區計算最近 window 列最小值、最大值與全距（最大值減最小值），附加 moving_min_3、moving_max_3、moving_range_3。空白占列，全空留空。
moving_sum 如 [3] 按最近 window 列精確加總，附加 moving_sum_3。可與 moving_avg 共用視窗及分區，平均欄在前。全空白時留空。
moving_avg 如 [3] 搭配 window 指定最近幾列（含本列，預設 3，範圍 1 至 32768），附加 moving_avg_3。支援 partition_by。空白占一列但不算入平均，無值時留空，四捨五入到小數第六位。
delta 如 [3] 附加 delta_3，為同區本筆減前筆有效數值。首筆及空白留空，空白不重設前值。可與 running_sum 同用。
running_sum 如 [3,4] 在排序去重後、分頁前逐列累計，附加 running_sum_3、running_sum_4。可搭配 partition_by 如 [1] 按欄值獨立累計，保留明細。
sort.numeric 設為 true 可依十進位數值排序，空白與非數值置後。
範例  --query '{\"header\":true,\"filter\":{\"column\":2,\"contains\":\"甲\"},\"sort\":{\"column\":1},\"columns\":[2,1]}'
預設從標準輸入讀取 UTF-8，最多 256 KiB、32768 個儲存格。unique 保留首次出現的列。";

pub(crate) fn manifest() -> Result<crate::apps::Manifest> {
    crate::apps::bundled_web(
        ID,
        9,
        crate::apps::Category::Development,
        include_str!("../../apps/table-tools/index.html").to_owned(),
        include_str!("../../apps/table-tools/table.bundle.js").to_owned(),
    )
}

pub(crate) fn trusted(package: &crate::apps::Package) -> bool {
    package.installed
        && package.native.is_none()
        && package.rendered_view.is_none()
        && package.manifest.id == ID
        && manifest().is_ok_and(|manifest| manifest == package.manifest)
}

type Rows = Vec<Vec<String>>;
pub(crate) fn delimited(input: &str, separator: char) -> Result<Rows> {
    delimited_limited(input, separator, MAX_CELLS, MAX_CELLS)
}

// 呼叫端可在讀取時限制列寬與筆數，避免為了回報超限而先配置整份表格。
pub(crate) fn delimited_limited(
    input: &str, separator: char, max_rows: usize, max_columns: usize,
) -> Result<Rows> {
    let mut rows = Rows::new();
    read::visit(input, separator, max_rows, max_columns, |line, column, cell| {
        if column == 1 { rows.push(Vec::new()); }
        rows[line - 1].push(std::mem::take(cell));
    })?;
    Ok(rows)
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Query {
    #[serde(default)]
    header: bool,
    filter: Option<Rules<Filter>>,
    #[serde(default)]
    filter_mode: FilterMode,
    group_by: Option<Vec<usize>>,
    pivot: Option<Vec<usize>>,
    #[serde(default)]
    pivot_totals: bool,
    #[serde(default)]
    pivot_column_totals: bool,
    unpivot: Option<Vec<usize>>,
    sum: Option<Vec<usize>>,
    avg: Option<Vec<usize>>,
    min: Option<Vec<usize>>,
    max: Option<Vec<usize>>,
    median: Option<Vec<usize>>,
    q1: Option<Vec<usize>>,
    q3: Option<Vec<usize>>,
    iqr: Option<Vec<usize>>,
    range: Option<Vec<usize>>,
    nonblank: Option<Vec<usize>>,
    distinct: Option<Vec<usize>>,
    blank: Option<Vec<usize>>,
    duplicates: Option<Vec<usize>>,
    mode: Option<Vec<usize>>,
    first_nonblank: Option<Vec<usize>>,
    last_nonblank: Option<Vec<usize>>,
    sort: Option<Rules<Sort>>,
    dedup: Option<Dedup>,
    running_sum: Option<Vec<usize>>,
    delta: Option<Vec<usize>>,
    moving_avg: Option<Vec<usize>>,
    moving_sum: Option<Vec<usize>>,
    moving_min: Option<Vec<usize>>,
    moving_max: Option<Vec<usize>>,
    moving_range: Option<Vec<usize>>,
    moving_nonblank: Option<Vec<usize>>,
    moving_blank: Option<Vec<usize>>,
    moving_distinct: Option<Vec<usize>>,
    moving_duplicates: Option<Vec<usize>>,
    rank: Option<Vec<usize>>,
    dense_rank: Option<Vec<usize>>,
    rank_asc: Option<Vec<usize>>,
    dense_rank_asc: Option<Vec<usize>>,
    frequency: Option<Vec<usize>>,
    occurrence: Option<Vec<usize>>,
    partition_sum: Option<Vec<usize>>,
    partition_avg: Option<Vec<usize>>,
    partition_min: Option<Vec<usize>>,
    partition_max: Option<Vec<usize>>,
    partition_range: Option<Vec<usize>>,
    partition_median: Option<Vec<usize>>,
    partition_q1: Option<Vec<usize>>,
    partition_q3: Option<Vec<usize>>,
    partition_iqr: Option<Vec<usize>>,
    partition_nonblank: Option<Vec<usize>>,
    partition_distinct: Option<Vec<usize>>,
    partition_blank: Option<Vec<usize>>,
    partition_duplicates: Option<Vec<usize>>,
    partition_mode: Option<Vec<usize>>,
    partition_first_nonblank: Option<Vec<usize>>,
    partition_last_nonblank: Option<Vec<usize>>,
    lag: Option<Vec<usize>>,
    lead: Option<Vec<usize>>,
    shift: Option<usize>,
    window: Option<usize>,
    partition_by: Option<Vec<usize>>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
    columns: Option<Vec<usize>>,
}
#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Dedup {
    columns: Vec<usize>,
    #[serde(default)]
    keep: Keep,
}

#[derive(Default, serde::Deserialize)]
#[serde(rename_all = "lowercase")]
enum Keep {
    #[default]
    First,
    Last,
    Single,
    Repeated,
}

impl Dedup {
    fn apply(&self, rows: &mut Rows, start: usize, width: usize) -> Result<()> {
        let columns = indices(&self.columns, width)?;
        // 借用原始欄值作複合鍵，先記錄位置，最後一次移除列以維持排序。
        let mut groups = HashMap::new();
        for (index, row) in rows.iter().enumerate().skip(start) {
            let key: Vec<_> = columns.iter().map(|&col| row[col].as_str()).collect();
            let span = groups.entry(key).or_insert((index, index));
            span.1 = index;
        }
        let repeated = matches!(self.keep, Keep::Repeated);
        let mut keep = vec![repeated; rows.len()];
        for (first, last) in groups.into_values() {
            match self.keep {
                Keep::First => keep[first] = true,
                Keep::Last => keep[last] = true,
                Keep::Single => keep[first] = first == last,
                Keep::Repeated if first == last => keep[first] = false,
                Keep::Repeated => {}
            }
        }
        keep[..start].fill(true);
        let mut flags = keep.into_iter();
        rows.retain(|_| flags.next().unwrap());
        Ok(())
    }
}

#[derive(serde::Deserialize)]
#[serde(untagged)]
enum Rules<T> {
    One(T),
    Many(Vec<T>),
}

impl<T> Rules<T> {
    fn items(&self) -> Result<&[T]> {
        match self {
            Self::One(item) => Ok(std::slice::from_ref(item)),
            Self::Many(list) => {
                ensure!(
                    (1..=8).contains(&list.len()),
                    "篩選或排序須有 1 至 8 個條件"
                );
                Ok(list)
            }
        }
    }
}

#[derive(Default, serde::Deserialize)]
#[serde(rename_all = "lowercase")]
enum FilterMode {
    #[default]
    All,
    Any,
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct Filter {
    column: usize,
    equals: Option<String>,
    contains: Option<String>,
    not_equals: Option<String>,
    not_contains: Option<String>,
    starts_with: Option<String>,
    ends_with: Option<String>,
    one_of: Option<Vec<String>>,
    none_of: Option<Vec<String>>,
    number: Option<NumberFilter>,
    blank: Option<bool>,
}

enum Predicate<'a> {
    Blank(bool),
    Membership { values: HashSet<&'a str>, include: bool },
    Equals(&'a str),
    Contains(&'a str),
    NotEquals(&'a str),
    NotContains(&'a str),
    StartsWith(&'a str),
    EndsWith(&'a str),
    Number((std::ops::Bound<Decimal>, std::ops::Bound<Decimal>)),
}

impl Filter {
    fn prepare(&self, width: usize) -> Result<(usize, Predicate<'_>)> {
        let col = column(self.column, width)?;
        fn membership(values: Option<&[String]>, include: bool) -> Result<Option<Predicate<'_>>> {
            values.map(|items| {
                ensure!(!items.is_empty(), "篩選清單至少需要一個值");
                Ok(Predicate::Membership {
                    values: items.iter().map(String::as_str).collect(),
                    include,
                })
            }).transpose()
        }
        let mut tests = [
            membership(self.one_of.as_deref(), true)?,
            membership(self.none_of.as_deref(), false)?,
            self.equals.as_deref().map(Predicate::Equals),
            self.contains.as_deref().map(Predicate::Contains),
            self.not_equals.as_deref().map(Predicate::NotEquals),
            self.not_contains.as_deref().map(Predicate::NotContains),
            self.starts_with.as_deref().map(Predicate::StartsWith),
            self.ends_with.as_deref().map(Predicate::EndsWith),
            self.blank.map(Predicate::Blank),
            self.number
                .as_ref()
                .map(NumberFilter::bounds)
                .transpose()?
                .map(Predicate::Number),
        ]
        .into_iter()
        .flatten();
        let test = tests.next().context("請指定篩選條件")?;
        ensure!(tests.next().is_none(), "每項篩選只能指定一種條件");
        Ok((col, test))
    }
}

pub(crate) fn trim_cell(value: &str) -> &str {
    value.trim_matches([' ', '\t', '\n', '\r'])
}

fn is_blank(value: &str) -> bool {
    trim_cell(value).is_empty()
}

impl Predicate<'_> {
    fn matches(&self, s: &str) -> bool {
        use std::ops::RangeBounds;
        match self {
            Self::Membership { values, include } => values.contains(s) == *include,
            Self::Blank(v) => is_blank(s) == *v,
            Self::Equals(v) => s == *v,
            Self::Contains(v) => s.contains(*v),
            Self::NotEquals(v) => s != *v,
            Self::NotContains(v) => !s.contains(*v),
            Self::StartsWith(v) => s.starts_with(*v),
            Self::EndsWith(v) => s.ends_with(*v),
            Self::Number(range) => decimal(s).is_some_and(|n| range.contains(&n)),
        }
    }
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
pub(crate) enum Decimal {
    Negative(std::cmp::Reverse<(usize, String, String)>),
    Positive((usize, String, String)),
}

pub(crate) fn decimal(text: &str) -> Option<Decimal> {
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
    fn add(&mut self, number: &Decimal) {
        self.accumulate(number, 1);
    }

    fn accumulate(&mut self, number: &Decimal, factor: i32) {
        let (sign, whole, fraction) = match number {
            Decimal::Negative(std::cmp::Reverse((_, w, f))) => (-1, w, f),
            Decimal::Positive((_, w, f)) => (1, w, f),
        };
        let sign = sign * factor;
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
    }

    fn text(&self, division: Option<(u32, usize)>) -> String {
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
        let split = digits.len() - self.fraction.len();
        if let Some((n, precision)) = division {
            // 多算一位決定是否進位。先除絕對值，最後套用符號。
            digits.resize(split + precision + 1, b'0');
            let mut remainder = 0;
            for d in &mut digits {
                let next = remainder * 10 + u32::from(*d - b'0');
                *d = b'0' + (next / n) as u8;
                remainder = next % n;
            }
            if digits.pop().unwrap() >= b'5' {
                for d in digits.iter_mut().rev() {
                    if *d != b'9' {
                        *d += 1;
                        break;
                    }
                    *d = b'0';
                }
                if digits.iter().all(|&d| d == b'0') {
                    digits.insert(0, b'1');
                }
            }
        }
        let scale = division.map_or(self.fraction.len(), |(_, precision)| precision);
        let (whole, fraction) = digits.split_at(digits.len() - scale);
        let whole = std::str::from_utf8(whole).unwrap().trim_start_matches('0');
        let fraction = std::str::from_utf8(fraction).unwrap().trim_end_matches('0');
        let mut result = String::new();
        if negative && !(whole.is_empty() && fraction.is_empty()) {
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

// 只要求不重複計數時不保存頻率。同欄同時要求兩項時共用一份索引。
enum TextIndex<'a> {
    Distinct(HashSet<&'a str>),
    Frequencies(HashMap<&'a str, (u32, u32)>),
}

#[derive(Default)]
struct Stats<'a> {
    text: Option<Box<TextIndex<'a>>>,
    first: &'a str,
    last: &'a str,
    count: u32,
    sum: Sum,
    min: Option<Decimal>,
    max: Option<Decimal>,
    samples: Option<Box<Vec<Decimal>>>,
}

#[derive(Default)]
struct ColumnStats {
    column: usize,
    total: bool,
    min: bool,
    max: bool,
    quantiles: bool,
    distinct: bool,
    mode: bool,
    endpoints: bool,
}

impl<'a> Stats<'a> {
    fn add(&mut self, raw: &'a str, spec: &ColumnStats) -> Result<()> {
        if is_blank(raw) {
            return Ok(());
        }
        self.count += 1;
        if spec.endpoints {
            if self.count == 1 {
                self.first = raw;
            }
            self.last = raw;
        }
        if spec.mode || spec.distinct {
            let index = self.text.get_or_insert_with(|| {
                Box::new(if spec.mode {
                    TextIndex::Frequencies(HashMap::new())
                } else {
                    TextIndex::Distinct(HashSet::new())
                })
            });
            match index.as_mut() {
                TextIndex::Distinct(values) => {
                    values.insert(raw);
                }
                TextIndex::Frequencies(values) => {
                    values.entry(raw).or_insert((0, self.count)).0 += 1;
                }
            }
        }
        if !spec.total && !spec.min && !spec.max && !spec.quantiles {
            return Ok(());
        }
        let value =
            decimal(raw).with_context(|| format!("第 {} 欄含無效的十進位數字", spec.column + 1))?;
        if spec.total {
            self.sum.add(&value);
        }
        if spec.min && self.min.as_ref().is_none_or(|old| value < *old) {
            self.min = Some(value.clone());
        }
        if spec.quantiles {
            self.samples
                .get_or_insert_with(Default::default)
                .push(value.clone());
        }
        if spec.max && self.max.as_ref().is_none_or(|old| value > *old) {
            self.max = Some(value);
        }
        Ok(())
    }

    fn result(&mut self, op: &str, rows: usize) -> String {
        if op == "nonblank" {
            return self.count.to_string();
        }
        if op == "blank" {
            return (rows - self.count as usize).to_string();
        }
        if matches!(op, "distinct" | "duplicates") {
            let unique = match self.text.as_deref() {
                Some(TextIndex::Distinct(values)) => values.len(),
                Some(TextIndex::Frequencies(values)) => values.len(),
                None => 0,
            };
            return if op == "distinct" { unique } else { self.count as usize - unique }.to_string();
        }
        if self.count == 0 {
            return String::new();
        }
        let number = match op {
            "sum" => return self.sum.text(None),
            "first_nonblank" => return self.first.to_owned(),
            "last_nonblank" => return self.last.to_owned(),
            "avg" => return self.sum.text(Some((self.count, 6))),
            "mode" => {
                let Some(TextIndex::Frequencies(values)) = self.text.as_deref() else {
                    unreachable!()
                };
                // 同票依首次出現的列序，與雜湊表的迭代順序無關。
                return values
                    .iter()
                    .max_by_key(|(_, (n, first))| (*n, std::cmp::Reverse(*first)))
                    .map(|(&value, _)| value.to_owned())
                    .unwrap_or_default();
            }
            "median" | "q1" | "q3" | "iqr" => {
                let values = self.samples.as_mut().unwrap();
                // 包含端點的線性插值。四倍權重維持整數，差值也只需除一次。
                let mut weighted = Sum::default();
                let mut add = |quarter: usize, sign: i32| {
                    let rank = (values.len() - 1) * quarter;
                    let weight = (rank % 4) as i32;
                    let (_, left, higher) = values.select_nth_unstable(rank / 4);
                    weighted.accumulate(left, sign * (4 - weight));
                    if weight != 0 {
                        weighted.accumulate(higher.iter().min().unwrap(), sign * weight);
                    }
                };
                match op {
                    "median" => add(2, 1),
                    "q1" => add(1, 1),
                    "q3" => add(3, 1),
                    _ => {
                        add(3, 1);
                        add(1, -1);
                    }
                }
                return weighted.text(Some((4, weighted.fraction.len() + 2)));
            }
            "range" => {
                let mut difference = Sum::default();
                difference.add(self.max.as_ref().unwrap());
                difference.accumulate(self.min.as_ref().unwrap(), -1);
                return difference.text(None);
            }
            "min" => self.min.as_ref(),
            "max" => self.max.as_ref(),
            _ => unreachable!(),
        };
        number.unwrap().text()
    }
}

impl Decimal {
    fn text(&self) -> String {
        let (sign, w, f) = match self {
            Decimal::Negative(std::cmp::Reverse((_, w, f))) => ("-", w, f),
            Decimal::Positive((_, w, f)) => ("", w, f),
        };
        format!(
            "{}{}{}{}",
            sign,
            if w.is_empty() { "0" } else { w },
            if f.is_empty() { "" } else { "." },
            f
        )
    }
}

// 同一個來源欄只剖析一次，平均與合計共用逐位加總的結果。
fn metric_plan<'a>(metrics: &[(&'a str, usize)]) -> (Vec<ColumnStats>, Vec<(&'a str, usize)>) {
    let mut specs = Vec::<ColumnStats>::new();
    let mut index = HashMap::new();
    let mut plan = Vec::new();
    for &(op, column) in metrics {
        let i = *index.entry(column).or_insert_with(|| {
            specs.push(ColumnStats {
                column,
                ..Default::default()
            });
            specs.len() - 1
        });
        match op {
            "sum" | "avg" => specs[i].total = true,
            "min" => specs[i].min = true,
            "max" => specs[i].max = true,
            "median" | "q1" | "q3" | "iqr" => specs[i].quantiles = true,
            "range" => {
                specs[i].min = true;
                specs[i].max = true;
            }
            "nonblank" | "blank" => {}
            "distinct" | "duplicates" => specs[i].distinct = true,
            "mode" => specs[i].mode = true,
            "first_nonblank" | "last_nonblank" => specs[i].endpoints = true,
            _ => unreachable!(),
        }
        plan.push((op, i));
    }
    (specs, plan)
}

// 分組鍵直接借用原始儲存格，不為每筆明細另建一份字串索引。
struct GroupKey<'a> {
    row: &'a [String],
    columns: &'a [usize],
}

impl GroupKey<'_> {
    fn cells(&self) -> impl Iterator<Item = &str> {
        self.columns.iter().map(|&i| self.row[i].as_str())
    }
}

impl Hash for GroupKey<'_> {
    fn hash<H: Hasher>(&self, state: &mut H) {
        for cell in self.cells() {
            cell.hash(state);
        }
    }
}

impl PartialEq for GroupKey<'_> {
    fn eq(&self, other: &Self) -> bool {
        self.cells().eq(other.cells())
    }
}

impl Eq for GroupKey<'_> {}

fn grouped(rows: &Rows, start: usize, keys: &[usize], metrics: &[(&str, usize)]) -> Result<Rows> {
    let (specs, plan) = metric_plan(metrics);
    let width = keys.len() + 1 + metrics.len();
    // 將同組列按輸入順序串接。一次只保留一組的數值、樣本與相異值，
    // 不必為每一格樞紐統計同時配置一整套累加器。
    struct Group {
        first: usize,
        last: usize,
        count: usize,
    }
    let mut groups = Vec::new();
    let mut next = Vec::new();
    if keys.is_empty() {
        groups.push(Group { first: start, last: start, count: rows.len() - start });
    } else {
        if !specs.is_empty() {
            next.resize(rows.len(), rows.len());
        }
        let mut slots = HashMap::new();
        for (index, row) in rows.iter().enumerate().skip(start) {
            let key = GroupKey { row, columns: keys };
            let slot = *slots.entry(key).or_insert_with(|| {
                groups.push(Group { first: index, last: index, count: 0 });
                groups.len() - 1
            });
            let group = &mut groups[slot];
            if !next.is_empty() && group.count != 0 {
                next[group.last] = index;
            }
            group.last = index;
            group.count += 1;
        }
    }
    ensure!(
        (groups.len() + start) * width <= MAX_CELLS,
        "分組結果超過 {MAX_CELLS} 格"
    );
    let mut output = Vec::with_capacity(groups.len() + start);
    let project = |index: usize| {
        let mut row = Vec::with_capacity(width);
        row.extend(keys.iter().map(|&k| rows[index][k].clone()));
        row
    };
    if start != 0 {
        let mut title = project(0);
        title.push("count".into());
        title.extend(metrics.iter().map(|(op, k)| format!("{op}_{}", k + 1)));
        output.push(title);
    }
    let mut values = Vec::with_capacity(specs.len());
    for Group { first, count, .. } in groups {
        let mut row = project(first);
        row.push(count.to_string());
        if !specs.is_empty() {
            values.clear();
            values.resize_with(specs.len(), Stats::default);
            let mut index = first;
            while index < rows.len() {
                for (stats, spec) in values.iter_mut().zip(&specs) {
                    stats.add(&rows[index][spec.column], spec)?;
                }
                index = if keys.is_empty() { index + 1 } else { next[index] };
            }
            row.extend(plan.iter().map(|&(op, i)| values[i].result(op, count)));
        }
        output.push(row);
    }
    Ok(output)
}

// 每個分區只存最近幾列，空白會讓舊資料移出，但不納入分母。
#[derive(Default)]
struct MovingWindow {
    values: VecDeque<Option<Decimal>>,
    total: Sum,
    count: u32,
}

impl MovingWindow {
    fn push(&mut self, value: Option<Decimal>, window: usize, average: bool, budget: &mut usize) -> Result<String> {
        if self.values.len() == window && let Some(Some(old)) = self.values.pop_front() {
            self.total.accumulate(&old, -1);
            self.count -= 1;
            while self.total.whole.len() > 1 && self.total.whole.last() == Some(&0) {
                self.total.whole.pop();
            }
            while self.total.fraction.last() == Some(&0) {
                self.total.fraction.pop();
            }
        }
        if let Some(number) = &value {
            self.total.add(number);
            self.count += 1;
        }
        self.values.push_back(value);
        if self.count == 0 {
            return Ok(String::new());
        }
        *budget = budget.checked_sub(self.total.whole.len() + self.total.fraction.len())
            .context("移動統計數字總位數超過上限")?;
        Ok(self.total.text(average.then_some((self.count, 6))))
    }
}

// 每個候選最多入列和出列各一次。相等時保留較晚到期的數值。
#[derive(Default)]
struct MovingExtreme {
    position: usize,
    candidates: VecDeque<(usize, Decimal)>,
}

impl MovingExtreme {
    fn push(&mut self, value: Option<Decimal>, window: usize, maximum: bool) {
        let pos = self.position;
        self.position += 1;
        if self.candidates.front().is_some_and(|(at, _)| at + window <= pos) {
            self.candidates.pop_front();
        }
        if let Some(value) = value {
            while self.candidates.back().is_some_and(|(_, old)| {
                if maximum { old <= &value } else { old >= &value }
            }) {
                self.candidates.pop_back();
            }
            self.candidates.push_back((pos, value));
        }
    }

    fn front(&self) -> Option<&Decimal> {
        self.candidates.front().map(|(_, value)| value)
    }
}

// 依資料出現順序逐筆累計，交錯的鍵共用同一份餘額，不改變輸出順序。
fn running_metrics(rows: &mut Rows, start: usize, width: usize, keys: &[usize], fields: &[usize], deltas: &[usize], averages: &[usize], totals: &[usize], minima: &[usize], maxima: &[usize], ranges: &[usize], nonblank: &[usize], blank: &[usize], window: usize) -> Result<()> {
    ensure!(rows.len() * (width + fields.len() + deltas.len() + averages.len() + totals.len() + minima.len() + maxima.len() + ranges.len() + nonblank.len() + blank.len()) <= MAX_CELLS, "逐筆結果超過 {MAX_CELLS} 格");
    if start == 1 {
        let names: HashSet<_> = rows[0].iter().map(String::as_str).collect();
        let extra: Vec<_> = fields.iter().map(|col| format!("running_sum_{}", col + 1))
            .chain(deltas.iter().map(|col| format!("delta_{}", col + 1)))
            .chain(averages.iter().map(|col| format!("moving_avg_{}", col + 1)))
            .chain(totals.iter().map(|col| format!("moving_sum_{}", col + 1)))
            .chain(minima.iter().map(|col| format!("moving_min_{}", col + 1)))
            .chain(maxima.iter().map(|col| format!("moving_max_{}", col + 1)))
            .chain(ranges.iter().map(|col| format!("moving_range_{}", col + 1)))
            .chain(nonblank.iter().map(|col| format!("moving_nonblank_{}", col + 1)))
            .chain(blank.iter().map(|col| format!("moving_blank_{}", col + 1))).collect();
        ensure!(!extra.iter().any(|name| names.contains(name.as_str())), "逐筆計算欄名與原欄名重複");
        rows[0].extend(extra);
    }
    // 同欄的全距與極值共用佇列。預先建立索引，逐列只更新一次。
    let mut slots = HashMap::new();
    let mut changes = Vec::new();
    let mut queues = 0;
    let mut slot = |col: usize, maximum: bool| {
        let index = *slots.entry(col).or_insert_with(|| {
            changes.push((col, [None; 2]));
            changes.len() - 1
        });
        *changes[index].1[usize::from(maximum)].get_or_insert_with(|| {
            queues += 1;
            queues - 1
        })
    };
    let mut outputs = Vec::new();
    for &col in minima { outputs.push((slot(col, false), None)); }
    for &col in maxima { outputs.push((slot(col, true), None)); }
    for &col in ranges { outputs.push((slot(col, true), Some(slot(col, false)))); }
    let mut groups = HashMap::new();
    // 限制反覆格式化長位數小數的成本，即使正負相抵也計入。
    let mut budget = 4 * MAX_BYTES;
    for row in &mut rows[start..] {
        let key: Vec<_> = keys.iter().map(|&i| row[i].clone()).collect();
        let (sums, previous, moving, extremes, presence) = groups.entry(key).or_insert_with(|| (
            Vec::from_iter(fields.iter().map(|_| Sum::default())),
            vec![None; deltas.len()],
            Vec::from_iter(averages.iter().chain(totals).map(|_| MovingWindow::default())),
            Vec::from_iter((0..queues).map(|_| MovingExtreme::default())),
            vec![(VecDeque::new(), 0usize); nonblank.len() + blank.len()],
        ));
        for (&col, sum) in fields.iter().zip(sums) {
            if !is_blank(&row[col]) {
                sum.add(&decimal(&row[col]).with_context(|| format!("第 {} 欄含非十進位數值", col + 1))?);
            }
            budget = budget.checked_sub(sum.whole.len() + sum.fraction.len()).context("累計數字總位數超過上限")?;
            row.push(sum.text(None));
        }
        for (&col, last) in deltas.iter().zip(previous) {
            let mut change = Sum::default();
            if !is_blank(&row[col]) {
                let value = decimal(&row[col]).with_context(|| format!("第 {} 欄含非十進位數值", col + 1))?;
                if let Some(before) = last.as_ref() {
                    change.add(&value);
                    change.accumulate(before, -1);
                }
                *last = Some(value);
            }
            row.push(change.text(None));
        }
        let read = |raw: &str, col: usize| -> Result<Option<Decimal>> {
            if is_blank(raw) {
                Ok(None)
            } else {
                Ok(Some(decimal(raw).with_context(|| format!("第 {} 欄含非十進位數值", col + 1))?))
            }
        };
        for (i, (&col, state)) in averages.iter().chain(totals).zip(moving).enumerate() {
            row.push(state.push(read(&row[col], col)?, window, i < averages.len(), &mut budget)?);
        }
        for &(col, [low, high]) in &changes {
            let value = read(&row[col], col)?;
            if let Some(index) = low {
                if high.is_none() {
                    extremes[index].push(value, window, false);
                    continue;
                }
                extremes[index].push(value.clone(), window, false);
            }
            if let Some(index) = high {
                extremes[index].push(value, window, true);
            }
        }
        for &(index, lower) in &outputs {
            let text = match (extremes[index].front(), lower) {
                (None, _) => String::new(),
                (Some(n), None) => n.text(),
                (Some(high), Some(low)) => {
                    let mut difference = Sum::default();
                    difference.add(high);
                    difference.accumulate(extremes[low].front().context("移動全距缺少最小值")?, -1);
                    difference.text(None)
                }
            };
            budget = budget.checked_sub(text.len()).context("移動統計數字總位數超過上限")?;
            row.push(text);
        }
        // 只保留每格是否符合條件，無須複製儲存格文字或重掃整個視窗。
        for (i, (&col, (queue, count))) in nonblank.iter().chain(blank).zip(presence).enumerate() {
            if queue.len() == window && queue.pop_front() == Some(true) {
                *count -= 1;
            }
            let hit = is_blank(&row[col]) == (i >= nonblank.len());
            queue.push_back(hit);
            *count += usize::from(hit);
            row.push(count.to_string());
        }
    }
    Ok(())
}

// 先把分區編成索引。各欄只排序數值和列號，避免重排或複製整列。
fn append_partition_columns(rows: &mut Rows, start: usize, keys: &[usize],
    unique: [&[usize]; 2], window: usize, rank_fields: [&[usize]; 4], counts: [&[usize]; 2], metrics: &[(&str, usize)], neighbors: [&[usize]; 2], shift: usize) -> Result<()> {
    let data = &mut rows[start..];
    let partitions: Vec<usize> = {
        let mut ids = HashMap::new();
        data.iter().map(|row| {
            let key: Vec<_> = keys.iter().map(|&i| row[i].as_str()).collect();
            let next = ids.len();
            *ids.entry(key).or_insert(next)
        }).collect()
    };
    // 相異與重複共用同欄的滑動視窗。借用原文計數，逐欄釋放，不複製儲存格。
    let mut rolling = HashMap::<usize, [Option<usize>; 2]>::new();
    let mut labels = Vec::new();
    for (mode, prefix) in ["moving_distinct", "moving_duplicates"].iter().enumerate() {
        for &col in unique[mode] {
            rolling.entry(col).or_default()[mode] = Some(labels.len());
            labels.push(format!("{prefix}_{}", col + 1));
        }
    }
    if !labels.is_empty() && !rows.is_empty() {
        let base = rows[0].len();
        if start == 1 {
            let existing: HashSet<_> = rows[0].iter().collect();
            ensure!(labels.iter().all(|n| !existing.contains(n)), "逐筆計算欄名與原欄名重複");
            rows[0].extend(labels.iter().cloned());
        }
        let data = &mut rows[start..];
        for row in data.iter_mut() {
            row.resize(base + labels.len(), String::new());
        }
        for (col, offsets) in rolling {
            let mut groups = HashMap::new();
            let mut results = Vec::with_capacity(data.len());
            for (row, &group) in data.iter().zip(&partitions) {
                let (queue, freq, filled) = groups.entry(group).or_insert_with(||
                    (VecDeque::<Option<&str>>::new(), HashMap::<&str, usize>::new(), 0usize));
                if queue.len() == window && let Some(Some(old)) = queue.pop_front() {
                    let count = freq.get_mut(old).unwrap();
                    *count -= 1;
                    if *count == 0 { freq.remove(old); }
                    *filled -= 1;
                }
                let value = (!is_blank(&row[col])).then_some(row[col].as_str());
                queue.push_back(value);
                if let Some(value) = value {
                    *freq.entry(value).or_default() += 1;
                    *filled += 1;
                }
                results.push([freq.len(), *filled - freq.len()]);
            }
            drop(groups);
            for (row, pair) in data.iter_mut().zip(results) {
                for (offset, value) in offsets.iter().zip(pair) {
                    if let Some(offset) = offset { row[base + offset] = value.to_string(); }
                }
            }
        }
    }
    // 相同來源欄只排序一次。正反走訪共用索引，輸出仍依查詢的欄序排列。
    let mut slots = std::collections::BTreeMap::<usize, [Option<usize>; 4]>::new();
    let mut names = Vec::new();
    let prefixes = ["rank", "dense_rank", "rank_asc", "dense_rank_asc"];
    for (mode, cols) in rank_fields.into_iter().enumerate() {
        for &col in cols {
            slots.entry(col).or_default()[mode] = Some(names.len());
            names.push(format!("{}_{}", prefixes[mode], col + 1));
        }
    }
    let count = names.len();
    if count > 0 && start == 1 {
        let existing: HashSet<_> = rows[0].iter().collect();
        ensure!(names.iter().all(|n| !existing.contains(n)), "逐筆計算欄名與原欄名重複");
        rows[0].extend(names);
    }
    let data = &mut rows[start..];
    if count > 0 {
        for row in data.iter_mut() {
            row.resize(row.len() + count, String::new());
        }
    }
    for (col, offsets) in slots {
        let mut sorted = Vec::new();
        for (idx, row) in data.iter().enumerate() {
            if !is_blank(&row[col]) {
                let value = decimal(&row[col]).with_context(|| format!("第 {} 欄含非十進位數值", col + 1))?;
                sorted.push((partitions[idx], value, idx));
            }
        }
        sorted.sort_unstable();
        for (direction, pair) in offsets.chunks_exact(2).enumerate() {
            if pair == [None, None] { continue; }
            let (mut first, mut rank, mut dense) = (0, 0, 0);
            let mut previous = None;
            for pos in 0..sorted.len() {
                let i = if direction == 0 { sorted.len() - 1 - pos } else { pos };
                let (group, value, idx) = &sorted[i];
                if previous.is_none_or(|(g, _)| g != group) {
                    first = pos;
                    rank = 1;
                    dense = 1;
                } else if previous.is_some_and(|(_, v)| v != value) {
                    rank = pos - first + 1;
                    dense += 1;
                }
                previous = Some((group, value));
                let row = &mut data[*idx];
                let base = row.len() - count;
                if let Some(slot) = pair[0] { row[base + slot] = rank.to_string(); }
                if let Some(slot) = pair[1] { row[base + slot] = dense.to_string(); }
            }
        }
    }
    // 每個來源欄獨立計數，分區和原文組成鍵。以索引保留次序，不複製儲存格。
    for (prefix, fields) in ["frequency", "occurrence"].into_iter().zip(counts) {
        for &col in fields {
            if start == 1 {
                let name = format!("{prefix}_{}", col + 1);
                ensure!(!rows[0].contains(&name), "逐筆計算欄名與原欄名重複");
                rows[0].push(name);
            }
            let data = &mut rows[start..];
            let mut totals = HashMap::new();
            let mut values = Vec::with_capacity(data.len());
            for (row, &group) in data.iter().zip(&partitions) {
                let count = totals.entry((group, row[col].as_str())).or_insert(0usize);
                *count += 1;
                values.push(*count);
            }
            if prefix == "frequency" {
                for ((row, &group), value) in data.iter().zip(&partitions).zip(&mut values) {
                    *value = totals[&(group, row[col].as_str())];
                }
            }
            for (row, value) in data.iter_mut().zip(values) {
                row.push(value.to_string());
            }
        }
    }
    // 只保存列號，原始欄位不會被後續附加的欄位覆寫。
    if !metrics.is_empty() || neighbors.iter().any(|cols| !cols.is_empty()) {
        let mut groups: Vec<Vec<usize>> = Vec::new();
        for (i, group) in partitions.into_iter().enumerate() {
            if group == groups.len() {
                groups.push(Vec::new());
            }
            groups[group].push(start + i);
        }
        let (specs, plan) = metric_plan(metrics);
        if start == 1 {
            let mut names: HashSet<_> = rows[0].iter().cloned().collect();
            let titles = metrics.iter().map(|(op,col)| format!("partition_{op}_{}", col+1))
                .chain(["lag", "lead"].into_iter().zip(neighbors).flat_map(|(prefix, cols)| {
                    cols.iter().map(move |col| format!("{prefix}_{}", col+1))
                }));
            for title in titles {
                ensure!(names.insert(title.clone()), "逐筆計算欄名與原欄名重複");
                rows[0].push(title);
            }
        }
        // 分區逐一處理。相同欄位共用加總、分位數樣本與原文計數，完成後即釋放。
        let mut budget = 4 * MAX_BYTES;
        for group in &groups {
            if !plan.is_empty() {
                let mut stats: Vec<_> = specs.iter().map(|_| Stats::default()).collect();
                for &source in group {
                    for (value, spec) in stats.iter_mut().zip(&specs) {
                        value.add(&rows[source][spec.column], spec)?;
                    }
                }
                let mut results = Vec::with_capacity(plan.len());
                for &(op, slot) in &plan {
                    let value = stats[slot].result(op, group.len());
                    budget = budget.checked_sub(value.len() * group.len())
                        .context("分區統計結果超過上限")?;
                    results.push(value);
                }
                drop(stats);
                for &dest in group {
                    rows[dest].extend(results.iter().cloned());
                }
            }
            for (prefix, cols) in ["lag", "lead"].into_iter().zip(neighbors) {
                for &col in cols {
                    for (i, &dest) in group.iter().enumerate() {
                        let from = if prefix == "lag" { i.checked_sub(shift) } else { Some(i + shift) };
                        let value = from.and_then(|j| group.get(j))
                            .map(|&j| rows[j][col].clone()).unwrap_or_default();
                        rows[dest].push(value);
                    }
                }
            }
        }
    }
    Ok(())
}

impl Query {
    pub(crate) fn parse(raw: &str) -> Result<Self> {
        ensure!(raw.len() <= QUERY_BYTES, "查詢條件超過 32 KiB");
        serde_json::from_str(raw).context("查詢條件須為有效的表格查詢 JSON")
    }
    fn apply(&self, rows: &mut Rows, width: usize, force_header: bool) -> Result<usize> {
        let limit = self.limit.unwrap_or(MAX_CELLS);
        ensure!(
            self.offset <= MAX_CELLS && limit <= MAX_CELLS,
            "略過列數和最多列數須為 0 至 {MAX_CELLS}"
        );
        ensure!(!(self.pivot_totals || self.pivot_column_totals) || self.pivot.is_some(), "總計需要樞紐欄");
        let header = self.header || force_header;
        let start = usize::from(header);
        if let Some(filters) = &self.filter {
            let tests = filters
                .items()?
                .iter()
                .map(|f| f.prepare(width))
                .collect::<Result<Vec<_>>>()?;
            let mut first = header;
            rows.retain(|row| {
                if std::mem::take(&mut first) {
                    return true;
                }
                let mut hits = tests.iter().map(|(col, test)| test.matches(&row[*col]));
                match self.filter_mode {
                    FilterMode::All => hits.all(|hit| hit),
                    FilterMode::Any => hits.any(|hit| hit),
                }
            });
        }
        let mut metrics = Vec::new();
        for (op, fields) in [
            ("sum", &self.sum),
            ("avg", &self.avg),
            ("min", &self.min),
            ("max", &self.max),
            ("median", &self.median),
            ("q1", &self.q1),
            ("q3", &self.q3),
            ("iqr", &self.iqr),
            ("range", &self.range),
            ("nonblank", &self.nonblank),
            ("distinct", &self.distinct),
            ("blank", &self.blank),
            ("duplicates", &self.duplicates),
            ("mode", &self.mode),
            ("first_nonblank", &self.first_nonblank),
            ("last_nonblank", &self.last_nonblank),
        ] {
            if let Some(list) = fields {
                metrics.extend(indices(list, width)?.into_iter().map(|col| (op, col)));
            }
        }
        let mut footer = None;
        let width = if let Some(fields) = &self.unpivot {
            ensure!(header, "欄轉列需要首列欄名");
            ensure!(self.pivot.is_none() && self.group_by.is_none() && metrics.is_empty(),
                    "欄轉列不能同時分組、統計或展開樞紐表");
            *rows = pivot::unpivot(rows, &indices(fields, width)?)?;
            rows[0].len()
        } else if let Some(pivot) = &self.pivot {
            ensure!(header, "樞紐分析需要首列欄名");
            let keys = indices(self.group_by.as_deref().unwrap_or_default(), width)?;
            (*rows, footer) = pivot::expand(
                rows, width, &keys, pivot, &metrics, self.pivot_totals, self.pivot_column_totals,
            )?;
            rows[0].len()
        } else if self.group_by.is_some() || !metrics.is_empty() {
            let keys = self
                .group_by
                .as_ref()
                .map(|v| indices(v, width))
                .transpose()?
                .unwrap_or_default();
            *rows = grouped(rows, start, &keys, &metrics)?;
            keys.len() + 1 + metrics.len()
        } else {
            width
        };
        if let Some(sorts) = &self.sort {
            let rules = sorts.items()?;
            let columns = indices(&rules.iter().map(|s| s.column).collect::<Vec<_>>(), width)?;
            // 由次要欄開始穩定排序，每次只須快取單欄的十進位值。
            for (sort, col) in rules.iter().zip(columns).rev() {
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
        }
        if let Some(dedup) = &self.dedup {
            dedup.apply(rows, start, width)?;
        }
        let window = self.window.unwrap_or(3);
        let has_window = self.moving_avg.is_some() || self.moving_sum.is_some()
            || self.moving_min.is_some() || self.moving_max.is_some() || self.moving_range.is_some()
            || self.moving_nonblank.is_some() || self.moving_blank.is_some()
            || self.moving_distinct.is_some() || self.moving_duplicates.is_some();
        ensure!(self.window.is_none() || has_window, "視窗列數需搭配移動統計欄");
        ensure!((1..=MAX_CELLS).contains(&window), "視窗列數須為 1 至 {MAX_CELLS}");
        let counts = self.frequency.is_some() || self.occurrence.is_some();
        let mut summaries = Vec::new();
        for (op, fields) in [
            ("sum", &self.partition_sum),
            ("avg", &self.partition_avg),
            ("min", &self.partition_min),
            ("max", &self.partition_max),
            ("range", &self.partition_range),
            ("median", &self.partition_median),
            ("q1", &self.partition_q1),
            ("q3", &self.partition_q3),
            ("iqr", &self.partition_iqr),
            ("nonblank", &self.partition_nonblank),
            ("distinct", &self.partition_distinct),
            ("blank", &self.partition_blank),
            ("duplicates", &self.partition_duplicates),
            ("mode", &self.partition_mode),
            ("first_nonblank", &self.partition_first_nonblank),
            ("last_nonblank", &self.partition_last_nonblank),
        ] {
            if let Some(list) = fields {
                summaries.extend(indices(list, width)?.into_iter().map(|col| (op, col)));
            }
        }
        let neighbors = self.lag.is_some() || self.lead.is_some();
        let shift = self.shift.unwrap_or(1);
        ensure!(self.shift.is_none() || neighbors, "跨列距離需搭配前列或後列");
        ensure!((1..=MAX_CELLS).contains(&shift), "跨列距離須為 1 至 {MAX_CELLS}");
        let width = if counts || !summaries.is_empty() || neighbors || self.running_sum.is_some() || self.delta.is_some() || has_window
            || self.rank.is_some() || self.dense_rank.is_some()
            || self.rank_asc.is_some() || self.dense_rank_asc.is_some() {
            let resolve = |list: &Option<Vec<usize>>| -> Result<Vec<usize>> {
                Ok(list.as_deref().map(|cols| indices(cols, width)).transpose()?.unwrap_or_default())
            };
            let fields = resolve(&self.running_sum)?;
            let deltas = resolve(&self.delta)?;
            let keys = resolve(&self.partition_by)?;
            let averages = resolve(&self.moving_avg)?;
            let totals = resolve(&self.moving_sum)?;
            let minima = resolve(&self.moving_min)?;
            let maxima = resolve(&self.moving_max)?;
            let ranges = resolve(&self.moving_range)?;
            let nonblank = resolve(&self.moving_nonblank)?;
            let blank = resolve(&self.moving_blank)?;
            let unique = [resolve(&self.moving_distinct)?, resolve(&self.moving_duplicates)?];
            let unique_count = unique.iter().map(Vec::len).sum::<usize>();
            let ranks = [resolve(&self.rank)?, resolve(&self.dense_rank)?,
                resolve(&self.rank_asc)?, resolve(&self.dense_rank_asc)?];
            let rank_count = ranks.iter().map(Vec::len).sum::<usize>();
            let frequency = resolve(&self.frequency)?;
            let occurrence = resolve(&self.occurrence)?;
            let lag = resolve(&self.lag)?;
            let lead = resolve(&self.lead)?;
            let running = fields.len() + deltas.len() + averages.len() + totals.len() + minima.len() + maxima.len() + ranges.len() + nonblank.len() + blank.len();
            let result_width = width + running + unique_count + rank_count + frequency.len() + occurrence.len() + summaries.len() + lag.len() + lead.len();
            ensure!((rows.len() + usize::from(footer.is_some())) * result_width <= MAX_CELLS, "逐筆結果超過 {MAX_CELLS} 格");
            if running != 0 {
                running_metrics(rows, start, width, &keys, &fields, &deltas, &averages, &totals, &minima, &maxima, &ranges, &nonblank, &blank, window)?;
            }
            if counts || !summaries.is_empty() || neighbors || rank_count > 0 || unique_count > 0 {
                append_partition_columns(rows, start, &keys, unique.each_ref().map(Vec::as_slice), window,
                    ranks.each_ref().map(Vec::as_slice), [&frequency, &occurrence], &summaries, [&lag, &lead], shift)?;
            }
            result_width
        } else {
            ensure!(self.partition_by.is_none(), "分區欄位需搭配累計加總、前筆差額、移動統計、排名、出現次數、分區統計或跨列取值");
            width
        };
        // 排序後才分頁，先截尾再移除前段，減少搬移及選欄工作量。
        if self.offset != 0 || self.limit.is_some() {
            let first = (start + self.offset).min(rows.len());
            rows.truncate(first + limit);
            if first > start {
                rows.drain(start..first);
            }
        }
        // 表尾僅反映篩選後的原始明細，不參與排序、去重、逐筆統計或分頁。
        if let Some(mut total) = footer && rows.len() > start {
            total.resize_with(width, String::new);
            rows.push(total);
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

fn object_format(format: &str) -> bool {
    matches!(format, "records" | "jsonl")
}

fn records(input: &str, lines: bool) -> Result<Rows> {
    if lines {
        // 逐行解析，不再複製整份輸入。保留空行在原文中的位置供錯誤定位。
        let items = input.lines().enumerate().filter_map(|(i, line)| {
            if line.trim_matches([' ', '\t', '\r']).is_empty() {
                return None;
            }
            Some((i + 1, serde_json::from_str::<Record>(line).with_context(|| {
                format!("JSONL 第 {} 行應為單一 JSON 物件", i + 1)
            })))
        });
        record_rows(items, "行")
    } else {
        let items = serde_json::from_str::<Vec<Record>>(input).context("請提供 JSON 物件陣列")?;
        record_rows(items.into_iter().enumerate().map(|(i, item)| (i + 1, Ok(item))), "筆物件")
    }
}

fn record_rows(items: impl Iterator<Item = (usize, Result<Record>)>, unit: &str) -> Result<Rows> {
    let mut names = Vec::new();
    let mut columns = HashMap::new();
    let mut last_seen = Vec::new();
    let mut rows = vec![vec![]];
    for (position, item) in items {
        let Record(fields) = item?;
        let limit = MAX_CELLS / (rows.len() + 1);
        ensure!(limit > 0 && names.len() <= limit, "第 {position} {unit}超過 {MAX_CELLS} 格");
        let mut row = Vec::new();
        for (key, value) in fields {
            let col = if let Some(&col) = columns.get(&key) {
                col
            } else {
                ensure!(names.len() < limit, "第 {position} {unit}超過 {MAX_CELLS} 格");
                let col = names.len();
                columns.insert(key.clone(), col);
                names.push(key);
                last_seen.push(0);
                col
            };
            ensure!(last_seen[col] != position, "第 {position} {unit}有重複欄名");
            last_seen[col] = position;
            if row.len() <= col {
                row.resize(col + 1, String::new());
            }
            row[col] = value;
        }
        rows.push(row);
    }
    ensure!(!names.is_empty(), "至少需要一個欄名");
    for row in &mut rows[1..] {
        row.resize(names.len(), String::new());
    }
    rows[0] = names;
    Ok(rows)
}

fn write_records(rows: &Rows, lines: bool) -> Result<String> {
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
    let mut out = String::new();
    if !lines {
        out.push('[');
    }
    for (index, row) in data.iter().enumerate() {
        if index > 0 {
            out.push(if lines { '\n' } else { ',' });
        }
        out.push('{');
        for (i, (key, value)) in keys.iter().zip(row).enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push_str(key);
            out.push(':');
            out.push_str(&serde_json::to_string(value)?);
            ensure!(out.len() + 1 + usize::from(!lines) <= 4 * 1024 * 1024, "物件輸出超過 4 MiB");
        }
        out.push('}');
    }
    if !lines {
        out.push(']');
    }
    Ok(out)
}

#[test]
fn table_jsonl_roundtrip() -> Result<()> {
    let input = "\u{feff} \r\n{\"id\":9007199254740993,\"n\":null}\r\n\t\n{\"n\":1e999,\"2\":[1, 2]}\n{}";
    let csv = convert(input, "jsonl", "csv", "convert")?.text;
    assert_eq!(csv, "id,n,2\n9007199254740993,,\n,1e999,\"[1, 2]\"\n,,");
    let lines = convert(&csv, "csv", "jsonl", "convert")?.text;
    assert_eq!(convert(&lines, "jsonl", "csv", "convert")?.text, csv);
    assert_eq!(lines.lines().count(), 3);
    assert_eq!(convert("id,n", "csv", "jsonl", "convert")?.text, "");
    let escaped = r#"{"a":"x\ny","b":"\t"}"#;
    assert_eq!(convert(escaped, "jsonl", "jsonl", "convert")?.text, escaped);
    for bad in [r#"{"a":1,"\u0061":2}"#, "null", "[]", "{}{}", "{", "42"] {
        let err = convert(&format!("{{}}\n \n{bad}"), "jsonl", "csv", "convert").err().unwrap();
        assert!(err.to_string().contains("第 3 行"));
    }
    assert!(convert(&"{}\n".repeat(MAX_CELLS), "jsonl", "csv", "convert").is_err());
    Ok(())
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

pub(crate) fn parse_rows(input: &str, from: &str) -> Result<Rows> {
    ensure!(input.len() <= MAX_BYTES, "輸入超過 256 KiB");
    ensure!(FORMATS.contains(&from), "{HELP}");
    let input = input.strip_prefix('\u{feff}').unwrap_or(input);
    let rows: Rows = match from {
        "records" | "jsonl" => records(input, from == "jsonl")?,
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
    Ok(rows)
}

fn process(
    input: &str,
    from: &str,
    to: &str,
    action: &str,
    query: Option<&Query>,
) -> Result<Output> {
    ensure!(FORMATS.contains(&to) && ACTIONS.contains(&action), "{HELP}");
    let mut rows = parse_rows(input, from)?;
    let width = rows[0].len();
    match action {
        "uppercase" | "lowercase" | "compact" => {
            for value in rows.iter_mut().flatten() {
                if value.is_empty() {
                    continue;
                }
                match action {
                    "uppercase" if value.is_ascii() => value.make_ascii_uppercase(),
                    "lowercase" if value.is_ascii() => value.make_ascii_lowercase(),
                    "uppercase" => *value = value.to_uppercase(),
                    "lowercase" => *value = value.to_lowercase(),
                    _ => {
                        let mut space = false;
                        let mut out = String::with_capacity(value.len());
                        for ch in value.chars() {
                            if ch.is_whitespace() {
                                space = !out.is_empty();
                            } else {
                                if space {
                                    out.push(' ');
                                    space = false;
                                }
                                out.push(ch);
                            }
                        }
                        *value = out;
                    }
                }
            }
        }
        "halfwidth" | "fullwidth" => {
            let narrow = action == "halfwidth";
            for value in rows.iter_mut().flatten() {
                if narrow && value.is_ascii() {
                    continue;
                }
                *value = alphanumeric_width(value, narrow);
            }
        }
        "trim" | "drop_blank_rows" | "drop_blank_columns" | "clean" => {
            if matches!(action, "trim" | "clean") {
                for value in rows.iter_mut().flatten() {
                    let trimmed = trim_cell(value);
                    if trimmed.len() != value.len() {
                        *value = trimmed.to_owned();
                    }
                }
            }
            if matches!(action, "drop_blank_rows" | "clean") {
                // 物件陣列需要固定欄名，不能把第一筆資料提升為欄名。
                let mut header = object_format(from) || object_format(to);
                rows.retain(|row| std::mem::take(&mut header) || row.iter().any(|v| !is_blank(v)));
                ensure!(!rows.is_empty(), "整理後沒有可保留的資料");
            }
            if matches!(action, "drop_blank_columns" | "clean") {
                let mut keep = vec![false; width];
                for row in &rows {
                    for (present, cell) in keep.iter_mut().zip(row) {
                        *present = *present || !is_blank(cell);
                    }
                }
                ensure!(keep.iter().any(|&v| v), "整理後沒有可保留的資料");
                for row in &mut rows {
                    let mut flags = keep.iter();
                    row.retain(|_| *flags.next().unwrap());
                }
            }
        }
        "fill_down" | "fill_up" | "fill_right" | "fill_left" => {
            let horizontal = matches!(action, "fill_right" | "fill_left");
            let reverse = matches!(action, "fill_up" | "fill_left");
            let height = rows.len() - 1;
            let (lines, length) = if horizontal { (height, width) } else { (width, height) };
            let mut remaining = MAX_BYTES;
            // 每條掃描線只記錄最近的來源座標，兩個方向都略過欄名。
            for line in 0..lines {
                let mut source: Option<(usize, usize)> = None;
                for step in 0..length {
                    let pos = if reverse { length - 1 - step } else { step };
                    let (r, c) = if horizontal { (line + 1, pos) } else { (pos + 1, line) };
                    if !is_blank(&rows[r][c]) {
                        source = Some((r, c));
                    } else if let Some((sr, sc)) = source {
                        let value = &rows[sr][sc];
                        remaining = remaining.checked_sub(value.len()).context("填滿新增文字超過 256 KiB")?;
                        rows[r][c] = value.clone();
                    }
                }
            }
        }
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
        Some(q) => q.apply(&mut rows, width, object_format(from) || object_format(to))?,
        None => rows[0].len(),
    };
    encode(rows, columns, to)
}

pub(crate) fn write_delimited_row<'a>(
    out: &mut String,
    sep: char,
    row: impl ExactSizeIterator<Item = &'a str>,
) {
    let single = row.len() == 1;
    for (j, v) in row.enumerate() {
        if j > 0 {
            out.push(sep);
        }
        if (v.is_empty() && single)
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

fn encode(rows: Rows, columns: usize, to: &str) -> Result<Output> {
    ensure!(FORMATS.contains(&to), "{HELP}");
    let text = if object_format(to) {
        write_records(&rows, to == "jsonl")?
    } else if to == "json" {
        serde_json::to_string(&rows)?
    } else {
        let sep = if to == "csv" { ',' } else { '\t' };
        let mut out = String::new();
        for (i, row) in rows.iter().enumerate() {
            if i > 0 {
                out.push('\n');
            }
            write_delimited_row(&mut out, sep, row.iter().map(String::as_str));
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
    let mut lookup = None;
    let (action, request, files) = match tail {
        [flag, format, path, spec, files @ ..] if flag == "--join" => {
            ensure!(
                !path.starts_with("--") && (path != "-" || matches!(files,[file] if file!="-")),
                "請提供兩份表格，只能有一份來自標準輸入"
            );
            lookup = Some((format, path, spec));
            ("convert", None, files)
        }
        [flag, action, files @ ..] if flag == "--action" => (action.as_str(), None, files),
        [flag, path, files @ ..] if flag == "--query-file" => {
            ensure!(!path.starts_with('-'), "{HELP}");
            let mut raw = String::new();
            std::fs::File::open(path)
                .context("無法開啟表格查詢設定檔")?
                .take((QUERY_BYTES + 1) as u64)
                .read_to_string(&mut raw)
                .context("無法讀取 UTF-8 表格查詢設定檔")?;
            ensure!(raw.len() <= QUERY_BYTES, "查詢條件超過 32 KiB");
            (
                "convert",
                Some(Query::parse(raw.trim_start_matches('\u{feff}'))?),
                files,
            )
        }
        [flag, raw, files @ ..] if flag == "--query" => {
            ("convert", Some(Query::parse(raw)?), files)
        }
        _ => ("convert", None, tail),
    };
    fn read(files: &[String]) -> Result<String> {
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
        Ok(input)
    }
    let input = read(files)?;
    let result = if let Some((format, path, spec)) = lookup {
        join(
            &input,
            from,
            to,
            &read(std::slice::from_ref(path))?,
            format,
            spec,
        )?
    } else {
        process(&input, from, to, action, request.as_ref())?
    };
    std::io::stdout().lock().write_all(result.text.as_bytes())?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn list_filters_match_exact_text_before_grouping() -> Result<()> {
        let data = "碼,區\n001,北\n1,北\n,南\nA,北\na,南\n A,南";
        let run = |spec: &str| query(data, "csv", "csv", &Query::parse(spec)?);
        assert_eq!(run(r#"{"header":true,"filter":{"column":1,"one_of":["001","","A","A"]},"group_by":[2]}"#)?.text,
                   "區,count\n北,2\n南,1");
        assert_eq!(run(r#"{"header":true,"filter":{"column":1,"none_of":["001","","A"]}}"#)?.text,
                   "碼,區\n1,北\na,南\n A,南");
        for rule in [r#""one_of":[]"#, r#""none_of":[1]"#, r#""one_of":["1"],"equals":"1""#] {
            assert!(run(&format!(r#"{{"filter":{{"column":1,{rule}}}}}"#)).is_err());
        }
        Ok(())
    }

    #[test]
    fn text_filters_compose_before_grouping() -> Result<()> {
        let data = "檔名,類別\n北區.csv,甲\n北區備份.csv,乙\n北區.CSV,丙\n南區.csv,丁";
        let run = |spec: &str| query(data, "csv", "csv", &Query::parse(spec)?);
        let selected = run(r#"{"header":true,"filter":[
            {"column":1,"starts_with":"北"},
            {"column":1,"ends_with":".csv"},
            {"column":1,"not_contains":"備份"}
        ],"group_by":[2]}"#)?;
        assert_eq!(selected.text, "類別,count\n甲,1");
        let any = run(r#"{"header":true,"filter_mode":"any","filter":[
            {"column":2,"not_equals":"乙"},{"column":1,"contains":"備份"}
        ]}"#)?;
        assert_eq!(any.text, data);
        for invalid in [
            r#"{"filter":{"column":1,"not_contains":false}}"#,
            r#"{"filter":{"column":1,"ends_with":"csv","blank":true}}"#,
            r#"{"filter":{"column":1,"equals":"甲","not_equals":"乙"}}"#,
        ] {
            assert!(run(invalid).is_err());
        }
        Ok(())
    }

    #[test]
    fn cleanup_preserves_text_and_record_headers() -> Result<()> {
        let input = r#"[[" ID "," ","值"],["001","", " 甲  乙 "],[" ","\t","\n"],["0","","=2+2"]]"#;
        let out = convert(input, "json", "csv", "clean")?;
        assert_eq!((out.rows, out.columns), (3, 2));
        assert_eq!(out.text, "ID,值\n001,甲  乙\n0,=2+2");
        assert_eq!(convert(input, "json", "csv", "drop_blank_rows")?.rows, 3);
        assert_eq!(convert(input, "json", "csv", "drop_blank_columns")?.columns, 2);
        assert_eq!(convert(" 甲　,　乙 ", "csv", "csv", "trim")?.text, "甲　,　乙");
        assert_eq!(convert(r#"[{"x":null},{"x":" 001 "}]"#, "records", "records", "clean")?.text,
                   r#"[{"x":"001"}]"#);
        assert!(convert(",\n1,2\n3,4", "csv", "records", "clean").is_err());
        assert!(convert("a, a \n1,2", "csv", "records", "trim").is_err());
        for op in ["clean", "drop_blank_rows", "drop_blank_columns"] {
            assert!(convert(",\n , ", "csv", "csv", op).is_err());
        }
        Ok(())
    }

    #[test]
    fn directional_fill_excludes_headers_and_bounds_copied_bytes() -> Result<()> {
        let input = "區,項,碼\n,甲,001\n北, ,\n,乙,0\n南,,";
        assert_eq!(convert(input,"csv","csv","fill_down")?.text, "區,項,碼\n,甲,001\n北,甲,001\n北,乙,0\n南,乙,0");
        assert_eq!(convert(input,"csv","csv","fill_up")?.text, "區,項,碼\n北,甲,001\n北,乙,0\n南,乙,0\n南,,");
        assert_eq!(convert(r#"[{"a":"01"},{"b":0}]"#,"records","csv","fill_down")?.text,"a,b\n01,\n01,0");
        let wide = "月,,季,\n001, ,0,\n,,乙,\n,,,";
        assert_eq!(convert(wide,"csv","csv","fill_right")?.text, "月,,季,\n001,001,0,0\n,,乙,乙\n,,,");
        assert_eq!(convert(wide,"csv","csv","fill_left")?.text, "月,,季,\n001,0,0,\n乙,乙,乙,\n,,,");
        assert_eq!(convert("a,b", "csv", "csv", "fill_left")?.text, "a,b");
        let huge = format!("a,b,c\n,,{}", "字".repeat(44000));
        assert!(convert(&huge,"csv","csv","fill_left").err().unwrap().to_string().contains("256 KiB"));
        let large = format!("欄,x\n{},1\n,2\n,3", "字".repeat(44000));
        assert!(convert(&large, "csv", "csv", "fill_down").err().unwrap().to_string().contains("256 KiB"));
        Ok(())
    }

    #[test]
    fn blank_filters_preserve_zero_and_handle_missing_record_fields() -> Result<()> {
        let data = r#"[{"id":"A","qty":null},{"id":"B"},{"id":"C","qty":" \t\r\n"},{"id":"D","qty":0},{"id":"E","qty":"　"}]"#;
        let run = |spec: &str| query(data, "records", "csv", &Query::parse(spec)?);
        assert_eq!(
            run(r#"{"filter":{"column":2,"blank":true},"columns":[1]}"#)?.text,
            "id\nA\nB\nC"
        );
        assert_eq!(
            run(r#"{"filter":{"column":2,"blank":false}}"#)?.text,
            "id,qty\nD,0\nE,　"
        );
        assert_eq!(
            run(r#"{"filter":[{"column":2,"blank":false},{"column":1,"equals":"D"}],"sum":[2]}"#)?
                .text,
            "count,sum_2\n1,0"
        );
        for invalid in [
            r#"{"filter":{"column":1,"blank":"false"}}"#,
            r#"{"filter":{"column":1,"blank":false,"contains":"x"}}"#,
            r#"{"filter":{"column":2,"blank":null}}"#,
        ] {
            assert!(run(invalid).is_err());
        }
        Ok(())
    }

    #[test]
    fn multi_rules_validate_all_columns_and_keep_stable_ties() -> Result<()> {
        let data = "team,cost,id\nA,9007199254740992,b\nB,0,a\nA,9007199254740993,c\nA,9007199254740992,d\nB,x,e";
        let run = |spec: &str| query(data, "csv", "csv", &Query::parse(spec)?);
        let sorted = run(
            r#"{"header":true,"sort":[{"column":1},{"column":2,"numeric":true,"descending":true}],"columns":[3]}"#,
        )?;
        assert_eq!(sorted.text, "id\nc\nb\nd\na\ne");
        let grouped = run(
            r#"{"header":true,"filter_mode":"any","filter":[{"column":1,"equals":"B"},{"column":2,"number":{"gt":"9007199254740992"}}],"group_by":[1],"sort":[{"column":2,"numeric":true,"descending":true},{"column":1}]}"#,
        )?;
        assert_eq!(grouped.text, "team,count\nB,2\nA,1");
        let outside = run(
            r#"{"header":true,"filter":[{"column":1,"equals":"A"},{"column":2,"number":{"lt":"1"}}]}"#,
        )?;
        assert_eq!(outside.text, "team,cost,id");
        for bad in [
            r#"{"filter":[]}"#,
            r#"{"sort":[]}"#,
            r#"{"filter_mode":"or"}"#,
            r#"{"filter":[{"column":1,"contains":""},{"column":4,"equals":"A"}],"filter_mode":"any"}"#,
            r#"{"filter":[{"column":1,"equals":"absent"},{"column":2,"number":{"between":["2","1"]}}]}"#,
            r#"{"sort":[{"column":1},{"column":1,"descending":true}]}"#,
        ] {
            assert!(run(bad).is_err(), "{bad}");
        }
        let rule = json!({"column":1,"contains":"A"});
        assert!(run(&json!({"filter":vec![rule.clone();8]}).to_string()).is_ok());
        assert!(run(&json!({"filter":vec![rule;9]}).to_string()).is_err());
        Ok(())
    }

    #[test]
    fn nonblank_endpoints_follow_filtered_input_before_sorting() -> Result<()> {
        let run = |data: &str, spec: &str| query(data, "csv", "csv", &Query::parse(spec)?);
        let data = "店,狀態,月\n北,忽略,0\n北, ,1\n南,,1\n北,001,1\n西, A ,1\n北,0,2\n北,,2";
        assert_eq!(
            run(data, r#"{"header":true,"filter":{"column":3,"not_equals":"0"},"group_by":[1],"first_nonblank":[2],"last_nonblank":[2],"sort":{"column":2}}"#)?.text,
            "店,count,first_nonblank_2,last_nonblank_2\n南,1,,\n西,1, A , A \n北,4,001,0"
        );
        assert_eq!(
            run(data, r#"{"header":true,"group_by":[1],"pivot":[3],"last_nonblank":[2]}"#)?.text,
            "店,0,1,2\n北,忽略,001,0\n南,,,\n西,, A ,"
        );
        assert_eq!(run(" ,\n01,x\n1, ", r#"{"first_nonblank":[1,2],"last_nonblank":[1,2]}"#)?.text, "3,01,x,1,x");
        for bad in [r#"{"first_nonblank":[]}"#, r#"{"last_nonblank":[2,2]}"#, r#"{"first_nonblank":[4]}"#] {
            assert!(run(data, bad).is_err());
        }
        Ok(())
    }

    #[test]
    fn blank_and_duplicate_counts_share_filtered_groups() -> Result<()> {
        let input = "店,編號,月\n北,01,1\n北,1,1\n北,01,1\n北,01,1\n北, ,1\n南,,2\n南, ,2";
        let run = |spec: &str| query(input, "csv", "csv", &Query::parse(spec)?);
        assert_eq!(run(r#"{"header":true,"group_by":[1],"blank":[2],"duplicates":[2],"mode":[2]}"#)?.text,
                   "店,count,blank_2,duplicates_2,mode_2\n北,5,1,2,01\n南,2,2,0,");
        assert_eq!(run(r#"{"header":true,"group_by":[1],"pivot":[3],"duplicates":[2]}"#)?.text,
                   "店,1,2\n北,2,\n南,,0");
        assert_eq!(run(r#"{"header":true,"filter":{"column":1,"equals":"西"},"blank":[2],"duplicates":[2]}"#)?.text,
                   "count,blank_2,duplicates_2\n0,0,0");
        for bad in [r#"{"blank":[]}"#,r#"{"duplicates":[2,2]}"#,r#"{"blank":[4]}"#] {
            assert!(run(bad).is_err());
        }
        Ok(())
    }

    #[test]
    fn text_mode_uses_first_seen_ties_and_preserves_identifiers() -> Result<()> {
        let run = |text: &str, spec: &str| query(text, "csv", "csv", &Query::parse(spec)?);
        let data =
            "店,貨號,月\n北,01,1\n北,1,1\n北,1,1\n北,01,1\n南, ,2\n南,,2\n西,a,1\n西,A,1\n西,A,1";
        assert_eq!(
            run(
                data,
                r#"{"header":true,"group_by":[1],"nonblank":[2],"distinct":[2],"mode":[2]}"#
            )?
            .text,
            "店,count,nonblank_2,distinct_2,mode_2\n北,4,4,2,01\n南,2,0,0,\n西,3,3,2,A"
        );
        assert_eq!(
            run(
                data,
                r#"{"header":true,"group_by":[1],"pivot":[3],"mode":[2]}"#
            )?
            .text,
            "店,1,2\n北,01,\n南,,\n西,A,"
        );
        assert_eq!(
            run(
                data,
                r#"{"header":true,"filter":{"column":1,"equals":"東"},"mode":[2]}"#
            )?
            .text,
            "count,mode_2\n0,"
        );
        assert_eq!(
            run("01,B\n1,A\n01,A", r#"{"median":[1],"mode":[1,2]}"#)?.text,
            "3,1,01,A"
        );
        assert!(run("A", r#"{"mode":[2]}"#).is_err());
        Ok(())
    }

    #[test]
    fn decimal_range_shares_extrema_in_groups_and_pivots() -> Result<()> {
        let run = |text: &str, spec: &str| query(text, "csv", "csv", &Query::parse(spec)?);
        let range = r#"{"range":[1]}"#;
        for (input, output) in [
            ("-10.001\n-9.9", "2,0.101"),
            ("9007199254740993.00000001\n9007199254740993", "2,0.00000001"),
            ("-999.9\n.1\n ", "3,1000"),
            (" \n\t", "2,"),
            ("-2", "1,0"),
            ("-0\n+0.00", "2,0"),
        ] {
            assert_eq!(run(input, range)?.text, output);
        }
        for invalid in [r#"{"range":[]}"#, r#"{"range":[1,1]}"#, r#"{"range":[2]}"#] {
            assert!(run("1", invalid).is_err());
        }
        assert!(run("NaN", range).is_err());
        let data = "店,月,金額\n北,1,-1.2\n北,1,2.6\n南,1, \n南,2,8";
        assert_eq!(
            run(data,r#"{"header":true,"group_by":[1],"min":[3],"max":[3],"range":[3]}"#)?.text,
            "店,count,min_3,max_3,range_3\n北,2,-1.2,2.6,3.8\n南,2,8,8,0"
        );
        assert_eq!(
            run(data,r#"{"header":true,"group_by":[1],"pivot":[2],"range":[3]}"#)?.text,
            "店,1,2\n北,3.8,\n南,,0"
        );
        Ok(())
    }

    #[test]
    fn table_quartiles_interpolate_and_preserve_precision() -> Result<()> {
        let spec = Query::parse(r#"{"median":[1],"q1":[1],"q3":[1],"iqr":[1]}"#)?;
        for (input, expected) in [
            ("4\n1\n3\n2", "4,2.5,1.75,3.25,1.5"),
            ("-10\n-2\n4\n ", "4,-2,-6,1,7"),
            (" \n\t", "2,,,,"),
            ("-3", "1,-3,-3,-3,0"),
            ("0.0000001\n0", "2,0.00000005,0.000000025,0.000000075,0.00000005"),
            ("9007199254740993\n9007199254740994",
             "2,9007199254740993.5,9007199254740993.25,9007199254740993.75,0.5"),
        ] {
            assert_eq!(query(input, "csv", "csv", &spec)?.text, expected);
        }
        let pivot = Query::parse(r#"{"header":true,"group_by":[1],"pivot":[2],"iqr":[3]}"#)?;
        assert_eq!(query("店,月,額\n北,1,3\n北,1,9\n南,2,7", "csv", "csv", &pivot)?.text,
                   "店,1,2\n北,3,\n南,,0");
        assert!(query("店,月,額\n北,1,錯誤", "csv", "csv", &pivot).is_err());
        Ok(())
    }

    #[test]
    fn table_statistics_are_decimal_and_share_only_nonempty_values() -> Result<()> {
        let run = |text: &str, spec: &str| query(text, "csv", "csv", &Query::parse(spec)?);
        let median = r#"{"median":[1]}"#;
        for (input, output) in [
            ("10\n2\n-1\n ", "4,2"),
            ("-1\n-2\n10\n-9", "4,-1.5"),
            (" \n\t", "2,"),
            ("0.0000001\n0", "2,0.00000005"),
            ("9007199254740993\n9007199254740994", "2,9007199254740993.5"),
        ] {
            assert_eq!(run(input, median)?.text, output);
        }
        assert!(run("1\nNaN", median).is_err());
        let stats = r#"{"avg":[1],"min":[1],"max":[1]}"#;
        for (input, output) in [
            ("-.00000049", "1,0,-0.00000049,-0.00000049"),
            ("+.0000005", "1,0.000001,0.0000005,0.0000005"),
            ("-9.9999995", "1,-10,-9.9999995,-9.9999995"),
            ("-1\n-1\n0\n ", "4,-0.666667,-1,0"),
            ("0.0\n-.0", "2,0,0,0"),
            (" \n\t", "2,,,"),
            (
                "9007199254740993.7\n9007199254740993.8",
                "2,9007199254740993.75,9007199254740993.7,9007199254740993.8",
            ),
        ] {
            assert_eq!(run(input, stats)?.text, output);
        }
        assert_eq!(run("部門,n\n甲,2\n乙,3\n甲, \n甲,-1\n丙,",r#"{"header":true,"group_by":[1],"avg":[2],"min":[2],"max":[2],"sum":[2],"sort":{"column":4,"numeric":true,"descending":true}}"#)?.text,
            "部門,count,sum_2,avg_2,min_2,max_2\n乙,1,3,3,3,3\n甲,3,1,0.5,-1,2\n丙,1,,,,");
        for invalid in [r#"{"avg":[]}"#, r#"{"min":[1,1]}"#, r#"{"max":[2]}"#] {
            assert!(run("1", invalid).is_err());
        }
        for invalid in ["=SUM(1)", "1e9", "NaN"] {
            assert!(run(invalid, stats).is_err());
        }
        Ok(())
    }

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
    fn count_text_by_group_and_pivot() -> Result<()> {
        let rows = "店,顧客,月\n北,01,1\n北,1,1\n北,01,1\n北, ,2\n南,,1\n南,A,2\n南,a,2";
        let run = |spec| query(rows, "csv", "csv", &Query::parse(spec)?);
        assert_eq!(
            run(r#"{"header":true,"group_by":[1],"nonblank":[2],"distinct":[2]}"#)?.text,
            "店,count,nonblank_2,distinct_2\n北,4,3,2\n南,3,2,2"
        );
        assert_eq!(
            run(r#"{"header":true,"group_by":[1],"pivot":[3],"distinct":[2]}"#)?.text,
            "店,1,2\n北,2,0\n南,0,2"
        );
        assert_eq!(run(r#"{"header":true,"filter":{"column":1,"equals":"西"},"nonblank":[2],"distinct":[2]}"#)?.text,
                   "count,nonblank_2,distinct_2\n0,0,0");
        assert!(run(r#"{"header":true,"sum":[2],"distinct":[2]}"#).is_err());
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
    fn dedup_preserves_sorted_row_order_and_exact_keys() -> Result<()> {
        let run = |spec: &str| {
            query(
                "區,額\n甲,4\n乙,7\n丙,2\n甲,3",
                "csv",
                "csv",
                &Query::parse(spec)?,
            )
        };
        assert_eq!(
            run(r#"{"header":true,"dedup":{"columns":[1],"keep":"last"}}"#)?.text,
            "區,額\n乙,7\n丙,2\n甲,3"
        );
        assert_eq!(run(r#"{"header":true,"sort":{"column":2,"numeric":true},"dedup":{"columns":[1]},"offset":1,"limit":1,"columns":[2]}"#)?.text,"額\n3");
        let spec = Query::parse(r#"{"dedup":{"columns":[1,2],"keep":"repeated"}}"#)?;
        let data = "a|b,c,1\na,b|c,2\n,,3\na|b,c,4\n,,5\n,,6";
        assert_eq!(
            query(data, "csv", "csv", &spec)?.text,
            "a|b,c,1\n,,3\na|b,c,4\n,,5\n,,6"
        );
        for bad in [
            r#"{"columns":[]}"#,
            r#"{"columns":[1,1]}"#,
            r#"{"columns":[3]}"#,
            r#"{"columns":[1],"keep":"all"}"#,
        ] {
            assert!(run(&format!(r#"{{"dedup":{bad}}}"#)).is_err());
        }
        Ok(())
    }

    #[test]
    fn table_pages_follow_grouping_and_stable_sort() -> Result<()> {
        let run = |spec: &str| {
            query(
                "區,額\n甲,4\n乙,7\n丙,2\n甲,3",
                "csv",
                "csv",
                &Query::parse(spec)?,
            )
        };
        let page = run(
            r#"{"header":true,"group_by":[1],"sum":[2],"sort":{"column":3,"numeric":true,"descending":true},"offset":1,"limit":1,"columns":[3,1]}"#,
        )?;
        assert_eq!(page.text, "sum_2,區\n7,乙");
        assert_eq!(run(r#"{"header":true,"offset":32768}"#)?.text, "區,額");
        assert_eq!(run(r#"{"limit":0}"#)?.rows, 0);
        assert_eq!(run(r#"{"offset":3}"#)?.text, "丙,2\n甲,3");
        for bad in [
            r#"{"offset":32769}"#,
            r#"{"limit":32769}"#,
            r#"{"offset":-1}"#,
            r#"{"limit":2.5}"#,
        ] {
            assert!(run(bad).is_err(), "{bad}");
        }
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


/// 只改英數寬度，每個字元對應一個碼點，保留空白、標點和假名。
pub(crate) fn alphanumeric_width(text: &str, narrow: bool) -> String {
    text.chars().map(|c| match c {
        '０'..='９' | 'Ａ'..='Ｚ' | 'ａ'..='ｚ' if narrow =>
            char::from_u32(c as u32 - 0xfee0).unwrap(),
        c if !narrow && c.is_ascii_alphanumeric() =>
            char::from_u32(c as u32 + 0xfee0).unwrap(),
        _ => c,
    }).collect()
}
