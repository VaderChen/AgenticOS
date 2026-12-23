//! 程式建立的漸層共用 Canvas 的座標變換及裁切遮罩。
use super::*;

pub(super) const TY: &str = "Landroid/graphics/drawable/GradientDrawable;";
const ORIENT: &str = "Landroid/graphics/drawable/GradientDrawable$Orientation;";
pub(super) struct Gradient {
    pub(super) colors: Vec<u32>,
    pub(super) positions: Vec<f32>,
    direction: u32,
    radius: f32,
    kind: u32,
    center: [f32; 2],
    pub(super) corners: Option<[f32; 8]>,
}
impl Default for Gradient {
    fn default() -> Self {
        Self {
            colors: vec![],
            positions: vec![],
            direction: 0,
            radius: 0.5,
            kind: 0,
            center: [0.5; 2],
            corners: None,
        }
    }
}
impl App {
    pub(super) fn gradient_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少漸層圖示")?;
        let g = self.graphics.gradients.entry(id).or_default();
        match (m.name.as_str(), m.sig.as_str(), rest) {
            (
                "<init>",
                "(Landroid/graphics/drawable/GradientDrawable$Orientation;[I)V",
                [_, list],
            )
            | ("setColors", "([I)V", [list])
            | ("setColors", "([I[F)V", [list, _]) => {
                let dir = if m.name == "<init>" {
                    rest[0]
                } else {
                    g.direction
                };
                if dir != 0 {
                    ensure!(self.obj(dir)?.ty == ORIENT, "漸層方向有誤");
                }
                let n = if *list == 0 {
                    0
                } else {
                    self.obj(*list)?.items.len()
                };
                ensure!(n <= 4096, "漸層色帶過大");
                self.charge(n * 8)?;
                let colors = if *list == 0 {
                    Vec::new()
                } else {
                    self.obj(*list)?.items.clone()
                };
                let mut positions = Vec::new();
                if let ("setColors", [_, p]) = (m.name.as_str(), rest)
                    && *p != 0
                {
                    positions = self
                        .obj(*p)?
                        .items
                        .iter()
                        .copied()
                        .map(f32::from_bits)
                        .collect();
                    if positions.len() != n
                        || positions.iter().any(|p| !p.is_finite())
                        || !positions.is_sorted()
                    {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "漸層位置與色帶不符",
                        );
                    }
                }
                let g = self.graphics.gradients.get_mut(&id).unwrap();
                g.direction = dir;
                g.colors = colors;
                g.positions = positions;
                self.view_mut(id)?.background = None;
            }
            ("getColors", "()[I", []) => {
                if g.colors.is_empty() {
                    return Ok(0);
                }
                let colors = g.colors.clone();
                let array = self.array("[I", colors.len())?;
                self.obj_mut(array)?.items = colors;
                return Ok(array);
            }
            (
                "setOrientation",
                "(Landroid/graphics/drawable/GradientDrawable$Orientation;)V",
                [v],
            ) => g.direction = *v,
            (
                "getOrientation",
                "()Landroid/graphics/drawable/GradientDrawable$Orientation;",
                [],
            ) => {
                if g.direction != 0 {
                    return Ok(g.direction);
                }
                return Ok(self.static_field(&Member::new(ORIENT, "TOP_BOTTOM", ORIENT))? as u32);
            }
            ("setGradientCenter", "(FF)V", [x, y]) => g.center = [*x, *y].map(f32::from_bits),
            ("setGradientRadius", "(F)V", [r]) => g.radius = f32::from_bits(*r),
            ("getGradientRadius", "()F", []) => {
                return Ok(if g.kind == 1 { g.radius.to_bits() } else { 0 });
            }
            ("setGradientType", "(I)V", [v]) => g.kind = *v,
            ("getGradientType", "()I", []) => return Ok(g.kind),
            ("setCornerRadii", "([F)V", [v]) => {
                let radii = if *v == 0 {
                    None
                } else {
                    let a = &self.obj(*v)?.items;
                    if a.len() < 8 {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "需要八個圓角半徑",
                        );
                    }
                    Some(std::array::from_fn(|i| f32::from_bits(a[i])))
                };
                self.graphics.gradients.get_mut(&id).unwrap().corners = radii;
                self.obj_mut(id)?.scalar = 0;
            }
            ("getCornerRadii", "()[F", []) => {
                let Some(a) = g.corners else { return Ok(0) };
                let array = self.array("[F", 8)?;
                self.obj_mut(array)?.items = a.map(f32::to_bits).to_vec();
                return Ok(array);
            }
            ("getCornerRadius", "()F", []) => return Ok(self.obj(id)?.scalar as u32),
            _ => bail!("尚未支援此漸層設定"),
        }
        self.invalidate_frame();
        Ok(0)
    }
}
impl App {
    pub(super) fn draw_gradient(&mut self, id: u32, canvas: u32, alpha: u8) -> Result<u32> {
        use tiny_skia::{
            FillRule, GradientStop, PathBuilder, Point, RadialGradient, Rect, SpreadMode, Stroke,
            Transform,
        };
        let o = self.obj(id)?;
        if o.drawable_rect == 0 {
            return Ok(0);
        }
        let [l, t, r, b] = self.edges(o.drawable_rect)?.map(|v| v as f32);
        if l >= r || t >= b {
            return Ok(0);
        }
        let (w, h) = (r - l, b - t);
        let stroke = match o.items.as_slice() {
            [s, c] if (*s as i32) > 0 => Some((*s as f32, *c)),
            _ => None,
        };
        let default = Gradient::default();
        let g = self.graphics.gradients.get(&id).unwrap_or(&default);
        let inset = stroke.map_or(0., |(s, _)| s / 2.);
        let Some(rect) = Rect::from_ltrb(l + inset, t + inset, r - inset, b - inset) else {
            return Ok(0);
        };
        let path = match o.id {
            1 => PathBuilder::from_oval(rect),
            0 => graphics::rounded(
                [rect.left(), rect.top(), rect.right(), rect.bottom()],
                g.corners.unwrap_or([f32::from_bits(o.scalar as u32); 8]),
                true,
            ),
            _ => bail!("尚未支援此漸層形狀"),
        };
        let Some(path) = path else { return Ok(0) };
        let mix = |c: u32| (c & 0xffffff) | ((((c >> 24) * u32::from(alpha) + 127) / 255) << 24);
        let mut paint =
            display::paint(mix(g.colors.first().copied().or(o.background).unwrap_or(0)));
        if g.colors.len() > 1 {
            let stops = g
                .colors
                .iter()
                .enumerate()
                .map(|(i, &c)| {
                    let [a, r, gc, b] = mix(c).to_be_bytes();
                    let pos = g
                        .positions
                        .get(i)
                        .copied()
                        .unwrap_or(i as f32 / (g.colors.len() - 1) as f32);
                    GradientStop::new(pos, tiny_skia::Color::from_rgba8(r, gc, b, a))
                })
                .collect();
            paint.shader = match g.kind {
                0 => {
                    let dir = if g.direction == 0 {
                        "TOP_BOTTOM"
                    } else {
                        &self.obj(g.direction)?.text
                    };
                    linear(dir, [l, t, r, b], stops)?
                }
                1 => {
                    let p = Point::from_xy(l + g.center[0] * w, t + g.center[1] * h);
                    RadialGradient::new(
                        p,
                        0.,
                        p,
                        g.radius.max(0.001),
                        stops,
                        SpreadMode::Pad,
                        Transform::identity(),
                    )
                }
                _ => bail!("尚未支援此漸層類型"),
            }
            .context("無效的漸層參數")?;
        }
        self.with_canvas(canvas, |app| {
            ensure!(app.graphics.canvas == canvas, "繪製目標不符");
            let state = app.graphics.stack.last().context("畫布沒有座標系")?;
            let img = app.graphics.surface.as_mut().context("缺少畫布")?;
            let clip = state.clip.as_deref();
            img.fill_path(&path, &paint, FillRule::Winding, state.matrix, clip);
            if let Some((width, color)) = stroke {
                img.stroke_path(
                    &path,
                    &display::paint(mix(color)),
                    &Stroke {
                        width,
                        ..Default::default()
                    },
                    state.matrix,
                    clip,
                );
            }
            let pixels = img.width() as usize * img.height() as usize;
            app.pixel_budget(pixels);
            Ok(0)
        })
    }
}

