//! View Animation 依傳入的畫格時間取樣。與屬性動畫不同，這裡只變更 Transformation。
use super::*;
const SET: &str = "Landroid/view/animation/AnimationSet;";
const SCALE: &str = "Landroid/view/animation/ScaleAnimation;";
const MOVE: &str = "Landroid/view/animation/TranslateAnimation;";
const ROTATE: &str = "Landroid/view/animation/RotateAnimation;";
use tiny_skia::Transform;
#[derive(Clone, Copy, Default)]
struct Coord(f32, u8);
impl Coord {
    fn px(self, axis: usize, bounds: [f32; 4]) -> f32 {
        self.0
            * match self.1 {
                1 => bounds[axis],
                2 => bounds[axis + 2],
                _ => 1.,
            }
    }
}
#[derive(Clone, Copy, Default)]
enum Effect {
    #[default]
    Alpha,
    Move([Coord; 4]),
    Scale([f32; 4], [Coord; 2]),
    Rotate([f32; 2], [Coord; 2]),
    Set,
}

const BASE: &str = "Landroid/view/animation/Animation;";
const ALPHA: &str = "Landroid/view/animation/AlphaAnimation;";
const TRANSFORM: &str = "Landroid/view/animation/Transformation;";
const INTERPOLATOR: &str = "Landroid/view/animation/Interpolator;";
const LISTENER: &str = "Landroid/view/animation/Animation$AnimationListener;";
pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        BASE | ALPHA | TRANSFORM | SCALE | MOVE | ROTATE | SET
    ) && !matches!(
        m.name.as_str(),
        "getClass" | "equals" | "hashCode" | "toString" | "wait" | "notify" | "notifyAll"
    )
}
#[derive(Clone, Copy)]
pub(super) struct Tween {
    alpha: [f32; 2],
    bounds: [f32; 4],
    effect: Effect,
    share: bool,
    explicit_duration: bool,
    start: i64,
    offset: i64,
    duration: i64,
    repeats: i32,
    remaining: i32,
    reverse: bool,
    backwards: bool,
    started: bool,
    ended: bool,
    fill: bool,
    before: bool,
    after: bool,
    listener: u32,
    interpolator: u32,
}
impl Default for Tween {
    fn default() -> Self {
        Self {
            alpha: [1., 1.],
            bounds: [0.; 4],
            effect: Effect::Alpha,
            share: false,
            explicit_duration: false,
            start: -1,
            offset: 0,
            duration: 0,
            repeats: 0,
            remaining: 0,
            reverse: false,
            backwards: false,
            started: false,
            ended: false,
            fill: false,
            before: true,
            after: false,
            listener: 0,
            interpolator: 0,
        }
    }
}
impl App {
    fn resource_interpolator(&mut self, resource: u32) -> Result<u32> {
        let mut p = vec![];
        let kind = match resource {
            0x010a0004 | 0x010c0006 => "AccelerateDecelerate",
            0x010a0005 | 0x010c0000 => "Accelerate",
            0x010a0006 | 0x010c0001 => "Decelerate",
            0x010a000b | 0x010c000b => "Linear",
            0x010c0002..=0x010c0005 => {
                p.push(if resource <= 0x010c0003 { 1.5f32 } else { 2.5 });
                if resource & 1 == 0 {
                    "Accelerate"
                } else {
                    "Decelerate"
                }
            }
            0x010c000d => {
                p = vec![0.4, 0., 0.2, 1.];
                "Path"
            }
            0x010c000e => {
                p = vec![0., 0., 0.2, 1.];
                "Path"
            }
            0x010c000f => {
                p = vec![0.4, 0., 1., 1.];
                "Path"
            }
            _ => {
                let tags = self.animator_xml(resource)?;
                let node = &tags[0];
                match node.name.as_str() {
                    "linearInterpolator" => "Linear",
                    "accelerateDecelerateInterpolator" => "AccelerateDecelerate",
                    "accelerateInterpolator" | "decelerateInterpolator" => {
                        p.push(self.tween_number(node, "factor", 1.)?);
                        if node.name.starts_with('a') {
                            "Accelerate"
                        } else {
                            "Decelerate"
                        }
                    }
                    "pathInterpolator" => {
                        for attr in ["controlX1", "controlY1", "controlX2", "controlY2"] {
                            if node.attrs.contains_key(attr) {
                                p.push(self.tween_number(node, attr, 0.)?);
                            }
                        }
                        ensure!(p.len() == 2 || p.len() == 4, "路徑插值器控制點不完整");
                        "Path"
                    }
                    other => bail!("未支援的插值器 {other}"),
                }
            }
        };
        let ty = format!("Landroid/view/animation/{kind}Interpolator;");
        let id = self.named(&ty, "")?;
        let sig = format!("({})V", "F".repeat(p.len()));
        let mut args = vec![id];
        args.extend(p.into_iter().map(f32::to_bits));
        self.api(&Member::new(&ty, "<init>", &sig), &args)?;
        Ok(id)
    }
    fn tween_number(&mut self, tag: &xml::Tag, key: &str, default: f32) -> Result<f32> {
        let Some(a) = tag.attrs.get(key) else {
            return Ok(default);
        };
        let a = self.resolve_attr(a.clone())?;
        let value = match a.kind {
            4 => f32::from_bits(a.data),
            5 => f32::from_bits(Self::dimension(&a, "getDimension")?),
            6 => Self::complex_scalar(a.data),
            16..=31 => a.data as i32 as f32,
            3 => a.text.context("動畫缺少數值")?.parse()?,
            _ => bail!("不支援的動畫屬性 {key} 類型 {}", a.kind),
        };
        ensure!(value.is_finite(), "動畫數值無效");
        Ok(value)
    }
    fn anim_coord(&mut self, n: &xml::Tag, key: &str) -> Result<Coord> {
        let kind = if let Some(a) = n.attrs.get(key) {
            let v = self.resolve_attr(a.clone())?;
            if v.kind == 6 {
                1 + (v.data & 1) as u8
            } else {
                0
            }
        } else {
            0
        };
        Ok(Coord(self.tween_number(n, key, 0.)?, kind))
    }
    fn animation_node(&mut self, tags: &[xml::Tag], at: &mut usize) -> Result<u32> {
        let n = &tags[*at];
        *at += 1;
        let mut state = Tween::default();
        let mut children = vec![];
        let ty = match n.name.as_str() {
            "alpha" => {
                state.alpha = [
                    self.tween_number(n, "fromAlpha", 1.)?,
                    self.tween_number(n, "toAlpha", 1.)?,
                ];
                ALPHA
            }
            "set" => {
                state.effect = Effect::Set;
                state.share = n.data("shareInterpolator").unwrap_or(1) != 0;
                while *at < tags.len() && tags[*at].depth > n.depth {
                    let child = self.animation_node(tags, at)?;
                    let t = self.tweens[&child];
                    state.duration = state.duration.max(t.offset.saturating_add(t.duration));
                    children.push(child);
                }
                SET
            }
            "scale" => {
                let axes = [
                    self.tween_number(n, "fromXScale", 1.)?,
                    self.tween_number(n, "toXScale", 1.)?,
                    self.tween_number(n, "fromYScale", 1.)?,
                    self.tween_number(n, "toYScale", 1.)?,
                ];
                state.effect = Effect::Scale(
                    axes,
                    [self.anim_coord(n, "pivotX")?, self.anim_coord(n, "pivotY")?],
                );
                SCALE
            }
            "rotate" => {
                state.effect = Effect::Rotate(
                    [
                        self.tween_number(n, "fromDegrees", 0.)?,
                        self.tween_number(n, "toDegrees", 0.)?,
                    ],
                    [self.anim_coord(n, "pivotX")?, self.anim_coord(n, "pivotY")?],
                );
                ROTATE
            }
            "translate" => {
                state.effect = Effect::Move([
                    self.anim_coord(n, "fromXDelta")?,
                    self.anim_coord(n, "toXDelta")?,
                    self.anim_coord(n, "fromYDelta")?,
                    self.anim_coord(n, "toYDelta")?,
                ]);
                MOVE
            }
            other => bail!("未支援的檢視動畫 {other}"),
        };
        if ty != SET && *at < tags.len() {
            ensure!(tags[*at].depth <= n.depth, "只有動畫集合可以有子標籤");
        }
        state.explicit_duration = n.attrs.contains_key("duration");
        state.duration = self.tween_number(n, "duration", state.duration as f32)? as i64;
        ensure!(state.duration >= 0, "負的動畫時間");
        state.offset = self.tween_number(n, "startOffset", 0.)? as i64;
        state.repeats = (self.tween_number(n, "repeatCount", 0.)? as i32).max(-1);
        state.remaining = state.repeats;
        state.reverse = n.data("repeatMode") == Some(2);
        state.fill = n.data("fillEnabled").unwrap_or(0) != 0;
        state.before = n.data("fillBefore").unwrap_or(1) != 0;
        state.after = n.data("fillAfter").unwrap_or(0) != 0;
        if let Some(ip) = n.data("interpolator").filter(|&v| v != 0) {
            state.interpolator = self.resource_interpolator(ip)?;
        }
        let id = self.named(ty, "")?;
        self.charge(std::mem::size_of::<Tween>() + children.len() * 4)?;
        self.obj_mut(id)?.items = children;
        self.tweens.insert(id, state);
        Ok(id)
    }
    // 子動畫分別以自身的延遲和時長取樣，同組共用一份 Transformation。
    fn tween_part(
        &mut self,
        id: u32,
        state: Tween,
        elapsed: i64,
        level: usize,
        budget: &mut usize,
    ) -> Result<(f32, Transform)> {
        ensure!(level <= 16 && *budget > 0, "動畫組合過大或含有循環");
        *budget -= 1;
        let identity = Transform::identity();
        if state.fill
            && ((elapsed < 0 && !state.before) || (elapsed > state.duration && !state.after))
        {
            return Ok((1., identity));
        }
        if matches!(state.effect, Effect::Set) {
            let mut out = (1., identity);
            let children = self.obj(id)?.items.clone();
            for child in children.into_iter().rev() {
                let mut item = *self.tweens.get(&child).context("動畫集合缺少子動畫")?;
                item.bounds = state.bounds;
                if state.explicit_duration {
                    item.duration = state.duration;
                    item.explicit_duration = true;
                }
                if state.share {
                    item.interpolator = state.interpolator;
                }
                let (alpha, mat) = self.tween_part(
                    child,
                    item,
                    elapsed.saturating_sub(item.offset),
                    level + 1,
                    budget,
                )?;
                out.0 *= alpha;
                out.1 = out.1.pre_concat(mat);
            }
            return Ok(out);
        }
        let t = if state.duration == 0 {
            u32::from(elapsed >= 0) as f32
        } else {
            (elapsed as f32 / state.duration as f32).clamp(0., 1.)
        };
        let t = if state.backwards { 1. - t } else { t };
        let t = if state.interpolator == 0 {
            (1. - (t * std::f32::consts::PI).cos()) * 0.5
        } else {
            f32::from_bits(self.invoke(
                &Member::new(INTERPOLATOR, "getInterpolation", "(F)F"),
                &[state.interpolator, t.to_bits()],
                0x72,
            )? as u32)
        };
        let lerp = |a: f32, b: f32| a + (b - a) * t;
        let around = |p: [Coord; 2], m: Transform| {
            let (x, y) = (p[0].px(0, state.bounds), p[1].px(1, state.bounds));
            m.pre_translate(-x, -y).post_translate(x, y)
        };
        Ok(match state.effect {
            Effect::Alpha => (lerp(state.alpha[0], state.alpha[1]), identity),
            Effect::Move(p) => (
                1.,
                Transform::from_translate(
                    lerp(p[0].px(0, state.bounds), p[1].px(0, state.bounds)),
                    lerp(p[2].px(1, state.bounds), p[3].px(1, state.bounds)),
                ),
            ),
            Effect::Scale([x, x2, y, y2], pivot) => (
                1.,
                around(pivot, Transform::from_scale(lerp(x, x2), lerp(y, y2))),
            ),
            Effect::Rotate([a, b], pivot) => {
                (1., around(pivot, Transform::from_rotate(lerp(a, b))))
            }
            Effect::Set => unreachable!(),
        })
    }

