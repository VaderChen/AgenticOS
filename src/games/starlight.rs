//! 星光迴路。每個開關只影響自身與排列在後的星星。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};

pub(crate) const SIZES: &[usize] = &[4, 5, 6];

fn links(n: usize, i: usize) -> Vec<usize> {
    let (x, y) = (i % n, i / n);
    let mut cells = vec![i];
    if x + 1 < n {
        cells.push(i + 1);
    }
    if y + 1 < n {
        if (x + y) % 2 == 0 {
            cells.push(i + n);
        } else {
            if x > 0 {
                cells.push(i + n - 1);
            }
            if x + 1 < n {
                cells.push(i + n + 1);
            }
        }
    }
    cells
}

pub(crate) fn circuits() -> Value {
    let mut result = json!({});
    for &n in SIZES {
        result[n.to_string()] = json!((0..n * n).map(|i| links(n, i)).collect::<Vec<_>>());
    }
    result
}

fn parse(board: &str) -> Result<(usize, Vec<bool>)> {
    ensure!(board.len() <= 41, "盤面過大");
    let rows: Vec<_> = board.split('/').collect();
    let n = rows.len();
    ensure!(
        SIZES.contains(&n)
            && rows
                .iter()
                .all(|r| r.len() == n && r.bytes().all(|c| matches!(c, b'0' | b'1'))),
        "請使用 4 至 6 階方陣，1 亮 0 暗，以 / 分列"
    );
    let lit = rows
        .iter()
        .flat_map(|r| r.bytes().map(|b| b == b'1'))
        .collect();
    Ok((n, lit))
}

pub fn play(board: &str, moves: &str) -> Result<Value> {
    let (n, mut lit) = parse(board)?;
    ensure!(moves.len() <= 4096, "步驟文字過長");
    let mut played = 0;
    for coord in moves.split_whitespace() {
        ensure!(!lit.iter().all(|&v| v), "盤面已完成，無法繼續操作");
        let &[col, row] = coord.as_bytes() else {
            bail!("請使用 A1 格式的座標");
        };
        let x = col.to_ascii_uppercase().wrapping_sub(b'A') as usize;
        let y = row.wrapping_sub(b'1') as usize;
        ensure!(x < n && y < n, "第 {} 步超出盤面", played + 1);
        for j in links(n, y * n + x) {
            lit[j] = !lit[j];
        }
        played += 1;
    }
    ensure!(played > 0, "請至少提供一步");
    let code = lit
        .chunks(n)
        .map(|row| {
            row.iter()
                .map(|&v| if v { '1' } else { '0' })
                .collect::<String>()
        })
        .collect::<Vec<_>>()
        .join("/");
    let hint = solve(&code)?;
    Ok(
        json!({"board":code,"played":played,"solved":hint["next"].is_null(),
              "remaining":hint["remaining"],"next":hint["next"]}),
    )
}

pub fn solve(board: &str) -> Result<Value> {
    let (n, mut lit) = parse(board)?;
    let mut moves = Vec::new();
    // 後面的開關無法改變目前這格，因此暗格必按。重複按兩次會抵消。
    for i in 0..n * n {
        if !lit[i] {
            moves.push(format!("{}{}", (b'A' + (i % n) as u8) as char, i / n + 1));
            for j in links(n, i) {
                lit[j] = !lit[j];
            }
        }
    }
    Ok(json!({"next":moves.first(),"remaining":moves.len(),"moves":moves}))
}

pub fn cli(args: &[String]) -> Result<()> {
    match args {
        [s] if s == "--help" || s == "-h" => println!(
            "agenticos --starlight-hint '0011/0111/1111/1111' [--moves 'A1']\n以 / 分列，1 亮 0 暗，左上為 A1。"
        ),
        [s, flag, moves] if flag == "--moves" => println!("{}", play(s, moves)?),
        [s] => println!("{}", solve(s)?),
        _ => bail!("請提供星光迴路盤面"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn circuits_are_forward_and_bounded() {
        for &n in SIZES {
            for i in 0..n * n {
                let v = links(n, i);
                assert_eq!(v[0], i);
                assert!(v.windows(2).all(|w| w[0] < w[1] && w[1] < n * n));
            }
        }
        assert_eq!(
            solve("0011/0111/1111/1111").unwrap()["moves"],
            json!(["A1"])
        );
        for bad in [
            "",
            "000/000/000",
            "1111/1111/1111/111x",
            "0000/1111/1111/111",
        ] {
            assert!(solve(bad).is_err());
        }
    }
}
