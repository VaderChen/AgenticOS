//! 每個 View 共用一個屬性動畫控制器。相同屬性的新請求取代舊值，
//! 不相關屬性可並行，以既有的畫格佇列及 ValueAnimator 送出回呼。
use super::*;
pub(super) const TYPE: &str = "Landroid/view/ViewPropertyAnimator;";
const VIEW: &str = "Landroid/view/View;";

#[derive(Clone)]
struct Property {
    name: String,
    start: f32,
    end: f32,
}
#[derive(Default)]
pub(super) struct Plan {
    view: u32,
    properties: Vec<Property>,
    before: u32,
    after: u32,
    layer: bool,
    old_layer: Option<u32>,
    running: Vec<u32>,
}

impl App {
    pub(crate) fn property_controller(&mut self, view: u32) -> Result<u32> {
        let prior = self.obj(view)?.property_controller;
        if prior != 0 {
            return Ok(prior);
        }
        let id = self.named(TYPE, "")?;
        self.new_animator(id)?;
        self.charge(size_of::<Plan>())?;
        self.animators.get_mut(&id).unwrap().plan = Some(Box::new(Plan {
            view,
            ..Default::default()
        }));
        self.view_mut(view)?.property_controller = id;
        Ok(id)
    }
    pub(super) fn run_view_action(&mut self, task: u32) -> Result<()> {
        if task != 0 {
            self.invoke(
                &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                &[task],
                0x72,
            )?;
        }
        Ok(())
    }
    pub(super) fn apply_plan(&mut self, id: u32, f: f32) -> Result<()> {
        let Some(plan) = self.animators[&id].plan.as_ref() else {
            return Ok(());
        };
        let view = plan.view;
        for p in plan.properties.clone() {
            let value = p.start + (p.end - p.start) * f;
            self.view_property(
                &Member::new(VIEW, &format!("set{}", p.name), "(F)V"),
                &[view, value.to_bits()],
            )?;
        }
        Ok(())
    }
    pub(super) fn close_plan(&mut self, id: u32, cancel: bool) -> Result<u32> {
        let Some(plan) = self.animators.get_mut(&id).unwrap().plan.take() else {
            return Ok(0);
        };
        if let Some(old) = plan.old_layer {
            self.view_mut(plan.view)?.view_layer = old;
        }
        let controller = self.obj(plan.view)?.property_controller;
        if let Some(active) = self
            .animators
            .get_mut(&controller)
            .and_then(|s| s.plan.as_mut())
        {
            active.running.retain(|&a| a != id);
        }
        Ok(if cancel { 0 } else { plan.after })
    }
    pub(super) fn start_plan(&mut self, id: u32, token: u64) -> Result<()> {
        let control = self.animators.get_mut(&id).context("缺少屬性動畫")?;
        if token != control.generation {
            return Ok(());
        }
        control.generation += 1;
        let pending = control.plan.as_mut().context("沒有待播動畫")?;
        let mut next = Box::new(Plan {
            view: pending.view,
            properties: std::mem::take(&mut pending.properties),
            before: std::mem::take(&mut pending.before),
            after: std::mem::take(&mut pending.after),
            layer: std::mem::take(&mut pending.layer),
            ..Default::default()
        });
        if next.layer {
            next.old_layer = Some(self.obj(next.view)?.view_layer);
            self.view_mut(next.view)?.view_layer = 2;
        }
        let before = next.before;
        let value = self.named(VALUE, "")?;
        self.new_animator(value)?;
        self.charge(size_of::<Plan>())?;
        let control = self.animators.get_mut(&id).unwrap();
        control.plan.as_mut().unwrap().running.push(value);
        let (duration, delay, interpolator, listeners, updates) = (
            control.duration,
            control.delay,
            control.interpolator,
            control.listeners.clone(),
            control.updates.clone(),
        );
        let state = self.animators.get_mut(&value).unwrap();
        state.duration = duration;
        state.delay = delay;
        state.interpolator = interpolator;
        state.listeners = listeners;
        state.updates = updates;
        state.plan = Some(next);
        self.run_view_action(before)?;
        self.animator_api(&Member::new(BASE, "start", "()V"), &[value])?;
        Ok(())
    }
    pub(super) fn property_control(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少檢視屬性動畫")?;
        let state = self.animators.get_mut(&id).context("未知屬性動畫")?;
        let pending = state.plan.as_mut().context("缺少動畫目標")?;
        let op = m.name.as_str();
        match (op, m.sig.as_str(), tail) {
            ("setDuration" | "setStartDelay", sig, [_, _])
                if sig == "(J)Landroid/view/ViewPropertyAnimator;" =>
            {
                let ms = api::pair(tail, 0)? as i64;
                if ms < 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "時間不可為負");
                }
                if op == "setDuration" {
                    state.duration = ms
                } else {
                    state.delay = ms
                }
            }
            ("getDuration", "()J", []) => return Ok(state.duration as u64),
            ("getStartDelay", "()J", []) => return Ok(state.delay as u64),
            ("getInterpolator", "()Landroid/animation/TimeInterpolator;", []) => {
                return Ok(state.interpolator.into());
            }
            (
                "setInterpolator",
                "(Landroid/animation/TimeInterpolator;)Landroid/view/ViewPropertyAnimator;",
                [v],
            ) => state.interpolator = *v,
            (
                "setListener",
                "(Landroid/animation/Animator$AnimatorListener;)Landroid/view/ViewPropertyAnimator;",
                [v],
            )
            | (
                "setUpdateListener",
                "(Landroid/animation/ValueAnimator$AnimatorUpdateListener;)Landroid/view/ViewPropertyAnimator;",
                [v],
            ) => {
                let list = if op == "setListener" {
                    &mut state.listeners
                } else {
                    &mut state.updates
                };
                list.clear();
                if *v != 0 {
                    list.push(*v);
                }
            }
            ("withLayer", "()Landroid/view/ViewPropertyAnimator;", []) => pending.layer = true,
            (
                "withStartAction" | "withEndAction",
                "(Ljava/lang/Runnable;)Landroid/view/ViewPropertyAnimator;",
                [v],
            ) => {
                if op == "withStartAction" {
                    pending.before = *v
                } else {
                    pending.after = *v
                }
            }
            ("start", "()V", []) => {
                let token = state.generation;
                self.start_plan(id, token)?;
                return Ok(0);
            }
            ("cancel", "()V", []) => {
                state.generation += 1;
                pending.properties.clear();
                pending.before = 0;
                pending.after = 0;
                pending.layer = false;
                let ids = pending.running.clone();
                for key in ids {
                    self.animator_api(&Member::new(BASE, "cancel", "()V"), &[key])?;
                }
                return Ok(0);
            }
            (_, "(F)Landroid/view/ViewPropertyAnimator;", [arg]) => {
                let base = op.strip_suffix("By").unwrap_or(op);
                ensure!(
                    matches!(
                        base,
                        "alpha"
                            | "scaleX"
                            | "scaleY"
                            | "x"
                            | "y"
                            | "z"
                            | "translationX"
                            | "translationY"
                            | "translationZ"
                            | "rotation"
                            | "rotationX"
                            | "rotationY"
                    ),
                    "不支援的檢視屬性"
                );
                let mut name = base.to_owned();
                name[..1].make_ascii_uppercase();
                let view = pending.view;
                let running = pending.running.clone();
                for key in running {
                    let Some(playing) = self.animators.get_mut(&key).and_then(|a| a.plan.as_mut())
                    else {
                        continue;
                    };
                    let len = playing.properties.len();
                    playing.properties.retain(|p| p.name != name);
                    if len > 0 && playing.properties.is_empty() {
                        self.animator_api(&Member::new(BASE, "cancel", "()V"), &[key])?;
                    }
                }
                let start = f32::from_bits(
                    self.view_property(&Member::new(VIEW, &format!("get{name}"), "()F"), &[view])?,
                );
                let end = f32::from_bits(*arg) + if base == op { 0. } else { start };
                self.charge(size_of::<Property>() + name.len())?;
                let state = self.animators.get_mut(&id).unwrap();
                let pending = state.plan.as_mut().unwrap();
                pending.properties.retain(|p| p.name != name);
                pending.properties.push(Property { name, start, end });
                state.generation += 1;
                let token = state.generation;
                self.queue_animator(id, token)?;
            }
            _ => bail!("未實作此檢視屬性動畫 API"),
        }
        Ok(id.into())
    }
}