    pub(super) fn animation_resource(&mut self, resource: u32, interpolate: bool) -> Result<u32> {
        if interpolate {
            return self.resource_interpolator(resource);
        }
        let mut state = Tween::default();
        let ty = match resource {
            0x010a0000 | 0x010a0001 => {
                state.alpha = if resource == 0x010a0000 {
                    [0., 1.]
                } else {
                    [1., 0.]
                };
                state.duration = 200;
                ALPHA
            }
            _ => {
                let tags = self.animator_xml(resource)?;
                let mut at = 0;
                let result = self.animation_node(&tags, &mut at)?;
                ensure!(at == tags.len(), "檢視動畫只有一個根標籤");
                return Ok(result);
            }
        };
        let id = self.named(ty, "")?;
        self.charge(std::mem::size_of::<Tween>())?;
        self.tweens.insert(id, state);
        Ok(id)
    }

    pub(super) fn set_view_tween(&mut self, view: u32, animation: u32, start: bool) -> Result<()> {
        if animation == 0 {
            if let Some((prev, _)) = self.view_tweens.remove(&view) {
                let t = self.tweens.get_mut(&prev).context("找不到檢視動畫")?;
                if t.started && !t.ended {
                    t.ended = true;
                    self.tween_notify(prev, "onAnimationEnd")?;
                }
                self.invalidate_frame();
            }
            return Ok(());
        }
        let time = self
            .tweens
            .get(&animation)
            .context("未支援的檢視動畫")?
            .start;
        let out = if let Some(&(_, out)) = self.view_tweens.get(&view) {
            out
        } else {
            self.named(TRANSFORM, "")?
        };
        self.tween_reset(animation, if start { -1 } else { time });
        self.view_tweens.insert(view, (animation, out));
        self.invalidate_frame();
        Ok(())
    }
    pub(super) fn sample_view_tween(&mut self, view: u32) -> Result<(f32, Transform)> {
        let Some(&(animation, out)) = self.view_tweens.get(&view) else {
            return Ok((1., Transform::identity()));
        };
        let [x, y, w, h] = self.obj(view)?.bounds;
        if !self.tweens[&animation].ended {
            let parent = self.view_parent(view);
            let [_, _, pw, ph] = if parent != 0 {
                self.obj(parent)?.bounds
            } else {
                [0, 0, self.width, self.height]
            };
            self.tweens.get_mut(&animation).unwrap().bounds = [w, h, pw, ph].map(|n| n as f32);
            self.tween_api(&Member::new(TRANSFORM, "clear", "()V"), &[out])?;
            let t = self.graphics.drawing_time;
            self.invoke(
                &Member::new(
                    BASE,
                    "getTransformation",
                    "(JLandroid/view/animation/Transformation;)Z",
                ),
                &[animation, t as u32, (t >> 32) as u32, out],
                0x6e,
            )?;
            self.invalidate_frame();
        } else if !self.tweens[&animation].after {
            self.view_tweens.remove(&view);
            return Ok((1., Transform::identity()));
        }
        let t = self.obj(out)?;
        let transform = self
            .graphics
            .matrices
            .get(&t.listener)
            .copied()
            .unwrap_or_default()
            .pre_translate(-(x as f32), -(y as f32))
            .post_translate(x as f32, y as f32);
        Ok((f32::from_bits(t.scalar as u32).clamp(0., 1.), transform))
    }
    fn tween_reset(&mut self, id: u32, start: i64) {
        let tween = self.tweens.entry(id).or_default();
        tween.start = start;
        tween.remaining = tween.repeats;
        tween.backwards = false;
        tween.started = false;
        tween.ended = false;
    }
    fn tween_notify(&mut self, id: u32, name: &str) -> Result<()> {
        let listener = self.tweens[&id].listener;
        if listener != 0 {
            self.invoke(
                &Member::new(LISTENER, name, "(Landroid/view/animation/Animation;)V"),
                &[listener, id],
                0x72,
            )?;
        }
        Ok(())
    }
    fn tween_sample(&mut self, id: u32, time: i64, out: u32) -> Result<u64> {
        let tween = self.tweens.get_mut(&id).context("動畫尚未初始化")?;
        if tween.ended {
            return Ok(0);
        }
        if tween.start == -1 {
            tween.start = time;
        }
        let state = *tween;
        let elapsed = time
            .saturating_sub(state.start)
            .saturating_sub(state.offset);
        let done = elapsed >= state.duration;
        if !state.fill
            || ((elapsed >= 0 || state.before) && (elapsed <= state.duration || state.after))
        {
            if !state.started {
                self.tweens.get_mut(&id).unwrap().started = true;
                self.tween_notify(id, "onAnimationStart")?;
            }
            if !matches!(state.effect, Effect::Alpha) {
                let mut budget = 512;
                let (alpha, mat) = self.tween_part(id, state, elapsed, 0, &mut budget)?;
                let key = Member::new(TRANSFORM, "getMatrix", "()Landroid/graphics/Matrix;");
                let matrix = self.tween_api(&key, &[out])? as u32;
                self.graphics.matrices.insert(matrix, mat);
                self.obj_mut(out)?.scalar = alpha.to_bits().into();
            } else {
                let t = if state.duration == 0 {
                    u32::from(done) as f32
                } else {
                    (elapsed as f32 / state.duration as f32).clamp(0., 1.)
                };
                let t = if state.backwards { 1. - t } else { t };
                let t = if state.interpolator == 0 {
                    (1. - (t * std::f32::consts::PI).cos()) * 0.5
                } else {
                    f32::from_bits(self.invoke(
                        &Member::new(INTERPOLATOR, "getInterpolation", "(F)F"),
                        &[state.interpolator, t.to_bits()],
                        0x72,
                    )? as u32)
                };
                self.invoke(
                    &Member::new(
                        BASE,
                        "applyTransformation",
                        "(FLandroid/view/animation/Transformation;)V",
                    ),
                    &[id, t.to_bits(), out],
                    0x6e,
                )?;
            }
        }
        let tween = self.tweens.get_mut(&id).unwrap();
        if done && !tween.ended {
            if tween.remaining == 0 {
                tween.ended = true;
                self.tween_notify(id, "onAnimationEnd")?;
            } else {
                if tween.remaining > 0 {
                    tween.remaining -= 1;
                }
                tween.backwards ^= tween.reverse;
                tween.start = -1;
                self.tween_notify(id, "onAnimationRepeat")?;
            }
        }
        Ok(1)
    }
    pub(super) fn tween_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, rest) = args.split_first().context("缺少動畫物件")?;
        let name = m.name.as_str();
        if m.owner == TRANSFORM {
            match (name, rest) {
                ("<init>" | "clear", []) => {
                    let mat = self.obj(id)?.listener;
                    if mat != 0 {
                        self.matrix_api(
                            &Member::new("Landroid/graphics/Matrix;", "reset", "()V"),
                            &[mat],
                        )?;
                    }
                    self.obj_mut(id)?.scalar = 1f32.to_bits().into();
                }
                ("setAlpha", [v]) => self.obj_mut(id)?.scalar = (*v).into(),
                ("getAlpha", []) => return Ok(self.obj(id)?.scalar),
                ("getMatrix", []) => {
                    if self.obj(id)?.listener == 0 {
                        let mat = self.named("Landroid/graphics/Matrix;", "")?;
                        self.matrix_api(
                            &Member::new("Landroid/graphics/Matrix;", "<init>", "()V"),
                            &[mat],
                        )?;
                        self.obj_mut(id)?.listener = mat;
                    }
                    return Ok(self.obj(id)?.listener.into());
                }
                _ => bail!("未支援的畫格變換 {name}"),
            }
            return Ok(0);
        }
        if name == "<init>" {
            let mut state = Tween::default();
            match (m.owner.as_str(), m.sig.as_str(), rest) {
                (ALPHA, "(FF)V", [a, b]) => state.alpha = [f32::from_bits(*a), f32::from_bits(*b)],
                (BASE, "()V", []) => (),
                (SET, "(Z)V", [share]) => {
                    state.effect = Effect::Set;
                    state.share = *share != 0;
                }
                (MOVE, "(FFFF)V", [a, b, c, d]) => {
                    state.effect =
                        Effect::Move([*a, *b, *c, *d].map(|v| Coord(f32::from_bits(v), 0)))
                }
                (MOVE, "(IFIFIFIF)V", [a, x, b, y, c, z, d, w]) => {
                    state.effect = Effect::Move(
                        [(*a, *x), (*b, *y), (*c, *z), (*d, *w)]
                            .map(|(k, v)| Coord(f32::from_bits(v), k as u8)),
                    )
                }
                (SCALE, "(FFFFIFIF)V", [x, x2, y, y2, xt, xp, yt, yp]) => {
                    state.effect = Effect::Scale(
                        [*x, *x2, *y, *y2].map(f32::from_bits),
                        [
                            Coord(f32::from_bits(*xp), *xt as u8),
                            Coord(f32::from_bits(*yp), *yt as u8),
                        ],
                    )
                }
                (SCALE, "(FFFF)V", [x, x2, y, y2]) => {
                    state.effect = Effect::Scale(
                        [*x, *x2, *y, *y2].map(f32::from_bits),
                        [Coord::default(); 2],
                    )
                }
                _ => bail!("未支援的動畫建構子"),
            }
            self.charge(std::mem::size_of::<Tween>())?;
            self.tweens.insert(id, state);
            return Ok(0);
        }
        if let ("addAnimation", [child]) = (name, rest) {
            let sub = self.tweens.get(child).context("找不到子動畫")?;
            let end = sub.offset.saturating_add(sub.duration);
            ensure!(
                *child != id && self.obj(id)?.items.len() < 512,
                "動畫集合過大或直接循環"
            );
            let group = self.tweens.get_mut(&id).context("動畫集合未初始化")?;
            ensure!(matches!(group.effect, Effect::Set), "不是動畫集合");
            if !group.explicit_duration {
                group.duration = group.duration.max(end);
            }
            self.charge(4)?;
            self.obj_mut(id)?.items.push(*child);
            return Ok(0);
        }
        let state = self.tweens.get_mut(&id).context("動畫尚未初始化")?;
        match (name, rest) {
            ("initialize", [w, h, pw, ph]) => {
                state.bounds = [*w, *h, *pw, *ph].map(|v| (v as i32).max(0) as f32)
            }
            ("setDuration", [_, _]) => {
                let n = api::pair(args, 1)? as i64;
                if n < 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "負的動畫時間");
                }
                state.explicit_duration = true;
                state.duration = n;
            }
            ("getDuration", []) => return Ok(state.duration as u64),
            ("setStartOffset", [_, _]) => state.offset = api::pair(args, 1)? as i64,
            ("getStartOffset", []) => return Ok(state.offset as u64),
            ("setStartTime", [_, _]) => self.tween_reset(id, api::pair(args, 1)? as i64),
            ("getStartTime", []) => return Ok(state.start as u64),
            ("setRepeatCount", [n]) => {
                state.repeats = (*n as i32).max(-1);
                state.remaining = state.repeats;
            }
            ("getRepeatCount", []) => return Ok(state.repeats as u32 as u64),
            ("setRepeatMode", [n]) => state.reverse = *n == 2,
            ("getRepeatMode", []) => return Ok(if state.reverse { 2 } else { 1 }),
            ("setFillEnabled", [v]) => state.fill = *v != 0,
            ("setFillBefore", [v]) => state.before = *v != 0,
            ("setFillAfter", [v]) => state.after = *v != 0,
            ("isFillEnabled", []) => return Ok(state.fill.into()),
            ("getFillBefore", []) => return Ok(state.before.into()),
            ("getFillAfter", []) => return Ok(state.after.into()),
            ("setAnimationListener", [v]) => state.listener = *v,
            ("setInterpolator", [v]) => state.interpolator = *v,
            ("getInterpolator", []) => return Ok(state.interpolator.into()),
            ("hasStarted", []) => return Ok(state.started.into()),
            ("hasEnded", []) => return Ok(state.ended.into()),
            ("reset" | "start", []) => self.tween_reset(id, -1),
            ("startNow", []) => {
                let time = self.api_wide(
                    &Member::new("Landroid/os/SystemClock;", "uptimeMillis", "()J"),
                    &[],
                )?;
                self.tween_reset(id, time as i64);
            }
            ("cancel", []) => {
                let notify = state.started && !state.ended;
                state.ended = true;
                if notify {
                    self.tween_notify(id, "onAnimationEnd")?;
                }
            }
            ("getTransformation", [_, _, out] | [_, _, out, _]) => {
                return self.tween_sample(id, api::pair(args, 1)? as i64, *out);
            }
            ("applyTransformation", [t, out]) => {
                if m.owner == ALPHA || self.obj(id)?.ty == ALPHA {
                    let [a, b] = self.tweens[&id].alpha;
                    self.obj_mut(*out)?.scalar =
                        (a + (b - a) * f32::from_bits(*t)).to_bits().into();
                }
            }
            ("willChangeBounds" | "willChangeTransformationMatrix", []) => {
                return Ok((m.owner != ALPHA).into());
            }
            _ => bail!("未支援的檢視動畫 {name}{}", m.sig),
        }
        Ok(0)
    }
}
