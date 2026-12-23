//! ShapeDrawable 使用自己的 Paint，直接在工作階段的 Canvas 上畫圖。
use super::*;
pub(super) const DRAW: &str = "Landroid/graphics/drawable/ShapeDrawable;";
pub(super) const PAINT_DRAW: &str = "Landroid/graphics/drawable/PaintDrawable;";
pub(super) const INSET: &str = "Landroid/graphics/drawable/InsetDrawable;";
pub(super) const WRAPPER: &str = "Landroid/graphics/drawable/DrawableWrapper;";
const DRAWABLE: &str = "Landroid/graphics/drawable/Drawable;";
const ROUND: &str = "Landroid/graphics/drawable/shapes/RoundRectShape;";
pub(super) fn supported(ty: &str) -> bool {
    matches!(ty, DRAW | PAINT_DRAW | INSET | WRAPPER)
}
const OVAL: &str = "Landroid/graphics/drawable/shapes/OvalShape;";
const RECT: &str = "Landroid/graphics/drawable/shapes/RectShape;";
const SHAPE: &str = "Landroid/graphics/drawable/shapes/Shape;";
const CANVAS: &str = "Landroid/graphics/Canvas;";
impl App {
    pub(super) fn inset_bounds(&mut self, id: u32) -> Result<()> {
        let o = self.obj(id)?;
        let (child, rect) = (o.listener, o.drawable_rect);
        if child == 0 || rect == 0 {
            return Ok(());
        }
        let [l, t, r, b] = self.edges(rect)?;
        let [dl, dt, dr, db] = o.padding.map(|x| x as i32);
        let bounds = [
            l.saturating_add(dl),
            t.saturating_add(dt),
            r.saturating_sub(dr),
            b.saturating_sub(db),
        ]
        .map(|x| x as u32);
        self.invoke(
            &Member::new(DRAWABLE, "setBounds", "(IIII)V"),
            &[child, bounds[0], bounds[1], bounds[2], bounds[3]],
            0x6e,
        )?;
        Ok(())
    }
    pub(super) fn wrapper_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少圖示容器")?;
        let o = self.obj(id)?;
        let (old, pad) = (o.listener, o.padding);
        ensure!(self.platform_depth < 32, "圖示巢狀過深");
        match (m.name.as_str(), m.sig.as_str(), rest) {
            (
                "<init>",
                "(Landroid/graphics/drawable/Drawable;I)V"
                | "(Landroid/graphics/drawable/Drawable;IIII)V",
                [child, edges @ ..],
            )
            | (
                "<init>" | "setDrawable",
                "(Landroid/graphics/drawable/Drawable;)V",
                [child, edges @ ..],
            ) => {
                let padding = match edges {
                    [] => pad,
                    [v] => [*v; 4],
                    [l, t, r, b] => [*l, *t, *r, *b],
                    _ => bail!("內縮參數不符"),
                };
                let mut cursor = *child;
                for _ in 0..32 {
                    ensure!(cursor != id, "圖示容器循環");
                    if cursor == 0 || !matches!(self.obj(cursor)?.ty.as_str(), INSET | WRAPPER) {
                        cursor = 0;
                        break;
                    }
                    cursor = self.obj(cursor)?.listener;
                }
                ensure!(cursor == 0, "圖示容器巢狀過深");
                self.change_drawable(id, old, *child)?;
                self.obj_mut(id)?.listener = *child;
                self.view_mut(id)?.padding = padding;
                self.inset_bounds(id)?;
                self.invalidate_frame();
            }
            ("getDrawable", "()Landroid/graphics/drawable/Drawable;", []) => return Ok(old),
            ("getPadding", "(Landroid/graphics/Rect;)Z", [out]) => {
                if *out == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少內距矩形");
                }
                let mut edges = pad;
                if old != 0 {
                    self.invoke(
                        &Member::new(DRAWABLE, "getPadding", &m.sig),
                        &[old, *out],
                        0x6e,
                    )?;
                    for (edge, value) in edges.iter_mut().zip(self.edges(*out)?) {
                        *edge = edge.wrapping_add(value as u32);
                    }
                }
                self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[*out, edges[0], edges[1], edges[2], edges[3]],
                )?;
                return Ok((edges != [0; 4]).into());
            }
            ("getIntrinsicWidth" | "getIntrinsicHeight", "()I", []) => {
                if old == 0 {
                    return Ok(u32::MAX);
                }
                let dim =
                    self.invoke(&Member::new(DRAWABLE, &m.name, &m.sig), &[old], 0x6e)? as u32;
                if dim == u32::MAX {
                    return Ok(dim);
                }
                let i = usize::from(m.name == "getIntrinsicHeight");
                return Ok(dim.wrapping_add(pad[i]).wrapping_add(pad[i + 2]));
            }
            ("draw", "(Landroid/graphics/Canvas;)V", [canvas]) => {
                if old != 0 && !self.obj(old)?.hidden {
                    self.invoke(
                        &Member::new(DRAWABLE, "draw", &m.sig),
                        &[old, *canvas],
                        0x6e,
                    )?;
                }
            }
            _ => bail!("未支援此圖示容器操作"),
        }
        Ok(0)
    }
    pub(super) fn shape_api(
        &mut self,
        owner: &str,
        name: &str,
        sig: &str,
        args: &[u32],
    ) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少圖形")?;
        let owner = if owner == PAINT_DRAW { DRAW } else { owner };
        match (owner, name, sig, rest) {
            (OVAL | RECT | SHAPE, "<init>", "()V", []) => (),
            (ROUND, "<init>", "([FLandroid/graphics/RectF;[F)V", [outer, inset, inner]) => {
                for &array in [outer, inner] {
                    if array != 0
                        && (self.obj(array)?.ty != "[F" || self.obj(array)?.items.len() < 8)
                    {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "圓角半徑至少需要八個值",
                        );
                    }
                }
                self.charge(12)?;
                self.obj_mut(id)?.items = vec![*outer, *inset, *inner];
            }
            (DRAW, "setCornerRadii", "([F)V", [radii]) => {
                let shape = if *radii == 0 {
                    0
                } else {
                    let shape = self.named(ROUND, "")?;
                    self.shape_api(
                        ROUND,
                        "<init>",
                        "([FLandroid/graphics/RectF;[F)V",
                        &[shape, *radii, 0, 0],
                    )?;
                    shape
                };
                self.obj_mut(id)?.id = shape;
                self.invalidate_frame();
            }
            (DRAW, "<init>", "(I)V", [color]) if self.is_type(id, PAINT_DRAW)? => {
                self.shape_api(DRAW, "<init>", "()V", &[id])?;
                let paint = self.obj(id)?.listener;
                self.brush_api(
                    &Member::new(graphics::PAINT, "setColor", "(I)V"),
                    &[paint, *color],
                )?;
            }
            (DRAW, "setCornerRadius", "(F)V", [radius]) => {
                let shape = if f32::from_bits(*radius) > 0.0 {
                    let s = self.named(ROUND, "")?;
                    self.obj_mut(s)?.scalar = u64::from(*radius);
                    s
                } else {
                    0
                };
                self.obj_mut(id)?.id = shape;
                self.invalidate_frame();
            }
            (DRAW, "<init>", "()V", [])
            | (DRAW, "<init>", "(Landroid/graphics/drawable/shapes/Shape;)V", [_]) => {
                let p = self.named(graphics::PAINT, "")?;
                self.brush_api(&Member::new(graphics::PAINT, "<init>", "(I)V"), &[p, 1])?;
                self.obj_mut(id)?.listener = p;
                self.obj_mut(id)?.id = rest.first().copied().unwrap_or(0);
            }
            (DRAW, "setShape", "(Landroid/graphics/drawable/shapes/Shape;)V", [shape]) => {
                self.obj_mut(id)?.id = *shape;
                self.invalidate_frame();
            }
            (DRAW, "getShape", "()Landroid/graphics/drawable/shapes/Shape;", []) => {
                return Ok(self.obj(id)?.id);
            }
            (DRAW, "getPaint", "()Landroid/graphics/Paint;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (DRAW, "draw", "(Landroid/graphics/Canvas;)V", [canvas]) => {
                let obj = self.obj(id)?;
                let (p, shape, rect) = (obj.listener, obj.id, obj.drawable_rect);
                if rect == 0 {
                    return Ok(0);
                }
                let [l, t, r, b] = self.edges(rect)?;
                if l >= r || t >= b {
                    return Ok(0);
                }
                let op = if shape != 0 && self.is_type(shape, OVAL)? {
                    "drawOval"
                } else if shape == 0 || self.is_type(shape, RECT)? {
                    "drawRect"
                } else {
                    bail!("尚未支援此圖形")
                };
                let [l, t, r, b] = [l, t, r, b].map(|v| (v as f32).to_bits());
                if shape != 0 && self.obj(shape)?.ty == ROUND {
                    if !self.obj(shape)?.items.is_empty() {
                        return self.draw_round_shape(
                            shape,
                            *canvas,
                            p,
                            [l, t, r, b].map(f32::from_bits),
                        );
                    }
                    let radius = self.obj(shape)?.scalar as u32;
                    self.canvas_api(
                        &Member::new(CANVAS, "drawRoundRect", "(FFFFFFLandroid/graphics/Paint;)V"),
                        &[*canvas, l, t, r, b, radius, radius, p],
                    )?;
                    return Ok(0);
                }
                self.canvas_api(
                    &Member::new(CANVAS, op, "(FFFFLandroid/graphics/Paint;)V"),
                    &[*canvas, l, t, r, b, p],
                )?;
            }
            _ => bail!("尚未支援此圖形操作 {owner}.{name}{sig}"),
        }
        Ok(0)
    }
}
