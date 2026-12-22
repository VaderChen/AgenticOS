//! 格線、CLI 與 Agent 共用的矩形貼上。先驗證整批，再交給一般儲存格編輯流程。
use super::*;
use ironcalc::base::expressions::types::CellReferenceIndex;
#[path = "spreadsheet_distinct.rs"]
pub(super) mod distinct;
#[path = "spreadsheet_special.rs"]
mod special;
#[path = "spreadsheet_split.rs"]
pub(super) mod split;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Origin {
    sheet: u32,
    row: i32,
    column: i32,
    #[serde(default)]
    text: Vec<usize>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Paste {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: Option<i32>,
    right: Option<i32>,
    operation: Option<special::Operation>,
    tsv: String,
    origin: Option<Origin>,
    #[serde(default)]
    values_only: bool,
    #[serde(default)]
    transpose: bool,
    #[serde(default)]
    skip_blanks: bool,
}

impl Paste {
    // 同一個轉換雙向使用。文字索引保持剪貼簿順序，只有目的座標交換行列。
    fn offsets(&self, row: i32, column: i32) -> (i32, i32) {
        if self.transpose {
            (column, row)
        } else {
            (row, column)
        }
    }

    // 保留空列、空欄與引號內的換行。最後一個列結束符不會多清除下一列。
    fn parse(&self) -> Result<Vec<Edit>> {
        ensure!(coordinate(self.row, self.column), "貼上位置超出工作表範圍");
        let mut chars = self.tsv.chars().peekable();
        let mut result = Vec::new();
        let mut width = None;
        let (mut r, mut c) = (0, 0);
        loop {
            let (dr, dc) = self.offsets(r, c);
            let (row, column) = (self.row + dr, self.column + dc);
            ensure!(coordinate(row, column), "貼上範圍超出工作表邊界");
            ensure!(result.len() < 2048, "一次最多可貼上 2048 格");
            let mut input = String::new();
            let mut quoted = chars.next_if_eq(&'"').is_some();
            while let Some(&ch) = chars.peek() {
                if !quoted && matches!(ch, '\t' | '\n' | '\r') {
                    break;
                }
                chars.next();
                if quoted && ch == '"' {
                    if chars.next_if_eq(&'"').is_none() {
                        quoted = false;
                        ensure!(
                            matches!(chars.peek(), None | Some('\t' | '\n' | '\r')),
                            "貼上資料的引號後有多餘文字"
                        );
                        break;
                    }
                }
                if ch == '\r' {
                    chars.next_if_eq(&'\n');
                    input.push('\n');
                } else {
                    input.push(ch);
                }
                ensure!(
                    input.len() <= CELL_LIMIT && ch != '\0',
                    "貼上儲存格內容無效或過長"
                );
            }
            ensure!(!quoted, "貼上資料缺少結尾引號");
            result.push(Edit {
                sheet: self.sheet,
                row,
                column,
                input,
                rich_runs: None,
            });
            match chars.next() {
                Some('\t') => c += 1,
                separator => {
                    ensure!(*width.get_or_insert(c) == c, "貼上資料每列的欄數必須相同");
                    if separator == Some('\r') {
                        chars.next_if_eq(&'\n');
                    }
                    if chars.peek().is_none() {
                        return Ok(result);
                    }
                    r += 1;
                    c = 0;
                }
            }
        }
    }
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum Direction {
    Down,
    Right,
    Up,
    Left,
}

#[derive(Clone, Copy, Deserialize)]
#[serde(rename_all = "snake_case")]
enum DateStep {
    Day,
    Weekday,
    Week,
    Month,
    Quarter,
    Year,
    MonthStart,
    FirstWeekday,
    QuarterStart,
    QuarterEnd,
    MonthEnd,
    LastWeekday,
}

struct DateSeries {
    start: chrono::NaiveDate,
    current: chrono::NaiveDate,
    step: DateStep,
    text: bool,
}

impl DateSeries {
    fn new(book: &Workbook, sheet: u32, row: i32, column: i32, source: &str, step: DateStep) -> Result<Self> {
        use ironcalc::base::formatter::{dates::from_excel_date, lexer::is_likely_date_number_format};
        let literal = source.strip_prefix('\'');
        let start = if let Some(value) = literal {
            let date = chrono::NaiveDate::parse_from_str(value, "%Y-%m-%d").context("請輸入 YYYY-MM-DD 日期")?;
            ensure!(date.to_string() == value, "請輸入 YYYY-MM-DD 日期");
            date
        } else {
            let number = source.parse::<i64>().context("日期填滿需要日期常數")?;
            let style = book.model.get_cell_style_or_none(sheet, row, column).map_err(anyhow::Error::msg)?;
            ensure!(style.is_some_and(|s| is_likely_date_number_format(&s.num_fmt)), "來源必須是日期");
            from_excel_date(number).map_err(anyhow::Error::msg)?
        };
        ensure!((1..=9999).contains(&chrono::Datelike::year(&start)), "來源日期超出範圍");
        Ok(Self { start, current: start, step, text: literal.is_some() })
    }

