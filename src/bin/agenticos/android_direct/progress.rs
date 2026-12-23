//! 進度元件保留兩組 Drawable，切換模式不會遺失原有進度。
use super::*;
const DRAW: &str = "Landroid/graphics/drawable/Drawable;";
#[derive(Clone, Copy)]
pub(super) struct State {
    min: i32,
    max: i32,
    value: i32,
    secondary: i32,
    mode: Option<bool>,
    images: [u32; 3],
    tint: [u32; 5],
    increment: i32,
    listener: u32,
}
impl Default for State {
    fn default() -> Self {
        Self {
            min: 0,
            max: 100,
            value: 0,
            secondary: 0,
            mode: None,
            images: [0; 3],
            tint: [0; 5],
            increment: 5,
            listener: 0,
        }
    }
}
impl State {
    fn busy(self) -> bool {
        self.mode
            .unwrap_or(self.images[0] == 0 && self.images[1] != 0)
    }
}
pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        "Landroid/widget/ProgressBar;" | "Landroid/widget/AbsSeekBar;" | "Landroid/widget/SeekBar;"
    ) && matches!(
        m.name.as_str(),
        "setProgress"
            | "getProgress"
            | "incrementProgressBy"
            | "setSecondaryProgress"
            | "getSecondaryProgress"
            | "incrementSecondaryProgressBy"
            | "getMin"
            | "getMax"
            | "setMin"
            | "setMax"
            | "setIndeterminate"
            | "isIndeterminate"
            | "getProgressDrawable"
            | "setProgressDrawable"
            | "getIndeterminateDrawable"
            | "setIndeterminateDrawable"
            | "setThumb"
            | "getThumb"
            | "setKeyProgressIncrement"
            | "getKeyProgressIncrement"
            | "setOnSeekBarChangeListener"
            | "setProgressTintList"
            | "getProgressTintList"
            | "setProgressBackgroundTintList"
            | "getProgressBackgroundTintList"
            | "setSecondaryProgressTintList"
            | "getSecondaryProgressTintList"
            | "setIndeterminateTintList"
            | "getIndeterminateTintList"
            | "setThumbTintList"
            | "getThumbTintList"
    )
}
impl App {
    pub(super) fn progress_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, a) = args.split_first().context("缺少進度元件")?;
        self.obj(id)?;
        let mut state = self.progress.get(&id).copied().unwrap_or_default();
        let old = state;
        let name = m.name.as_str();
        match (name, a) {
            ("isIndeterminate", []) => return Ok(state.busy() as u32),
            ("setIndeterminate", [v]) => state.mode = Some(*v != 0),
            ("getMin", []) => return Ok(state.min as u32),
            ("getMax", []) => return Ok(state.max as u32),
            ("setMin", [n]) => state.min = (*n as i32).min(state.max),
            ("setMax", [n]) => state.max = (*n as i32).max(state.min),
            ("getProgress", []) => return Ok(if state.busy() { 0 } else { state.value as u32 }),
            ("getSecondaryProgress", []) => {
                return Ok(if state.busy() {
                    0
                } else {
                    state.secondary as u32
                });
            }
            ("setProgress", [n] | [n, _]) if !state.busy() => state.value = *n as i32,
            ("incrementProgressBy", [n]) if !state.busy() => {
                state.value = state.value.saturating_add(*n as i32)
            }
            ("setSecondaryProgress", [n]) if !state.busy() => state.secondary = *n as i32,
            ("incrementSecondaryProgressBy", [n]) if !state.busy() => {
                state.secondary = state.secondary.saturating_add(*n as i32)
            }
            (
                "setProgress"
                | "incrementProgressBy"
                | "setSecondaryProgress"
                | "incrementSecondaryProgressBy",
                _,
            ) if state.busy() => return Ok(0),
            ("setOnSeekBarChangeListener", [v]) => {
                if *v != 0 {
                    self.obj(*v)?;
                }
                state.listener = *v;
            }
            ("setKeyProgressIncrement", [n]) => state.increment = (*n as i32).saturating_abs(),
            ("getKeyProgressIncrement", []) => return Ok(state.increment as u32),
            (_, [] | [_]) => {
                let index = if name.contains("Indeterminate") {
                    1
                } else if name.contains("Thumb") {
                    2
                } else if name.contains("Background") {
                    3
                } else if name.contains("Secondary") {
                    4
                } else {
                    0
                };
                let tint = name.ends_with("TintList");
                let slot = if tint {
                    &mut state.tint[index]
                } else {
                    &mut state.images[index]
                };
                if name.starts_with("get") {
                    return Ok(*slot);
                }
                let &v = a.first().context("缺少進度圖形")?;
                if v != 0 {
                    self.obj(v)?;
                }
                let prev = std::mem::replace(slot, v);
                if !tint {
                    self.change_drawable(
                        id,
                        if state.images.contains(&prev) {
                            0
                        } else {
                            prev
                        },
                        v,
                    )?;
                }
            }
            _ => bail!("進度元件參數錯誤"),
        }
        state.value = state.value.clamp(state.min, state.max);
        state.secondary = state.secondary.clamp(state.min, state.max);
        self.progress.insert(id, state);
        let ix = state.busy() as usize;
        let active = state.images[ix];
        let res = if active == 0 {
            0
        } else {
            self.obj(active)?.image
        };
        let view = self.view_mut(id)?;
        view.image_object = active;
        view.image = res;
        view.tint_list = state.tint[ix];
        if ix == 0 && active != 0 {
            let range = i64::from(state.max) - i64::from(state.min);
            let level = (i64::from(state.value) - i64::from(state.min)) * 10000 / range.max(1);
            self.api(
                &Member::new(DRAW, "setLevel", "(I)Z"),
                &[active, level as u32],
            )?;
        }
        self.invalidate_frame();
        if state.listener != 0 && old.value != state.value && !state.busy() {
            self.invoke(
                &Member::new(
                    "Landroid/widget/SeekBar$OnSeekBarChangeListener;",
                    "onProgressChanged",
                    "(Landroid/widget/SeekBar;IZ)V",
                ),
                &[state.listener, id, state.value as u32, 0],
                0x72,
            )?;
        }
        Ok(0)
    }
}