fn linear(
    dir: &str,
    [l, t, r, b]: [f32; 4],
    stops: Vec<tiny_skia::GradientStop>,
) -> Result<Option<tiny_skia::Shader<'static>>> {
    use tiny_skia::{LinearGradient, Point, SpreadMode, Transform};
    let (x, y, u, v) = match dir {
        "TOP_BOTTOM" => (l, t, l, b),
        "TR_BL" => (r, t, l, b),
        "RIGHT_LEFT" => (r, t, l, t),
        "BR_TL" => (r, b, l, t),
        "BOTTOM_TOP" => (l, b, l, t),
        "BL_TR" => (l, b, r, t),
        "LEFT_RIGHT" => (l, t, r, t),
        "TL_BR" => (l, t, r, b),
        _ => bail!("無效的漸層方向"),
    };
    Ok(LinearGradient::new(
        Point::from_xy(x, y),
        Point::from_xy(u, v),
        stops,
        SpreadMode::Pad,
        Transform::identity(),
    ))
}

impl App {
    pub(super) fn xml_gradient(
        &mut self,
        tag: &xml::Tag,
        bounds: [u32; 4],
    ) -> Result<tiny_skia::Paint<'static>> {
        use tiny_skia::{Color, GradientStop, Point, RadialGradient, SpreadMode, Transform};
        let [x, y, w, h] = bounds.map(|v| v as i32 as f32);
        let mut scalar = |name: &str, default: f32| -> Result<f32> {
            let Some(attr) = tag.attrs.get(name) else {
                return Ok(default);
            };
            let a = self.resolve_attr(attr.clone())?;
            let n = match a.kind {
                4 => f32::from_bits(a.data),
                5 => f32::from_bits(Self::dimension(&a, "getDimension")?),
                6 => f32::from_bits(Self::fraction_value(a.data, w.min(h), w.min(h))),
                16 | 17 => a.data as i32 as f32,
                _ => bail!("不支援的漸層數值"),
            };
            ensure!(n.is_finite(), "漸層數值無效");
            Ok(n)
        };
        let angle = (scalar("angle", 0.)? as i32).rem_euclid(360);
        let radius = scalar("gradientRadius", 0.)?;
        let center = |key: &str| -> f32 {
            tag.attrs.get(key).map_or(0.5, |v| match v.kind {
                6 => Self::complex_scalar(v.data),
                4 => f32::from_bits(v.data),
                _ => 0.5,
            })
        };
        let (cx, cy) = (center("centerX"), center("centerY"));
        ensure!(cx.is_finite() && cy.is_finite(), "漸層中心無效");
        let offset = if cx != 0.5 { cx } else { cy };
        let mut stops = Vec::with_capacity(3);
        for (key, at) in [
            ("startColor", 0.),
            ("centerColor", offset.clamp(0., 1.)),
            ("endColor", 1.),
        ] {
            let c = if let Some(a) = tag.attrs.get(key) {
                self.drawable_color(a.clone())?
            } else if key == "centerColor" {
                continue;
            } else {
                0
            };
            let [a, r, g, b] = c.to_be_bytes();
            stops.push(GradientStop::new(at, Color::from_rgba8(r, g, b, a)));
        }
        let shader = match tag.data("type").unwrap_or(0) {
            0 => {
                ensure!(angle % 45 == 0, "線性漸層角度必須是 45 度的整數倍");
                let dir = [
                    "LEFT_RIGHT",
                    "BL_TR",
                    "BOTTOM_TOP",
                    "BR_TL",
                    "RIGHT_LEFT",
                    "TR_BL",
                    "TOP_BOTTOM",
                    "TL_BR",
                ][angle as usize / 45];
                linear(dir, [x, y, x + w, y + h], stops)?
            }
            1 => {
                let point = Point::from_xy(x + w * cx, y + h * cy);
                RadialGradient::new(
                    point,
                    0.,
                    point,
                    radius,
                    stops,
                    SpreadMode::Pad,
                    Transform::identity(),
                )
            }
            _ => bail!("尚未支援此 XML 漸層類型"),
        }
        .context("無效的 XML 漸層")?;
        Ok(tiny_skia::Paint {
            shader,
            ..Default::default()
        })
    }
}
