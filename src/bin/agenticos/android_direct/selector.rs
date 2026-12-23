//! 程式建立的 StateListDrawable 依加入順序選擇第一個符合條件的子項。
//! XML 選擇器仍由圖像資源路徑解碼。
use super::*;
pub(super) const SELECTOR: &str = "Landroid/graphics/drawable/StateListDrawable;";
const DRAW: &str = "Landroid/graphics/drawable/Drawable;";
pub(super) const SET: &str = "Landroid/util/StateSet;";
fn matches_spec(keys: &[u32], values: &[u32]) -> bool {
    keys.iter()
        .take_while(|&&s| s != 0)
        .all(|&s| values.contains(&(s as i32).unsigned_abs()) == ((s as i32) > 0))
}
impl App {
    // 保存可重建的圖像資料；位置、目前狀態、回呼及篩選器由各圖示自行持有。
    pub(super) fn drawable_copy(&mut self, id: u32, depth: usize) -> Result<u32> {
        ensure!(depth < 32, "圖示狀態巢狀過深");
        self.tick()?;
        let src = self.obj(id)?;
        let ty = src.ty.clone();
        if !matches!(
            ty.as_str(),
            SELECTOR
                | "Landroid/graphics/drawable/ColorDrawable;"
                | "Landroid/graphics/drawable/BitmapDrawable;"
        ) && !(ty.starts_with("Landroid/graphics/drawable/") && src.image != 0)
        {
            return Ok(0);
        }
        let (res, color, bitmap) = (src.image, src.background, src.listener);
        let tint = (src.tint, src.tint_list, src.tint_mode, src.drawable_alpha);
        let copy = self.named(&ty, "")?;
        let dest = self.view_mut(copy)?;
        dest.image = res;
        dest.background = color;
        (
            dest.tint,
            dest.tint_list,
            dest.tint_mode,
            dest.drawable_alpha,
        ) = tint;
        if ty == "Landroid/graphics/drawable/BitmapDrawable;" {
            self.obj_mut(copy)?.listener = bitmap;
        }
        if ty == SELECTOR && !self.obj(id)?.items.is_empty() {
            let pairs = self.obj(id)?.items.clone();
            self.charge(4 * pairs.len())?;
            for pair in pairs.chunks_exact(2) {
                let child = self.drawable_copy(pair[1], depth + 1)?;
                if child == 0 {
                    return Ok(0);
                }
                let values = self.obj(pair[0])?.items.clone();
                let spec = self.array("[I", values.len())?;
                self.obj_mut(spec)?.items = values;
                self.obj_mut(copy)?.items.extend([spec, child]);
            }
            self.selector_refresh(copy)?;
        }
        Ok(copy)
    }
    pub(super) fn state_set(&mut self, m: &Member, a: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), a) {
            ("isWildCard", "([I)Z", [key]) => {
                Ok((self.obj(*key)?.items.first().copied().unwrap_or(0) == 0).into())
            }
            ("stateSetMatches", "([I[I)Z", [key, 0]) => {
                Ok((*key == 0 || self.obj(*key)?.items.first().copied().unwrap_or(0) == 0).into())
            }
            ("stateSetMatches", "([I[I)Z" | "([II)Z", [key, values]) => {
                let keys = &self.obj(*key)?.items;
                let values = if m.sig == "([II)Z" {
                    std::slice::from_ref(values)
                } else {
                    self.obj(*values)?.items.as_slice()
                };
                let n = values.iter().position(|&s| s == 0).unwrap_or(values.len());
                ensure!(
                    keys.len().saturating_mul(n.max(1)) <= 4194304,
                    "狀態條件過於複雜"
                );
                Ok(matches_spec(keys, &values[..n]).into())
            }
            ("trimStateSet", "([II)[I", [key, n]) => {
                let values = &self.obj(*key)?.items;
                if *n as usize == values.len() {
                    return Ok(*key);
                }
                if *n as usize > values.len() {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "狀態範圍超出陣列",
                    );
                }
                let items = values[..*n as usize].to_vec();
                let result = self.array("[I", items.len())?;
                self.obj_mut(result)?.items = items;
                Ok(result)
            }
            _ => bail!("未支援的狀態集操作"),
        }
    }

    pub(super) fn state_match(&self, id: u32, values: &[u32]) -> Result<Option<usize>> {
        let n = values.iter().position(|&s| s == 0).unwrap_or(values.len());
        let mut work = 0usize;
        for (i, pair) in self.obj(id)?.items.chunks_exact(2).enumerate() {
            let keys = &self.obj(pair[0])?.items;
            work = work.saturating_add(keys.len().saturating_mul(n.max(1)));
            ensure!(work <= 4194304, "狀態條件過於複雜");
            if matches_spec(keys, &values[..n]) {
                return Ok(Some(i));
            }
        }
        Ok(None)
    }
    pub(super) fn selector_refresh(&mut self, id: u32) -> Result<u32> {
        ensure!(self.platform_depth < 32, "圖示選擇器層級過深");
        let obj = self.obj(id)?;
        let next = self
            .state_match(id, &obj.high_words)?
            .map_or(0, |i| obj.items[2 * i + 1]);
        let changed = next != obj.listener;
        let bounds = obj.drawable_rect;
        let states = obj.high_words.clone();
        if changed {
            self.obj_mut(id)?.listener = next;
            self.invalidate_frame();
            if next != 0 && bounds != 0 {
                self.invoke(
                    &Member::new(DRAW, "setBounds", "(Landroid/graphics/Rect;)V"),
                    &[next, bounds],
                    0x6e,
                )?;
            }
        }
        if next != 0 && self.invoke(&Member::new(DRAW, "isStateful", "()Z"), &[next], 0x6e)? != 0 {
            let arr = self.array("[I", states.len())?;
            self.obj_mut(arr)?.items = states;
            let result =
                self.invoke(&Member::new(DRAW, "setState", "([I)Z"), &[next, arr], 0x6e)?;
            return Ok((changed || result != 0).into());
        }
        Ok(changed.into())
    }
    // 用按下、聚焦與懸停狀態呈現靜態高亮。未模擬漣漪動畫。
    pub(super) fn item_selector(&mut self) -> Result<u32> {
        let id = self.named(SELECTOR, "")?;
        for (state, color) in [
            (0x010100a7, 0x1f000000),
            (0x0101009c, 0x1f000000),
            (0x01010367, 0x0a000000),
            (0, 0),
        ] {
            let spec = self.array("[I", usize::from(state != 0))?;
            if state != 0 {
                self.obj_mut(spec)?.items[0] = state;
            }
            let child = self.named("Landroid/graphics/drawable/ColorDrawable;", "")?;
            self.view_mut(child)?.background = Some(color);
            self.obj_mut(id)?.items.extend([spec, child]);
        }
        self.charge(32)?;
        self.selector_refresh(id)?;
        Ok(id)
    }
    pub(super) fn selector_api(&mut self, m: &Member, a: &[u32]) -> Result<u32> {
        let (&id, args) = a.split_first().context("缺少狀態圖示")?;
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("<init>", "()V", []) => Ok(0),
            ("addState", "([ILandroid/graphics/drawable/Drawable;)V", [states, child]) => {
                if *child == 0 {
                    return Ok(0);
                }
                ensure!(
                    *child != id && self.obj(id)?.items.len() < 1024,
                    "圖示循環或條件過多"
                );
                let spec = if *states == 0 {
                    self.array("[I", 0)?
                } else {
                    ensure!(self.obj(*states)?.ty == "[I", "狀態陣列格式錯誤");
                    *states
                };
                self.charge(8)?;
                self.obj_mut(id)?.items.extend([spec, *child]);
                self.selector_refresh(id)?;
                Ok(0)
            }
            ("getStateCount", "()I", []) => Ok((self.obj(id)?.items.len() / 2) as u32),
            ("getStateSet" | "getStateDrawable", _, [i]) => {
                let items = &self.obj(id)?.items;
                if *i as usize >= items.len() / 2 {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "圖示索引越界");
                }
                Ok(items[*i as usize * 2 + usize::from(m.name == "getStateDrawable")])
            }
            ("findStateDrawableIndex" | "getStateDrawableIndex", "([I)I", [states]) => Ok(self
                .state_match(id, &self.obj(*states)?.items)?
                .map_or(u32::MAX, |n| n as u32)),
            _ => bail!("無此狀態圖示操作"),
        }
    }
    pub(super) fn selected_drawable(&self, mut id: u32) -> Result<u32> {
        for _ in 0..32 {
            if id == 0 {
                return Ok(0);
            }
            let d = self.obj(id)?;
            if d.ty != SELECTOR || d.items.is_empty() {
                return Ok(id);
            }
            id = d.listener;
        }
        bail!("圖示選擇器循環或層級過深")
    }
    pub(super) fn refresh_selectors(&mut self, view: u32) -> Result<()> {
        let v = self.obj(view)?;
        let ids = [v.backdrop, v.foreground, v.image_object];
        for id in ids {
            if id != 0 && self.obj(id)?.ty == SELECTOR {
                let states = self.drawable_states(view)?;
                if self.obj(id)?.high_words != states {
                    let old = self.obj(id)?.high_words.len();
                    self.charge(states.len().saturating_sub(old) * 4)?;
                    self.obj_mut(id)?.high_words = states;
                    self.selector_refresh(id)?;
                }
            }
        }
        Ok(())
    }
}