    fn advance(&mut self, index: i32) -> Result<String> {
        use chrono::{Datelike, Days, Months};
        // 每期都從來源日推算，短月或閏日調整不影響後續日期。
        let period = index as u32;
        let next = match self.step {
            DateStep::Month => self.start.checked_add_months(Months::new(period)),
            DateStep::Quarter => self.start.checked_add_months(Months::new(3 * period)),
            DateStep::Year => self.start.checked_add_months(Months::new(12 * period)),
            DateStep::MonthStart | DateStep::FirstWeekday | DateStep::MonthEnd
            | DateStep::LastWeekday | DateStep::QuarterStart | DateStep::QuarterEnd => {
                // 先定位目標期間的首日。季以曆年為準，從來源所在季度起算。
                let quarterly = matches!(self.step, DateStep::QuarterStart | DateStep::QuarterEnd);
                let months = if quarterly { 3 * period - self.start.month0() % 3 } else { period };
                let first = self.start.with_day(1)
                    .and_then(|date| date.checked_add_months(Months::new(months)))
                    .context("填滿日期超出範圍")?;
                match self.step {
                    DateStep::MonthStart | DateStep::QuarterStart => Some(first),
                    DateStep::FirstWeekday => {
                        let weekday = first.weekday().number_from_monday();
                        first.checked_add_days(Days::new(if weekday > 5 { u64::from(8 - weekday) } else { 0 }))
                    }
                    _ => {
                        let end = first.checked_add_months(Months::new(if quarterly { 3 } else { 1 }))
                            .and_then(|date| date.pred_opt())
                            .context("填滿日期超出範圍")?;
                        let back = if matches!(self.step, DateStep::LastWeekday) {
                            end.weekday().number_from_monday().saturating_sub(5)
                        } else {
                            0
                        };
                        end.checked_sub_days(Days::new(u64::from(back)))
                    }
                }
            }
            DateStep::Week => self.current.checked_add_days(Days::new(7)),
            DateStep::Day => self.current.succ_opt(),
            DateStep::Weekday => {
                let weekday = self.current.weekday().number_from_monday();
                self.current.checked_add_days(Days::new(if weekday < 5 { 1 } else { u64::from(8-weekday) }))
            }
        };
        self.current = next.filter(|d| d.year() <= 9999).context("填滿日期超出範圍")?;
        Ok(format!("{}{}", if self.text { "'" } else { "" }, self.current))
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Fill {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    direction: Direction,
    #[serde(default)]
    series: bool,
    #[serde(default)]
    growth: bool,
    #[serde(default)]
    interpolate: bool,
    #[serde(default)]
    trend: bool,
    #[serde(default)]
    blanks_only: bool,
    #[serde(default)]
    nearest: bool,
    cycle: Option<i32>,
    #[serde(default)]
    serial: bool,
    date_step: Option<DateStep>,
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum TextMode {
    Trim,
    Compact,
    Upper,
    Lower,
    Proper,
    Clean,
    Halfwidth,
    Fullwidth,
    Number,
}

// 僅接受無分隔符號的十進位文字，避免誤轉料號與超過試算表精度的識別碼。
pub(super) fn decimal_input(text: &str) -> Option<String> {
    let text = text.trim();
    let digits = text.strip_prefix(['+', '-']).unwrap_or(text);
    let (whole, fraction) = match digits.split_once('.') {
        Some((_, "")) => return None,
        Some(parts) => parts,
        None => (digits, ""),
    };
    if whole.is_empty() || (whole.len() > 1 && whole.starts_with('0'))
        || !whole.bytes().chain(fraction.bytes()).all(|b| b.is_ascii_digit())
        || whole.trim_start_matches('0').len() + fraction.len() > 15
    {
        return None;
    }
    Some(text.parse::<f64>().ok()?.to_string())
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct TextTransform {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    mode: TextMode,
}

impl TextTransform {
    fn prepare(self, workbook: &Workbook) -> Result<Block> {
        let Self { sheet, row, column, bottom, right, mode } = self;
        ensure!(
            coordinate(row, column) && coordinate(bottom, right) && bottom >= row && right >= column,
            "文字整理範圍無效"
        );
        ensure!(i64::from(bottom - row + 1) * i64::from(right - column + 1) <= 2048,
            "一次最多可選取 2048 格整理文字");
        let source = workbook.model.workbook.worksheet(sheet).map_err(anyhow::Error::msg)?;
        ensure!(source.state == ironcalc::base::types::SheetState::Visible, "請指定可見工作表");
        let mut bytes = 0;
        let mut edits = Vec::new();
        for r in row..=bottom {
            for c in column..=right {
                // 只處理文字常數，明確選擇轉為數值時才移除文字引號。
                let (raw, formula) = transfer_input(workbook, sheet, r, c)?;
                if formula { continue; }
                let Some(text) = raw.strip_prefix('\'') else { continue };
                let result = match mode {
                    TextMode::Trim => text.trim().to_owned(),
                    TextMode::Compact => text.split_whitespace().collect::<Vec<_>>().join(" "),
                    TextMode::Upper => text.to_uppercase(),
                    TextMode::Lower => text.to_lowercase(),
                    TextMode::Clean => text.chars().filter(|&ch| ch >= ' ').collect(),
                    TextMode::Proper => {
                        let mut result = String::with_capacity(text.len());
                        let mut initial = true;
                        for ch in text.chars() {
                            if initial {
                                result.extend(ch.to_uppercase());
                            } else {
                                result.extend(ch.to_lowercase());
                            }
                            initial = !ch.is_alphabetic();
                        }
                        result
                    }
                    TextMode::Halfwidth | TextMode::Fullwidth =>
                        crate::table_tools::alphanumeric_width(text, matches!(mode, TextMode::Halfwidth)),
                    TextMode::Number => match decimal_input(text) {
                        Some(value) => value,
                        None => continue,
                    },
                };
                let input = if matches!(mode, TextMode::Number) {
                    result
                } else if result == text {
                    continue;
                } else if result.is_empty() {
                    result
                } else {
                    format!("'{result}")
                };
                bytes += input.len();
                ensure!(input.len() <= CELL_LIMIT && bytes <= REQUEST_LIMIT, "整理後文字超出大小限制");
                edits.push(Edit { sheet, row: r, column: c, input, rich_runs: None });
            }
        }
        Ok(Block { sheet, row, column, bottom, right, edits })
    }
}

struct Block {
    sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    edits: Vec<Edit>,
}

// 匯入的文字不一定有 Excel 的 quotePrefix。用輸入協定的文字前綴保留型別，
// 避免前導零、等號、日期形文字在複製、填滿或復原時被重新解讀。
pub(super) fn transfer_input(
    book: &Workbook,
    sheet: u32,
    row: i32,
    column: i32,
) -> Result<(String, bool)> {
    let model = &book.model;
    if let Some(formula) = model
        .get_cell_formula(sheet, row, column)
        .map_err(anyhow::Error::msg)?
    {
        return Ok((formula, true));
    }
    Ok((value_input(book, sheet, row, column)?, false))
}

// 使用計算後的實際型別，避免從顯示字串反推數字或執行文字中的等號。
pub(super) fn value_input(book: &Workbook, sheet: u32, row: i32, column: i32) -> Result<String> {
    use ironcalc::base::{cell::CellValue, types::CellType};
    let model = &book.model;
    let value = model
        .get_cell_value_by_index(sheet, row, column)
        .map_err(anyhow::Error::msg)?;
    let input = match value {
        CellValue::String(text)
            if model
                .get_cell_type(sheet, row, column)
                .map_err(anyhow::Error::msg)?
                == CellType::Text =>
        {
            format!("'{text}")
        }
        CellValue::Number(number) => number.to_string(),
        CellValue::Boolean(value) => if value { "TRUE" } else { "FALSE" }.to_owned(),
        CellValue::None => String::new(),
        CellValue::String(error) => error,
    };
    Ok(input)
}

// 用來源數值的十進位表示求公差，避免逐格相加讓 0.1、0.2 變成 0.30000000000000004。
struct Series {
    first: i128,
    delta: i128,
    scale: usize,
}

impl Series {
    fn new(first: &str, second: &str) -> Result<Self> {
        let (first, second, scale) = Self::scaled_pair(first, second)?;
        let delta = second.checked_sub(first).context("數列公差過大")?;
        Ok(Self { first, delta, scale })
    }

    fn scaled_pair(first: &str, second: &str) -> Result<(i128, i128, usize)> {
        let scale = [first, second]
            .iter()
            .filter_map(|value| value.split_once('.').map(|(_, digits)| digits.len()))
            .max()
            .unwrap_or(0);
        let scaled = |value: &str| -> Result<i128> {
            let (integer, fraction) = value.split_once('.').unwrap_or((value, ""));
            format!("{integer}{fraction:0<scale$}")
                .parse()
                .context("數列來源超出十進位精度")
        };
        Ok((scaled(first)?, scaled(second)?, scale))
    }

    // 以兩端的十進位整數加權，讓反向填滿與正向得到同一個值。
    // 在最後才將商轉為試算表數值，避免反覆累加誤差。
    fn between(a: i128, b: i128, scale: usize, distance: i32, offset: i32) -> Result<String> {
        let numerator = a.checked_mul(i128::from(distance - offset))
            .and_then(|left| left.checked_add(b.checked_mul(i128::from(offset))?))
            .context("線性內插超出數值範圍")?;
        Self::ratio(numerator, i128::from(distance), scale)
    }

    fn ratio(numerator: i128, divisor: i128, scale: usize) -> Result<String> {
        if numerator % divisor == 0 {
            return Self::decimal(numerator / divisor, scale);
        }
        let whole = (numerator / divisor).unsigned_abs();
        let remainder = (numerator % divisor).abs();
        let fraction = remainder * 10_i128.pow(22) / divisor;
        let sign = if numerator < 0 { "-" } else { "" };
        let value = format!("{sign}{whole}.{fraction:022}e-{scale}").parse::<f64>()?;
        ensure!(value.is_finite(), "線性內插超出數值範圍");
        Ok(value.to_string())
    }

    fn at(&self, step: i32) -> Result<String> {
        let value = self
            .delta
            .checked_mul(i128::from(step))
            .and_then(|offset| self.first.checked_add(offset))
            .context("數列超出範圍")?;
        Self::decimal(value, self.scale)
    }

    fn decimal(value: i128, scale: usize) -> Result<String> {
        let mut text = format!("{:0width$}", value.unsigned_abs(), width = scale + 1);
        if scale > 0 {
            text.insert(text.len() - scale, '.');
            text.truncate(text.trim_end_matches('0').trim_end_matches('.').len());
        }
        if value < 0 {
            text.insert(0, '-');
        }
        ensure!(
            text.parse::<f64>()?.to_string() == text,
            "數列超出試算表可保留的精度"
        );
        Ok(text)
    }
}

// 逐格以約分後的分數相乘。先消去分母再乘分子，避免浮點誤差累積。
struct Growth {
    value: i128,
    scale: usize,
    numerator: i128,
    denominator: i128,
}

impl Growth {
    fn gcd(a: i128, b: i128) -> Result<i128> {
        let (mut a, mut b) = (a.unsigned_abs(), b.unsigned_abs());
        while b != 0 {
            (a, b) = (b, a % b);
        }
        i128::try_from(a).context("數列超出範圍")
    }

    fn new(first: &str, second: &str) -> Result<Self> {
        let (a, b, scale) = Series::scaled_pair(first, second)?;
        ensure!(a != 0, "等比數列的第一格不能是零");
        let divisor = Self::gcd(a, b)? * a.signum();
        Ok(Self {
            value: b,
            scale,
            numerator: b.checked_div(divisor).context("公比超出範圍")?,
            denominator: a.checked_div(divisor).context("公比超出範圍")?,
        })
    }

    fn advance(&mut self) -> Result<String> {
        let common = Self::gcd(self.value, self.denominator)?;
        let mut divisor = self.denominator / common;
        self.value /= common;
        for factor in [2, 5] {
            while divisor % factor == 0 {
                divisor /= factor;
                self.value = self.value.checked_mul(10 / factor).context("等比數列超出範圍")?;
                self.scale += 1;
            }
        }
        ensure!(divisor == 1, "等比數列結果含無法精確儲存的循環小數");
        self.value = self.value.checked_mul(self.numerator).context("等比數列超出範圍")?;
        while self.scale > 0 && self.value % 10 == 0 {
            self.value /= 10;
            self.scale -= 1;
        }
        Series::decimal(self.value, self.scale)
    }
}

// 以文字保存最後一段半形數字，不經浮點轉換，避免長編號失去精度。
struct Serial {
    prefix: String,
    digits: Vec<u8>,
    suffix: String,
}

impl Serial {
    fn new(input: &str) -> Result<Self> {
        ensure!(input.starts_with('\''), "編號遞增需要文字常數，純數字前請加單引號");
        let bytes = input.as_bytes();
        let end = bytes.iter().rposition(u8::is_ascii_digit)
            .context("編號必須含有半形數字")? + 1;
        let start = bytes[..end].iter().rposition(|ch| !ch.is_ascii_digit()).map_or(0, |i| i + 1);
        Ok(Self {
            prefix: input[..start].to_owned(),
            digits: bytes[start..end].to_vec(),
            suffix: input[end..].to_owned(),
        })
    }

    fn advance(&mut self) -> Result<String> {
        let mut carry = true;
        for digit in self.digits.iter_mut().rev() {
            if *digit < b'9' {
                *digit += 1;
                carry = false;
                break;
            }
            *digit = b'0';
        }
        if carry {
            self.digits.insert(0, b'1');
        }
        let size = self.prefix.len() + self.digits.len() + self.suffix.len();
        ensure!(size <= CELL_LIMIT, "遞增後編號超過儲存格長度限制");
        let mut value = String::with_capacity(size);
        value.push_str(&self.prefix);
        value.push_str(std::str::from_utf8(&self.digits)?);
        value.push_str(&self.suffix);
        Ok(value)
    }
}

// 以儲存格位置為自變數。保留空格的距離，整段只做一次最小平方法擬合。
fn trend_gaps(segment: &[Option<String>]) -> Result<Vec<(i32, String)>> {
    let mut result = Vec::new();
    let points = segment.iter().enumerate().filter_map(|(i, v)| v.as_deref().map(|v| (i as i128, v)));
    let n = points.clone().count() as i128;
    if n < 2 || n == segment.len() as i128 {
        return Ok(result);
    }
    let scale = points.clone().filter_map(|(_, v)| v.split_once('.').map(|(_, f)| f.len())).max().unwrap_or(0);
    let zero = format!("0.{:0<scale$}", "");
    let (mut sx, mut sy, mut xx, mut xy) = (0i128, 0i128, 0i128, 0i128);
    const LIMIT: &str = "線性趨勢超出數值範圍";
    for (x, value) in points {
        let (y, _, _) = Series::scaled_pair(value, &zero)?;
        sx += x;
        xx += x * x;
        sy = sy.checked_add(y).context(LIMIT)?;
        xy = xy.checked_add(x.checked_mul(y).context(LIMIT)?).context(LIMIT)?;
    }
    // 選區至多 2048 格，位置平方和與分母皆可直接以 i128 表示。
    let divisor = n * xx - sx * sx;
    let intercept = sy.checked_mul(xx).and_then(|a| a.checked_sub(sx.checked_mul(xy)?)).context(LIMIT)?;
    let slope = n.checked_mul(xy).and_then(|a| a.checked_sub(sx.checked_mul(sy)?)).context(LIMIT)?;
    for (i, cell) in segment.iter().enumerate() {
        if cell.is_none() {
            let value = slope.checked_mul(i as i128).and_then(|v| v.checked_add(intercept)).context(LIMIT)?;
            result.push((i as i32, Series::ratio(value, divisor, scale)?));
        }
    }
    Ok(result)
}

impl Fill {
    fn prepare(self, workbook: &Workbook) -> Result<Block> {
        let Self {
            sheet,
            row,
            column,
            bottom,
            right,
            direction,
            series,
            growth,
            interpolate,
            trend,
            blanks_only,
            nearest,
            cycle,
            serial,
            date_step,
        } = self;
        ensure!(
            [series, growth, interpolate, trend, blanks_only, nearest, cycle.is_some(), serial, date_step.is_some()].into_iter().filter(|v| *v).count() <= 1,
            "等差數列、等比數列、線性內插、線性趨勢、只填空白、就近填滿、循環填滿、日期及編號遞增只能選用一種"
        );
        ensure!(
            coordinate(row, column)
                && coordinate(bottom, right)
                && bottom >= row
                && right >= column,
            "填滿範圍無效"
        );
        let size = i64::from(bottom - row + 1) * i64::from(right - column + 1);
        ensure!(size <= 2048, "一次最多可選取 2048 格填滿");
        // 沿填滿方向保留來源邊。該方向僅選一格時，來源移到選區外相鄰的一格。
        let (dr, dc) = match direction {
            Direction::Down => (1, 0),
            Direction::Up => (-1, 0),
            Direction::Right => (0, 1),
            Direction::Left => (0, -1),
        };
        let vertical = dr != 0;
        let (span, lanes) = if vertical {
            (bottom - row, right - column)
        } else {
            (right - column, bottom - row)
        };
        ensure!(
            !(series || growth) || span >= 2,
            "數列需選取兩個起始數值及至少一格目標"
        );
        ensure!(!(interpolate || trend) || span >= 2, "線性內插或趨勢至少需選取三格");
        if let Some(period) = cycle {
            ensure!((2..=span).contains(&period), "循環至少兩格，並需保留一格以上的填滿目標");
        }
        ensure!(!nearest || span > 0, "就近填滿至少需選取兩格");
        let outside = i32::from(span == 0);
        let source_row = if dr < 0 { bottom } else { row } - dr * outside;
        let source_column = if dc < 0 { right } else { column } - dc * outside;
        ensure!(
            coordinate(source_row, source_column),
            "填滿範圍外沒有可用來源"
        );
        let mut edits = Vec::with_capacity(size as usize);
        let mut bytes = 0;
        let model = &workbook.model;
        // 先取出每條來源軸的原始輸入。公式直接用引擎已解析的語法樹計算目的參照。
        for offset in 0..=lanes {
            let (r, c) = if vertical {
                (source_row, source_column + offset)
            } else {
                (source_row + offset, source_column)
            };
            if trend {
                let mut segment = Vec::new();
                for step in 0..=span + 1 {
                    if step <= span {
                        let (value, formula) = transfer_input(workbook, sheet, r + dr * step, c + dc * step)?;
                        if !formula && (value.is_empty() || value.parse::<f64>().is_ok_and(f64::is_finite)) {
                            segment.push((!value.is_empty()).then_some(value));
                            continue;
                        }
                    }
                    let start = step - segment.len() as i32;
                    for (i, input) in trend_gaps(&segment)? {
                        bytes += input.len();
                        ensure!(bytes <= REQUEST_LIMIT, "填滿內容超出大小限制");
                        edits.push(Edit {
                            sheet, row: r + dr * (start + i), column: c + dc * (start + i), input, rich_runs: None,
                        });
                    }
                    segment.clear();
                }
                continue;
            }
            if interpolate {
                let mut previous: Option<(i32, String)> = None;
                for step in 0..=span {
                    let (value, formula) = transfer_input(workbook, sheet, r + dr*step, c + dc*step)?;
                    if value.is_empty() {
                        continue;
                    }
                    if formula || !value.parse::<f64>().is_ok_and(f64::is_finite) {
                        previous = None;
                        continue;
                    }
                    if let Some((start, first)) = previous.take().filter(|(i, _)| step - i > 1) {
                        let (a, b, scale) = Series::scaled_pair(&first, &value)?;
                        for i in start+1..step {
                            let input = Series::between(a, b, scale, step-start, i-start)?;
                            bytes += input.len();
                            ensure!(bytes <= REQUEST_LIMIT, "填滿內容超出大小限制");
                            edits.push(Edit {
                                sheet, row: r + dr*i, column: c + dc*i, input, rich_runs: None,
                            });
                        }
                    }
                    previous = Some((step, value));
                }
                continue;
            }
            // 只記錄原始非空格的位置，按方向推進，避免每個空格都重新掃描整段。
            let mut anchors = Vec::new();
            if nearest {
                for step in 0..=span {
                    let (value, _) = transfer_input(workbook, sheet, r + dr * step, c + dc * step)?;
                    if !value.is_empty() {
                        anchors.push(step);
                    }
                }
                if anchors.is_empty() || anchors.len() == (span + 1) as usize {
                    continue;
                }
            }
            let mut next = 0;
            let (mut source, mut formula) = transfer_input(workbook, sheet, r, c)?;
            let mut origin = (r, c);
            ensure!(source.len() <= CELL_LIMIT, "來源儲存格過長");
            let mut geometric = None;
            let sequence = if series || growth {
                let (second, second_formula) = transfer_input(workbook, sheet, r + dr, c + dc)?;
                ensure!(
                    !formula
                        && !second_formula
                        && source.parse::<f64>().is_ok()
                        && second.parse::<f64>().is_ok(),
                    "數列的前兩格必須是數值常數"
                );
                if growth {
                    geometric = Some(Growth::new(&source, &second)?);
                    None
                } else {
                    Some(Series::new(&source, &second)?)
                }
            } else {
                None
            };
            let mut dates = date_step.map(|step| DateSeries::new(workbook, sheet, r, c, &source, step)).transpose()?;
            let mut numbering = serial.then(|| Serial::new(&source)).transpose()?;
            let first_target = cycle.unwrap_or(if nearest { 0 } else if series || growth { 2 } else { 1 });
            for step in first_target..=span.max(1) {
                let (row, column) = (r + dr * step, c + dc * step);
                if let Some(period) = cycle {
                    // 每一格都從原始週期取值，公式不經過已填入的中間格。
                    let phase = step % period;
                    origin = (r + dr * phase, c + dc * phase);
                    (source, formula) = transfer_input(workbook, sheet, origin.0, origin.1)?;
                    ensure!(source.len() <= CELL_LIMIT, "來源儲存格過長");
                } else if nearest {
                    if anchors.get(next) == Some(&step) {
                        next += 1;
                        continue;
                    }
                    // 同距離時，選擇從填滿起點先遇到的來源。
                    let anchor = match (next.checked_sub(1).map(|i| anchors[i]), anchors.get(next)) {
                        (Some(a), Some(&b)) if b - step < step - a => b,
                        (Some(a), _) => a,
                        (None, Some(&b)) => b,
                        (None, None) => continue,
                    };
                    let position = (r + dr * anchor, c + dc * anchor);
                    if origin != position {
                        origin = position;
                        (source, formula) = transfer_input(workbook, sheet, origin.0, origin.1)?;
                        ensure!(source.len() <= CELL_LIMIT, "來源儲存格過長");
                    }
                } else if blanks_only {
                    // 使用原始輸入辨識空格，保留顯示為空字串的公式與文字。
                    let current = transfer_input(workbook, sheet, row, column)?;
                    if !current.0.is_empty() {
                        (source, formula) = current;
                        origin = (row, column);
                        continue;
                    }
                    if source.is_empty() {
                        continue;
                    }
                    ensure!(source.len() <= CELL_LIMIT, "來源儲存格過長");
                }
                let input = if let Some(sequence) = &mut dates {
                    sequence.advance(step)?
                } else if let Some(numbering) = &mut numbering {
                    numbering.advance()?
                } else if let Some(ratio) = &mut geometric {
                    ratio.advance()?
                } else if let Some(sequence) = &sequence {
                    sequence.at(step)?
                } else if formula {
                    model
                        .extend_to(sheet, origin.0, origin.1, row, column)
                        .map_err(anyhow::Error::msg)?
                } else {
                    source.clone()
                };
                bytes += input.len();
                ensure!(bytes <= REQUEST_LIMIT, "填滿內容超出大小限制");
                edits.push(Edit {
                    sheet,
                    row,
                    column,
                    input,
                    rich_runs: None,
                });
            }
        }
        Ok(Block {
            sheet,
            row,
            column,
            bottom,
            right,
            edits,
        })
    }
}

// 外部 TSV 沒有型別資訊。僅辨識明確的十進位數和布林值，保留長編號、
// 前導零、日期與可能被當成公式的文字。空白欄沿用清除語意。
pub(super) fn external_value(input: &mut String) -> Result<()> {
    if input.is_empty() || matches!(input.as_str(), "TRUE" | "FALSE") {
        return Ok(());
    }
    let magnitude = input.strip_prefix('-').unwrap_or(input);
    if !magnitude.is_empty()
        && magnitude.bytes().all(|c| c.is_ascii_digit() || c == b'.')
        && magnitude.bytes().filter(u8::is_ascii_digit).count() <= 15
        && serde_json::from_str::<serde_json::Number>(magnitude).is_ok()
    {
        return Ok(());
    }
    ensure!(input.len() < CELL_LIMIT, "文字超出儲存格上限");
    input.insert(0, '\'');
    Ok(())
}

fn prepare_paste(workbook: &mut Workbook, paste: Paste) -> Result<Block> {
    let destination = workbook.model.workbook.worksheet(paste.sheet).map_err(anyhow::Error::msg)?;
    ensure!(destination.state == ironcalc::base::types::SheetState::Visible, "請指定可見工作表");
    let mut edits = paste.parse()?;
    let last = edits.last().unwrap();
    let (height, width) = (last.row - paste.row + 1, last.column - paste.column + 1);
    let (bottom, right) = match (paste.bottom, paste.right) {
        (None, None) => (last.row, last.column),
        (Some(bottom), Some(right)) => (bottom, right),
        _ => bail!("重複貼上須同時指定末列及末欄"),
    };
    ensure!(coordinate(bottom, right) && bottom >= paste.row && right >= paste.column,
        "選擇性貼上範圍無效");
    let (rows, columns) = (bottom - paste.row + 1, right - paste.column + 1);
    ensure!(i64::from(rows) * i64::from(columns) <= 2048, "一次最多可貼上 2048 格");
    ensure!(rows % height == 0 && columns % width == 0, "選取範圍的長寬須為貼上資料的整數倍");
    if paste.values_only {
        ensure!(paste.origin.is_none(), "外部純值貼上不能指定公式來源");
        if paste.operation.is_none() {
            for edit in &mut edits {
                external_value(&mut edit.input)?;
            }
        }
    } else if let Some(origin) = &paste.origin {
        let (dr, dc) = paste.offsets(height - 1, width - 1);
        ensure!(
            coordinate(origin.row, origin.column)
                && coordinate(origin.row + dr, origin.column + dc),
            "複製來源超出工作表範圍"
        );
        workbook
            .model
            .workbook
            .worksheet(origin.sheet)
            .map_err(anyhow::Error::msg)?;
        // 先還原文字型別，避免把文字中的等號交給公式引擎。
        let mut previous = None;
        for &index in &origin.text {
            ensure!(previous.is_none_or(|last| index > last), "文字位置必須遞增");
            let edit = edits.get_mut(index).context("文字位置超出貼上範圍")?;
            ensure!(edit.input.len() < CELL_LIMIT, "文字超出儲存格上限");
            edit.input.insert(0, '\'');
            previous = Some(index);
        }
    }
    // 先還原文字型別再平鋪。只展開一次，來源和目的地重疊時仍使用複製當下的快照。
    let count = edits.len();
    let copies = (rows / height * (columns / width)) as usize;
    if copies > 1 {
        let bytes: usize = edits.iter().map(|edit| edit.input.len()).sum();
        ensure!(bytes * copies <= REQUEST_LIMIT, "重複貼上超出復原上限");
        edits.reserve_exact((copies - 1) * count);
        for tile in 1..copies as i32 {
            let dy = tile / (columns / width) * height;
            let dx = tile % (columns / width) * width;
            for i in 0..count {
                let source = &edits[i];
                edits.push(Edit {
                    sheet: paste.sheet,
                    row: source.row + dy,
                    column: source.column + dx,
                    input: source.input.clone(),
                    rich_runs: None,
                });
            }
        }
    }
    if let Some(origin) = &paste.origin {
        for edit in &mut edits {
            if !edit.input.starts_with('=') {
                continue;
            }
            ensure!(paste.operation.is_none(), "運算貼上請提供公式的數值快照");
            let (dr, dc) = paste.offsets((edit.row - paste.row) % height, (edit.column - paste.column) % width);
            let from = CellReferenceIndex {
                sheet: origin.sheet,
                row: origin.row + dr,
                column: origin.column + dc,
            };
            let to = CellReferenceIndex {
                sheet: edit.sheet,
                row: edit.row,
                column: edit.column,
            };
            if from != to {
                edit.input = workbook
                    .model
                    .extend_copied_value(&edit.input, &from, &to)
                    .map_err(anyhow::Error::msg)?;
                ensure!(edit.input.len() <= CELL_LIMIT, "調整後的公式超出儲存格上限");
            }
        }
    }
    // 先按完整矩形還原文字索引與公式位置。只略過空欄，保留空格、零與空字串公式。
    if paste.skip_blanks {
        edits.retain(|edit| !edit.input.is_empty());
    }
    Ok(Block {
        sheet: paste.sheet,
        row: paste.row,
        column: paste.column,
        bottom,
        right,
        edits,
    })
}

pub(super) fn apply_block(
    workbook: &mut Workbook,
    request: &mut Request,
    originals: &mut OriginalInputs,
) -> Result<Option<Value>> {
    let operation = request.paste.as_ref().and_then(|paste| paste.operation);
    ensure!(request.block_count() <= 1, "請分開執行貼上、填滿、文字整理、分欄與不重複清單");
    let overwrite = request.split_text.as_ref().map(|split| split.overwrite)
        .or_else(|| request.distinct_rows.as_ref().map(|rows| rows.overwrite));
    let mut summary = None;
    let mut unchanged = Vec::new();
    let Block {
        sheet,
        row,
        column,
        bottom,
        right,
        edits,
    } = if let Some(paste) = request.paste.take() {
        prepare_paste(workbook, paste)?
    } else if let Some(fill) = request.fill.take() {
        fill.prepare(workbook)?
    } else if let Some(transform) = request.text_transform.take() {
        transform.prepare(workbook)?
    } else if let Some(split) = request.split_text.take() {
        split.prepare(workbook)?
    } else if let Some(rows) = request.distinct_rows.take() {
        let (block, stats) = rows.prepare(workbook)?;
        summary = Some(stats);
        block
    } else {
        return Ok(None);
    };
    let mut previous = Vec::new();
    let mut bytes = 0;
    let mut changed = Vec::new();
    for mut edit in edits {
        let before = transfer_input(workbook, edit.sheet, edit.row, edit.column)?.0;
        let operand = if let Some(op) = operation {
            let position = || format!("第 {} 列第 {} 欄", edit.row, edit.column);
            let rhs = special::operand(&edit.input).with_context(position)?;
            edit.input = op.apply(&before, &rhs).with_context(position)?;
            Some(rhs)
        } else {
            None
        };
        if before == edit.input {
            // 預覽須呈現原本就相同的資料，但復原歷程只記錄確實改動的格子。
            if overwrite.is_some() && !before.is_empty() {
                unchanged.push(json!({"row":edit.row,"column":edit.column,"after":before}));
            }
            continue;
        }
        ensure!(overwrite != Some(false) || before.is_empty(),
            "第 {} 列第 {} 欄已有內容，請更改目的地或明確允許覆寫", edit.row, edit.column);
        ensure!(before.len() <= CELL_LIMIT, "目標含有超出編輯上限的儲存格");
        bytes += before.len() + edit.input.len();
        ensure!(bytes <= REQUEST_LIMIT, "修改資料與原始內容超出復原上限");
        let mut detail = json!({"row":edit.row,"column":edit.column});
        if let Some(rhs) = operand {
            detail["operand"] = rhs.into();
            if before.starts_with('=') {
                detail["before_value"] = special::numeric_result(workbook, &edit)?.into();
            }
        }
        detail["before"] = before.into();
        detail["after"] = edit.input.clone().into();
        previous.push(detail);
        changed.push(edit);
    }
    if !changed.is_empty() {
        let replaced: std::collections::HashSet<_> =
            changed.iter().map(|e| (e.row, e.column)).collect();
        request
            .edits
            .retain(|e| e.sheet != sheet || !replaced.contains(&(e.row, e.column)));
        let prior: usize = request
            .sheet_ops
            .iter()
            .map(|op| op.preceding_edits().len())
            .sum();
        ensure!(
            prior + request.edits.len() + changed.len() <= 2048,
            "一次最多可套用 2048 筆編輯"
        );
        for (key, value) in edit_cells(workbook, &changed, request.capture_rich)? {
            originals.entry(key).or_insert(value);
        }
        if operation.is_some() {
            for (edit, detail) in changed.iter().zip(&mut previous) {
                let result = special::numeric_result(workbook, edit)?;
                if edit.input.starts_with('=') {
                    detail["after_value"] = result.into();
                }
            }
        }
        request.edits.extend(changed);
    }
    let mut result = json!({"sheet":sheet,"row":row,"column":column,"bottom":bottom,"right":right,"changes":previous});
    if overwrite.is_some() {
        result["unchanged"] = Value::Array(unchanged);
    }
    if let Some(Value::Object(stats)) = summary {
        result.as_object_mut().unwrap().extend(stats);
    }
    Ok(Some(result))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(tsv: &str) -> Result<Vec<Edit>> {
        Paste {
            sheet: 0,
            row: 28,
            column: 12,
            bottom: None,
            right: None,
            operation: None,
            tsv: tsv.into(),
            values_only: false,
            transpose: false,
            skip_blanks: false,
            origin: None,
        }
        .parse()
    }

    #[test]
    fn decimal_series_handles_mixed_scales_and_rejects_precision_loss() -> Result<()> {
        let series = Series::new("-0.25", "0")?;
        assert_eq!(series.at(2)?, "0.25");
        assert_eq!(series.at(5)?, "1");
        assert_eq!(Series::new("1.2", "1.25")?.at(3)?, "1.35");
        assert_eq!(Series::new("2", "2")?.at(2047)?, "2");
        assert!(
            Series::new("9007199254740991", "9007199254740992")?
                .at(2)
                .is_err()
        );
        assert!(Series::new("0", &i128::MAX.to_string())?.at(2).is_err());
        Ok(())
    }

    #[test]
    fn quoted_table_preserves_empty_fields_and_embedded_lines() -> Result<()> {
        let edits = parse("\"甲\t乙\"\t\"A\"\"B\"\t\r\n\"上\r\n下\"\t\t=1+2\r\n")?;
        assert_eq!(
            edits.iter().map(|e| e.input.as_str()).collect::<Vec<_>>(),
            ["甲\t乙", "A\"B", "", "上\n下", "", "=1+2"]
        );
        assert_eq!((edits[5].row, edits[5].column), (29, 14));
        assert_eq!(parse("1\r\r3\r")?.len(), 3);
        Ok(())
    }

    #[test]
    fn invalid_or_oversized_paste_is_rejected() {
        for bad in ["1\t2\n3", "\"x", "\"a\"b", "\0"] {
            assert!(parse(bad).is_err());
        }
        assert!(parse(&"\t".repeat(2048)).is_err());
        assert!(parse(&"界".repeat(2731)).is_err());
        assert!(
            Paste {
                sheet: 0,
                row: ROW_LIMIT,
                column: COLUMN_LIMIT,
                bottom: None,
                right: None,
                operation: None,
                tsv: "1\t2".into(),
                values_only: false,
                transpose: false,
                skip_blanks: false,
                origin: None
            }
            .parse()
            .is_err()
        );
    }
}
