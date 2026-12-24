//! 僅從公開的數字和旗子推導踩地雷提示。座標依畫面順序從 1 起算。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};

type Cell = [usize; 2];

struct Region {
    source: Cell,
    missing: i8,
    covered: Vec<Cell>,
}

struct Hint {
    action: &'static str,
    sources: Vec<Cell>,
    cells: Vec<Cell>,
}

impl Hint {
    fn consider(&mut self, action: &'static str, sources: &[Cell], cells: &[Cell]) {
        if !cells.is_empty()
            && (self.action == "none" || (self.action == "flag" && action == "open"))
        {
            self.action = action;
            self.sources = sources.to_vec();
            self.cells = cells.to_vec();
        }
    }
}

pub fn hint(board: &str) -> Result<Value> {
    ensure!(board.len() <= 271, "盤面最多 16 列 16 欄");
    let rows: Vec<_> = board.split('/').map(str::as_bytes).collect();
    let width = rows[0].len();
    ensure!(
        rows.len() <= 16
            && (1..=16).contains(&width)
            && rows
                .iter()
                .all(|r| r.len() == width
                    && r.iter().all(|c| matches!(c, b'0'..=b'8' | b'#' | b'F'))),
        "請用 / 分列，列寬須相同，僅接受 0 至 8、# 和 F"
    );
    let mut best = Hint {
        action: "none",
        sources: vec![],
        cells: vec![],
    };
    let mut regions = Vec::new();
    for (y, row) in rows.iter().enumerate() {
        for (x, &c) in row.iter().enumerate() {
            if !c.is_ascii_digit() {
                continue;
            }
            let source = [y + 1, x + 1];
            let mut missing = (c - b'0') as i8;
            let mut covered = Vec::with_capacity(8);
            for r in y.saturating_sub(1)..=(y + 1).min(rows.len() - 1) {
                for col in x.saturating_sub(1)..=(x + 1).min(width - 1) {
                    match rows[r][col] {
                        b'F' => missing -= 1,
                        b'#' => covered.push([r + 1, col + 1]),
                        _ => (),
                    }
                }
            }
            if missing < 0 || missing as usize > covered.len() {
                return Ok(json!({"action":"conflict","sources":[source],"cells":[]}));
            }
            if covered.is_empty() {
                continue;
            }
            if missing == 0 {
                best.consider("open", &[source], &covered)
            } else if missing as usize == covered.len() {
                best.consider("flag", &[source], &covered)
            }
            regions.push(Region {
                source,
                missing,
                covered,
            });
        }
    }
    let direct = best.action != "none";
    // 只有相距至多兩列、兩欄的數字可能有共同鄰格。
    for (i, a) in regions.iter().enumerate() {
        for b in &regions[i + 1..] {
            if b.source[0] > a.source[0] + 2 {
                break;
            }
            if a.source[1].abs_diff(b.source[1]) > 2
                || !a.covered.iter().any(|c| b.covered.contains(c))
            {
                continue;
            }
            let (high, low) = if a.missing > b.missing
                || (a.missing == b.missing && a.covered.len() <= b.covered.len())
            {
                (a, b)
            } else {
                (b, a)
            };
            let delta = (high.missing - low.missing) as usize;
            let extra: Vec<_> = high
                .covered
                .iter()
                .copied()
                .filter(|c| !low.covered.contains(c))
                .collect();
            let pair = [a.source, b.source];
            if delta > extra.len() {
                return Ok(json!({"action":"conflict","sources":pair,"cells":[]}));
            }
            if !direct && delta == extra.len() {
                let safe: Vec<_> = low
                    .covered
                    .iter()
                    .copied()
                    .filter(|c| !high.covered.contains(c))
                    .collect();
                best.consider("open", &pair, &safe);
                best.consider("flag", &pair, &extra);
            }
        }
    }
    if best.action == "none"
        && regions.len() >= 3
        && let Some(linked) = linked_hint(&regions)
    {
        best = linked;
    }
    Ok(json!({"action":best.action,"sources":best.sources,"cells":best.cells}))
}

