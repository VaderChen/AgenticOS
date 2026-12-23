//! 桌面單指事件。計時器使用既有畫格迴圈，不另建常駐執行緒。
use super::*;
use std::time::{Duration, Instant};
pub(super) const VELOCITY: &str = "Landroid/view/VelocityTracker;";
impl App {
    // 同一時間點只保留最後座標。單指來源使用最近 100 ms 內最多二十次取樣的線性迴歸。
    pub(super) fn velocity_tracker(&mut self, name: &str, args: &[u32]) -> Result<u32> {
        if name == "obtain" && args.is_empty() {
            let id = self.named(VELOCITY, "")?;
            self.charge(20 * 16)?;
            self.obj_mut(id)?.items = Vec::with_capacity(80);
            return Ok(id);
        }
        let (&id, tail) = args.split_first().context("缺少速度追蹤器")?;
        match (name, tail) {
            ("clear" | "recycle", []) => {
                let tracker = self.obj_mut(id)?;
                tracker.items.clear();
                tracker.scalar = 0;
            }
            ("addMovement", [event]) => {
                if *event == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "未提供動作事件");
                }
                let event = self.obj(*event)?;
                let action = event.scalar & 255;
                let now = api::pair(&event.items, 4)?;
                let (x, y) = (event.items[0], event.items[1]);
                let t = self.obj_mut(id)?;
                if action == 0 || action == 3 {
                    t.items.clear();
                    t.scalar = 0;
                }
                if matches!(action, 0 | 2 | 7) {
                    while t.items.len() >= 4 {
                        let age = now.checked_sub(api::pair(&t.items, 0)?);
                        if t.items.len() < 80 && age.is_some_and(|ms| ms <= 100) {
                            break;
                        }
                        t.items.drain(..4);
                    }
                    let n = t.items.len();
                    if n > 0 && api::pair(&t.items, n - 4)? == now {
                        t.items.truncate(n - 4);
                    }
                    t.items.extend([now as u32, (now >> 32) as u32, x, y]);
                }
            }
            ("computeCurrentVelocity", [units, ..]) if tail.len() <= 2 => {
                let max = tail.get(1).map_or(f32::MAX, |v| f32::from_bits(*v).abs());
                if max.is_nan() {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "速度上限無效");
                }
                let samples = &self.obj(id)?.items;
                let mut sums = [0.; 6];
                for point in samples.chunks_exact(4) {
                    let t = (api::pair(point, 0)? - api::pair(samples, 0)?) as f64;
                    let x = f32::from_bits(point[2]) as f64;
                    let y = f32::from_bits(point[3]) as f64;
                    for (sum, value) in sums.iter_mut().zip([t, t * t, x, y, t * x, t * y]) {
                        *sum += value;
                    }
                }
                let n = (samples.len() / 4) as f64;
                let [t, tt, x, y, tx, ty] = sums;
                let slope = |v: f64, tv: f64| {
                    let divisor = n * tt - t * t;
                    let velocity = if divisor > 0. {
                        ((n * tv - t * v) * (*units as i32 as f64) / divisor) as f32
                    } else {
                        0.
                    };
                    u64::from(velocity.clamp(-max, max).to_bits())
                };
                self.obj_mut(id)?.scalar = slope(x, tx) | (slope(y, ty) << 32);
            }
            ("isAxisSupported", [axis]) => return Ok((*axis <= 1).into()),
            ("getAxisVelocity", [axis, ..]) if tail.len() <= 2 => {
                return self.velocity_axis(id, *axis, &tail[1..]);
            }
            ("getXVelocity" | "getYVelocity", []) | ("getXVelocity" | "getYVelocity", [_]) => {
                return self.velocity_axis(id, u32::from(name == "getYVelocity"), tail);
            }
            _ => bail!("不支援的速度追蹤操作 {name}"),
        }
        Ok(0)
    }
    fn velocity_axis(&self, id: u32, axis: u32, pointer: &[u32]) -> Result<u32> {
        if axis > 1 || pointer.first().is_some_and(|&p| p != 0 && p != u32::MAX) {
            return Ok(0);
        }
        Ok((self.obj(id)?.scalar >> (axis * 32)) as u32)
    }
}
pub(super) const DETECTOR: &str = "Landroid/view/GestureDetector;";
pub(super) const SIMPLE: &str = "Landroid/view/GestureDetector$SimpleOnGestureListener;";
const EVENT: &str = "Landroid/view/MotionEvent;";
const LISTENER: &str = "Landroid/view/GestureDetector$OnGestureListener;";
const DOUBLE: &str = "Landroid/view/GestureDetector$OnDoubleTapListener;";
#[derive(Clone, Copy, Default)]
pub(super) struct Gesture {
    listener: u32,
    double: u32,
    no_long: bool,
    down: u32,
    last: u32,
    prior: u32,
    previous_up: u64,
    moved: bool,
    held: bool,
    twice: bool,
    show: Option<Instant>,
    long: Option<Instant>,
    confirm: Option<Instant>,
}
impl App {
    pub(super) fn gesture_wake(&self) -> Option<Instant> {
        self.gestures
            .values()
            .flat_map(|g| [g.show, g.long, g.confirm])
            .flatten()
            .min()
    }
    fn gesture_call(&mut self, listener: u32, op: &str, event: u32) -> Result<u32> {
        if listener == 0 {
            return Ok(0);
        }
        let sig = if matches!(op, "onLongPress" | "onShowPress") {
            "(Landroid/view/MotionEvent;)V"
        } else {
            "(Landroid/view/MotionEvent;)Z"
        };
        let ty = if matches!(
            op,
            "onDoubleTap" | "onDoubleTapEvent" | "onSingleTapConfirmed"
        ) {
            DOUBLE
        } else {
            LISTENER
        };
        Ok(self.invoke(&Member::new(ty, op, sig), &[listener, event], 0x72)? as u32)
    }
    pub(super) fn fire_gestures(&mut self, now: Instant) -> Result<()> {
        let mut events = vec![];
        for (&id, g) in &mut self.gestures {
            if g.show.is_some_and(|due| due <= now) {
                events.push((g.show.take(), id, g.listener, "onShowPress", g.down));
            }
            if g.long.is_some_and(|due| due <= now) {
                events.push((g.long.take(), id, g.listener, "onLongPress", g.down));
                g.held = true;
            }
            if g.confirm.is_some_and(|due| due <= now) {
                events.push((
                    g.confirm.take(),
                    id,
                    g.double,
                    "onSingleTapConfirmed",
                    g.prior,
                ));
                g.prior = 0;
            }
        }
        events.sort_unstable();
        for (_, _, listener, op, event) in events {
            self.gesture_call(listener, op, event)?;
        }
        Ok(())
    }
    fn gesture_sample(&self, event: u32) -> Result<(f32, f32, u64)> {
        let e = self.obj(event)?;
        ensure!(
            e.ty == EVENT && e.items.len() >= 6,
            "觸控事件缺少座標或時間"
        );
        Ok((
            f32::from_bits(e.items[0]),
            f32::from_bits(e.items[1]),
            api::pair(&e.items, 4)?,
        ))
    }
    pub(super) fn gesture_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少手勢辨識器")?;
        let op = m.name.as_str();
        let sig = m.sig.as_str();
        if op == "<init>" {
            let listener = *tail
                .get(usize::from(sig.starts_with("(Landroid/content/Context;")))
                .context("缺少手勢監聽器")?;
            if listener == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少手勢監聽器");
            }
            let double = if self.is_type(listener, DOUBLE)? {
                listener
            } else {
                0
            };
            ensure!(self.gestures.len() < 4096, "手勢辨識器過多");
            self.charge(std::mem::size_of::<Gesture>())?;
            self.gestures.insert(
                id,
                Gesture {
                    listener,
                    double,
                    ..Default::default()
                },
            );
            return Ok(0);
        }
        let now = Instant::now();
        let mut g = *self.gestures.get(&id).context("未初始化手勢辨識器")?;
        let event = match (op, sig, tail) {
            ("isLongpressEnabled", "()Z", []) => return Ok((!g.no_long).into()),
            ("setIsLongpressEnabled", "(Z)V", [enabled]) => {
                g.no_long = *enabled == 0;
                if g.no_long {
                    g.long = None;
                }
                self.gestures.insert(id, g);
                return Ok(0);
            }
            (
                "setOnDoubleTapListener",
                "(Landroid/view/GestureDetector$OnDoubleTapListener;)V",
                [cb],
            ) => {
                g.double = *cb;
                g.confirm = None;
                g.prior = 0;
                self.gestures.insert(id, g);
                return Ok(0);
            }
            ("onGenericMotionEvent", "(Landroid/view/MotionEvent;)Z", [_]) => return Ok(0),
            ("onTouchEvent", "(Landroid/view/MotionEvent;)Z", [e]) => *e,
            _ => bail!("不支援此手勢操作"),
        };
        let action = self.obj(event)?.scalar & 255;
        let (x, y, time) = self.gesture_sample(event)?;
        if action == 0 {
            let old = g.prior;
            let elapsed = time.saturating_sub(g.previous_up);
            g.twice = if old != 0 && g.double != 0 && (40..=300).contains(&elapsed) {
                let (px, py, _) = self.gesture_sample(old)?;
                (x - px).hypot(y - py) < 100.
            } else {
                false
            };
            g.prior = 0;
            g.confirm = None;
            g.down = event;
            g.last = event;
            g.held = false;
            g.moved = false;
            g.show = Some(now + Duration::from_millis(100));
            g.long = (!g.no_long)
                .then(|| now + Duration::from_millis(view_config::LONG_PRESS_MS.into()));
            self.gestures.insert(id, g);
            let mut handled = 0;
            if g.twice {
                handled |= self.gesture_call(g.double, "onDoubleTap", old)?;
                handled |= self.gesture_call(g.double, "onDoubleTapEvent", event)?;
            } else if old != 0 {
                self.gesture_call(g.double, "onSingleTapConfirmed", old)?;
            }
            return Ok(handled | self.gesture_call(g.listener, "onDown", event)?);
        }
        if g.down == 0 {
            return Ok(0);
        }
        let start = g.down;
        let (x0, y0, t0) = self.gesture_sample(start)?;
        let (px, py, _) = self.gesture_sample(g.last)?;
        let (dx, dy) = (x - x0, y - y0);
        if dx.hypot(dy) > view_config::TOUCH_SLOP as f32 {
            g.moved = true;
        }
        if action != 2 || g.moved {
            g.show = None;
            g.long = None;
        }
        if action == 2 && g.moved {
            g.last = event;
        }
        if action != 2 {
            g.down = 0;
        }
        if action == 1 && !g.moved && !g.held && !g.twice && g.double != 0 {
            g.prior = start;
            g.previous_up = time;
            g.confirm = Some(now + Duration::from_millis(300));
        }
        self.gestures.insert(id, g);
        if g.held || !matches!(action, 1 | 2) {
            return Ok(0);
        }
        if g.twice {
            return self.gesture_call(g.double, "onDoubleTapEvent", event);
        }
        if !g.moved {
            return if action == 1 {
                self.gesture_call(g.listener, "onSingleTapUp", event)
            } else {
                Ok(0)
            };
        }
        let (name, a, b) = if action == 1 {
            let speed = 1000. / time.saturating_sub(t0).max(1) as f32;
            let (vx, vy) = (
                (dx * speed).clamp(-8000., 8000.),
                (dy * speed).clamp(-8000., 8000.),
            );
            if vx.abs().max(vy.abs()) < 50. {
                return Ok(0);
            }
            ("onFling", vx, vy)
        } else {
            ("onScroll", px - x, py - y)
        };
        let key = Member::new(
            LISTENER,
            name,
            "(Landroid/view/MotionEvent;Landroid/view/MotionEvent;FF)Z",
        );
        Ok(self.invoke(
            &key,
            &[g.listener, start, event, a.to_bits(), b.to_bits()],
            0x72,
        )? as u32)
    }
}

