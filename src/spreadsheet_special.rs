//! 運算貼上把來源當成數值快照，目的格若有公式，保留其參照與計算順序。
use super::*;

#[derive(Clone, Copy, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(super) enum Operation {
    Add,
    Subtract,
    Multiply,
    Divide,
}

fn operand(input: &str) -> Result<String> {
    if input.is_empty() {
        return Ok("0".into());
    }
    decimal_input(input).context("請使用十進位數字，文字、日期字串或精度過高的數字不能運算")
}

impl Operation {
    pub(super) fn apply(self, book: &Workbook, edit: &Edit, before: &str) -> Result<String> {
        let rhs = operand(&edit.input)?;
        if matches!(self, Self::Divide) {
            ensure!(rhs.parse::<f64>()? != 0.0, "無法除以零或空白");
        }
        if let Some(formula) = before.strip_prefix('=') {
            use ironcalc::base::cell::CellValue;
            let value = book
                .model
                .get_cell_value_by_index(edit.sheet, edit.row, edit.column)
                .map_err(anyhow::Error::msg)?;
            ensure!(
                matches!(value, CellValue::Number(n) if n.is_finite()),
                "目的格的公式須為數值"
            );
            let symbol = match self {
                Self::Add => '+',
                Self::Subtract => '-',
                Self::Multiply => '*',
                Self::Divide => '/',
            };
            let result = format!("=({formula}){symbol}({rhs})");
            ensure!(result.len() <= CELL_LIMIT, "運算後的公式超出長度限制");
            return Ok(result);
        }
        let lhs = operand(before)?;
        self.calculate(&lhs, &rhs)
    }

    // 十進位小數先轉成整數。乘法分開處理兩個小數位數，避免無謂地放大乘積。
    fn calculate(self, lhs: &str, rhs: &str) -> Result<String> {
        if matches!(self, Self::Multiply) {
            let (a, _, sa) = Series::scaled_pair(lhs, "0")?;
            let (b, _, sb) = Series::scaled_pair(rhs, "0")?;
            let product = a.checked_mul(b).context("乘積超出範圍")?;
            return Series::decimal(product, sa + sb);
        }
        let (a, b, scale) = Series::scaled_pair(lhs, rhs)?;
        let answer = match self {
            Self::Add => a.checked_add(b),
            Self::Subtract => a.checked_sub(b),
            Self::Multiply => unreachable!(),
            Self::Divide => {
                ensure!(b != 0, "無法除以零");
                let common = Growth::gcd(a, b)?;
                let quotient = (a / common) as f64 / (b / common) as f64;
                // 與來源的十五位數精度一致，循環小數仍能儲存為數值。
                return Ok(format!("{quotient:.14e}").parse::<f64>()?.to_string());
            }
        };
        Series::decimal(answer.context("運算超出範圍")?, scale)
    }
}
