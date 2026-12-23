//! 文字四邊的圖示共用原有 Drawable，僅在查詢及繪製時解析相對方向。
use super::*;
const DRAW: &str = "Landroid/graphics/drawable/Drawable;";
#[derive(Default, Clone, Copy)]
pub(super) struct Icons {
    pub(super) drawables: [u32; 4],
    pub(super) sizes: [[u32; 2]; 4],
    relative: bool,
    pub(super) gap: i32,
    pub(super) tint: u32,
    pub(super) mode: u32,
}
impl App {
    pub(super) fn icons_for(&mut self, id: u32, relative: bool) -> Result<Icons> {
        let mut icons = self.obj(id)?.icons;
        if relative != icons.relative
            && self.api(
                &Member::new("Landroid/view/View;", "getLayoutDirection", "()I"),
                &[id],
            )? == 1
        {
            icons.drawables.swap(0, 2);
            icons.sizes.swap(0, 2);
        }
        Ok(icons)
    }
    pub(super) fn compound_icons(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少文字檢視")?;
        let name = m.name.as_str();
        match (name, m.sig.as_str(), tail) {
            ("setCompoundDrawablePadding", "(I)V", [v]) => self.view_mut(id)?.icons.gap = *v as i32,
            ("getCompoundDrawablePadding", "()I", []) => return Ok(self.obj(id)?.icons.gap as u32),
            ("setCompoundDrawableTintList", "(Landroid/content/res/ColorStateList;)V", [v]) => {
                self.view_mut(id)?.icons.tint = *v
            }
            ("getCompoundDrawableTintList", "()Landroid/content/res/ColorStateList;", []) => {
                return Ok(self.obj(id)?.icons.tint);
            }
            ("setCompoundDrawableTintMode", "(Landroid/graphics/PorterDuff$Mode;)V", [v]) => {
                self.view_mut(id)?.icons.mode = *v
            }
            ("getCompoundDrawableTintMode", "()Landroid/graphics/PorterDuff$Mode;", []) => {
                return Ok(self.obj(id)?.icons.mode);
            }
            (
                "getCompoundDrawables" | "getCompoundDrawablesRelative",
                "()[Landroid/graphics/drawable/Drawable;",
                [],
            ) => {
                let icons = self.icons_for(id, name.ends_with("Relative"))?;
                let array = self.array("[Landroid/graphics/drawable/Drawable;", 4)?;
                self.obj_mut(array)?.items = icons.drawables.to_vec();
                return Ok(array);
            }
            (_, "()I", []) if name.starts_with("getCompoundPadding") => {
                let icons = self.icons_for(id, false)?;
                let rtl = self.api(
                    &Member::new("Landroid/view/View;", "getLayoutDirection", "()I"),
                    &[id],
                )? == 1;
                let at = match &name["getCompoundPadding".len()..] {
                    "Top" => 1,
                    "Bottom" => 3,
                    "Left" => 0,
                    "Right" => 2,
                    "Start" => {
                        if rtl {
                            2
                        } else {
                            0
                        }
                    }
                    "End" => {
                        if rtl {
                            0
                        } else {
                            2
                        }
                    }
                    _ => bail!("無效的文字間距"),
                };
                let gap = if icons.drawables[at] == 0 {
                    0
                } else {
                    icons.gap
                };
                return Ok(self.resolved_padding(id)?[at]
                    .wrapping_add(icons.sizes[at][at % 2])
                    .wrapping_add_signed(gap));
            }
            (
                _,
                "(IIII)V"
                | "(Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;)V",
                [_, _, _, _],
            ) if name.starts_with("setCompoundDrawables") => {
                let old = self.obj(id)?.icons;
                let mut next = Icons {
                    relative: name.contains("Relative"),
                    drawables: [0; 4],
                    sizes: [[0; 2]; 4],
                    ..old
                };
                for (index, &value) in tail.iter().enumerate() {
                    if value == 0 {
                        continue;
                    }
                    let d = if m.sig == "(IIII)V" {
                        self.image_drawable(value)?
                    } else {
                        value
                    };
                    if name.ends_with("WithIntrinsicBounds") {
                        let mut size = [0u32; 2];
                        for (n, op) in ["getIntrinsicWidth", "getIntrinsicHeight"]
                            .into_iter()
                            .enumerate()
                        {
                            size[n] =
                                self.invoke(&Member::new(DRAW, op, "()I"), &[d], 0x6e)? as u32;
                        }
                        self.invoke(
                            &Member::new(DRAW, "setBounds", "(IIII)V"),
                            &[d, 0, 0, size[0], size[1]],
                            0x6e,
                        )?;
                    }
                    let rect = self.obj(d)?.drawable_rect;
                    if rect != 0 {
                        let [l, t, r, b] = self.edges(rect)?;
                        next.sizes[index] = [
                            r.saturating_sub(l).max(0) as u32,
                            b.saturating_sub(t).max(0) as u32,
                        ];
                    }
                    next.drawables[index] = d;
                    self.view_mut(d)?.drawable_callback = id;
                }
                for d in old.drawables {
                    if d != 0
                        && !next.drawables.contains(&d)
                        && self.obj(d)?.drawable_callback == id
                    {
                        self.view_mut(d)?.drawable_callback = 0;
                    }
                }
                self.view_mut(id)?.icons = next;
            }
            _ => bail!("未支援此文字圖示操作"),
        }
        self.invalidate_frame();
        Ok(0)
    }
}
