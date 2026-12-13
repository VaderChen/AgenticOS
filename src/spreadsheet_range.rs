//! 以工作表絕對座標讀取跨頁範圍，與貼上共用 TSV 的欄位規則。
use super::*;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Range {
    pub(super) sheet: u32,
    row: i32,
    column: i32,
    bottom: i32,
    right: i32,
    #[serde(default)]
    display: bool,
    #[serde(default)]
    include_values: bool,
}

// QUARTILE.INC 的零起算位置為 (n-1)*k/4。只分割到指定順位，無須完整排序。
fn quartile(values: &mut [f64], k: usize) -> Option<f64> {
    let rank = values.len().checked_sub(1)? * k;
    let (_, lower, rest) = values.select_nth_unstable_by(rank / 4, f64::total_cmp);
    if rank % 4 == 0 {
        return Some(*lower);
    }
    let upper = rest.iter().copied().min_by(f64::total_cmp)?;
    let weight = (rank % 4) as f64 / 4.0;
    // 異號極值相減可能溢位，同號則用差值保留接近數值的精度。
    Some(if lower.is_sign_negative() != upper.is_sign_negative() {
        *lower * (1.0 - weight) + upper * weight
    } else {
        *lower + (upper - *lower) * weight
    })
}

impl Range {
    fn validate(&self) -> Result<()> {
        ensure!(
            coordinate(self.row, self.column)
                && coordinate(self.bottom, self.right)
                && self.row <= self.bottom
                && self.column <= self.right,
            "選取範圍無效"
        );
        Ok(())
    }

    // 只遍歷有內容的列與欄，整欄選取不必建立矩形或將文字傳至介面。
    pub(super) fn summary(&self, book: &Workbook) -> Result<Value> {
        use ironcalc::base::types::{Cell, FormulaValue, SheetState, SpillValue};
        self.validate()?;
        ensure!(!self.display && !self.include_values, "統計不接受複製格式");
        let sheet = book
            .model
            .workbook
            .worksheet(self.sheet)
            .map_err(anyhow::Error::msg)?;
        ensure!(sheet.state == SheetState::Visible, "請指定可見工作表");
        let rows = sheet.sheet_data.rows();
        let start = rows.partition_point(|r| *r < self.row);
        let mut count = 0u64;
        let mut values = Vec::new();
        let mut scale = 1.0;
        let (mut origin, mut mean, mut norm) = (0.0_f64, 0.0_f64, 0.0_f64);
        let (mut sum, mut correction) = (0.0_f64, 0.0_f64);
        let (mut min, mut max) = (f64::INFINITY, f64::NEG_INFINITY);
        for &row in &rows[start..] {
            if row > self.bottom {
                break;
            }
            for (_, cell) in sheet
                .sheet_data
                .cells_in_row_between(row, self.column, self.right)
            {
                if matches!(cell.as_ref(), Cell::EmptyCell { .. }) {
                    continue;
                }
                count += 1;
                let number = match cell.as_ref() {
                    Cell::NumberCell { v, .. }
                    | Cell::CellFormula {
                        v: FormulaValue::Number(v),
                        ..
                    }
                    | Cell::ArrayFormula {
                        v: FormulaValue::Number(v),
                        ..
                    }
                    | Cell::SpillCell {
                        v: SpillValue::Number(v),
                        ..
                    } => *v,
                    _ => continue,
                };
                values.push(number);
                let numbers = values.len();
                // 平移至第一筆數值後用 Welford 遞推。以 hypot 累積離均差的範數，
                // 避免大數平方溢位，也不必再掃描一次。
                // 極大值改以二的冪次縮放，為正負相減及整張工作表的範數留出空間。
                if scale == 1.0 && number.abs() > 1e300 {
                    scale = 4294967296.0;
                    origin /= scale;
                    mean /= scale;
                    norm /= scale;
                }
                if numbers == 1 {
                    origin = number / scale;
                } else {
                    let n = numbers as f64;
                    let delta = (number / scale - origin) - mean;
                    mean += delta / n;
                    norm = norm.hypot(delta * ((n - 1.0) / n).sqrt());
                }
                min = min.min(number);
                max = max.max(number);
                // Neumaier 補償加總，減少大數正負相抵時損失小數值。
                let next = sum + number;
                correction += if sum.abs() >= number.abs() {
                    (sum - next) + number
                } else {
                    (number - next) + sum
                };
                sum = next;
            }
        }
        let numbers = values.len();
        let total = sum + correction;
        ensure!(total.is_finite(), "加總超出數值範圍");
        Ok(
            json!({"revision":book.revision,"selection":self.selection(),"quartiles":{
                "q1":quartile(&mut values,1),
                "median":quartile(&mut values,2),
                "q3":quartile(&mut values,3)
            },"deviation":{
                "population":(numbers>0).then(|| norm/(numbers as f64).sqrt()*scale),
                "sample":(numbers>1).then(|| norm/((numbers-1) as f64).sqrt()*scale)
            },"summary":{
                "count":count, "numbers":numbers, "sum":total,
                "average":(numbers>0).then(|| total/numbers as f64),
                "min":(numbers>0).then_some(min), "max":(numbers>0).then_some(max)
            }}),
        )
    }

