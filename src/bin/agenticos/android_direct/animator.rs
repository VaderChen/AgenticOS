//! 工作階段的 animator_duration_scale 為 0。手動定位仍會計算插值，
//! start 在畫格事件邊界送出終點，避免從完成回呼重啟時不斷巢狀呼叫。
use super::*;
mod keys;
mod sets;
pub(super) mod transition;
mod view;

const FLOAT_PROPERTY: &str = "Landroid/util/FloatProperty;";
const INT_PROPERTY: &str = "Landroid/util/IntProperty;";
pub(super) const PROPERTY: &str = "Landroid/util/Property;";
const OBJECT: &str = "Landroid/animation/ObjectAnimator;";
const HOLDER: &str = "Landroid/animation/PropertyValuesHolder;";
pub(super) const SELECTOR: &str = "Landroid/animation/StateListAnimator;";
const TIMER: &str = "Landroid/animation/TimeAnimator;";
const TIME_LISTENER: &str = "Landroid/animation/TimeAnimator$TimeListener;";
const VALUE: &str = "Landroid/animation/ValueAnimator;";
const BASE: &str = "Landroid/animation/Animator;";
const ADAPTER: &str = "Landroid/animation/AnimatorListenerAdapter;";
const LISTENER: &str = "Landroid/animation/Animator$AnimatorListener;";
const UPDATE: &str = "Landroid/animation/ValueAnimator$AnimatorUpdateListener;";
const INTERPOLATOR: &str = "Landroid/animation/TimeInterpolator;";

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Float,
    Int,
    Argb,
    Object,
}

