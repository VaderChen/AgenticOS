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

// 依順位由低到高分割，後續只需在尚未處理的右側找下一個順位。
// 每次保留分割點，讓小選區中落在同一區間的百分位數共用下界。
fn percentiles(values: &mut [f64]) -> [Option<f64>; 6] {
    let Some(last) = values.len().checked_sub(1) else { return [None; 6] };
    let mut base = 0;
    [25, 50, 75, 90, 95, 99].map(|p| {
        let rank = last * p;
        let index = rank / 100;
        let (_, lower, rest) = values[base..].select_nth_unstable_by(index - base, f64::total_cmp);
        let low = *lower;
        let result = if rank % 100 == 0 {
            low
        } else {
            let high = rest.iter().copied().min_by(f64::total_cmp)?;
            let weight = (rank % 100) as f64 / 100.0;
            if low.is_sign_negative() != high.is_sign_negative() {
                low * (1.0 - weight) + high * weight
            } else {
                low + (high - low) * weight
            }
        };
        base = index;
        Some(result)
    })
}

// 先除以自由度再乘回範數，避免平方溢位後才除。只在結果可表示時提供公式。
fn variance(norm: f64, scale: f64, degrees: usize) -> Option<f64> {
    if degrees == 0 {
        return None;
    }
    let value = (norm / degrees as f64 * norm) * scale * scale;
    value.is_finite().then_some(value)
}

// 用同一種補償加總處理淨額及各方向的小計。
#[derive(Default)]
struct Subtotal {
    count: usize,
    sum: f64,
    correction: f64,
}

impl Subtotal {
    fn add(&mut self, number: f64) {
        self.count += 1;
        let next = self.sum + number;
        self.correction += if self.sum.abs() >= number.abs() {
            (self.sum - next) + number
        } else {
            (number - next) + self.sum
        };
        self.sum = next;
    }

    fn value(&self) -> Option<f64> {
        let value = self.sum + self.correction;
        value.is_finite().then_some(value)
    }
}

impl Range {
    fn absolute_reference(&self, sheet_name: &str) -> Result<String> {
        let cell = |row, column| -> Result<String> {
            let label =
                ironcalc::base::expressions::utils::number_to_column(column).context("欄位無效")?;
            Ok(format!("${label}${row}"))
        };
        let name = sheet_name.replace("'", "''");
        let mut target = format!("'{name}'!{}", cell(self.row, self.column)?);
        if self.row != self.bottom || self.column != self.right {
            target.push(':');
            target.push_str(&cell(self.bottom, self.right)?);
        }
        Ok(target)
    }