    pub(super) fn read(&self, book: &Workbook) -> Result<Value> {
        self.validate()?;
        let rows = self.bottom - self.row + 1;
        let columns = self.right - self.column + 1;
        ensure!(
            i64::from(rows) * i64::from(columns) <= 2048,
            "一次最多可複製 2048 格"
        );
        ensure!(
            !(self.display && self.include_values),
            "顯示格式與原始值請分開讀取"
        );
        let mut result = self.table(book, columns, false)?;
        result["revision"] = json!(book.revision);
        result["rows"] = json!(rows);
        result["columns"] = json!(columns);
        if self.include_values {
            result["values"] = self.table(book, columns, true)?;
        }
        Ok(result)
    }

    fn table(&self, book: &Workbook, columns: i32, values_only: bool) -> Result<Value> {
        let mut text = Vec::new();
        let mut tsv = String::new();
        for row in self.row..=self.bottom {
            for column in self.column..=self.right {
                if column != self.column {
                    tsv.push('\t');
                }
                let value = if self.display {
                    book.model
                        .get_formatted_cell_value(self.sheet, row, column)
                        .map_err(anyhow::Error::msg)?
                } else {
                    let input = if values_only {
                        paste::value_input(book, self.sheet, row, column)?
                    } else {
                        paste::transfer_input(book, self.sheet, row, column)?.0
                    };
                    if let Some(raw) = input.strip_prefix('\'') {
                        text.push((row - self.row) * columns + column - self.column);
                        raw.to_owned()
                    } else {
                        input
                    }
                };
                ensure!(value.len() <= CELL_LIMIT, "選取內容含有過長的儲存格");
                if value.contains(['\t', '\n', '\r', '"']) {
                    tsv.push('"');
                    tsv.push_str(&value.replace('"', "\"\""));
                    tsv.push('"');
                } else {
                    tsv.push_str(&value);
                }
                ensure!(tsv.len() <= REQUEST_LIMIT, "選取內容超出大小限制");
            }
            // 最後一列只有一個空格時也要保留列結束符，讓貼上可辨認空白列。
            if row != self.bottom || (columns == 1 && (tsv.is_empty() || tsv.ends_with('\n'))) {
                tsv.push('\n');
            }
        }
        ensure!(tsv.len() <= REQUEST_LIMIT, "選取內容超出大小限制");
        let mut result = json!({"tsv":tsv});
        if !self.display {
            result["origin"] = json!({"sheet":self.sheet,"row":self.row,"column":self.column});
            if !text.is_empty() {
                result["origin"]["text"] = json!(text);
            }
        }
        Ok(result)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn inclusive_quartiles_match_sorted_ranks() {
        assert_eq!(quartile(&mut [], 2), None);
        let mut extremes = [f64::MAX, -f64::MAX];
        assert_eq!(quartile(&mut extremes, 2), Some(0.0));
        assert!(quartile(&mut extremes, 3).unwrap().is_finite());
        for n in 1..=256 {
            let mut values: Vec<_> = (0..n).map(|i| ((i * 37) % 53) as f64 - 26.0).collect();
            let mut sorted = values.clone();
            sorted.sort_unstable_by(f64::total_cmp);
            for k in 1..=3 {
                let pos = (n - 1) as f64 * k as f64 / 4.0;
                let expected = sorted[pos.floor() as usize] * (1.0 - pos.fract())
                    + sorted[pos.ceil() as usize] * pos.fract();
                assert_eq!(quartile(&mut values, k), Some(expected));
            }
        }
    }

    #[test]
    fn deviation_handles_large_offsets_and_small_selections() -> Result<()> {
        let mut book = local_workbook(Path::new("-"), false)?;
        let req: Request = serde_json::from_value(json!({"edits":[
            {"sheet":0,"row":1,"column":1,"input":"1000000000000"},
            {"sheet":0,"row":2,"column":1,"input":"=A1+1"},
            {"sheet":0,"row":3,"column":1,"input":"=A1+2"},
            {"sheet":0,"row":4,"column":1,"input":"'42"}
        ]}))?;
        apply(&mut book, &req)?;
        let mut range: Range = serde_json::from_value(
            json!({"sheet":0,"row":1,"column":1,"bottom":4,"right":1}),
        )?;
        let d = &range.summary(&book)?["deviation"];
        assert!((d["sample"].as_f64().unwrap() - 1.0).abs() < 1e-12);
        assert!((d["population"].as_f64().unwrap() - (2.0_f64 / 3.0).sqrt()).abs() < 1e-12);
        range.row = 3;
        assert_eq!(range.summary(&book)?["deviation"], json!({"population":0.0,"sample":null}));
        range.row = 4;
        assert_eq!(range.summary(&book)?["deviation"], json!({"population":null,"sample":null}));
        Ok(())
    }

    #[test]
    fn sparse_summary_counts_types_and_preserves_small_values() -> Result<()> {
        let mut book = local_workbook(Path::new("-"), false)?;
        let req: Request = serde_json::from_value(json!({"edits":[
            {"sheet":0,"row":1,"column":1,"input":"10000000000000000"},
            {"sheet":0,"row":1,"column":2,"input":"1"},
            {"sheet":0,"row":2,"column":1,"input":"-10000000000000000"},
            {"sheet":0,"row":3,"column":1,"input":"'007"},
            {"sheet":0,"row":4,"column":1,"input":"=1/0"},
            {"sheet":0,"row":5,"column":1,"input":"TRUE"},
            {"sheet":0,"row":1000,"column":6,"input":"=6*7"}
        ]}))?;
        apply(&mut book, &req)?;
        let mut range: Range = serde_json::from_value(
            json!({"sheet":0,"row":1,"column":1,"bottom":ROW_LIMIT,"right":COLUMN_LIMIT}),
        )?;
        let data = range.summary(&book)?;
        assert_eq!(data["summary"]["count"], 7);
        assert_eq!(data["summary"]["numbers"], 4);
        assert_eq!(data["summary"]["sum"], 43.0);
        range.row = 6;
        range.bottom = 999;
        assert_eq!(
            range.summary(&book)?["summary"],
            json!({"count":0,"numbers":0,"sum":0.0,"average":null,"min":null,"max":null})
        );
        range.row = 1000;
        assert!(range.summary(&book).is_err());
        Ok(())
    }

    #[test]
    fn rectangle_tracks_unsaved_inputs_and_calculated_values() -> Result<()> {
        let mut book = local_workbook(Path::new("-"), false)?;
        let request: Request = serde_json::from_value(json!({"edits":[
            {"sheet":0,"row":28,"column":12,"input":"甲\t\"乙\""},
            {"sheet":0,"row":29,"column":13,"input":"=6*7"}
        ]}))?;
        apply(&mut book, &request)?;
        let mut range = Range {
            sheet: 0,
            row: 28,
            column: 12,
            bottom: 29,
            right: 13,
            display: false,
            include_values: true,
        };
        assert_eq!(range.read(&book)?["tsv"], "\"甲\t\"\"乙\"\"\"\t\n\t=6*7");
        let copy = range.read(&book)?;
        assert_eq!(copy["values"]["tsv"], "\"甲\t\"\"乙\"\"\"\t\n\t42");
        assert_eq!(copy["values"]["origin"]["text"], json!([0]));
        range.display = true;
        assert!(range.read(&book).is_err());
        range.include_values = false;
        assert_eq!(range.read(&book)?["tsv"], "\"甲\t\"\"乙\"\"\"\t\n\t42");
        range.column = 13;
        range.bottom = 30;
        assert_eq!(range.read(&book)?["tsv"], "\n42\n\n");
        range.row = 1;
        range.column = 1;
        range.bottom = ROW_LIMIT;
        range.right = COLUMN_LIMIT;
        assert!(range.read(&book).is_err());
        Ok(())
    }
}

pub(super) struct SheetIndex {
    pub(super) visible: HashMap<String, u32>,
    pub(super) current: Option<u32>,
}

impl SheetIndex {
    fn new(book: &Workbook, current: Option<u32>) -> Self {
        let sheets = book.model.get_worksheets_properties();
        let current = current.or_else(|| {
            sheets
                .iter()
                .position(|s| s.state == "visible")
                .map(|i| i as u32)
        });
        let visible = sheets
            .iter()
            .enumerate()
            .filter(|(_, s)| s.state == "visible")
            .map(|(i, s)| (s.name.to_lowercase(), i as u32))
            .collect();
        Self { visible, current }
    }