// 單點桌面使用雙點加垂直拖曳。未送出第二指或觸控筆事件。
pub(super) const SCALE: &str = "Landroid/view/ScaleGestureDetector;";
const SCALE_LISTENER: &str = "Landroid/view/ScaleGestureDetector$OnScaleGestureListener;";
pub(super) const SIMPLE_SCALE: &str =
    "Landroid/view/ScaleGestureDetector$SimpleOnScaleGestureListener;";
#[derive(Default, Clone, Copy)]
pub(super) struct Zoom {
    listener: u32,
    quick: bool,
    stylus: bool,
    tap: Option<u64>,
    focus: [f32; 2],
    start: [f32; 2],
    active: bool,
    anchored: bool,
    moved: bool,
    above: bool,
    span: f32,
    previous: f32,
    time: u64,
    last: u64,
}
impl App {
    pub(super) fn scale_gesture(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少縮放物件")?;
        let op = m.name.as_str();
        if op == "<init>" {
            let listener = *tail.get(1).context("缺少縮放監聽器")?;
            self.obj(listener)?;
            self.charge(std::mem::size_of::<Zoom>())?;
            let target = self.package.metadata["target_sdk"].as_u64().unwrap_or(1);
            self.zoom.insert(
                id,
                Zoom {
                    listener,
                    quick: target >= 19,
                    stylus: target >= 23,
                    ..Default::default()
                },
            );
            return Ok(0);
        }
        let mut z = *self.zoom.get(&id).context("縮放物件尚未初始化")?;
        let value = match (op, m.sig.as_str(), tail) {
            ("setQuickScaleEnabled", "(Z)V", [n]) => {
                z.quick = *n != 0;
                z.tap = None;
                0
            }
            ("setStylusScaleEnabled", "(Z)V", [n]) => {
                z.stylus = *n != 0;
                0
            }
            ("isQuickScaleEnabled", "()Z", []) => z.quick.into(),
            ("isStylusScaleEnabled", "()Z", []) => z.stylus.into(),
            ("isInProgress", "()Z", []) => z.active.into(),
            ("getEventTime", "()J", []) => return Ok(z.time),
            ("getTimeDelta", "()J", []) => return Ok(z.time.saturating_sub(z.last)),
            ("getFocusX", "()F", []) => z.focus[0].to_bits(),
            ("getFocusY", "()F", []) => z.focus[1].to_bits(),
            ("getCurrentSpanX" | "getPreviousSpanX", "()F", []) => 0,
            ("getCurrentSpan" | "getCurrentSpanY", "()F", []) => z.span.to_bits(),
            ("getPreviousSpan" | "getPreviousSpanY", "()F", []) => z.previous.to_bits(),
            ("getScaleFactor", "()F", []) => {
                let delta = if z.previous > 0. {
                    (1. - z.span / z.previous).abs() * 0.5
                } else {
                    0.
                };
                let up = (z.span > z.previous) != z.above;
                (if up { 1. + delta } else { 1. - delta }).to_bits()
            }
            ("onTouchEvent", "(Landroid/view/MotionEvent;)Z", [event]) => {
                let (x, y, t) = self.gesture_sample(*event)?;
                let action = self.obj(*event)?.scalar & 0xff;
                z.time = t;
                let delta = (x - z.start[0]).hypot(y - z.start[1]);
                let call = |op: &str| {
                    Member::new(
                        SCALE_LISTENER,
                        op,
                        if op == "onScaleEnd" {
                            "(Landroid/view/ScaleGestureDetector;)V"
                        } else {
                            "(Landroid/view/ScaleGestureDetector;)Z"
                        },
                    )
                };
                let params = [z.listener, id];
                if matches!(action, 0 | 1 | 3) && z.active {
                    self.zoom.insert(id, z);
                    self.invoke(&call("onScaleEnd"), &params, 0x72)?;
                    z.active = false;
                }
                match action {
                    0 => {
                        z.anchored = z.quick
                            && delta < 100.
                            && z.tap
                                .is_some_and(|last| (40..=300).contains(&t.saturating_sub(last)));
                        z.tap = None;
                        z.start = [x, y];
                        z.focus = [x, y];
                        z.moved = false;
                        z.previous = 0.;
                        z.span = 0.;
                        z.last = t;
                    }
                    2 => {
                        z.moved |= delta > view_config::TOUCH_SLOP as f32;
                        if !z.anchored {
                            z.focus = [x, y];
                        } else {
                            z.above = y < z.start[1];
                            z.span = 2. * (y - z.start[1]).abs();
                            if !z.active && z.span > 2. * view_config::TOUCH_SLOP as f32 {
                                z.previous = z.span;
                                z.last = t;
                                self.zoom.insert(id, z);
                                z.active = self.invoke(&call("onScaleBegin"), &params, 0x72)? != 0;
                            }
                            self.zoom.insert(id, z);
                            if !z.active || self.invoke(&call("onScale"), &params, 0x72)? != 0 {
                                z.previous = z.span;
                                z.last = t;
                            }
                        }
                    }
                    1 | 3 => {
                        z.tap = (action == 1
                            && !z.anchored
                            && z.quick
                            && !z.moved
                            && delta <= view_config::TOUCH_SLOP as f32)
                            .then_some(t);
                        z.anchored = false;
                    }
                    _ => bail!("桌面只提供單指縮放"),
                }
                1
            }
            _ => bail!("無效的縮放操作"),
        };
        self.zoom.insert(id, z);
        Ok(u64::from(value))
    }
}