pub(super) struct State {
    group: Option<sets::Group>,
    plan: Option<Box<view::Plan>>,
    kind: Kind,
    implicit_start: bool,
    values: Vec<u32>,
    keys: Vec<(f32, u32)>,
    interpolator: u32,
    evaluator: u32,
    duration: i64,
    delay: i64,
    repeats: i32,
    mode: u32,
    fraction: f32,
    elapsed: u64,
    result: u32,
    started: bool,
    paused: bool,
    backwards: bool,
    generation: u64,
    listeners: Vec<u32>,
    updates: Vec<u32>,
    timer: Option<(u32, Option<std::time::Instant>)>,
}
pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        VALUE
            | TIMER
            | PROPERTY
            | FLOAT_PROPERTY
            | INT_PROPERTY
            | view::TYPE
            | transition::TY
            | sets::SET
            | sets::BUILDER
            | BASE
            | ADAPTER
            | OBJECT
            | keys::KEY
            | HOLDER
            | SELECTOR
            | "Landroid/animation/AnimatorInflater;"
            | "Landroid/animation/IntEvaluator;"
            | "Landroid/animation/ArgbEvaluator;"
            | "Landroid/animation/FloatEvaluator;"
    ) && !matches!(
        m.name.as_str(),
        "getClass" | "equals" | "hashCode" | "toString"
    )
}
fn argb(a: u32, b: u32, p: f32) -> u32 {
    let mut value = 0;
    for shift in [0, 8, 16, 24] {
        let power = if shift == 24 { 1.0 } else { 2.2 };
        let channel = |bits: u32| (((bits >> shift) & 255) as f32 / 255.).powf(power);
        let (x, y) = (channel(a), channel(b));
        let linear = (x + (y - x) * p).clamp(0., 1.);
        value |= ((linear.powf(1. / power) * 255.).round() as u32) << shift;
    }
    value
}
impl App {
    fn new_animator(&mut self, id: u32) -> Result<()> {
        self.charge(size_of::<State>() + 64)?;
        let interpolator = self.named(
            "Landroid/view/animation/AccelerateDecelerateInterpolator;",
            "",
        )?;
        self.animators.insert(
            id,
            State {
                group: None,
                plan: None,
                kind: Kind::Float,
                implicit_start: false,
                values: vec![0, 1f32.to_bits()],
                keys: vec![],
                interpolator,
                evaluator: 0,
                duration: 300,
                delay: 0,
                repeats: 0,
                mode: 1,
                fraction: 0.,
                elapsed: 0,
                result: 0,
                started: false,
                paused: false,
                backwards: false,
                generation: 0,
                listeners: Vec::new(),
                updates: Vec::new(),
                timer: None,
            },
        );
        Ok(())
    }
    fn animator_values(&mut self, id: u32, ty: Kind, array: u32) -> Result<()> {
        if array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少動畫值");
        }
        let a = self.obj(array)?;
        ensure!(
            match ty {
                Kind::Object => a.ty.starts_with("[L") || a.ty.starts_with("[["),
                Kind::Float => a.ty == "[F",
                _ => a.ty == "[I",
            },
            "動畫數值型別錯誤"
        );
        if a.items.is_empty() {
            return Ok(());
        }
        let mut values = a.items.clone();
        let implicit = values.len() == 1;
        if values.len() == 1 {
            values.insert(0, 0)
        }
        self.charge(values.len() * 4)?;
        let state = self.animators.get_mut(&id).context("尚未建立動畫")?;
        state.implicit_start = implicit;
        state.kind = ty;
        state.values = values;
        state.keys.clear();
        state.result = 0;
        Ok(())
    }
    fn animator_event(&mut self, id: u32, event: &str) -> Result<()> {
        let snapshot = self.animators[&id].listeners.clone();
        let key = Member::new(LISTENER, event, "(Landroid/animation/Animator;)V");
        for listener in snapshot {
            self.invoke(&key, &[listener, id], 0x72)?;
        }
        Ok(())
    }
    fn property_holder(&mut self, name: u32, kind: Kind, array: u32) -> Result<u32> {
        if name == 0 || array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少動畫屬性或數值");
        }
        let key = self.obj(name)?.text.clone();
        ensure!(!key.is_empty() && key.len() <= 4096, "無效的動畫屬性");
        let id = self.named(HOLDER, &key)?;
        if self.is_type(name, PROPERTY)? {
            self.obj_mut(id)?.listener = name;
        }
        self.new_animator(id)?;
        self.animator_values(id, kind, array)?;
        Ok(id)
    }
    fn property_animator(&mut self, target: u32, holders: Vec<u32>) -> Result<u64> {
        self.holder_animator(OBJECT, target, holders)
    }
    fn holder_animator(&mut self, ty: &str, target: u32, holders: Vec<u32>) -> Result<u64> {
        if holders.is_empty() {
            return self.exception("Ljava/lang/IllegalArgumentException;", "動畫沒有屬性");
        }
        ensure!(
            holders.len() <= 256
                && holders.iter().all(|h| self.animators.contains_key(h)
                    && self.obj(*h).is_ok_and(|o| o.ty == HOLDER)),
            "動畫屬性無效"
        );
        let id = self.named(ty, "")?;
        self.new_animator(id)?;
        self.charge(holders.len() * 4)?;
        let obj = self.obj_mut(id)?;
        obj.listener = target;
        obj.items = holders;
        Ok(id.into())
    }
    fn apply_properties(&mut self, id: u32, progress: f32) -> Result<Option<u32>> {
        let object = self.obj(id)?;
        if !matches!(object.ty.as_str(), OBJECT | VALUE) || object.items.is_empty() {
            return Ok(None);
        }
        let target = object.listener;
        let mut first = None;
        for holder in object.items.clone() {
            let property = self.obj(holder)?.listener;
            let key = &self.obj(holder)?.text;
            let mut chars = key.chars();
            let suffix = format!(
                "{}{}",
                chars.next().context("沒有屬性名稱")?.to_uppercase(),
                chars.as_str()
            );
            if target != 0 && self.animators[&holder].implicit_start {
                let ty = if self.animators[&holder].kind == Kind::Float {
                    "F"
                } else {
                    "I"
                };
                let getter = Member::new(
                    &self.obj(target)?.ty,
                    &format!("get{suffix}"),
                    &format!("(){ty}"),
                );
                let start = if property != 0 {
                    let obj = self.invoke(
                        &Member::new(PROPERTY, "get", "(Ljava/lang/Object;)Ljava/lang/Object;"),
                        &[property, target],
                        0x6e,
                    )? as u32;
                    if self.animators[&holder].kind == Kind::Object {
                        obj
                    } else {
                        let get = if ty == "F" {
                            Member::new("Ljava/lang/Number;", "floatValue", "()F")
                        } else {
                            Member::new("Ljava/lang/Number;", "intValue", "()I")
                        };
                        self.invoke(&get, &[obj], 0x6e)? as u32
                    }
                } else {
                    self.invoke(&getter, &[target], 0x6e)? as u32
                };
                let prop = self.animators.get_mut(&holder).unwrap();
                prop.values[0] = start;
                prop.implicit_start = false;
            }
            let (ty, bits) = self.sample_value(holder, progress)?;
            let value = self.box_result(ty, bits.into())?;
            first.get_or_insert(value);
            self.animators.get_mut(&holder).unwrap().result = value;
            if target != 0 && property != 0 {
                self.invoke(
                    &Member::new(PROPERTY, "set", "(Ljava/lang/Object;Ljava/lang/Object;)V"),
                    &[property, target, value],
                    0x6e,
                )?;
            } else if target != 0 {
                let setter = Member::new(
                    &self.obj(target)?.ty,
                    &format!("set{suffix}"),
                    &format!("({ty})V"),
                );
                self.invoke(&setter, &[target, bits], 0x6e)?;
            }
        }
        Ok(first)
    }

    pub(super) fn animator_xml(&mut self, id: u32) -> Result<Vec<xml::Tag>> {
        let path = self.res_text(id)?;
        let bytes = self.file(&path)?;
        let mut tags = vec![];
        xml::walk_layout(&bytes, |tag| {
            if tags.len() >= 512 || tag.depth > 12 {
                return None;
            }
            tags.push(tag);
            Some(())
        })
        .with_context(|| format!("無效的動畫 XML {path}"))?;
        ensure!(!tags.is_empty(), "缺少動畫標籤");
        Ok(tags)
    }
    fn object_animator_xml(&mut self, tag: &xml::Tag) -> Result<u32> {
        ensure!(
            tag.name == "objectAnimator",
            "尚未支援動畫標籤 {}",
            tag.name
        );
        let key = self.string(tag.text("propertyName").context("缺少動畫屬性")?)?;
        let mut attrs = vec![];
        for k in ["valueFrom", "valueTo"] {
            if let Some(attr) = tag.attrs.get(k) {
                attrs.push(self.resolve_attr(attr.clone())?);
            }
        }
        ensure!(!attrs.is_empty(), "缺少動畫端點");
        let kind = match tag.data("valueType").unwrap_or(4) {
            0 => Kind::Float,
            1 => Kind::Int,
            3 => Kind::Argb,
            4 if attrs.iter().any(|a| matches!(a.kind, 28..=31)) => Kind::Argb,
            4 => Kind::Float,
            _ => bail!("不支援的動畫數值型別"),
        };
        let values = self.array(if kind == Kind::Float { "[F" } else { "[I" }, attrs.len())?;
        for (index, v) in attrs.iter().enumerate() {
            let value = match (v.kind, kind) {
                (5, Kind::Float) => Self::dimension(v, "getDimension")?,
                (5, _) => Self::dimension(v, "getDimensionPixelOffset")?,
                (4, Kind::Float) => v.data,
                (16..=31, Kind::Float) => (v.data as i32 as f32).to_bits(),
                (16..=31, _) => v.data,
                _ => bail!("不支援動畫數值類別 {}", v.kind),
            };
            self.obj_mut(values)?.items[index] = value;
        }
        let prop = self.property_holder(key, kind, values)?;
        let id = self.property_animator(0, vec![prop])? as u32;
        for k in ["duration", "startOffset"] {
            if let Some(a) = tag.attrs.get(k) {
                let n = self.resolve_attr(a.clone())?.data as i32;
                ensure!(n >= 0, "負動畫時間");
                let state = self.animators.get_mut(&id).unwrap();
                if k == "duration" {
                    state.duration = n.into()
                } else {
                    state.delay = n.into()
                }
            }
        }
        Ok(id)
    }
    fn state_list_xml(&mut self, id: u32) -> Result<u32> {
        let tags = self.animator_xml(id)?;
        ensure!(tags[0].name == "selector", "動畫資源不是狀態清單");
        let list = self.named(SELECTOR, "")?;
        let mut tags = tags.iter().skip(1);
        while let Some(item) = tags.next() {
            ensure!(item.depth == 2 && item.name == "item", "動畫清單缺少項目");
            let mut keys = vec![];
            for (&key, attr) in &item.by_id {
                if key == 0x010101cd {
                    continue;
                }
                let condition = self.resolve_attr(attr.clone())?;
                ensure!(
                    key != 0 && key <= i32::MAX as u32 && matches!(condition.kind, 16..=18),
                    "無效的動畫狀態"
                );
                keys.push(if condition.data == 0 {
                    key.wrapping_neg()
                } else {
                    key
                });
            }
            let states = self.array("[I", keys.len())?;
            self.obj_mut(states)?.items = keys;
            let animator = if let Some(reference) = item.data("animation") {
                let source = self.animator_xml(reference)?;
                ensure!(source.len() == 1, "尚未支援複合動畫資源");
                self.object_animator_xml(&source[0])?
            } else {
                let nested = tags.next().context("缺少項目動畫")?;
                ensure!(nested.depth == 3, "缺少內嵌動畫");
                self.object_animator_xml(nested)?
            };
            self.charge(8)?;
            self.obj_mut(list)?.items.extend([states, animator]);
        }
        Ok(list)
    }
    fn state_animation(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少狀態動畫")?;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("<init>", "()V", []) => {
                self.obj(id)?;
            }
            ("addState", "([ILandroid/animation/Animator;)V", [states, animator]) => {
                ensure!(
                    self.obj(*states)?.ty == "[I" && self.animators.contains_key(animator),
                    "無效的狀態動畫"
                );
                self.charge(8)?;
                self.obj_mut(id)?.items.extend([*states, *animator]);
            }
            ("jumpToCurrentState", "()V", []) => {
                let playing = self.obj(id)?.id;
                if playing != 0 && self.animators[&playing].started {
                    self.animator_api(&Member::new(BASE, "end", "()V"), &[playing])?;
                }
            }
            _ => bail!("尚未支援此狀態動畫操作"),
        }
        Ok(0)
    }
    pub(super) fn set_view_animator(&mut self, id: u32, list: u32) -> Result<()> {
        let prior = self.obj(id)?.state_animator;
        if prior == list {
            return Ok(());
        }
        if prior != 0 {
            let old = self.obj(prior)?.id;
            self.obj_mut(prior)?.id = 0;
            if old != 0 {
                self.animator_api(&Member::new(BASE, "cancel", "()V"), &[old])?;
            }
        }
        if list != 0 {
            ensure!(self.obj(list)?.ty == SELECTOR, "無效的動畫清單");
        }
        self.view_mut(id)?.state_animator = list;
        self.refresh_state_animator(id)
    }
    pub(super) fn drawable_states(&mut self, mut id: u32) -> Result<Vec<u32>> {
        for depth in 0..=128 {
            if !self.obj(id)?.duplicate_parent {
                break;
            }
            let parent = self.view_parent(id);
            if parent == 0 {
                break;
            }
            ensure!(depth < 128, "繪圖狀態繼承過深");
            id = parent;
        }
        let view = self.obj(id)?;
        let mut states: Vec<u32> = [
            (0x101009d, self.window_focused),
            (0x10100a1, view.selected),
            (0x101009c, self.focus == id),
            (0x101009e, !view.disabled),
            (0x10100a7, view.pressed),
            (0x10102fe, view.activated),
            (0x10100a0, view.checked),
        ]
        .into_iter()
        .filter_map(|(key, on)| on.then_some(key))
        .collect();
        if view.child_states {
            ensure!(self.platform_depth < 96, "子檢視狀態巢狀過深");
            let get = Member::new("Landroid/view/View;", "getDrawableState", "()[I");
            for child in view.children.clone() {
                if self.obj(child)?.duplicate_parent {
                    return self.exception(
                        "Ljava/lang/IllegalStateException;",
                        "不能同時繼承父狀態及合併子狀態",
                    );
                }
                let values = self.invoke(&get, &[child], 0x6e)? as u32;
                if values != 0 {
                    let extra = &self.obj(values)?.items;
                    ensure!(states.len() + extra.len() <= 65536, "子檢視繪圖狀態過多");
                    states.extend_from_slice(extra);
                    while states.last() == Some(&0) {
                        states.pop();
                    }
                }
            }
        }
        Ok(states)
    }
    pub(super) fn refresh_state_animator(&mut self, id: u32) -> Result<()> {
        if id == 0 {
            return Ok(());
        }
        let view = self.obj(id)?;
        let list = view.state_animator;
        self.refresh_selectors(id)?;
        if list == 0 {
            return Ok(());
        }
        let states = self.drawable_states(id)?;
        let old = self.obj(list)?.id;
        let next = if let Some(index) = self.state_match(list, &states)? {
            self.obj(list)?.items[2 * index + 1]
        } else {
            0
        };
        if next == old {
            return Ok(());
        }
        self.obj_mut(list)?.id = next;
        if old != 0 {
            self.animator_api(&Member::new(BASE, "cancel", "()V"), &[old])?;
        }
        if next != 0 && self.obj(list)?.id == next {
            self.obj_mut(next)?.listener = id;
            self.animator_api(&Member::new(BASE, "start", "()V"), &[next])?;
        }
        Ok(())
    }

    fn sample_value(&mut self, id: u32, progress: f32) -> Result<(&'static str, u32)> {
        let state = &self.animators[&id];
        let (index, mut p, interpolator) = if state.keys.is_empty() {
            let x = progress * (state.values.len() - 1) as f32;
            let index = (x as usize).min(state.values.len() - 2);
            (index, x - index as f32, 0)
        } else {
            let end = state
                .keys
                .partition_point(|(t, _)| *t <= progress)
                .clamp(1, state.keys.len() - 1);
            let start = state.keys[end - 1].0;
            let (stop, interpolator) = state.keys[end];
            (
                end - 1,
                if stop == start {
                    1.
                } else {
                    (progress - start) / (stop - start)
                },
                interpolator,
            )
        };
        let (a, b) = (state.values[index], state.values[index + 1]);
        let (ev, kind) = (state.evaluator, state.kind);
        if interpolator != 0 {
            p = f32::from_bits(self.invoke(
                &Member::new(INTERPOLATOR, "getInterpolation", "(F)F"),
                &[interpolator, p.to_bits()],
                0x72,
            )? as u32);
        }
        let ty = match kind {
            Kind::Float => "F",
            Kind::Int | Kind::Argb => "I",
            Kind::Object => "Ljava/lang/Object;",
        };
        if ev != 0 {
            let from = self.box_result(ty, a.into())?;
            let to = self.box_result(ty, b.into())?;
            let m = Member::new(
                "Landroid/animation/TypeEvaluator;",
                "evaluate",
                "(FLjava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
            );
            let result = self.invoke(&m, &[ev, p.to_bits(), from, to], 0x72)? as u32;
            if kind == Kind::Object {
                return Ok((ty, result));
            }
            let conv = if kind == Kind::Float {
                Member::new("Ljava/lang/Number;", "floatValue", "()F")
            } else {
                Member::new("Ljava/lang/Number;", "intValue", "()I")
            };
            return Ok((ty, self.invoke(&conv, &[result], 0x6e)? as u32));
        }
        let bits = match kind {
            Kind::Float => {
                let (a, b) = (f32::from_bits(a), f32::from_bits(b));
                (a + (b - a) * p).to_bits()
            }
            Kind::Int => {
                (a as i32 as f32 + p * (b as i32).wrapping_sub(a as i32) as f32) as i32 as u32
            }
            Kind::Argb => argb(a, b, p),
            Kind::Object => {
                return self.exception("Ljava/lang/IllegalStateException;", "物件動畫缺少估值器");
            }
        };
        Ok((ty, bits))
    }
    fn animate_value(&mut self, id: u32, progress: f32) -> Result<()> {
        let interp = self.animators[&id].interpolator;
        let progress = if interp == 0 {
            progress
        } else {
            f32::from_bits(self.invoke(
                &Member::new(INTERPOLATOR, "getInterpolation", "(F)F"),
                &[interp, progress.to_bits()],
                0x72,
            )? as u32)
        };
        self.apply_plan(id, progress)?;
        let value = if let Some(value) = self.apply_properties(id, progress)? {
            value
        } else {
            let (ty, bits) = self.sample_value(id, progress)?;
            self.box_result(ty, bits.into())?
        };
        let state = self.animators.get_mut(&id).unwrap();
        state.result = value;
        state.fraction = progress;
        let listeners = state.updates.clone();
        let callback = Member::new(
            UPDATE,
            "onAnimationUpdate",
            "(Landroid/animation/ValueAnimator;)V",
        );
        for listener in listeners {
            self.invoke(&callback, &[listener, id], 0x72)?;
        }
        Ok(())
    }
    // TimeAnimator 在每個畫格提供累計時間與差值，直到取消或結束。
    pub(super) fn animator_frame(&mut self, id: u32, token: u64) -> Result<()> {
        let Some(state) = self.animators.get_mut(&id).filter(|s| s.timer.is_some()) else {
            return self.finish_animator(id, token, false);
        };
        if !state.started || state.paused || state.generation != token {
            return Ok(());
        }
        let (listener, last) = state.timer.as_mut().unwrap();
        let now = std::time::Instant::now();
        let delta = last
            .replace(now)
            .map_or(0, |t| now.saturating_duration_since(t).as_millis() as u64);
        state.elapsed = state.elapsed.saturating_add(delta);
        let total = state.elapsed;
        let listener = *listener;
        if listener != 0 {
            self.invoke(
                &Member::new(
                    TIME_LISTENER,
                    "onTimeUpdate",
                    "(Landroid/animation/TimeAnimator;JJ)V",
                ),
                &[
                    listener,
                    id,
                    total as u32,
                    (total >> 32) as u32,
                    delta as u32,
                    (delta >> 32) as u32,
                ],
                0x72,
            )?;
        }
        let a = &self.animators[&id];
        if a.started && !a.paused && a.generation == token {
            self.queue_animator(id, token)?
        }
        Ok(())
    }
    pub(super) fn finish_animator(&mut self, id: u32, generation: u64, cancel: bool) -> Result<()> {
        if self.obj(id)?.ty == view::TYPE {
            return self.start_plan(id, generation);
        }
        let a = &self.animators[&id];
        if !a.started || a.generation != generation || a.paused && !cancel {
            return Ok(());
        }
        let reverse = a.backwards ^ (a.mode == 2 && a.repeats > 0 && a.repeats % 2 == 1);
        let a = self.animators.get_mut(&id).unwrap();
        a.generation += 1;
        let token = a.generation;
        a.started = false;
        a.paused = false;
        if a.group.is_some() {
            if cancel {
                self.animator_event(id, "onAnimationCancel")?;
            }
            if self.animators[&id].generation == token {
                self.group_frame(id, true, cancel)?;
            }
        } else if cancel {
            self.animator_event(id, "onAnimationCancel")?
        } else if a.timer.is_none() {
            a.elapsed = a.duration as u64;
            self.animate_value(id, if reverse { 0. } else { 1. })?
        }
        if self.animators[&id].generation == token {
            let task = self.close_plan(id, cancel)?;
            self.animator_event(id, "onAnimationEnd")?;
            self.run_view_action(task)?
        }
        Ok(())
    }
    pub(super) fn animator_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        ensure!(self.platform_depth < 32, "動畫回呼過深");
        if m.owner == view::TYPE {
            return self.property_control(m, args);
        }
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        if matches!(
            m.owner.as_str(),
            "Landroid/animation/IntEvaluator;"
                | "Landroid/animation/ArgbEvaluator;"
                | "Landroid/animation/FloatEvaluator;"
        ) {
            if op == "<init>" && sig == "()V" {
                return Ok(0);
            }
            let [_, fraction, from, to] = args else {
                bail!("無效的估值參數")
            };
            ensure!(
                op == "evaluate"
                    && (sig == "(FLjava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;"
                        || types::methods(&m.owner).any(|(n, s, _)| n == op && s == sig)),
                "不支援此估值方法"
            );
            let t = f32::from_bits(*fraction);
            if *from == 0 || *to == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少估值端點");
            }
            if m.owner == "Landroid/animation/FloatEvaluator;" {
                let key = Member::new("Ljava/lang/Number;", "floatValue", "()F");
                let a = f32::from_bits(self.invoke(&key, &[*from], 0x6e)? as u32);
                let b = f32::from_bits(self.invoke(&key, &[*to], 0x6e)? as u32);
                return self
                    .box_result("F", (a + (b - a) * t).to_bits().into())
                    .map(u64::from);
            }
            if self.obj(*from)?.ty != "Ljava/lang/Integer;"
                || self.obj(*to)?.ty != "Ljava/lang/Integer;"
            {
                return self.exception("Ljava/lang/ClassCastException;", "估值端點必須為整數");
            }
            let key = Member::new("Ljava/lang/Integer;", "intValue", "()I");
            let a = self.invoke(&key, &[*from], 0x6e)? as u32;
            let b = self.invoke(&key, &[*to], 0x6e)? as u32;
            let val = if m.owner == "Landroid/animation/ArgbEvaluator;" {
                argb(a, b, t)
            } else {
                (a as i32 as f32 + t * (b as i32).wrapping_sub(a as i32) as f32) as i32 as u32
            };
            return self.box_result("I", val.into()).map(u64::from);
        }
        if m.owner == "Landroid/animation/AnimatorInflater;" {
            return match (op, sig, args) {
                (
                    "loadStateListAnimator",
                    "(Landroid/content/Context;I)Landroid/animation/StateListAnimator;",
                    [_, id],
                ) => self.state_list_xml(*id).map(u64::from),
                (
                    "loadAnimator",
                    "(Landroid/content/Context;I)Landroid/animation/Animator;",
                    [_, id],
                ) => {
                    let tags = self.animator_xml(*id)?;
                    ensure!(tags.len() == 1, "尚未支援複合動畫資源");
                    self.object_animator_xml(&tags[0]).map(u64::from)
                }
                _ => bail!("無效的動畫載入操作"),
            };
        }
        if m.owner == transition::TY {
            return self.transition_api(m, args);
        }
        if m.owner == sets::BUILDER {
            return self.group_builder(m, args);
        }
        if m.owner == SELECTOR {
            return self.state_animation(m, args);
        }
        if matches!(m.owner.as_str(), PROPERTY | INT_PROPERTY | FLOAT_PROPERTY) {
            let (&id, tail) = args.split_first().context("缺少動畫屬性")?;
            if matches!(m.owner.as_str(), INT_PROPERTY | FLOAT_PROPERTY) {
                let (ty, method, parameter, boxed) = if m.owner == INT_PROPERTY {
                    (
                        "Ljava/lang/Integer;",
                        "intValue",
                        "I",
                        "(Ljava/lang/Object;Ljava/lang/Integer;)V",
                    )
                } else {
                    (
                        "Ljava/lang/Float;",
                        "floatValue",
                        "F",
                        "(Ljava/lang/Object;Ljava/lang/Float;)V",
                    )
                };
                match (op, sig, tail) {
                    ("<init>", "(Ljava/lang/String;)V", [name]) => {
                        let class = self.class_value(ty)?;
                        return self.animator_api(
                            &Member::new(
                                PROPERTY,
                                "<init>",
                                "(Ljava/lang/Class;Ljava/lang/String;)V",
                            ),
                            &[id, class, *name],
                        );
                    }
                    ("set", s, [target, value])
                        if s == boxed || s == "(Ljava/lang/Object;Ljava/lang/Object;)V" =>
                    {
                        if *value == 0 {
                            return self.exception(
                                "Ljava/lang/NullPointerException;",
                                "數值屬性不可設為空",
                            );
                        }
                        if !self.is_type(*value, ty)? {
                            return self
                                .exception("Ljava/lang/ClassCastException;", "數值屬性型別錯誤");
                        }
                        let bits = self.invoke(
                            &Member::new(ty, method, &format!("(){parameter}")),
                            &[*value],
                            0x6e,
                        )? as u32;
                        return self.invoke(
                            &Member::new(
                                &m.owner,
                                "setValue",
                                &format!("(Ljava/lang/Object;{parameter})V"),
                            ),
                            &[id, *target, bits],
                            0x6e,
                        );
                    }
                    _ => (),
                }
            }
            return match (op, sig, tail) {
                ("<init>", "(Ljava/lang/Class;Ljava/lang/String;)V", [ty, name]) => {
                    let key = self.text(*name)?;
                    self.charge(key.len())?;
                    let p = self.obj_mut(id)?;
                    p.listener = *ty;
                    p.text = key;
                    Ok(0)
                }
                ("getName", "()Ljava/lang/String;", []) => {
                    self.string(&self.obj(id)?.text.clone()).map(u64::from)
                }
                ("getType", "()Ljava/lang/Class;", []) => Ok(self.obj(id)?.listener as u64),
                ("isReadOnly", "()Z", []) => Ok(0),
                ("get", "(Ljava/lang/Object;)Ljava/lang/Object;", [target])
                | ("set", "(Ljava/lang/Object;Ljava/lang/Object;)V", [target, _]) => {
                    let p = self.obj(id)?;
                    if p.ty != PROPERTY {
                        return self.exception(
                            "Ljava/lang/UnsupportedOperationException;",
                            "此屬性沒有提供寫入方法",
                        );
                    }
                    let mut chars = p.text.chars();
                    let suffix = format!(
                        "{}{}",
                        chars.next().context("缺少屬性名稱")?.to_uppercase(),
                        chars.as_str()
                    );
                    let v = "Landroid/view/View;";
                    if op == "get" {
                        let bits = self.invoke(
                            &Member::new(v, &format!("get{suffix}"), "()F"),
                            &[*target],
                            0x6e,
                        )?;
                        self.box_result("F", bits).map(u64::from)
                    } else {
                        let bits = self.invoke(
                            &Member::new("Ljava/lang/Number;", "floatValue", "()F"),
                            &[tail[1]],
                            0x6e,
                        )? as u32;
                        self.invoke(
                            &Member::new(v, &format!("set{suffix}"), "(F)V"),
                            &[*target, bits],
                            0x6e,
                        )
                    }
                }
                _ => bail!("不支援的屬性操作 {op}"),
            };
        }
        match (m.owner.as_str(), op, sig, args) {
            (keys::KEY, _, _, _) => return self.key_api(m, args),
            (
                HOLDER,
                "ofKeyframe",
                "(Ljava/lang/String;[Landroid/animation/Keyframe;)Landroid/animation/PropertyValuesHolder;",
                [name, a],
            ) => return self.key_holder(*name, *a),
            (HOLDER, "clone", "()Landroid/animation/PropertyValuesHolder;", [id]) => {
                return self.clone_holder(*id);
            }
            (
                VALUE,
                "ofPropertyValuesHolder",
                "([Landroid/animation/PropertyValuesHolder;)Landroid/animation/ValueAnimator;",
                [a],
            ) => return self.holder_animator(VALUE, 0, self.obj(*a)?.items.clone()),
            (
                VALUE | OBJECT,
                "getAnimatedValue",
                "(Ljava/lang/String;)Ljava/lang/Object;",
                [id, key],
            ) => {
                let name = &self.obj(*key)?.text;
                for holder in &self.obj(*id)?.items {
                    if &self.obj(*holder)?.text == name {
                        return Ok(self
                            .animators
                            .get(holder)
                            .context("缺少動畫屬性")?
                            .result
                            .into());
                    }
                }
                return Ok(0);
            }
            _ => (),
        }
        if matches!(m.owner.as_str(), OBJECT | HOLDER) {
            let kind = if op == "ofFloat" {
                Kind::Float
            } else if op == "ofArgb" {
                Kind::Argb
            } else {
                Kind::Int
            };
            match (op, sig, args) {
                (
                    "ofFloat" | "ofInt",
                    "(Landroid/util/Property;[F)Landroid/animation/PropertyValuesHolder;"
                    | "(Landroid/util/Property;[I)Landroid/animation/PropertyValuesHolder;"
                    | "(Ljava/lang/String;[F)Landroid/animation/PropertyValuesHolder;"
                    | "(Ljava/lang/String;[I)Landroid/animation/PropertyValuesHolder;",
                    [key, array],
                ) => return self.property_holder(*key, kind, *array).map(u64::from),
                (
                    "ofFloat" | "ofInt" | "ofArgb",
                    "(Ljava/lang/Object;Landroid/util/Property;[F)Landroid/animation/ObjectAnimator;"
                    | "(Ljava/lang/Object;Landroid/util/Property;[I)Landroid/animation/ObjectAnimator;"
                    | "(Ljava/lang/Object;Ljava/lang/String;[F)Landroid/animation/ObjectAnimator;"
                    | "(Ljava/lang/Object;Ljava/lang/String;[I)Landroid/animation/ObjectAnimator;",
                    [target, key, array],
                ) => {
                    let holder = self.property_holder(*key, kind, *array)?;
                    return self.property_animator(*target, vec![holder]);
                }
                (
                    "ofPropertyValuesHolder",
                    "(Ljava/lang/Object;[Landroid/animation/PropertyValuesHolder;)Landroid/animation/ObjectAnimator;",
                    [target, holders],
                ) => return self.property_animator(*target, self.obj(*holders)?.items.clone()),
                ("ofObject", _, [key, ev, values] | [_, key, ev, values])
                    if sig.contains("Landroid/animation/TypeEvaluator;[Ljava/lang/Object;")
                        && sig.contains("Landroid/util/Property;") =>
                {
                    let holder = self.property_holder(*key, Kind::Object, *values)?;
                    self.animators.get_mut(&holder).unwrap().evaluator = *ev;
                    return if m.owner == OBJECT {
                        self.property_animator(args[0], vec![holder])
                    } else {
                        Ok(holder.into())
                    };
                }
                ("getTarget", "()Ljava/lang/Object;", [id]) => {
                    return Ok(self.obj(*id)?.listener.into());
                }
                ("setTarget", "(Ljava/lang/Object;)V", [id, target]) => {
                    self.obj_mut(*id)?.listener = *target;
                    return Ok(0);
                }
                ("getPropertyName", "()Ljava/lang/String;", [id]) => {
                    let key = self.obj(*id)?.items.first().copied().unwrap_or(*id);
                    return self.string(&self.obj(key)?.text.clone()).map(u64::from);
                }
                _ => (),
            }
        }
        if m.owner == ADAPTER {
            return match (op, sig) {
                ("<init>", "()V")
                | (
                    "onAnimationStart" | "onAnimationCancel" | "onAnimationEnd"
                    | "onAnimationRepeat" | "onAnimationPause" | "onAnimationResume",
                    "(Landroid/animation/Animator;)V",
                ) => Ok(0),
                _ => bail!("尚未支援此動畫接聽操作"),
            };
        }
        match (op, sig, args) {
            ("getDurationScale", "()F", []) | ("areAnimatorsEnabled", "()Z", []) => return Ok(0),
            (
                "ofObject",
                "(Landroid/animation/TypeEvaluator;[Ljava/lang/Object;)Landroid/animation/ValueAnimator;",
                [ev, array],
            ) => {
                let id = self.named(VALUE, "")?;
                self.new_animator(id)?;
                self.animator_values(id, Kind::Object, *array)?;
                self.animators.get_mut(&id).unwrap().evaluator = *ev;
                return Ok(id.into());
            }
            ("ofFloat", "([F)Landroid/animation/ValueAnimator;", [array])
            | ("ofInt" | "ofArgb", "([I)Landroid/animation/ValueAnimator;", [array]) => {
                let id = self.named(VALUE, "")?;
                self.new_animator(id)?;
                self.animator_values(
                    id,
                    match op {
                        "ofFloat" => Kind::Float,
                        "ofInt" => Kind::Int,
                        _ => Kind::Argb,
                    },
                    *array,
                )?;
                return Ok(id.into());
            }
            ("<init>", "()V", [id]) => {
                self.new_animator(*id)?;
                if m.owner == TIMER {
                    let state = self.animators.get_mut(id).unwrap();
                    state.timer = Some((0, None));
                    state.interpolator = 0;
                }
                if m.owner == sets::SET {
                    let state = self.animators.get_mut(id).unwrap();
                    state.group = Some(sets::Group::default());
                    state.duration = -1;
                    state.interpolator = 0;
                }
                return Ok(0);
            }
            _ => (),
        }
        let (&id, rest) = args.split_first().context("缺少動畫物件")?;
        if self.animators.get(&id).is_some_and(|s| s.group.is_some())
            && let Some(value) = self.group_command(m, id, rest)?
        {
            return Ok(value);
        }
        let state = self.animators.get_mut(&id).context("尚未建立動畫")?;
        let token = state.generation;
        match (op, sig, rest) {
            ("getDuration", "()J", []) => return Ok(state.duration as u64),
            ("setTimeListener", "(Landroid/animation/TimeAnimator$TimeListener;)V", [l]) => {
                state.timer.as_mut().context("需要時間動畫")?.0 = *l;
            }
            ("getStartDelay", "()J", []) => return Ok(state.delay as u64),
            ("getTotalDuration", "()J", []) => {
                return Ok(if state.repeats < 0 {
                    u64::MAX
                } else {
                    state
                        .duration
                        .saturating_mul(i64::from(state.repeats) + 1)
                        .saturating_add(state.delay) as u64
                });
            }
            ("getCurrentPlayTime", "()J", []) => return Ok(state.elapsed),
            ("getRepeatCount", "()I", []) => return Ok(state.repeats as u32 as u64),
            ("getRepeatMode", "()I", []) => return Ok(state.mode.into()),
            ("getAnimatedValue", "()Ljava/lang/Object;", []) => return Ok(state.result.into()),
            ("getAnimatedFraction", "()F", []) => return Ok(state.fraction.to_bits().into()),
            ("getInterpolator", "()Landroid/animation/TimeInterpolator;", []) => {
                return Ok(state.interpolator.into());
            }
            ("isRunning" | "isStarted", "()Z", []) => return Ok(state.started.into()),
            ("isPaused", "()Z", []) => return Ok(state.paused.into()),
            (
                "setDuration",
                "(J)Landroid/animation/Animator;"
                | "(J)Landroid/animation/ValueAnimator;"
                | "(J)Landroid/animation/ObjectAnimator;"
                | "(J)Landroid/animation/AnimatorSet;",
                [_, _],
            ) => {
                let duration = api::pair(rest, 0)? as i64;
                if duration < 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "負的動畫長度");
                }
                state.duration = duration;
                return Ok(id.into());
            }
            ("setStartDelay", "(J)V", [_, _]) => state.delay = (api::pair(rest, 0)? as i64).max(0),
            ("setRepeatCount", "(I)V", [n]) => state.repeats = *n as i32,
            ("setRepeatMode", "(I)V", [mode]) => state.mode = *mode,
            ("setInterpolator", "(Landroid/animation/TimeInterpolator;)V", [v]) => {
                state.interpolator = *v
            }
            ("setObjectValues", "([Ljava/lang/Object;)V", [array]) => {
                self.animator_values(id, Kind::Object, *array)?
            }
            ("setEvaluator", "(Landroid/animation/TypeEvaluator;)V", [ev]) => {
                let key = self.obj(id)?.items.first().copied().unwrap_or(id);
                self.animators
                    .get_mut(&key)
                    .context("缺少動畫屬性")?
                    .evaluator = *ev;
            }
            ("setFloatValues", "([F)V", [array]) | ("setIntValues", "([I)V", [array]) => self
                .animator_values(
                    id,
                    if op == "setFloatValues" {
                        Kind::Float
                    } else {
                        Kind::Int
                    },
                    *array,
                )?,
            (
                "addListener" | "removeListener",
                "(Landroid/animation/Animator$AnimatorListener;)V",
                [v],
            )
            | (
                "addUpdateListener" | "removeUpdateListener",
                "(Landroid/animation/ValueAnimator$AnimatorUpdateListener;)V",
                [v],
            ) => {
                let list = if op.contains("Update") {
                    &mut state.updates
                } else {
                    &mut state.listeners
                };
                if op.starts_with("add") {
                    ensure!(list.len() < 1024, "動畫接聽者過多");
                    list.push(*v);
                } else if let Some(at) = list.iter().position(|x| x == v) {
                    list.remove(at);
                }
            }
            ("removeAllListeners", "()V", []) => state.listeners.clear(),
            ("removeAllUpdateListeners", "()V", []) => state.updates.clear(),
            ("getListeners", "()Ljava/util/ArrayList;", []) => {
                if state.listeners.is_empty() {
                    return Ok(0);
                }
                let copy = state.listeners.clone();
                self.charge(copy.len() * 4)?;
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(list)?.items = copy;
                return Ok(list.into());
            }
            ("setCurrentPlayTime", "(J)V", [_, _]) | ("setCurrentFraction", "(F)V", [_]) => {
                let duration = state.duration as f32;
                let raw = if op == "setCurrentFraction" {
                    f32::from_bits(rest[0])
                } else if duration == 0. {
                    1.
                } else {
                    api::pair(rest, 0)? as i64 as f32 / duration
                };
                let max = if state.repeats < 0 {
                    f32::MAX
                } else {
                    state.repeats as f32 + 1.
                };
                let t = raw.clamp(0., max);
                state.elapsed = (duration * t) as u64;
                let cycle = (t.ceil() - 1.).max(0.);
                let reverse = state.backwards ^ (state.mode == 2 && cycle % 2. == 1.);
                let p = t - cycle;
                self.animate_value(id, if reverse { 1. - p } else { p })?
            }
            ("start" | "reverse" | "end", "()V", []) => {
                let new = !state.started || op == "start";
                state.started = true;
                state.paused = false;
                if op == "reverse" {
                    state.backwards = !state.backwards
                } else if op == "start" {
                    state.backwards = false
                }
                state.generation += 1;
                let token = state.generation;
                let start = if state.backwards { 1. } else { 0. };
                if new {
                    state.elapsed = 0;
                    self.animator_event(id, "onAnimationStart")?
                }
                if op == "end" {
                    self.finish_animator(id, token, false)?
                } else if self.animators[&id].generation == token {
                    if let Some((_, last)) = &mut self.animators.get_mut(&id).unwrap().timer {
                        *last = None;
                    } else if self.animators[&id].group.is_some() {
                        self.group_frame(id, false, false)?;
                    } else {
                        self.animate_value(id, start)?;
                    }
                    self.queue_animator(id, token)?;
                }
            }
            ("cancel", "()V", []) => self.finish_animator(id, token, true)?,
            ("pause", "()V", []) => state.paused = state.started,
            ("resume", "()V", []) => {
                if state.paused {
                    state.paused = false;
                    if let Some((_, last)) = &mut state.timer {
                        *last = None;
                    }
                    self.queue_animator(id, token)?
                }
            }
            _ => bail!("尚未支援此動畫操作"),
        }
        Ok(0)
    }
}