    fn sheet(&self, raw: &str) -> Result<u32> {
        let name = if let Some(inner) = raw.strip_prefix('\'').and_then(|s| s.strip_suffix('\'')) {
            let decoded = inner.replace("''", "'");
            ensure!(decoded.replace("'", "''") == inner, "工作表名稱引號無效");
            decoded
        } else {
            ensure!(!raw.contains(['!', '\'']), "工作表名稱須使用單引號");
            raw.to_owned()
        };
        self.visible
            .get(&name.to_lowercase())
            .copied()
            .context("找不到可見的工作表")
    }

    pub(super) fn canonical(
        &self,
        sheets: &[String],
        reference: &str,
        absolute: bool,
    ) -> Result<String> {
        let (sheet, cells) = reference
            .trim()
            .rsplit_once('!')
            .context("請指定工作表與範圍")?;
        let area = parse_cells(self.sheet(sheet)?, cells, absolute)?;
        let cell = |row, column| -> Result<String> {
            let label =
                ironcalc::base::expressions::utils::number_to_column(column).context("欄位無效")?;
            Ok(format!("${label}${row}"))
        };
        let name = sheets[area.sheet as usize].replace("'", "''");
        let mut target = format!("'{name}'!{}", cell(area.row, area.column)?);
        if area.row != area.bottom || area.column != area.right {
            target.push(':');
            target.push_str(&cell(area.bottom, area.right)?);
        }
        Ok(target)
    }

