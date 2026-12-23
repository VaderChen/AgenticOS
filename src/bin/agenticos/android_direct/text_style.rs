//! 文字樣式以 DEX 物件的狀態保留。更新繪製或量測畫筆時共用同一組屬性。
use super::*;
pub(super) const IMAGE: &str = "Landroid/text/style/ImageSpan;";
const DYNAMIC: &str = "Landroid/text/style/DynamicDrawableSpan;";
const DRAWABLE: &str = "Landroid/graphics/drawable/Drawable;";
const GET_DRAWABLE: &str = "()Landroid/graphics/drawable/Drawable;";
pub(super) const FG: &str = "Landroid/text/style/ForegroundColorSpan;";
pub(super) const BG: &str = "Landroid/text/style/BackgroundColorSpan;";
pub(super) const ABS: &str = "Landroid/text/style/AbsoluteSizeSpan;";
pub(super) const REL: &str = "Landroid/text/style/RelativeSizeSpan;";
pub(super) const STYLE: &str = "Landroid/text/style/StyleSpan;";
pub(super) const FACE: &str = "Landroid/text/style/TypefaceSpan;";
pub(super) const UNDER: &str = "Landroid/text/style/UnderlineSpan;";
pub(super) const STRIKE: &str = "Landroid/text/style/StrikethroughSpan;";
pub(super) const SUPER: &str = "Landroid/text/style/SuperscriptSpan;";
pub(super) const SUB: &str = "Landroid/text/style/SubscriptSpan;";
const BULLET: &str = "Landroid/text/style/BulletSpan;";
const LOCALE: &str = "Landroid/text/style/LocaleSpan;";
const URL: &str = "Landroid/text/style/URLSpan;";
pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        IMAGE
            | DYNAMIC
            | FG
            | BG
            | ABS
            | REL
            | STYLE
            | FACE
            | UNDER
            | STRIKE
            | SUPER
            | SUB
            | BULLET
            | LOCALE
            | URL
    ) && !matches!(
        m.name.as_str(),
        "getUnderlying" | "equals" | "hashCode" | "toString" | "getClass"
    )
}
impl App {
    fn span_drawable(&mut self, id: u32) -> Result<(u32, [i32; 4])> {
        let v = self.invoke(
            &Member::new(DYNAMIC, "getDrawable", GET_DRAWABLE),
            &[id],
            0x6e,
        )? as u32;
        if v == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少內嵌圖形");
        }
        let rect = self.api(
            &Member::new(DRAWABLE, "getBounds", "()Landroid/graphics/Rect;"),
            &[v],
        )?;
        Ok((v, self.edges(rect)?))
    }
    pub(super) fn style_span(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少文字樣式")?;
        let (kind, op, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        let num = self.obj(id)?.scalar as u32;
        match (kind, op, sig, rest) {
            (DYNAMIC, "<init>", "()V", []) => (),
            (DYNAMIC, "<init>", "(I)V", [align]) => self.obj_mut(id)?.scalar = (*align).into(),
            (IMAGE, "<init>", _, _) => {
                let mut source = 0;
                let (drawable, alignment) = match (sig, rest) {
                    ("(Landroid/graphics/drawable/Drawable;)V", [v]) => (*v, 0),
                    ("(Landroid/graphics/drawable/Drawable;I)V", [v, align]) => (*v, *align),
                    ("(Landroid/graphics/drawable/Drawable;Ljava/lang/String;)V", [v, s])
                    | ("(Landroid/graphics/drawable/Drawable;Ljava/lang/String;I)V", [v, s, _]) => {
                        source = *s;
                        (*v, rest.get(2).copied().unwrap_or_default())
                    }
                    ("(Landroid/content/Context;Landroid/graphics/Bitmap;)V", [_, bitmap])
                    | ("(Landroid/content/Context;Landroid/graphics/Bitmap;I)V", [_, bitmap, _])
                    | ("(Landroid/graphics/Bitmap;)V", [bitmap])
                    | ("(Landroid/graphics/Bitmap;I)V", [bitmap, _]) => {
                        let ty = "Landroid/graphics/drawable/BitmapDrawable;";
                        let v = self.named(ty, "")?;
                        self.api(
                            &Member::new(ty, "<init>", "(Landroid/graphics/Bitmap;)V"),
                            &[v, *bitmap],
                        )?;
                        let mut size = [0; 2];
                        for (n, op) in ["getIntrinsicWidth", "getIntrinsicHeight"]
                            .iter()
                            .enumerate()
                        {
                            size[n] = (self.api(&Member::new(DRAWABLE, op, "()I"), &[v])? as i32)
                                .max(0) as u32;
                        }
                        self.api(
                            &Member::new(DRAWABLE, "setBounds", "(IIII)V"),
                            &[v, 0, 0, size[0], size[1]],
                        )?;
                        (
                            v,
                            if sig.ends_with("I)V") {
                                *rest.last().unwrap()
                            } else {
                                0
                            },
                        )
                    }
                    _ => bail!("尚未支援的圖片樣式來源 {sig}"),
                };
                let obj = self.obj_mut(id)?;
                obj.scalar = alignment.into();
                obj.listener = drawable;
                obj.id = source;
            }
            (IMAGE, "getSource", "()Ljava/lang/String;", []) => return Ok(self.obj(id)?.id),
            (IMAGE, "getDrawable", GET_DRAWABLE, []) => return Ok(self.obj(id)?.listener),
            (IMAGE | DYNAMIC, "getVerticalAlignment", "()I", []) => return Ok(num),
            (
                IMAGE | DYNAMIC,
                "updateDrawState" | "updateMeasureState",
                "(Landroid/text/TextPaint;)V",
                [_],
            ) => (),
            (
                IMAGE | DYNAMIC,
                "getSize",
                "(Landroid/graphics/Paint;Ljava/lang/CharSequence;IILandroid/graphics/Paint$FontMetricsInt;)I",
                [_, _, _, _, fm],
            ) => {
                let (_, [_, _, w, h]) = self.span_drawable(id)?;
                if *fm != 0 {
                    for (k, n) in [
                        ("ascent", h.wrapping_neg()),
                        ("descent", 0),
                        ("top", h.wrapping_neg()),
                        ("bottom", 0),
                    ] {
                        self.put_instance_field(
                            *fm,
                            &Member::new(graphics::INT_METRICS, k, "I"),
                            n as u32 as u64,
                        )?;
                    }
                }
                return Ok(w as u32);
            }
            (
                IMAGE | DYNAMIC,
                "draw",
                "(Landroid/graphics/Canvas;Ljava/lang/CharSequence;IIFIIILandroid/graphics/Paint;)V",
                [c, _, _, _, x, top, _, bottom, paint],
            ) => {
                let (v, [_, t, _, h]) = self.span_drawable(id)?;
                let mut dy = (*bottom as i32).wrapping_sub(h);
                if num == 1 {
                    let descent = f32::from_bits(
                        self.brush_api(&Member::new(graphics::PAINT, "descent", "()F"), &[*paint])?,
                    )
                    .round() as i32;
                    dy = dy.wrapping_sub(descent);
                } else if num == 2 {
                    dy = ((*top as i32 as i64 + *bottom as i32 as i64) / 2
                        - (i64::from(h) - i64::from(t)) / 2) as i32;
                }
                let op = |name, sig| Member::new(graphics::CANVAS, name, sig);
                self.canvas_api(&op("save", "()I"), &[*c])?;
                self.canvas_api(&op("translate", "(FF)V"), &[*c, *x, (dy as f32).to_bits()])?;
                let draw = self.invoke(
                    &Member::new(DRAWABLE, "draw", "(Landroid/graphics/Canvas;)V"),
                    &[v, *c],
                    0x6e,
                );
                self.canvas_api(&op("restore", "()V"), &[*c])?;
                draw?;
            }
            (FG | BG | ABS | STYLE | BULLET, "<init>", "(I)V", [n])
            | (REL, "<init>", "(F)V", [n]) => self.obj_mut(id)?.scalar = u64::from(*n),
            (ABS, "<init>", "(IZ)V", [n, dip]) | (BULLET, "<init>", "(II)V", [n, dip]) => {
                self.obj_mut(id)?.scalar = u64::from(*n);
                self.obj_mut(id)?.id = *dip;
            }
            (UNDER | STRIKE | SUPER | SUB, "<init>", "()V", []) => (),
            (LOCALE, "<init>", "(Ljava/util/Locale;)V", [x])
            | (URL | FACE, "<init>", "(Ljava/lang/String;)V", [x]) => {
                self.obj_mut(id)?.listener = *x
            }
            (FACE, "<init>", "(Landroid/graphics/Typeface;)V", [x]) => self.obj_mut(id)?.id = *x,
            (FG, "getForegroundColor", "()I", [])
            | (BG, "getBackgroundColor", "()I", [])
            | (ABS, "getSize", "()I", [])
            | (STYLE, "getStyle", "()I", [])
            | (REL, "getSizeChange", "()F", [])
            | (BULLET, "getGapWidth", "()I", []) => return Ok(num),
            (ABS, "getDip", "()Z", [])
            | (FACE, "getTypeface", "()Landroid/graphics/Typeface;", [])
            | (BULLET, "getColor", "()I", []) => return Ok(self.obj(id)?.id),
            (BULLET, "getLeadingMargin", "(Z)I", [_]) => return Ok(num.wrapping_add(8)),
            (URL, "getURL", "()Ljava/lang/String;", [])
            | (FACE, "getFamily", "()Ljava/lang/String;", [])
            | (LOCALE, "getLocale", "()Ljava/util/Locale;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (_, "updateDrawState" | "updateMeasureState", "(Landroid/text/TextPaint;)V", [p]) => {
                if *p == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少文字畫筆");
                }
                let brush = |op, sig| Member::new(graphics::PAINT, op, sig);
                let field = |name, ty| Member::new(graphics::TEXT_PAINT, name, ty);
                match kind {
                    FG => {
                        self.brush_api(&brush("setColor", "(I)V"), &[*p, num])?;
                    }
                    BG => {
                        self.put_instance_field(*p, &field("bgColor", "I"), u64::from(num))?;
                    }
                    UNDER | STRIKE => {
                        self.brush_api(
                            &brush(
                                if kind == UNDER {
                                    "setUnderlineText"
                                } else {
                                    "setStrikeThruText"
                                },
                                "(Z)V",
                            ),
                            &[*p, 1],
                        )?;
                    }
                    REL | ABS => {
                        let mut size = if kind == REL {
                            f32::from_bits(self.brush_api(&brush("getTextSize", "()F"), &[*p])?)
                                * f32::from_bits(num)
                        } else {
                            num as i32 as f32
                        };
                        if kind == ABS && self.obj(id)?.id != 0 {
                            let density = self
                                .obj(*p)?
                                .fields
                                .get(&field("density", "F"))
                                .copied()
                                .unwrap_or(1f32.to_bits().into());
                            size *= f32::from_bits(density as u32);
                        }
                        self.brush_api(&brush("setTextSize", "(F)V"), &[*p, size.to_bits()])?;
                    }
                    STYLE | FACE => {
                        let old = self.brush_api(
                            &brush("getTypeface", "()Landroid/graphics/Typeface;"),
                            &[*p],
                        )?;
                        let face = self.obj(id)?.id;
                        let next = if kind == FACE && face != 0 {
                            face
                        } else {
                            let family = if kind == STYLE {
                                old
                            } else {
                                self.obj(id)?.listener
                            };
                            if kind == FACE && family == 0 {
                                return Ok(0);
                            }
                            let name = if family == 0 {
                                "sans-serif".to_string()
                            } else {
                                self.obj(family)?.text.clone()
                            };
                            let bits = if old == 0 { 800 } else { self.obj(old)?.scalar };
                            let style = if kind == STYLE { num } else { 0 };
                            let weight = if style & 1 != 0 {
                                700
                            } else {
                                (bits >> 1) as u32
                            };
                            self.typeface(&name, weight, bits & 1 != 0 || style & 2 != 0)?
                        };
                        self.brush_api(
                            &brush(
                                "setTypeface",
                                "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;",
                            ),
                            &[*p, next],
                        )?;
                    }
                    SUB | SUPER => {
                        let shift = field("baselineShift", "I");
                        let old = self
                            .obj(*p)?
                            .fields
                            .get(&shift)
                            .copied()
                            .unwrap_or_default() as i32;
                        let delta =
                            (f32::from_bits(self.brush_api(&brush("ascent", "()F"), &[*p])?) * 0.5)
                                as i32;
                        let new = if kind == SUPER {
                            old.wrapping_add(delta)
                        } else {
                            old.wrapping_sub(delta)
                        };
                        self.put_instance_field(*p, &shift, u64::from(new as u32))?;
                    }
                    _ => bail!("尚未支援此樣式的畫筆更新 {kind}"),
                }
            }
            _ => bail!("尚未支援的文字樣式操作 {kind}.{op}{sig}"),
        }
        Ok(0)
    }
}
