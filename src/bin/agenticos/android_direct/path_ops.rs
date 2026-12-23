//! Android 的填色路徑轉為有限數量的折線後做布林運算，結果仍是可重用的向量路徑。
use i_overlay::core::{fill_rule::FillRule as Rule, overlay_rule::OverlayRule};
use i_overlay::float::single::SingleFloatOverlay;
use kurbo::{PathEl, Point};
use tiny_skia::{FillRule, PathBuilder, PathSegment};

type Contours = Vec<Vec<[f64; 2]>>;
// 相交點最壞情況隨線段數平方成長，兩個輸入合併計算。
const LIMIT: usize = 768;
fn contours(path: &PathBuilder, left: &mut usize) -> Option<Contours> {
    let mut out = Contours::new();
    if path.len() > LIMIT {
        return None;
    }
    let Some(p) = path.clone().finish() else {
        return Some(out);
    };
    let segments = elements(&p);
    let stop = std::cell::Cell::new(false);
    kurbo::flatten(segments.take_while(|_| !stop.get()), 0.01, |el| {
        let p = match el {
            PathEl::MoveTo(p) => {
                out.push(Vec::new());
                p
            }
            PathEl::LineTo(p) => p,
            _ => return,
        };
        if *left == 0 || !p.x.is_finite() || !p.y.is_finite() {
            stop.set(true);
            return;
        }
        *left -= 1;
        if let Some(row) = out.last_mut() {
            row.push([p.x, p.y]);
        }
    });
    out.retain(|row| row.len() >= 3);
    (!stop.get()).then_some(out)
}
fn nonzero(paths: &mut Contours, rule: FillRule) {
    if rule == FillRule::EvenOdd && !paths.is_empty() {
        *paths = paths
            .overlay(&Contours::new(), OverlayRule::Subject, Rule::EvenOdd)
            .into_iter()
            .flatten()
            .collect();
    }
}
pub(super) fn combine(
    a: &PathBuilder,
    ar: FillRule,
    b: &PathBuilder,
    br: FillRule,
    op: &str,
) -> Option<PathBuilder> {
    let mut left = LIMIT;
    let mut a = contours(a, &mut left)?;
    let mut b = contours(b, &mut left)?;
    let rule = if ar == br && ar == FillRule::EvenOdd {
        Rule::EvenOdd
    } else {
        nonzero(&mut a, ar);
        nonzero(&mut b, br);
        if a.iter().chain(&b).map(Vec::len).sum::<usize>() > LIMIT {
            return None;
        }
        Rule::NonZero
    };
    let op = match op {
        "INTERSECT" => OverlayRule::Intersect,
        "DIFFERENCE" => OverlayRule::Difference,
        "REVERSE_DIFFERENCE" => OverlayRule::InverseDifference,
        "UNION" => OverlayRule::Union,
        "XOR" => OverlayRule::Xor,
        _ => return None,
    };
    let mut result = PathBuilder::new();
    if a.is_empty() && b.is_empty() {
        return Some(result);
    }
    for row in a.overlay(&b, op, rule).into_iter().flatten() {
        if result.len() + row.len() + 1 > 16384 {
            return None;
        }
        if let Some(([x, y], tail)) = row.split_first() {
            result.move_to(*x as f32, *y as f32);
            for [x, y] in tail {
                result.line_to(*x as f32, *y as f32);
            }
            result.close();
        }
    }
    Some(result)
}
#[cfg(test)]
#[test]
fn boolean_bounds() {
    use tiny_skia::Rect;
    let mut a = PathBuilder::new();
    a.push_rect(Rect::from_xywh(0., 0., 4., 4.).unwrap());
    let mut b = PathBuilder::new();
    b.push_rect(Rect::from_xywh(2., 0., 4., 4.).unwrap());
    for (op, expected) in [
        ("INTERSECT", (2., 4.)),
        ("UNION", (0., 6.)),
        ("DIFFERENCE", (0., 2.)),
        ("REVERSE_DIFFERENCE", (4., 6.)),
        ("XOR", (0., 6.)),
    ] {
        let p = combine(&a, FillRule::EvenOdd, &b, FillRule::Winding, op)
            .unwrap()
            .finish()
            .unwrap();
        assert_eq!((p.bounds().left(), p.bounds().right()), expected);
    }
    let empty = PathBuilder::new();
    assert!(
        combine(
            &empty,
            FillRule::Winding,
            &b,
            FillRule::Winding,
            "INTERSECT"
        )
        .unwrap()
        .finish()
        .is_none()
    );
    assert!(
        combine(&empty, FillRule::Winding, &b, FillRule::Winding, "UNION")
            .unwrap()
            .finish()
            .is_some()
    );
    let mut long = PathBuilder::new();
    for i in 0..=LIMIT {
        long.line_to(i as f32, i as f32);
    }
    assert!(combine(&a, FillRule::Winding, &long, FillRule::Winding, "XOR").is_none());
}