    fn target(&self, definition: &ooxml::DefinedName) -> Result<Range> {
        let raw = definition.target.as_deref().context("名稱不可定位")?.trim();
        let (sheet, cells) = raw
            .strip_prefix('=')
            .unwrap_or(raw)
            .rsplit_once('!')
            .context("名稱缺少工作表")?;
        // 不執行公式，不推測相對位置，也不跟隨名稱鏈或外部連結。
        parse_cells(self.sheet(sheet)?, cells, true)
    }
}

fn definitions(book: &Workbook) -> Result<Vec<ooxml::DefinedName>> {
    match &book.source {
        Some(bytes) if !book.model.workbook.defined_names.is_empty() => ooxml::defined_names(bytes),
        _ => Ok(Vec::new()),
    }
}

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub(super) struct NameSearch {
    query: String,
    after: Option<String>,
}

// 先依作用域合併，再解析有效參照。續頁從上一頁的最後一個名稱之後開始。
pub(super) fn names(
    book: &Workbook,
    current: Option<u32>,
    search: &NameSearch,
    result: &mut Value,
) -> Result<()> {
    const LIMIT: usize = 256;
    let after = search.after.as_deref().unwrap_or_default();
    ensure!(
        search.query.chars().count() <= 255 && after.chars().count() <= 255,
        "名稱搜尋條件過長"
    );
    let after = after.to_lowercase();
    let query = search.query.trim().to_lowercase();
    let index = SheetIndex::new(book, current);
    let sheet = index.current.context("沒有可見工作表")?;
    ensure!(
        index.visible.values().any(|s| *s == sheet),
        "請指定可見工作表"
    );
    let definitions = definitions(book)?;
    let mut by_name = std::collections::BTreeMap::new();
    for d in definitions
        .iter()
        .filter(|d| d.scope.is_none())
        .chain(definitions.iter().filter(|d| d.scope == Some(sheet)))
    {
        let key = d.name.to_lowercase();
        if key > after && key.contains(&query) {
            by_name.insert(key, d);
        }
    }
    let mut names = Vec::<Value>::new();
    let mut next = None;
    for definition in by_name.values() {
        if let Ok(area) = index.target(definition) {
            if names.len() == LIMIT {
                next = Some(names[LIMIT - 1]["name"].clone());
                break;
            }
            names.push(json!({"name":definition.name,"scope":definition.scope,"selection":area.selection()}));
        }
    }
    result["sheet"] = json!(sheet);
    result["more_names"] = json!(next.is_some());
    result["next_name"] = next.unwrap_or(Value::Null);
    result["named_ranges"] = Value::Array(names);
    Ok(())
}

pub(super) fn valid_name(name: &str) -> bool {
    let Some(first) = name.chars().next() else {
        return false;
    };
    let lower = name.to_lowercase();
    if name.encode_utf16().count() > 255
        || lower.starts_with("_xlnm.")
        || lower.starts_with("_xlfn.")
    {
        return false;
    }
    if first.is_ascii() {
        ironcalc::base::expressions::utils::is_valid_identifier(name)
    } else {
        first.is_alphabetic()
            && name
                .chars()
                .all(|c| c.is_alphanumeric() || matches!(c, '_' | '.'))
    }
}

// 只為未被占用的簡單名稱提供建立提示。疑似輸錯的 A1 位址仍回報錯誤。
fn can_suggest(name: &str) -> bool {
    let letters = name.bytes().take_while(u8::is_ascii_alphabetic).count();
    let digits = &name[letters..];
    let address_like = (1..=3).contains(&letters)
        && !digits.is_empty()
        && digits.bytes().all(|c| c.is_ascii_digit());
    !address_like && valid_name(name)
}

pub(super) fn resolve(
    book: &Workbook,
    current: Option<u32>,
    reference: &str,
    suggest_name: bool,
) -> Result<Option<Range>> {
    ensure!(reference.len() <= 1280, "位址過長");
    let index = SheetIndex::new(book, current);
    let reference = reference.trim();
    let (sheet, cells) = if let Some((name, cells)) = reference.rsplit_once('!') {
        (index.sheet(name)?, cells)
    } else {
        let sheet = index.current.context("沒有可見工作表")?;
        ensure!(
            index.visible.values().any(|s| *s == sheet),
            "請指定可見工作表"
        );
        (sheet, reference)
    };
    if let Ok(area) = parse_cells(sheet, cells, false) {
        return Ok(Some(area));
    }
    let key = cells.to_lowercase();
    let definitions = definitions(book)?;
    let definition = definitions
        .iter()
        .filter(|d| d.scope.is_none() || d.scope == Some(sheet))
        .filter(|d| d.name.to_lowercase() == key)
        .max_by_key(|d| d.scope.is_some());
    if definition.is_none() && suggest_name && cells == reference && can_suggest(cells) {
        return Ok(None);
    }
    index
        .target(definition.context("無效的儲存格位址或命名範圍")?)
        .map(Some)
        .context("僅支援可見工作表上的單一絕對命名範圍")
}

fn parse_cells(sheet: u32, cells: &str, absolute: bool) -> Result<Range> {
    let cell = |text: &str| -> Result<(i32, i32)> {
        ensure!(!absolute || text.starts_with('$'), "相對欄無法定位");
        let text = text.strip_prefix('$').unwrap_or(text);
        let n = text.bytes().take_while(u8::is_ascii_alphabetic).count();
        ensure!(!absolute || text[n..].starts_with('$'), "相對列無法定位");
        let digits = text[n..].strip_prefix('$').unwrap_or(&text[n..]);
        ensure!(
            (1..=3).contains(&n)
                && (1..=7).contains(&digits.len())
                && !digits.starts_with('0')
                && digits.bytes().all(|v| v.is_ascii_digit()),
            "無效的儲存格位址"
        );
        ooxml::address(&text.to_ascii_uppercase())
    };
    // 整列與整欄只展開邊界座標，交由一般選取、統計和寫入上限處理。
    if let Some((a, b)) = cells.split_once(':') {
        let axis = |part: &str| -> Result<(bool, i32)> {
            ensure!(!absolute || part.starts_with('$'), "相對範圍無法定位");
            let part = part.strip_prefix('$').unwrap_or(part);
            if (1..=3).contains(&part.len()) && part.bytes().all(|x| x.is_ascii_alphabetic()) {
                return Ok((
                    true,
                    ooxml::address(&format!("{}1", part.to_ascii_uppercase()))?.1,
                ));
            }
            ensure!(
                (1..=7).contains(&part.len())
                    && !part.starts_with('0')
                    && part.bytes().all(|x| x.is_ascii_digit()),
                "無效的列號"
            );
            let row = part.parse()?;
            ensure!(coordinate(row, 1), "列號超出範圍");
            Ok((false, row))
        };
        if let (Ok((columns, first)), Ok((same_axis, last))) = (axis(a), axis(b)) {
            ensure!(columns == same_axis, "列欄範圍不可混用");
            let (lo, hi) = (first.min(last), first.max(last));
            let (row, column, bottom, right) = if columns {
                (1, lo, ROW_LIMIT, hi)
            } else {
                (lo, 1, hi, COLUMN_LIMIT)
            };
            return Ok(Range {
                sheet,
                row,
                column,
                bottom,
                right,
                display: false,
                include_values: false,
            });
        }
    }
    let (start, end) = cells.split_once(':').unwrap_or((cells, cells));
    let (r, c) = cell(start)?;
    let (rr, cc) = cell(end)?;
    Ok(Range {
        sheet,
        row: r.min(rr),
        column: c.min(cc),
        bottom: r.max(rr),
        right: c.max(cc),
        display: false,
        include_values: false,
    })
}

#[derive(Clone, Copy, Deserialize)]
#[serde(rename_all = "lowercase")]
pub(super) enum Direction {
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
}

// 只檢查已有資料的座標。若起點與鄰格皆非空，走到連續區段的最後一格。
fn edge(start: i32, limit: i32, mut positions: Vec<i32>, occupied: impl Fn(i32) -> bool) -> i32 {
    let step = (limit - start).signum();
    if step == 0 {
        return start;
    }
    if step < 0 {
        positions.reverse();
    }
    let first = positions.partition_point(|&p| (p - start) * step <= 0);
    let mut last = start;
    for &pos in &positions[first..] {
        if !occupied(pos) {
            continue;
        }
        if last == start && (!occupied(start) || pos != start + step) {
            return pos;
        }
        if pos != last + step {
            break;
        }
        last = pos;
    }
    if last == start { limit } else { last }
}

pub(super) fn navigate(book: &Workbook, request: &Request, direction: Direction) -> Result<Range> {
    use ironcalc::base::types::{Cell, SheetState};
    let sheet = request.sheet.context("請指定起點工作表")?;
    let mut row = request.row.context("請指定起點列")?;
    let mut column = request.column.context("請指定起點欄")?;
    ensure!(coordinate(row, column), "起點超出範圍");
    let worksheet = book
        .model
        .workbook
        .worksheet(sheet)
        .map_err(anyhow::Error::msg)?;
    ensure!(worksheet.state == SheetState::Visible, "請指定可見工作表");
    let data = &worksheet.sheet_data;
    let occupied = |r, c| {
        data.cell(r, c)
            .is_some_and(|cell| !matches!(cell.as_ref(), Cell::EmptyCell { .. }))
    };
    match direction {
        Direction::Home => (row, column) = (1, 1),
        Direction::End => {
            (row, column) = (1, 1);
            for (r, c, cell) in data.cells() {
                if !matches!(cell.as_ref(), Cell::EmptyCell { .. }) {
                    row = row.max(r);
                    column = column.max(c);
                }
            }
        }
        Direction::Up | Direction::Down => {
            let limit = if matches!(direction, Direction::Up) {
                1
            } else {
                ROW_LIMIT
            };
            row = edge(row, limit, data.rows(), |r| occupied(r, column));
        }
        Direction::Left | Direction::Right => {
            let limit = if matches!(direction, Direction::Left) {
                1
            } else {
                COLUMN_LIMIT
            };
            column = edge(column, limit, data.columns_in_row(row), |c| {
                occupied(row, c)
            });
        }
    }
    Ok(Range {
        sheet,
        row,
        column,
        bottom: row,
        right: column,
        display: false,
        include_values: false,
    })
}

impl Range {
    fn selection(&self) -> Value {
        json!({"sheet":self.sheet,"row":self.row,"column":self.column,"bottom":self.bottom,"right":self.right})
    }
    pub(super) fn page(&self, book: &Workbook) -> Result<Value> {
        let request = Request {
            sheet: Some(self.sheet),
            row: Some(self.row - (self.row - 1) % PAGE_ROWS),
            column: Some(self.column - (self.column - 1) % PAGE_COLUMNS),
            ..Default::default()
        };
        let mut result = super::page(book, &request)?;
        result["selection"] = self.selection();
        Ok(result)
    }
}

#[cfg(test)]
mod navigation {
    use super::*;

