//! 以半開區間記錄整數座標的水平線段，避免為兩個相距很遠的矩形配置整張畫布。
use super::*;
use tiny_skia::{Mask, Transform};

type Span = (i32, i32, i32);
const MAX: usize = 65536;
pub(super) const TY: &str = "Landroid/graphics/Region;";

fn rectangle([l, t, r, b]: [i32; 4]) -> Result<Vec<Span>> {
    if r <= l || b <= t {
        return Ok(vec![]);
    }
    ensure!(b.abs_diff(t) <= MAX as u32, "區域高度過大");
    Ok((t..b).map(|y| (y, l, r)).collect())
}
fn bounds(src: &[Span]) -> [i32; 4] {
    if src.is_empty() {
        return [0; 4];
    }
    let mut l = i32::MAX;
    let mut r = i32::MIN;
    for &(_, a, b) in src {
        l = l.min(a);
        r = r.max(b);
    }
    [l, src[0].0, r, src.last().unwrap().0 + 1]
}
fn combine(a: &[Span], b: &[Span], op: &str) -> Result<Vec<Span>> {
    let flag = match op {
        "DIFFERENCE" => 0b0010,
        "INTERSECT" => 0b1000,
        "UNION" => 0b1110,
        "XOR" => 0b0110,
        "REVERSE_DIFFERENCE" => 0b0100,
        "REPLACE" => 0b1100,
        _ => bail!("無效的區域運算"),
    };
    let mut events = Vec::with_capacity((a.len() + b.len()) * 2);
    for (rows, bit) in [(a, 1), (b, 2)] {
        for &(y, l, r) in rows {
            events.push((y, l, bit));
            events.push((y, r, bit));
        }
    }
    events.sort_unstable();
    let mut out = vec![];
    let (mut mask, mut last) = (0, 0);
    let mut events = events.into_iter().peekable();
    while let Some((y, x, bit)) = events.next() {
        let before = flag & (1 << mask) != 0;
        mask ^= bit;
        while let Some(&(_, _, v)) = events.peek().filter(|(r, c, _)| (*r, *c) == (y, x)) {
            mask ^= v;
            events.next();
        }
        let after = flag & (1 << mask) != 0;
        if !before && after {
            last = x;
        }
        if before && !after {
            ensure!(out.len() < MAX, "區域線段過多");
            out.push((y, last, x));
        }
    }
    Ok(out)
}
impl App {
    fn intersect_path(&mut self, path: u32, clip: u32) -> Result<Vec<Span>> {
        let Some((shape, rule)) = self.snapshot_outline_path(path)? else {
            return Ok(vec![]);
        };
        let rows = self.graphics.regions.get(&clip).context("缺少裁切區域")?;
        if rows.is_empty() {
            return Ok(vec![]);
        }
        let [l, t, r, b] = bounds(rows);
        let (w, h) = (r.abs_diff(l), b.abs_diff(t));
        ensure!(u64::from(w) * u64::from(h) <= 4194304, "區域遮罩過大");
        let mut mask = Mask::new(w, h).context("遮罩尺寸無效")?;
        mask.fill_path(
            &shape,
            rule,
            false,
            Transform::from_translate(-(l as f32), -(t as f32)),
        );
        let mut out = vec![];
        for &(y, a, b) in rows {
            let base = (y - t) as usize * w as usize;
            let mut x = a;
            while x < b {
                let hit = |x: i32| mask.data()[base + (x - l) as usize] != 0;
                while x < b && !hit(x) {
                    x += 1;
                }
                let left = x;
                while x < b && hit(x) {
                    x += 1;
                }
                if x > left {
                    ensure!(out.len() < MAX, "路徑過於複雜");
                    out.push((y, left, x));
                }
            }
        }
        Ok(out)
    }
    pub(super) fn region_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少區域")?;
        let src = self
            .graphics
            .regions
            .get(&id)
            .map_or(&[][..], Vec::as_slice);
        let next = match (m.name.as_str(), m.sig.as_str(), params) {
            ("<init>" | "setEmpty", "()V", []) => vec![],
            (
                "<init>" | "set",
                "(Landroid/graphics/Rect;)V" | "(Landroid/graphics/Rect;)Z",
                [r],
            ) => rectangle(self.edges(*r)?)?,
            ("<init>" | "set", "(IIII)V" | "(IIII)Z", [l, t, r, b]) => {
                rectangle([*l as i32, *t as i32, *r as i32, *b as i32])?
            }
            (
                "<init>" | "set",
                "(Landroid/graphics/Region;)V" | "(Landroid/graphics/Region;)Z",
                [r],
            ) => self
                .graphics
                .regions
                .get(r)
                .context("缺少來源區域")?
                .clone(),
            ("setPath", "(Landroid/graphics/Path;Landroid/graphics/Region;)Z", [p, c]) => {
                self.intersect_path(*p, *c)?
            }
            ("op", "(Landroid/graphics/Region;Landroid/graphics/Region$Op;)Z", [r, op]) => combine(
                src,
                self.graphics.regions.get(r).context("缺少運算區域")?,
                &self.obj(*op)?.text,
            )?,
            ("op", "(Landroid/graphics/Rect;Landroid/graphics/Region$Op;)Z", [r, op]) => {
                combine(src, &rectangle(self.edges(*r)?)?, &self.obj(*op)?.text)?
            }
            ("contains", "(II)Z", [x, y]) => {
                let (x, y) = (*x as i32, *y as i32);
                let i = src.partition_point(|&(row, _, end)| row < y || row == y && end <= x);
                return Ok(src
                    .get(i)
                    .is_some_and(|&(row, start, _)| row == y && start <= x)
                    .into());
            }
            ("isEmpty", "()Z", []) => return Ok(src.is_empty().into()),
            ("isRect" | "isComplex", "()Z", []) => {
                if src.is_empty() {
                    return Ok(0);
                }
                let [l, t, r, b] = bounds(src);
                let rect = src.len() == b.abs_diff(t) as usize
                    && src
                        .iter()
                        .enumerate()
                        .all(|(i, &s)| s == (t + i as i32, l, r));
                return Ok((rect == (m.name == "isRect")).into());
            }
            ("getBounds", "()Landroid/graphics/Rect;", [])
            | ("getBounds", "(Landroid/graphics/Rect;)Z", [_]) => {
                let [l, t, r, b] = bounds(src).map(|v| v as u32);
                let rect = if params.is_empty() {
                    self.named(graphics::RECT, "")?
                } else {
                    params[0]
                };
                self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[rect, l, t, r, b],
                )?;
                return Ok(if params.is_empty() {
                    rect
                } else {
                    (l != r).into()
                });
            }
            _ => bail!("不支援此區域操作"),
        };
        let present = !next.is_empty();
        self.charge(
            next.len()
                .saturating_sub(self.graphics.regions.get(&id).map_or(0, Vec::len))
                * std::mem::size_of::<Span>(),
        )?;
        self.graphics.regions.insert(id, next);
        Ok((m.sig.ends_with('Z') && present).into())
    }
}
#[test]
fn region_boolean_edges() -> Result<()> {
    let a = rectangle([-3, 1, 2, 2])?;
    let b = rectangle([0, 1, 3, 2])?;
    for (mode, want) in [
        ("UNION", vec![(1, -3, 3)]),
        ("INTERSECT", vec![(1, 0, 2)]),
        ("XOR", vec![(1, -3, 0), (1, 2, 3)]),
        ("DIFFERENCE", vec![(1, -3, 0)]),
        ("REVERSE_DIFFERENCE", vec![(1, 2, 3)]),
        ("REPLACE", b.clone()),
    ] {
        assert_eq!(combine(&a, &b, mode)?, want);
    }
    assert!(combine(&a, &a, "XOR")?.is_empty());
    assert!(rectangle([0, i32::MIN, 1, i32::MAX]).is_err());
    Ok(())
}
