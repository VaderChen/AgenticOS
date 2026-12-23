//! 狀態按資源中出現的順序比對。負值表示該狀態不得存在。
use super::*;
pub(super) const TY: &str = "Landroid/content/res/ColorStateList;";
impl App {
    pub(super) fn hsv_color(&mut self, name: &str, args: &[u32]) -> Result<u32> {
        let (&array, colors) = args.split_last().context("缺少 HSV 陣列")?;
        if array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "HSV 陣列不可為空");
        }
        let obj = self.obj(array)?;
        ensure!(obj.ty == "[F", "HSV 需要浮點數陣列");
        if obj.items.len() < 3 {
            return self.exception(
                "Ljava/lang/RuntimeException;",
                "3 components required for hsv",
            );
        }
        if name == "HSVToColor" {
            let get = |i: usize| f32::from_bits(obj.items[i]);
            let hue = get(0);
            let h = if (0.0..360.0).contains(&hue) {
                hue / 60.0
            } else {
                0.0
            };
            let s = get(1).clamp(0.0, 1.0);
            let v = get(2).clamp(0.0, 1.0);
            let f = h.fract();
            let low = v * (1.0 - s);
            let up = v * (1.0 - s * (1.0 - f));
            let down = v * (1.0 - s * f);
            let rgb = match h as u32 {
                0 => [v, up, low],
                1 => [down, v, low],
                2 => [low, v, up],
                3 => [low, down, v],
                4 => [up, low, v],
                _ => [v, low, down],
            };
            return Ok(rgb
                .into_iter()
                .fold(colors.first().copied().unwrap_or(255), |out, c| {
                    (out << 8) | (255.0 * c).round() as u32
                }));
        }
        let [r, g, b] = match colors {
            [argb] => [argb >> 16, argb >> 8, *argb],
            [r, g, b] => [*r, *g, *b],
            _ => bail!("RGB 分量數量不符"),
        }
        .map(|v| (v & 255) as f32);
        let max = r.max(g).max(b);
        let delta = max - r.min(g).min(b);
        let h = if delta == 0.0 {
            0.0
        } else if r == max {
            (g - b) / delta
        } else if g == max {
            2.0 + (b - r) / delta
        } else {
            4.0 + (r - g) / delta
        };
        let hue = if h < 0.0 { h * 60.0 + 360.0 } else { h * 60.0 };
        let sat = if max == 0.0 { 0.0 } else { delta / max };
        self.obj_mut(array)?.items[..3].copy_from_slice(&[hue, sat, max / 255.0].map(f32::to_bits));
        Ok(0)
    }
    pub(super) fn themed_color_value(&mut self, attr: xml::Attr, theme: u32) -> Result<xml::Attr> {
        let resolved = self.resolve_attr(attr)?;
        if resolved.kind != 2 {
            return Ok(resolved);
        }
        let styles = if theme != 0 {
            self.theme_styles(theme)?
        } else {
            vec![self.active_theme()]
        };
        let value = self
            .themed(&styles, resolved.data)?
            .with_context(|| format!("主題缺少色彩屬性 {:#x}", resolved.data))?;
        self.resolve_attr(value)
    }
    pub(super) fn load_color_list(
        &mut self,
        attr: xml::Attr,
        theme: u32,
        depth: usize,
    ) -> Result<u32> {
        ensure!(depth < 8, "色彩參照過深");
        let value = self.themed_color_value(attr, theme)?;
        if matches!(value.kind, 28..=31) {
            let out = self.named(TY, "")?;
            self.view_mut(out)?.background = Some(value.data);
            return Ok(out);
        }
        let file = value.text.context("無效的顏色資源")?;
        ensure!(file.ends_with(".xml"), "顏色並非 XML");
        let bytes = self.file(&file)?;
        let mut items = vec![];
        xml::walk_layout(&bytes, |tag| {
            if tag.depth == 1 {
                return (tag.name == "selector").then_some(());
            }
            if tag.name != "item" || tag.depth != 2 || items.len() >= 512 {
                return None;
            }
            items.push(tag);
            Some(())
        })
        .with_context(|| format!("無效的顏色選擇器 {file}"))?;
        ensure!(!items.is_empty(), "空顏色清單");
        let refs = self.array("[[I", items.len())?;
        let colors = self.array("[I", items.len())?;
        for (i, mut item) in items.into_iter().enumerate() {
            let attr = item.attrs.remove("color").context("項目缺少顏色")?;
            let value = self.themed_color_value(attr, theme)?;
            let mut color = if matches!(value.kind, 28..=31) {
                value.data
            } else {
                let list = self.load_color_list(value, theme, depth + 1)?;
                self.obj(list)?.background.context("缺少巢狀顏色")?
            };
            if let Some(a) = item.attrs.remove("alpha") {
                let a = self.themed_color_value(a, theme)?;
                let alpha = if a.kind == 4 {
                    f32::from_bits(a.data)
                } else {
                    a.data as i32 as f32
                };
                color = (color & 0xffffff)
                    | ((((color >> 24) as f32 * alpha).round().clamp(0., 255.) as u32) << 24);
            }
            let mut keys = vec![];
            for (key, v) in item.by_id {
                if matches!(key, 0 | 0x010101a5 | 0x0101031f | 0x01010647) || v.kind != 18 {
                    continue;
                }
                keys.push(if v.data == 0 { key.wrapping_neg() } else { key });
            }
            let states = self.array("[I", keys.len())?;
            self.obj_mut(states)?.items = keys;
            self.obj_mut(refs)?.items[i] = states;
            self.obj_mut(colors)?.items[i] = color;
        }
        let out = self.named(TY, "")?;
        self.color_state_api(&Member::new(TY, "<init>", "([[I[I)V"), &[out, refs, colors])?;
        Ok(out)
    }
    pub(super) fn text_color_for_state(&mut self, id: u32, hint: bool) -> Result<Option<u32>> {
        let v = self.obj(id)?;
        let list = v.text_colors[usize::from(hint)];
        let fallback = if hint { v.hint_color } else { v.color };
        if list != 0 && !self.obj(list)?.items.is_empty() {
            let states = self.drawable_states(id)?;
            if let Some(i) = self.state_match(list, &states)? {
                return Ok(Some(self.obj(list)?.items[2 * i + 1]));
            }
        }
        Ok(fallback)
    }
    pub(super) fn color_state_api(&mut self, m: &Member, a: &[u32]) -> Result<u32> {
        let (&id, tail) = a.split_first().context("缺少顏色清單")?;
        let op = m.name.as_str();
        match (op, m.sig.as_str(), tail) {
            ("valueOf", "(I)Landroid/content/res/ColorStateList;", []) => {
                let out = self.named(TY, "")?;
                self.view_mut(out)?.background = Some(id);
                Ok(out)
            }
            ("<init>", "([[I[I)V", [refs, values]) => {
                let states = &self.obj(*refs)?.items;
                let colors = &self.obj(*values)?.items;
                ensure!(
                    states.len() == colors.len() && states.len() <= 4096,
                    "顏色與條件數量不符"
                );
                let mut default = colors.first().copied().unwrap_or(0xffff0000);
                let mut items = Vec::with_capacity(states.len() * 2);
                for (&state, &color) in states.iter().zip(colors) {
                    let s = self.obj(state)?;
                    ensure!(s.ty == "[I", "顏色條件類型不符");
                    if s.items.is_empty() {
                        default = color;
                    }
                    items.extend([state, color]);
                }
                self.charge(items.len() * 4)?;
                self.obj_mut(id)?.items = items;
                self.view_mut(id)?.background = Some(default);
                Ok(0)
            }
            ("getDefaultColor", "()I", []) => self.obj(id)?.background.context("缺少預設顏色"),
            ("getColorForState", "([II)I", [active, default]) => {
                let list = self.obj(id)?;
                if list.items.is_empty() {
                    return Ok(list.background.unwrap_or(*default));
                }
                let values = if *active == 0 {
                    &[][..]
                } else {
                    self.obj(*active)?.items.as_slice()
                };
                if let Some(index) = self.state_match(id, values)? {
                    return Ok(list.items[2 * index + 1]);
                }
                Ok(*default)
            }
            ("isStateful", "()Z", []) => Ok(if let Some(&first) = self.obj(id)?.items.first() {
                (!self.obj(first)?.items.is_empty()).into()
            } else {
                0
            }),
            ("withAlpha", "(I)Landroid/content/res/ColorStateList;", [alpha]) => {
                let modify = |c: u32| c & 0xffffff | (alpha << 24);
                let mut items = self.obj(id)?.items.clone();
                for pair in items.chunks_exact_mut(2) {
                    pair[1] = modify(pair[1]);
                }
                let default = self.obj(id)?.background.map(modify);
                self.charge(items.len() * 4)?;
                let out = self.named(TY, "")?;
                self.obj_mut(out)?.items = items;
                self.view_mut(out)?.background = default;
                Ok(out)
            }
            _ => bail!("尚未支援此顏色清單操作"),
        }
    }
}
