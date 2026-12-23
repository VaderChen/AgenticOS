//! 桌面採用 160 dpi。以單調時鐘計算位置，慣性滑動使用 Android 的距離估計，
//! 途中採三次減速曲線，不模擬越過邊界的第二段彈跳。
use super::*;
use std::time::Instant;
#[derive(Clone, Copy)]
pub(super) struct Motion {
    created: Instant,
    ms: u32,
    start: [i32; 2],
    point: [i32; 2],
    end: [i32; 2],
    finished: bool,
    friction: f64,
    interpolator: u32,
    speed: f32,
    velocity: f32,
    fling: bool,
}
impl Motion {
    fn distance(&self, v: i32) -> (i32, u32) {
        if v == 0 {
            return (0, 0);
        }
        let decel = 0.78_f64.ln() / 0.9_f64.ln();
        let k = self.friction * 9.80665 * 39.37 * 160. * 0.84;
        let t = (0.35 * f64::from(v).abs() / k).powf(1. / (decel - 1.));
        ((0.35 * f64::from(v) * t) as i32, (t * 1000.) as u32)
    }
    fn finish(&mut self) {
        self.point = self.end;
        self.velocity = 0.;
        self.finished = true;
    }
    fn begin(&mut self, start: [i32; 2], end: [i32; 2], ms: u32, velocity: f32, fling: bool) {
        self.start = start;
        self.point = start;
        self.end = end;
        self.ms = ms;
        self.created = Instant::now();
        self.finished = false;
        self.velocity = velocity;
        self.speed = velocity;
        self.fling = fling;
    }
}
impl App {
    pub(super) fn scroller(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, p) = args.split_first().context("缺少捲動物件")?;
        if m.name == "<init>" {
            self.obj(*p.first().context("缺少捲動環境")?)?;
            self.charge(std::mem::size_of::<Motion>())?;
            self.scrollers.insert(
                id,
                Motion {
                    created: Instant::now(),
                    ms: 0,
                    start: [0; 2],
                    point: [0; 2],
                    end: [0; 2],
                    finished: true,
                    friction: 0.015,
                    interpolator: p.get(1).copied().unwrap_or(0),
                    speed: 0.,
                    velocity: 0.,
                    fling: false,
                },
            );
            return Ok(0);
        }
        let mut a = *self.scrollers.get(&id).context("未初始化捲動物件")?;
        let op = m.name.as_str();
        let axis = usize::from(op.ends_with('Y'));
        let mut result = 0;
        match (op, m.sig.as_str(), p) {
            ("isFinished", "()Z", []) => return Ok(a.finished.into()),
            ("getCurrX" | "getCurrY", "()I", []) => return Ok(a.point[axis] as u32),
            ("getStartX" | "getStartY", "()I", []) => return Ok(a.start[axis] as u32),
            ("getFinalX" | "getFinalY", "()I", []) => return Ok(a.end[axis] as u32),
            ("getDuration", "()I", []) => return Ok(a.ms),
            ("getCurrVelocity", "()F", []) => return Ok(a.velocity.to_bits()),
            ("setFriction", "(F)V", [v]) => {
                let friction = f32::from_bits(*v);
                ensure!(friction.is_finite() && friction > 0., "無效捲動摩擦力");
                a.friction = friction.into();
            }
            ("forceFinished", "(Z)V", [v]) => a.finished = *v != 0,
            ("abortAnimation", "()V", []) => a.finish(),
            ("setFinalX" | "setFinalY", "(I)V", [v]) => {
                a.end[axis] = *v as i32;
                a.finished = false;
            }
            ("startScroll", "(IIII)V" | "(IIIII)V", [x, y, dx, dy, ..]) => {
                let ms = (p.get(4).copied().unwrap_or(250) as i32).max(0) as u32;
                a.begin(
                    [*x as i32, *y as i32],
                    [x.wrapping_add(*dx) as i32, y.wrapping_add(*dy) as i32],
                    ms,
                    0.,
                    false,
                );
            }
            ("springBack", "(IIIIII)Z", [x, y, l, r, t, b]) => {
                let start = [*x as i32, *y as i32];
                let (l, r, t, b) = (*l as i32, *r as i32, *t as i32, *b as i32);
                ensure!(l <= r && t <= b, "捲動範圍錯誤");
                let end = [start[0].clamp(l, r), start[1].clamp(t, b)];
                let distance = start[0].abs_diff(end[0]).max(start[1].abs_diff(end[1]));
                a.begin(
                    start,
                    end,
                    (distance as f32 * 1000.).sqrt() as u32,
                    0.,
                    true,
                );
                a.finished = distance == 0;
                result = (!a.finished).into();
            }
            ("fling", "(IIIIIIII)V" | "(IIIIIIIIII)V", [x, y, vx, vy, l, r, t, b, ..]) => {
                let (l, r, t, b) = (*l as i32, *r as i32, *t as i32, *b as i32);
                ensure!(l <= r && t <= b, "慣性範圍錯誤");
                let start = [*x as i32, *y as i32];
                let (dx, tx) = a.distance(*vx as i32);
                let (dy, ty) = a.distance(*vy as i32);
                let end = [
                    start[0].saturating_add(dx).clamp(l, r),
                    start[1].saturating_add(dy).clamp(t, b),
                ];
                a.begin(
                    start,
                    end,
                    tx.max(ty),
                    (*vx as i32 as f32).hypot(*vy as i32 as f32),
                    true,
                );
            }
            ("computeScrollOffset", "()Z", []) => {
                if a.finished {
                    return Ok(0);
                }
                result = 1;
                let elapsed = a.created.elapsed().as_millis();
                if elapsed >= u128::from(a.ms) {
                    a.finish();
                } else {
                    let fraction = elapsed as f32 / a.ms as f32;
                    let f = if a.fling || a.interpolator == 0 {
                        1. - (1. - fraction).powi(3)
                    } else {
                        let key = Member::new(
                            "Landroid/animation/TimeInterpolator;",
                            "getInterpolation",
                            "(F)F",
                        );
                        f32::from_bits(self.invoke(
                            &key,
                            &[a.interpolator, fraction.to_bits()],
                            0x72,
                        )? as u32)
                    };
                    ensure!(f.is_finite(), "捲動插值無效");
                    a.point = [0, 1].map(|i| {
                        let d = f64::from(a.end[i]) - f64::from(a.start[i]);
                        (f64::from(a.start[i]) + (d * f64::from(f) + 0.5).floor()) as i32
                    });
                    a.velocity = a.speed * (1. - fraction).powi(2);
                }
            }
            _ => bail!("不支援此捲動操作"),
        }
        self.scrollers.insert(id, a);
        Ok(result)
    }
}