    fn locate(book: &Workbook, current: Option<u32>, reference: &str) -> Result<Range> {
        resolve(book, current, reference, false)?.context("未取得範圍")
    }

    #[test]
    fn name_box_suggests_only_unqualified_names_on_request() -> Result<()> {
        let book = local_workbook(Path::new("-"), false)?;
        for name in ["營收", "Sales_2026", "_total"] {
            assert!(resolve(&book, None, name, true)?.is_none());
            assert!(resolve(&book, None, name, false).is_err());
        }
        for invalid in [
            "", "XFE1", "A0", "A01", "B1048577", "A1:", "R", "_xlnm.a", "a b",
        ] {
            assert!(resolve(&book, None, invalid, true).is_err(), "{invalid}");
        }
        assert!(resolve(&book, None, "A1:B2", true)?.is_some());
        Ok(())
    }

    #[test]
    fn sparse_edges_match_contiguous_and_separated_runs() {
        // 逐一比對八格的所有資料排列，涵蓋邊界、正反方向和中間空白。
        for bits in 0u32..256 {
            let occupied = |n: i32| bits & (1 << (n - 1)) != 0;
            let stored: Vec<_> = (1..=8).filter(|&i| occupied(i)).collect();
            for start in 1..=8 {
                for limit in [1i32, 8] {
                    let step = (limit - start).signum();
                    let mut target = start;
                    if occupied(start) && occupied(start + step) {
                        while target != limit && occupied(target + step) {
                            target += step;
                        }
                    } else {
                        while target != limit {
                            target += step;
                            if occupied(target) {
                                break;
                            }
                        }
                    }
                    assert_eq!(edge(start, limit, stored.clone(), occupied), target);
                }
            }
        }
    }

