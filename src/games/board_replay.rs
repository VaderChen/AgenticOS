//! 以內建棋盤的座標規則重播公開棋譜，與使用者目前的對局分離。
use crate::games::Game;
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::collections::HashSet;

fn neighbors(at: usize, n: usize) -> impl Iterator<Item = usize> {
    let x = at % n;
    [
        (x > 0).then(|| at - 1),
        (x + 1 < n).then_some(at + 1),
        at.checked_sub(n),
        (at + n < n * n).then_some(at + n),
    ]
    .into_iter()
    .flatten()
}

// 同色連通區及相鄰顏色的位元遮罩，空格用最低位元表示。
fn region(board: &[u8], start: usize, n: usize) -> (Vec<usize>, u8) {
    let mut seen = [false; 19 * 19];
    let mut cells = vec![start];
    seen[start] = true;
    let mut borders = 0;
    let mut i = 0;
    while i < cells.len() {
        for at in neighbors(cells[i], n) {
            if board[at] != board[start] {
                borders |= 1 << board[at];
            } else if !seen[at] {
                seen[at] = true;
                cells.push(at);
            }
        }
        i += 1;
    }
    (cells, borders)
}

fn area(board: &[u8], n: usize) -> [f64; 2] {
    let mut scores = [0., 6.5];
    let mut seen = [false; 19 * 19];
    for (at, &side) in board.iter().enumerate() {
        if side != 0 {
            scores[side as usize - 1] += 1.;
        } else if !seen[at] {
            let (cells, borders) = region(board, at, n);
            match borders {
                2 => scores[0] += cells.len() as f64,
                4 => scores[1] += cells.len() as f64,
                _ => {}
            }
            for cell in cells {
                seen[cell] = true;
            }
        }
    }
    scores
}

fn five(board: &[u8], at: usize, n: usize) -> bool {
    [(1, 0), (0, 1), (1, 1), (1, -1)]
        .into_iter()
        .any(|(dx, dy)| {
            let mut count = 1;
            for sign in [-1, 1] {
                let (mut x, mut y) = ((at % n) as i32, (at / n) as i32);
                loop {
                    x += dx * sign;
                    y += dy * sign;
                    if !(0..n as i32).contains(&x)
                        || !(0..n as i32).contains(&y)
                        || board[y as usize * n + x as usize] != board[at]
                    {
                        break;
                    }
                    count += 1;
                }
            }
            count >= 5
        })
}

fn coordinate(token: &str, n: usize) -> Option<usize> {
    let (&first, rest) = token.as_bytes().split_first()?;
    let col = first.to_ascii_uppercase().checked_sub(b'A')? as usize;
    if col >= n
        || rest.len() > 2
        || !rest.iter().all(u8::is_ascii_digit)
        || rest.first() == Some(&b'0')
    {
        return None;
    }
    let row = token[1..].parse::<usize>().ok()?;
    Some(n.checked_sub(row)? * n + col)
}

pub(crate) fn replay(record: &str) -> Result<Value> {
    ensure!(record.len() <= 24576, "棋譜超過 24 KiB");
    let mut fields = record.split_ascii_whitespace();
    let kind = fields.next().context("缺少棋類")?;
    let game = match kind {
        "go" => Game::Go,
        "gomoku" => Game::Gomoku,
        _ => bail!("棋類須為 go 或 gomoku"),
    };
    let size = fields.next().context("缺少棋盤大小")?;
    let n = game
        .board_sizes()
        .iter()
        .copied()
        .find(|n| n.to_string() == size)
        .context("不支援的棋盤大小")?;
    let mut board = vec![0u8; n * n];
    let mut history = HashSet::from([board.clone()]);
    let mut captured = [0usize; 2];
    let mut passed = false;
    let mut score = None;
    let mut outcome = None;
    let mut count = 0;
    let sides = ["black", "white"];
    for token in fields {
        let side = (count % 2 + 1) as u8;
        count += 1;
        ensure!(count <= 4096, "棋譜最多 4096 手");
        ensure!(outcome.is_none(), "第 {count} 手已在終局之後");
        if game == Game::Go && token.eq_ignore_ascii_case("pass") {
            if passed {
                let [black, white] = area(&board, n);
                score = Some(json!({"black":black,"white":white}));
                outcome = Some(if black > white { "black" } else { "white" });
            }
            passed = true;
            continue;
        }
        passed = false;
        let at = coordinate(token, n).with_context(|| format!("第 {count} 手座標無效"))?;
        ensure!(board[at] == 0, "第 {count} 手位置已有棋子");
        board[at] = side;
        if game == Game::Go {
            for other in neighbors(at, n) {
                if board[other] != 3 - side {
                    continue;
                }
                let (stones, borders) = region(&board, other, n);
                if borders & 1 == 0 {
                    captured[side as usize - 1] += stones.len();
                    for stone in stones {
                        board[stone] = 0;
                    }
                }
            }
            ensure!(region(&board, at, n).1 & 1 != 0, "第 {count} 手為自殺手");
            ensure!(history.insert(board.clone()), "第 {count} 手重複盤面");
        } else if five(&board, at, n) {
            outcome = Some(sides[side as usize - 1]);
        } else if count == board.len() {
            outcome = Some("draw");
        }
    }
    let rows: Vec<String> = board
        .chunks(n)
        .map(|row| row.iter().map(|cell| char::from(b'0' + cell)).collect())
        .collect();
    let mut result = json!({"game":kind,"size":n,"moves":count,"board":rows,"outcome":outcome,
        "next":outcome.is_none().then_some(sides[count%2])});
    if game == Game::Go {
        result["captures"] = json!({"black":captured[0],"white":captured[1]});
        result["score"] = json!(score);
    }
    Ok(result)
}

// 先驗證整份原譜，再由指定手數重建局面。分支不繼承原譜後續的劫爭歷史。
pub(crate) fn variation(record: &str, step: &str, moves: &str) -> Result<Value> {
    let at: usize = step.parse().context("請指定保留的手數")?;
    ensure!(moves.len() <= 24576, "試下棋譜超過 24 KiB");
    let source = replay(record)?;
    ensure!(at <= source["moves"].as_u64().unwrap() as usize, "保留手數超出原譜");
    let branch = record.split_ascii_whitespace().take(at + 2)
        .chain(moves.split_ascii_whitespace()).collect::<Vec<_>>().join(" ");
    let mut result = replay(&branch)?;
    result["record"] = json!(branch);
    result["branch_at"] = json!(at);
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    match args {
        [s] if s == "-h" || s == "--help" => println!(
            "agenticos --board-replay 'go 9 B9 A9 A8 pass pass' [--at 2 --moves 'C9 B8']\n--at 指定保留原譜的手數，0 表示開局。省略 --moves 可只查該手盤面。\n棋類 go 或 gomoku，接棋盤大小與依序落子的座標，左下角為 A1，欄位包含 I。"
        ),
        [s, flag, step] if flag == "--at" => println!("{}", variation(s, step, "")?),
        [s, flag, step, more, moves] if flag == "--at" && more == "--moves" =>
            println!("{}", variation(s, step, moves)?),
        [s] => println!("{}", replay(s)?),
        _ => bail!("請提供一份棋譜，範例 agenticos --board-replay 'gomoku 15 H8 H9'"),
    }
    Ok(())
}