    fn summary_formulas(&self, sheet_name: &str, numbers: usize, variance: [Option<f64>; 2]) -> Result<Value> {
        // 固定來源工作表和列欄，讓貼到另一張工作表的公式仍指向原選區。
        let target = self.absolute_reference(sheet_name)?;
        let mut formulas = json!({
            "count":format!("=COUNTA({target})"),
            "blanks":format!("=COUNTBLANK({target})"),
            "numbers":format!("=COUNT({target})")
        });
        if numbers > 0 {
            for (key, function) in [
                ("average","AVERAGE"), ("sum","SUM"), ("min","MIN"), ("max","MAX"),
                ("population","STDEV.P"), ("median","MEDIAN"),
            ] {
                formulas[key] = json!(format!("={function}({target})"));
            }
            for k in [1,3] {
                formulas[format!("q{k}")] = json!(format!("=QUARTILE.INC({target},{k})"));
            }
            for p in [90, 95, 99] {
                formulas[format!("p{p}")] = json!(format!("=PERCENTILE.INC({target},0.{p})"));
            }
            if numbers > 1 {
                formulas["sample"] = json!(format!("=STDEV.S({target})"));
            }
        }
        for (key, function, value) in [("var_p", "VAR.P", variance[0]), ("var_s", "VAR.S", variance[1])] {
            if value.is_some() {
                formulas[key] = json!(format!("={function}({target})"));
            }
        }
        Ok(formulas)
    }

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
        fn numeric(cell: &Cell) -> Option<f64> {
            match cell {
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
                } => Some(*v),
                _ => None,
            }
        }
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
        // 從選區面積扣除有內容的格子，整欄和整張表也只走訪已存在的儲存格。
        let mut blanks =
            (self.bottom - self.row + 1) as u64 * (self.right - self.column + 1) as u64;
        let mut values = Vec::new();
        let mut scale = 1.0;
        let (mut origin, mut mean, mut norm) = (0.0_f64, 0.0_f64, 0.0_f64);
        let mut net = Subtotal::default();
        let mut positive = Subtotal::default();
        let mut negative = Subtotal::default();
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
                // 空字串公式同時計入 COUNTA 和 COUNTBLANK。
                let empty_text = match cell.as_ref() {
                    Cell::SharedString { si, .. } => book
                        .model
                        .workbook
                        .shared_strings
                        .get(*si as usize)
                        .is_some_and(String::is_empty),
                    Cell::CellFormula {
                        v: FormulaValue::Text(t),
                        ..
                    }
                    | Cell::ArrayFormula {
                        v: FormulaValue::Text(t),
                        ..
                    }
                    | Cell::SpillCell {
                        v: SpillValue::Text(t),
                        ..
                    } => t.is_empty(),
                    _ => false,
                };
                if !empty_text {
                    blanks -= 1;
                }
                let Some(number) = numeric(cell.as_ref()) else { continue };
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
                net.add(number);
                if number > 0.0 {
                    positive.add(number);
                } else if number < 0.0 {
                    negative.add(number);
                }
            }
        }
        let numbers = values.len();
        let [q1, median, q3, p90, p95, p99] = percentiles(&mut values);
        let population = variance(norm, scale, numbers);
        let sample = variance(norm, scale, numbers.saturating_sub(1));
        let mut formulas = self.summary_formulas(&sheet.name, numbers, [population, sample])?;
        let total = net.value().context("加總超出數值範圍")?;
        let mut spread = json!({"range":null,"iqr":null,"lower_fence":null,"upper_fence":null});
        let mut outliers = Value::Null;
        let mut signs = json!({});
        if numbers > 0 {
            let target = self.absolute_reference(&sheet.name)?;
            // 沿用含端點四分位數，不再掃描選區。各差值分開檢查浮點溢位。
            if let (Some(low), Some(high)) = (q1, q3) {
                let width = high - low;
                let first = format!("QUARTILE.INC({target},1)");
                let third = format!("QUARTILE.INC({target},3)");
                let iqr = format!("{third}-{first}");
                for (key, value, formula) in [
                    ("range", max - min, format!("=MAX({target})-MIN({target})")),
                    ("iqr", width, format!("={iqr}")),
                    ("lower_fence", low - 1.5 * width, format!("={first}-1.5*({iqr})")),
                    ("upper_fence", high + 1.5 * width, format!("={third}+1.5*({iqr})")),
                ] {
                    if value.is_finite() {
                        spread[key] = json!(value);
                        formulas[key] = json!(formula);
                    }
                }
            }
            if let (Some(lower), Some(upper)) =
                (spread["lower_fence"].as_f64(), spread["upper_fence"].as_f64())
            {
                // 百分位數會重排暫存值。僅在超界時回查稀疏表，避免為每一格保留座標。
                let mut below = 0usize;
                let mut above = 0usize;
                let mut cells = Vec::new();
                if min < lower || max > upper {
                    for &row in rows[start..].iter().take_while(|&&r| r <= self.bottom) {
                        for (column, cell) in sheet.sheet_data.cells_in_row_between(row, self.column, self.right) {
                            let Some(value) = numeric(cell.as_ref()) else { continue };
                            if value < lower {
                                below += 1;
                            } else if value > upper {
                                above += 1;
                            } else {
                                continue;
                            }
                            if cells.len() < 32 {
                                let label = ironcalc::base::expressions::utils::number_to_column(column)
                                    .context("欄位無效")?;
                                cells.push(json!({"address":format!("{label}{row}"),"value":value}));
                            }
                        }
                    }
                }
                outliers = json!({"below":below,"above":above,"cells":cells,
                    "truncated":below + above > cells.len()});
                for (key, op, fence) in [("below", "<", "lower_fence"), ("above", ">", "upper_fence")] {
                    let bound = formulas[fence].as_str().and_then(|f| f.strip_prefix('='))
                        .context("缺少離群值界線公式")?;
                    let formula = format!(r#"=COUNTIF({target},"{op}"&({bound}))"#);
                    formulas[key] = json!(formula);
                }
            }
            for (key, op, part) in [("positive", ">", positive), ("negative", "<", negative)] {
                signs[key] = json!({"count":part.count,"sum":part.value()});
                formulas[format!("{key}_count")] = json!(format!(r#"=COUNTIF({target},"{op}0")"#));
                if part.value().is_some() {
                    formulas[format!("{key}_sum")] = json!(format!(r#"=SUMIF({target},"{op}0")"#));
                }
            }
        }
        let result = json!({"revision":book.revision,"selection":self.selection(),"signs":signs,
                "formulas":formulas,"blanks":blanks,"spread":spread,"outliers":outliers,
                "variance":{"population":population,"sample":sample},
                "percentiles":{"p90":p90,"p95":p95,"p99":p99},
                "quartiles":{"q1":q1,"median":median,"q3":q3},"deviation":{
                "population":(numbers>0).then(|| norm/(numbers as f64).sqrt()*scale),
                "sample":(numbers>1).then(|| norm/((numbers-1) as f64).sqrt()*scale)
            },"summary":{
                "count":count, "numbers":numbers, "sum":total,
                "average":(numbers>0).then(|| total/numbers as f64),
                "min":(numbers>0).then_some(min), "max":(numbers>0).then_some(max)
            }});
        Ok(result)
    }

    pub(super) fn editor_metrics(result: &mut Value) {
        // 讓編輯器按同一份對照表排列數值及公式，略過無法計算的統計。
        let mut metrics = Vec::new();
        for (i, (key, label, path)) in [
            ("average", "", "/summary/average"), ("count", "", "/summary/count"),
            ("sum", "", "/summary/sum"), ("numbers", "", "/summary/numbers"),
            ("min", "", "/summary/min"), ("max", "", "/summary/max"),
            ("population", "STDEV.P", "/deviation/population"),
            ("sample", "STDEV.S", "/deviation/sample"),
            ("var_p", "VAR.P", "/variance/population"), ("var_s", "VAR.S", "/variance/sample"),
            ("p90", "P90", "/percentiles/p90"), ("p95", "P95", "/percentiles/p95"),
            ("p99", "P99", "/percentiles/p99"), ("q1", "Q1", "/quartiles/q1"),
            ("median", "MEDIAN", "/quartiles/median"), ("q3", "Q3", "/quartiles/q3"),
            ("range", "MAX−MIN", "/spread/range"), ("iqr", "IQR", "/spread/iqr"),
            ("lower_fence", "Q1−1.5×IQR", "/spread/lower_fence"),
            ("upper_fence", "Q3+1.5×IQR", "/spread/upper_fence"),
            ("below", "COUNT < Q1−1.5×IQR", "/outliers/below"),
            ("above", "COUNT > Q3+1.5×IQR", "/outliers/above"),
            ("blanks", "COUNTBLANK", "/blanks"),
            ("positive_count", "COUNT >0", "/signs/positive/count"),
            ("positive_sum", "SUM >0", "/signs/positive/sum"),
            ("negative_count", "COUNT <0", "/signs/negative/count"),
            ("negative_sum", "SUM <0", "/signs/negative/sum"),
        ].into_iter().enumerate() {
            if result["formulas"][key].is_string() && let Some(value) = result.pointer(path) {
                let label = if label.is_empty() { json!(i) } else { json!(label) };
                metrics.push(json!([key,label,value]));
            }
        }
        result["metrics"] = Value::Array(metrics);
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
    fn variance_divides_before_squaring_and_checks_bounds() {
        assert_eq!(variance(0.0, 1.0, 0), None);
        assert_eq!(variance(0.0, 1.0, 1), Some(0.0));
        assert_eq!(variance(3.0, 2.0, 2), Some(18.0));
        assert_eq!(variance(2e154, 1.0, 4), Some(1e308));
        assert_eq!(variance(2e154, 1.0, 1), None);
    }

    #[test]
    fn inclusive_quartiles_match_sorted_ranks() {
        assert_eq!(percentiles(&mut []), [None; 6]);
        let mut extremes = [f64::MAX, -f64::MAX];
        assert_eq!(percentiles(&mut extremes)[1], Some(0.0));
        assert!(percentiles(&mut extremes)[2].unwrap().is_finite());
        for n in 1..=256 {
            let mut values: Vec<_> = (0..n).map(|i| ((i * 37) % 53) as f64 - 26.0).collect();
            let mut sorted = values.clone();
            sorted.sort_unstable_by(f64::total_cmp);
            let actual = percentiles(&mut values);
            for (i, p) in [25, 50, 75, 90, 95, 99].into_iter().enumerate() {
                let pos = ((n - 1) * p) as f64 / 100.0;
                let expected = sorted[pos.floor() as usize] * (1.0 - pos.fract())
                    + sorted[pos.ceil() as usize] * pos.fract();
                assert!((actual[i].unwrap() - expected).abs() < 1e-10);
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
    fn sign_totals_and_copied_formulas_agree() -> Result<()> {
        let mut book = local_workbook(Path::new("-"), false)?;
        let inputs = ["5", "-3", "=A1+2", "=-1", "0", "'007", "TRUE", "=1/0", r#"="""#];
        let edits: Vec<_> = inputs.iter().enumerate().map(|(i, input)| {
            json!({"sheet":0,"row":i+1,"column":1,"input":input})
        }).collect();
        apply(&mut book, &serde_json::from_value(json!({"edits":edits}))?)?;
        let mut range: Range = serde_json::from_value(
            json!({"sheet":0,"row":1,"column":1,"bottom":10,"right":1}),
        )?;
        let mut data = range.summary(&book)?;
        assert_eq!(data["signs"], json!({
            "positive":{"count":2,"sum":12.0}, "negative":{"count":2,"sum":-4.0}
        }));
        Range::editor_metrics(&mut data);
        assert_eq!(data["metrics"].as_array().unwrap().len(), 27);
        let edits: Vec<_> = ["positive_count", "positive_sum", "negative_count", "negative_sum"]
            .iter().enumerate().map(|(i,key)| {
                json!({"sheet":0,"row":i+1,"column":2,"input":data["formulas"][*key]})
            }).collect();
        apply(&mut book, &serde_json::from_value(json!({"edits":edits}))?)?;
        range.column = 2;
        range.right = 2;
        range.bottom = 4;
        range.display = true;
        assert_eq!(range.read(&book)?["tsv"], "2\n12\n2\n-4");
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
        area.absolute_reference(&sheets[area.sheet as usize])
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