    #[test]
    fn whole_axes_respect_bounds_and_absolute_references() -> Result<()> {
        let book = local_workbook(Path::new("-"), false)?;
        let rows = locate(&book, None, "$1048576:2")?;
        assert_eq!(
            (rows.row, rows.column, rows.bottom, rows.right),
            (2, 1, ROW_LIMIT, COLUMN_LIMIT)
        );
        let cols = parse_cells(0, "$XFD:$b", true)?;
        assert_eq!(
            (cols.row, cols.column, cols.bottom, cols.right),
            (1, 2, ROW_LIMIT, COLUMN_LIMIT)
        );
        assert!(parse_cells(0, "$B:C", true).is_err());
        for invalid in [
            "A:2",
            "A1:B",
            "0:2",
            "01:2",
            "A:XFE",
            "1:1048577",
            "A:",
            "$$A:B",
            "C:A:B",
        ] {
            assert!(locate(&book, None, invalid).is_err(), "{invalid}");
        }
        Ok(())
    }

    #[test]
    fn resolves_visible_draft_sheets_and_bounded_ranges() -> Result<()> {
        let mut book = local_workbook(Path::new("-"), false)?;
        let request: Request =
            serde_json::from_value(json!({"sheet_ops":[{"op":"add","name":"O'Brien ! 年"}]}))?;
        apply(&mut book, &request)?;
        let area = locate(&book, Some(0), "'o''brien ! 年'!$xFd$1048576:b2")?;
        assert_eq!(
            (area.sheet, area.row, area.column, area.bottom, area.right),
            (1, 2, 2, ROW_LIMIT, COLUMN_LIMIT)
        );
        let result = area.page(&book)?;
        assert_eq!(
            result["cells"].as_array().unwrap().len(),
            PAGE_ROWS as usize
        );
        assert_eq!(locate(&book, Some(1), "b$3")?.sheet, 1);
        for value in [
            "A0",
            "B01",
            "XFE1",
            "B1048577",
            "A$$3",
            "$$C2",
            "C3:",
            "A1:B2:C3",
            "A1,B2",
            "[x]Sheet1!B3",
            "'O'Brien ! 年'!C4",
            "B2+2",
            "甲1",
        ] {
            assert!(locate(&book, None, value).is_err(), "{value}");
        }
        book.model.workbook.worksheets[1].state = ironcalc::base::types::SheetState::Hidden;
        assert!(locate(&book, Some(1), "A1").is_err());
        assert!(locate(&book, None, "'O''Brien ! 年'!C4").is_err());
        Ok(())
    }
}
