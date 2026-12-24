//! 潮汐方晶的離線試落。與桌面共用形狀表，消行後每欄各自沉降。
use anyhow::{ensure, Result};
use serde_json::{json, Value};

pub(super) const SHAPES: &str = include_str!("../../apps/games/tide.json");

type Board = [[u8; 9]; 15];
type Cells = Vec<(usize, usize)>;

struct Position {
    board: Board,
    shapes: [Cells; 4],
    id: usize,
    turns: usize,
    x: usize,
    y: usize,
}

fn parse(board: &str, placement: &str) -> Result<Position> {
    ensure!(
        board.len() == 149 && placement.len() <= 16,
        "請提供 9 欄 15 列的盤面及方晶編號、旋轉次數、欄號"
    );
    let rows: Vec<_> = board.split('/').map(str::as_bytes).collect();
    ensure!(
        rows.len() == 15
            && rows
                .iter()
                .all(|r| r.len() == 9 && r.iter().all(u8::is_ascii_digit) && r.contains(&b'0')),
        "盤面格式錯誤或仍有未消除的滿列"
    );
    let parts = placement
        .split_whitespace()
        .map(str::parse)
        .collect::<std::result::Result<Vec<usize>, _>>()?;
    ensure!(
        matches!(parts.len(), 3 | 4),
        "請輸入方晶編號、旋轉次數、欄號，可加上起始列"
    );
    let (id, turns, col) = (parts[0], parts[1], parts[2]);
    let row = parts.get(3).copied().unwrap_or(1);
    ensure!((1..=15).contains(&row), "起始列超出邊界");
    let shapes: Vec<&str> = serde_json::from_str(SHAPES)?;
    ensure!(
        (1..=shapes.len()).contains(&id) && turns < 4 && (1..=9).contains(&col),
        "方晶位置或編號錯誤"
    );
    let mut cells = Vec::new();
    for (y, line) in shapes[id - 1].split('/').enumerate() {
        for (x, b) in line.bytes().enumerate() {
            if b == b'1' {
                cells.push((x, y))
            }
        }
    }
    let shapes = std::array::from_fn(|_| {
        let current = cells.clone();
        let bottom = cells.iter().map(|p| p.1).max().unwrap();
        for p in &mut cells {
            *p = (bottom - p.1, p.0)
        }
        current
    });
    let pos = Position {
        board: std::array::from_fn(|i| rows[i].try_into().unwrap()),
        shapes,
        id,
        turns,
        x: col - 1,
        y: row - 1,
    };
    ensure!(pos.fits(turns, pos.x, pos.y), "起始位置超出邊界或重疊");
    Ok(pos)
}

impl Position {
    fn fits(&self, turns: usize, x: usize, y: usize) -> bool {
        self.shapes[turns]
            .iter()
            .all(|&(i, j)| x + i < 9 && y + j < 15 && self.board[y + j][x + i] == b'0')
    }
    fn land(&self, turns: usize, x: usize) -> (Board, Vec<usize>, usize) {
        let mut rows = self.board;
        let mut y = self.y;
        while self.fits(turns, x, y + 1) {
            y += 1
        }
        for &(i, j) in &self.shapes[turns] {
            rows[y + j][x + i] = b'0' + self.id as u8
        }
        let mut waves = Vec::new();
        loop {
            let mut count = 0;
            for row in &mut rows {
                if !row.contains(&b'0') {
                    *row = [b'0'; 9];
                    count += 1
                }
            }
            if count == 0 {
                break;
            }
            waves.push(count);

            for i in 0..9 {
                let mut dst = 15;
                for j in (0..15).rev() {
                    if rows[j][i] != b'0' {
                        dst -= 1;
                        rows[dst][i] = rows[j][i];
                        if dst != j {
                            rows[j][i] = b'0'
                        }
                    }
                }
            }
        }
        (rows, waves, y + 1)
    }
}

fn result((rows, waves, row): (Board, Vec<usize>, usize)) -> Value {
    let result = rows
        .iter()
        .map(|r| std::str::from_utf8(r).unwrap())
        .collect::<Vec<_>>()
        .join("/");
    json!({"board":result,"waves":waves,"row":row})
}

pub(crate) fn drop_piece(board: &str, placement: &str) -> Result<Value> {
    let pos = parse(board, placement)?;
    Ok(result(pos.land(pos.turns, pos.x)))
}

// 同一高度最多 4 × 9 個狀態。廣度優先找最短操作，旋轉靠牆時按桌面順序平移。
pub(crate) fn hint(board: &str, placement: &str) -> Result<Value> {
    use std::collections::VecDeque;
    let pos = parse(board, placement)?;
    let mut queue = VecDeque::from([(pos.turns, pos.x, Vec::new())]);
    let mut seen = [[false; 9]; 4];
    let mut best = None;
    while let Some((turns, x, path)) = queue.pop_front() {
        if seen[turns][x] {
            continue;
        }
        seen[turns][x] = true;
        let landing = pos.land(turns, x);
        let rows = &landing.0;
        let heights: [usize; 9] =
            std::array::from_fn(|i| 15 - rows.iter().take_while(|r| r[i] == b'0').count());
        let holes =
            heights.iter().sum::<usize>() - rows.iter().flatten().filter(|&&b| b != b'0').count();
        let roughness = heights
            .windows(2)
            .map(|h| h[0].abs_diff(h[1]))
            .sum::<usize>();
        let rank = (
            landing.1.iter().sum::<usize>(),
            landing.1.len(),
            std::cmp::Reverse((holes, *heights.iter().max().unwrap(), roughness, path.len())),
        );
        if best.as_ref().is_none_or(|(score, _)| rank > *score) {
            let mut response = result(landing);
            response["placement"] = json!(format!("{} {} {} {}", pos.id, turns, x + 1, pos.y + 1));
            response["moves"] = json!(path.iter().copied().chain(["drop"]).collect::<Vec<_>>());
            best = Some((rank, response));
        }
        for (action, t, offsets) in [
            ("left", turns, &[-1][..]),
            ("right", turns, &[1][..]),
            ("turn", (turns + 1) % 4, &[0, -1, 1, -2, 2][..]),
        ] {
            if let Some(col) = offsets
                .iter()
                .filter_map(|&d| x.checked_add_signed(d))
                .find(|&c| pos.fits(t, c, pos.y))
            {
                if !seen[t][col] {
                    let mut steps = path.clone();
                    steps.push(action);
                    queue.push_back((t, col, steps));
                }
            }
        }
    }
    Ok(best.unwrap().1)
}
