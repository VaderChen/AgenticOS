//! 版面轉場的五種動畫各自保存時序、插值及範本。縮放為零時，
//! 加入與移除元件在同一次版面更新就派送開始和結束，不保留中間幀。
use super::*;
pub(in super::super) const TY: &str = "Landroid/animation/LayoutTransition;";
const LISTENER: &str = "Landroid/animation/LayoutTransition$TransitionListener;";
#[derive(Clone, Copy, Default)]
struct Entry {
    duration: u64,
    delay: u64,
    stagger: u64,
    template: Option<u32>,
    interpolation: Option<u32>,
}
pub(in super::super) struct Transition {
    entries: [Entry; 5],
    listeners: Vec<u32>,
    parent: bool,
}
impl App {
    pub(in super::super) fn transition_init(&mut self, id: u32) -> Result<()> {
        self.charge(size_of::<Transition>() + 32)?;
        self.obj_mut(id)?.scalar = 15;
        let mut entries = [Entry {
            duration: 300,
            ..Default::default()
        }; 5];
        entries[1].delay = 300;
        entries[2].delay = 300;
        self.transitions.insert(
            id,
            Transition {
                entries,
                listeners: Vec::new(),
                parent: true,
            },
        );
        Ok(())
    }
    pub(in super::super) fn transition_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少版面轉場")?;
        let op = m.name.as_str();
        if op == "<init>" && m.sig == "()V" {
            self.transition_init(id)?;
            return Ok(0);
        }
        let state = self
            .transitions
            .get_mut(&id)
            .context("尚未初始化的版面轉場")?;
        match (op, m.sig.as_str(), tail) {
            ("setDuration", "(J)V", [_, _]) => {
                let length = api::pair(tail, 0)?;
                for entry in &mut state.entries {
                    entry.duration = length;
                }
                return Ok(0);
            }
            (
                "addTransitionListener" | "removeTransitionListener",
                "(Landroid/animation/LayoutTransition$TransitionListener;)V",
                [item],
            ) => {
                if op == "addTransitionListener" {
                    ensure!(state.listeners.len() < 256, "版面轉場回呼過多");
                    if *item != 0 {
                        state.listeners.push(*item);
                    }
                } else if let Some(i) = state.listeners.iter().position(|v| v == item) {
                    state.listeners.remove(i);
                }
                return Ok(0);
            }
            ("getTransitionListeners", "()Ljava/util/List;", []) => {
                let values = state.listeners.clone();
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.charge(values.len() * 4)?;
                self.obj_mut(list)?.items = values;
                return Ok(list as u64);
            }
            ("setAnimateParentHierarchy", "(Z)V", [enabled]) => {
                state.parent = *enabled != 0;
                return Ok(0);
            }
            ("isRunning" | "isChangingLayout", "()Z", []) => return Ok(0),
            _ => {}
        }
        let (&ty, params) = tail.split_first().context("缺少版面轉場類型")?;
        let Some(entry) = state.entries.get_mut(ty as usize) else {
            return Ok(0);
        };
        match (op, m.sig.as_str(), params) {
            (
                "enableTransitionType" | "disableTransitionType" | "isTransitionTypeEnabled",
                "(I)V" | "(I)Z",
                [],
            ) => {
                let flags = &mut self.obj_mut(id)?.scalar;
                let bit = 1u64 << ty;
                match op {
                    "enableTransitionType" => *flags |= bit,
                    "disableTransitionType" => *flags &= !bit,
                    _ => return Ok(u64::from(*flags & bit != 0)),
                }
            }
            ("setDuration", "(IJ)V", [_, _]) => entry.duration = api::pair(params, 0)?,
            ("getDuration", "(I)J", []) => return Ok(entry.duration),
            ("setStartDelay", "(IJ)V", [_, _]) => entry.delay = api::pair(params, 0)?,
            ("getStartDelay", "(I)J", []) => return Ok(entry.delay),
            ("setStagger", "(IJ)V", [_, _]) if !matches!(ty, 2 | 3) => {
                entry.stagger = api::pair(params, 0)?
            }
            ("getStagger", "(I)J", []) => return Ok(entry.stagger),
            ("setInterpolator", "(ILandroid/animation/TimeInterpolator;)V", [v]) => {
                entry.interpolation = Some(*v)
            }
            ("getInterpolator", "(I)Landroid/animation/TimeInterpolator;", []) => {
                if let Some(value) = entry.interpolation {
                    return Ok(value.into());
                }
                let value = self.named(
                    if matches!(ty, 2 | 3) {
                        "Landroid/view/animation/AccelerateDecelerateInterpolator;"
                    } else {
                        "Landroid/view/animation/DecelerateInterpolator;"
                    },
                    "",
                )?;
                self.transitions.get_mut(&id).unwrap().entries[ty as usize].interpolation =
                    Some(value);
                return Ok(value.into());
            }
            ("setAnimator", "(ILandroid/animation/Animator;)V", [v]) => entry.template = Some(*v),
            ("getAnimator", "(I)Landroid/animation/Animator;", []) => {
                if let Some(value) = entry.template {
                    return Ok(value.into());
                }
                let properties: &[&str] = if matches!(ty, 2 | 3) {
                    &["alpha"]
                } else {
                    &["left", "top", "right", "bottom", "scrollX", "scrollY"]
                };
                let mut holders = vec![];
                for &key in properties {
                    let prop = self.string(key)?;
                    let float = key == "alpha";
                    let values = self.array(if float { "[F" } else { "[I" }, 2)?;
                    self.obj_mut(values)?.items = if ty == 2 {
                        vec![0, 1f32.to_bits()]
                    } else if ty == 3 {
                        vec![1f32.to_bits(), 0]
                    } else {
                        vec![0, 1]
                    };
                    holders.push(self.property_holder(
                        prop,
                        if float { Kind::Float } else { Kind::Int },
                        values,
                    )?);
                }
                let value = self.property_animator(0, holders)? as u32;
                self.transitions.get_mut(&id).unwrap().entries[ty as usize].template = Some(value);
                return Ok(value.into());
            }
            _ => bail!("尚未支援此版面轉場設定"),
        }
        Ok(0)
    }
    pub(in super::super) fn notify_transition(
        &mut self,
        parent: u32,
        child: u32,
        added: bool,
    ) -> Result<()> {
        let id = self.obj(parent)?.transition;
        if id == 0 {
            return Ok(());
        }
        let ty = if added { 2 } else { 3 };
        if self.obj(id)?.scalar & (1 << ty) == 0 {
            return Ok(());
        }
        let Some(state) = self.transitions.get(&id) else {
            return Ok(());
        };
        let listeners = state.listeners.clone();
        for op in ["startTransition", "endTransition"] {
            let key = Member::new(
                LISTENER,
                op,
                "(Landroid/animation/LayoutTransition;Landroid/view/ViewGroup;Landroid/view/View;I)V",
            );
            for &cb in &listeners {
                self.invoke(&key, &[cb, id, parent, child, ty], 0x72)?;
            }
        }
        Ok(())
    }
}