// 共用未翻格的數字形成一組限制。分組後可獨立求解，不用列舉整盤地雷配置。
fn linked_hint(regions: &[Region]) -> Option<Hint> {
    use std::collections::{BTreeMap, BTreeSet};
    let mut neighbors = BTreeMap::<Cell, Vec<usize>>::new();
    for (i, region) in regions.iter().enumerate() {
        for &cell in &region.covered {
            neighbors.entry(cell).or_default().push(i);
        }
    }
    let mut seen = vec![false; regions.len()];
    let mut budget = 32768;
    let mut best = Hint {
        action: "none",
        sources: vec![],
        cells: vec![],
    };
    for first in 0..regions.len() {
        if seen[first] {
            continue;
        }
        let mut pending = vec![first];
        seen[first] = true;
        let mut component = vec![];
        let mut cells = BTreeSet::new();
        while let Some(i) = pending.pop() {
            component.push(i);
            for &cell in &regions[i].covered {
                if cells.insert(cell) {
                    for &j in &neighbors[&cell] {
                        if !seen[j] {
                            seen[j] = true;
                            pending.push(j);
                        }
                    }
                }
            }
        }
        if component.len() < 3 || cells.len() > 24 {
            continue;
        }
        component.sort_unstable();
        let cells: Vec<_> = cells.into_iter().collect();
        let mut checks = vec![Vec::new(); cells.len()];
        for &i in &component {
            let r = &regions[i];
            let mask = r.covered.iter().fold(0u32, |mask, c| {
                mask | (1 << cells.binary_search(c).unwrap())
            });
            for (bit, list) in checks.iter_mut().enumerate() {
                if mask & (1 << bit) != 0 {
                    list.push((mask, r.missing as u32));
                }
            }
        }
        let mut possible = [0u32; 2];
        let full = (1u32 << cells.len()) - 1;
        if !enumerate(&checks, 0, 0, full, &mut possible, &mut budget) {
            break;
        }
        let sources: Vec<_> = component.iter().map(|&i| regions[i].source).collect();
        if possible == [0, 0] {
            return Some(Hint {
                action: "conflict",
                sources,
                cells: vec![],
            });
        }
        for (action, excluded) in [("open", possible[1]), ("flag", possible[0])] {
            let forced: Vec<_> = cells
                .iter()
                .enumerate()
                .filter_map(|(i, &c)| (excluded & (1 << i) == 0).then_some(c))
                .collect();
            best.consider(action, &sources, &forced);
        }
    }
    (best.action != "none").then_some(best)
}

// possible 分別累積能為空格、能為雷的位元。超出預算就捨棄該組全部部分結果。
fn enumerate(
    checks: &[Vec<(u32, u32)>],
    bit: usize,
    mines: u32,
    full: u32,
    possible: &mut [u32; 2],
    budget: &mut usize,
) -> bool {
    if bit == checks.len() {
        possible[0] |= full ^ mines;
        possible[1] |= mines;
        return true;
    }
    let assigned = (2u32 << bit) - 1;
    for next in [mines, mines | (1 << bit)] {
        if *budget == 0 {
            return false;
        }
        *budget -= 1;
        let valid = checks[bit].iter().all(|&(mask, need)| {
            let found = (next & mask).count_ones();
            found <= need && found + (mask & !assigned).count_ones() >= need
        });
        if valid && !enumerate(checks, bit + 1, next, full, possible, budget) {
            return false;
        }
        if *possible == [full, full] {
            break;
        }
    }
    true
}

pub fn cli(args: &[String]) -> Result<()> {
    match args {
        [s] if s == "-h" || s == "--help" => println!(
            "agenticos --mines-hint '11#/###'\n用 / 分列，# 未翻開，F 旗子，0 至 8 已翻開。座標 [列,欄] 從 1 起算。"
        ),
        [s] => println!("{}", hint(s)?),
        _ => bail!("請提供一份公開盤面，範例 agenticos --mines-hint '11#/###'"),
    }
    Ok(())
}