fn elements(p: &tiny_skia::Path) -> impl Iterator<Item = PathEl> + '_ {
    let point = |p: tiny_skia::Point| Point::new(p.x as f64, p.y as f64);
    p.segments().map(move |s| match s {
        PathSegment::MoveTo(a) => PathEl::MoveTo(point(a)),
        PathSegment::LineTo(a) => PathEl::LineTo(point(a)),
        PathSegment::QuadTo(a, b) => PathEl::QuadTo(point(a), point(b)),
        PathSegment::CubicTo(a, b, c) => PathEl::CurveTo(point(a), point(b), point(c)),
        PathSegment::Close => PathEl::ClosePath,
    })
}

// 與布林運算共用曲線轉換。量距時保留開放路徑、分段、弧長及閉合狀態。
#[derive(Default)]
pub(super) struct Measure {
    rows: Vec<Row>,
    at: usize,
}
#[derive(Default)]
pub(super) struct Row {
    pub closed: bool,
    points: Vec<(f64, Point)>,
}
impl Row {
    fn push(&mut self, p: Point) {
        let distance = if let Some(&(d, q)) = self.points.last() {
            if p == q {
                return;
            }
            d + q.distance(p)
        } else {
            0.
        };
        self.points.push((distance, p));
    }
    pub fn length(&self) -> f64 {
        self.points.last().map_or(0., |v| v.0)
    }
    fn close(&mut self) {
        self.closed = true;
        if let Some(&(_, p)) = self.points.first() {
            self.push(p);
        }
    }
    pub fn sample(&self, d: f64) -> ([f32; 2], [f32; 2]) {
        let d = d.clamp(0., self.length());
        let i = self
            .points
            .partition_point(|v| v.0 < d)
            .clamp(1, self.points.len() - 1);
        let (a, p) = self.points[i - 1];
        let (b, q) = self.points[i];
        let t = (q - p) / (b - a);
        let pos = p + t * (d - a);
        ([pos.x as f32, pos.y as f32], [t.x as f32, t.y as f32])
    }
    pub fn segment(&self, from: f64, to: f64) -> Vec<[f32; 2]> {
        let mut result = vec![self.sample(from).0];
        result.extend(
            self.points
                .iter()
                .filter(|(d, _)| *d > from && *d < to)
                .map(|(_, p)| [p.x as f32, p.y as f32]),
        );
        result.push(self.sample(to).0);
        result
    }
}
impl Measure {
    pub fn row(&self) -> Option<&Row> {
        self.rows.get(self.at)
    }
    pub fn next(&mut self) -> bool {
        self.at = (self.at + 1).min(self.rows.len());
        self.row().is_some()
    }
    pub fn bytes(&self) -> usize {
        self.rows.capacity() * std::mem::size_of::<Row>()
            + self
                .rows
                .iter()
                .map(|r| r.points.capacity() * std::mem::size_of::<(f64, Point)>())
                .sum::<usize>()
    }
    pub fn new(path: &PathBuilder, closed: bool) -> Option<Self> {
        let mut result = Self::default();
        let Some(p) = path.clone().finish() else {
            return Some(result);
        };
        let left = std::cell::Cell::new(16385usize);
        kurbo::flatten(elements(&p).take_while(|_| left.get() > 0), 0.01, |el| {
            left.set(left.get().saturating_sub(1));
            if left.get() == 0 {
                return;
            }
            if matches!(el, PathEl::MoveTo(_)) {
                result.rows.push(Row::default());
            }
            let Some(row) = result.rows.last_mut() else {
                return;
            };
            match el {
                PathEl::MoveTo(p) | PathEl::LineTo(p) if p.x.is_finite() && p.y.is_finite() => {
                    row.push(p)
                }
                PathEl::ClosePath => row.close(),
                _ => left.set(0),
            }
        });
        result.rows.retain(|r| r.length() > 0.);
        if closed {
            for row in &mut result.rows {
                row.close();
            }
        }
        (left.get() != 0).then_some(result)
    }
}
