//! 與 linux/sharing/remote-viewer.c 共用小端序封包。畫面與命中測試共用相同的矩形。
use super::*;
use std::time::{Duration, Instant};

#[derive(Clone, Copy)]
pub(super) struct Press {
    id: u32,
    event: u32,
    origin: [u32; 2],
    pub(super) deadline: Option<Instant>,
    handled: bool,
}
use tiny_skia::{FillRule, Paint, PathBuilder, Pixmap, Rect, Transform};
use ttf_parser::{Face, OutlineBuilder};

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) struct Layer {
    id: u32,
    bounds: [u32; 4],
    parent: usize,
    direction: u32,
}

pub(super) struct Glyph(pub(super) PathBuilder);
impl OutlineBuilder for Glyph {
    fn move_to(&mut self, x: f32, y: f32) {
        self.0.move_to(x, y)
    }
    fn line_to(&mut self, x: f32, y: f32) {
        self.0.line_to(x, y)
    }
    fn quad_to(&mut self, x: f32, y: f32, u: f32, v: f32) {
        self.0.quad_to(x, y, u, v)
    }
    fn curve_to(&mut self, x: f32, y: f32, u: f32, v: f32, i: f32, j: f32) {
        self.0.cubic_to(x, y, u, v, i, j)
    }
    fn close(&mut self) {
        self.0.close()
    }
}
pub(super) fn font() -> Result<&'static [u8]> {
    static FONT: std::sync::OnceLock<Vec<u8>> = std::sync::OnceLock::new();
    let data = FONT.get_or_init(|| {
        let mut paths = vec![
            "/usr/share/fonts/agenticos/NotoSansTC-Regular.ttf",
            "/opt/agenticos/fonts/NotoSansTC-Regular.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/System/Library/Fonts/STHeiti Light.ttc",
            "/System/Library/Fonts/Supplemental/Arial.ttf",
        ];
        if cfg!(debug_assertions) {
            paths.push("assets/fonts/noto/NotoSansTC.ttf")
        }
        paths
            .iter()
            .find_map(|p| std::fs::read(p).ok())
            .unwrap_or_default()
    });
    ensure!(!data.is_empty(), "找不到桌面字型");
    Ok(data)
}
pub(super) fn paint(color: u32) -> Paint<'static> {
    let mut p = Paint::default();
    let [a, r, g, b] = color.to_be_bytes();
    p.set_color_rgba8(r, g, b, a);
    p
}
fn fill(img: &mut Pixmap, [x, y, w, h]: [u32; 4], color: u32) {
    if let Some(rect) = Rect::from_xywh(x as i32 as f32, y as i32 as f32, w as f32, h as f32) {
        img.fill_rect(rect, &paint(color), Transform::identity(), None)
    }
}
fn outline(img: &mut Pixmap, [x, y, w, h]: [u32; 4], width: u32, color: u32) {
    let line = width.min(w / 2).min(h / 2);
    if line == 0 {
        return;
    }
    for rect in [
        [x, y, w, line],
        [x, y + h - line, w, line],
        [x, y + line, line, h - line * 2],
        [x + w - line, y + line, line, h - line * 2],
    ] {
        fill(img, rect, color);
    }
}
fn label(img: &mut Pixmap, [x, y, w, h]: [u32; 4], text: &str, color: u32) -> Result<()> {
    if w < 4 || h < 4 || text.is_empty() {
        return Ok(());
    }
    let face = Face::parse(font()?, 0).map_err(|_| anyhow::anyhow!("字型無效"))?;
    let glyphs = text
        .chars()
        .take(160)
        .filter_map(|c| face.glyph_index(c))
        .collect::<Vec<_>>();
    let advance = |id| face.glyph_hor_advance(id).unwrap_or(0) as f32;
    let width = glyphs.iter().copied().map(advance).sum::<f32>();
    let scale = (24.0f32.min(h as f32 * 0.65) / face.units_per_em() as f32)
        .min(w as f32 * 0.94 / width.max(1.));
    let mut left = x as f32 + (w as f32 - width * scale) / 2.;
    let base = (y + h / 2) as f32 + scale * face.units_per_em() as f32 * 0.34;
    for id in glyphs {
        let mut g = Glyph(PathBuilder::new());
        if face.outline_glyph(id, &mut g).is_some()
            && let Some(path) = g.0.finish()
        {
            img.fill_path(
                &path,
                &paint(color),
                FillRule::Winding,
                Transform::from_row(scale, 0., 0., -scale, left, base),
                None,
            )
        }
        left += scale * advance(id);
    }
    Ok(())
}
impl App {
    fn drawable(
        &mut self,
        img: &mut Pixmap,
        id: u32,
        bounds: [u32; 4],
        depth: usize,
        state: u32,
        scale: &str,
    ) -> Result<()> {
        ensure!(depth < 6, "圖層過深");
        let attr = self.resource(id)?;
        if (28..=31).contains(&attr.kind) {
            fill(img, bounds, attr.data);
            return Ok(());
        }
        let name = attr.text.context("缺少圖像")?;
        let data = if self.graphics.bitmap_ids.contains_key(&id) {
            vec![]
        } else {
            self.file(&name)?
        };
        if name.ends_with(".xml") {
            let mut layers: Vec<xml::Tag> = vec![];
            let mut vector = vec![];
            let mut selector = false;
            let mut shape = false;
            let mut colorless = false;
            let mut corners = None;
            let mut selected = false;
            let mut take = true;
            let v = &self.objects[state as usize];
            xml::walk(&data, |t| {
                if t.depth == 1 {
                    selector = t.name == "selector";
                    shape = t.name == "shape";
                    colorless = shape;
                } else if shape {
                    // 僅指定大小、內距或圓角的形狀沒有可見像素。未支援的填色仍需報錯。
                    colorless &= matches!(t.name.as_str(), "size" | "padding" | "corners");
                    if t.name == "corners" {
                        corners = Some(t);
                        return Some(());
                    }
                }
                if selector && t.depth == 2 {
                    take = !selected
                        && t.attrs.iter().all(|(name, value)| {
                            let actual = match name.as_str() {
                                "state_checked" => v.checked,
                                "state_enabled" => !v.disabled,
                                "state_focused" => self.focus == state && state != 0,
                                "state_selected" => v.selected,
                                "state_pressed" => v.pressed,
                                "state_window_focused" => true,
                                _ => return !name.starts_with("state_"),
                            };
                            actual == (value.data != 0)
                        });
                    selected |= take;
                }
                if !take {
                    return Some(());
                }
                if (t.depth == 1 && t.name == "vector") || !vector.is_empty() {
                    if vector.len() >= 1024 {
                        return None;
                    }
                    vector.push(t);
                    return Some(());
                }
                if matches!(
                    t.name.as_str(),
                    "solid"
                        | "gradient"
                        | "stroke"
                        | "background"
                        | "foreground"
                        | "item"
                        | "animated-vector"
                ) {
                    if layers.len() >= 32 {
                        return None;
                    }
                    layers.push(t)
                }
                Some(())
            })
            .context("無效的 XML 圖像")?;
            if !vector.is_empty() {
                return self.vector(img, bounds, &vector, state);
            }
            if colorless {
                return Ok(());
            }
            let mut radii = [0.; 8];
            if let Some(tag) = corners {
                for (i, key) in [
                    "topLeftRadius",
                    "topRightRadius",
                    "bottomRightRadius",
                    "bottomLeftRadius",
                ]
                .iter()
                .enumerate()
                {
                    if let Some(radius) = tag.attrs.get(*key).or_else(|| tag.attrs.get("radius")) {
                        let dim = self.resolve_attr(radius.clone())?;
                        let px = f32::from_bits(Self::dimension(&dim, "getDimension")?);
                        radii[i * 2..i * 2 + 2].fill(px.max(0.));
                    }
                }
            }
            let mut painted = false;
            for layer in layers {
                if layer.name == "gradient" {
                    let fill = self.xml_gradient(&layer, bounds)?;
                    let [x, y, w, h] = bounds.map(|v| v as i32 as f32);
                    if let Some(path) = graphics::rounded([x, y, x + w, y + h], radii, true) {
                        img.fill_path(&path, &fill, FillRule::Winding, Transform::identity(), None);
                    }
                    painted = true;
                } else if layer.name == "solid"
                    && let Some(color) = layer.attrs.get("color")
                {
                    let color = self.drawable_color(color.clone())?;
                    let [x, y, w, h] = bounds.map(|n| n as f32);
                    if radii.iter().any(|&n| n > 0.)
                        && let Some(path) = graphics::rounded([x, y, x + w, y + h], radii, true)
                    {
                        img.fill_path(
                            &path,
                            &paint(color),
                            FillRule::Winding,
                            Transform::identity(),
                            None,
                        );
                    } else {
                        fill(img, bounds, color);
                    }
                    painted = true;
                } else if layer.name == "stroke"
                    && let Some(color) = layer.attrs.get("color")
                    && let Some(width) = layer.attrs.get("width")
                {
                    let px = Self::dimension(
                        &self.resolve_attr(width.clone())?,
                        "getDimensionPixelSize",
                    )?;
                    outline(img, bounds, px, self.drawable_color(color.clone())?);
                    painted = true;
                } else if let Some(v) = layer.data("drawable") {
                    let [x, y, w, h] = bounds;
                    let dim = |name: &str, max: u32| {
                        layer
                            .attrs
                            .get(name)
                            .filter(|a| a.kind == 5 && a.data & 0xf <= 2)
                            .map_or(max, |a| {
                                let unit = [1., 1. / 128., 1. / 32768., 1. / 8388608.]
                                    [(a.data >> 4 & 3) as usize];
                                (((a.data as i32 >> 8) as f32 * unit).round() as u32).min(max)
                            })
                    };
                    let (dw, dh) = (dim("width", w), dim("height", h));
                    let g = layer.data("gravity").unwrap_or(0);
                    let dx = match g & 7 {
                        1 => (w - dw) / 2,
                        5 => w - dw,
                        _ => 0,
                    };
                    let dy = match g & 0x70 {
                        0x10 => (h - dh) / 2,
                        0x50 => h - dh,
                        _ => 0,
                    };
                    self.drawable(img, v, [x + dx, y + dy, dw, dh], depth + 1, state, scale)?;
                    painted = true;
                }
            }
            ensure!(painted, "不支援的 XML 圖像 {name} ({id:#x})");
        } else {
            let bitmap = self.cache_bitmap(id, &data)?;
            self.draw_bitmap_image(img, bitmap, bounds, scale)?;
        }
        Ok(())
    }
    pub(super) fn paint_tinted_image(
        &mut self,
        id: u32,
        img: &mut Pixmap,
        drawable: u32,
        image: u32,
        area: [u32; 4],
        scale: &str,
        compound: bool,
    ) -> Result<()> {
        let [x, y, w, h] = area;
        let v = self.obj(id)?;
        let (mut tint, mut list, mut mode) = if compound {
            (None, v.icons.tint, v.icons.mode)
        } else {
            (v.tint, v.tint_list, v.tint_mode)
        };
        let mut filter = if compound { 0 } else { v.color_filter };
        let mut alpha = 255;
        let mut mirror = false;
        for d in [drawable, self.selected_drawable(drawable)?] {
            if d == 0 {
                continue;
            }
            let value = self.obj(d)?;
            alpha = alpha.min(value.drawable_alpha.unwrap_or(255));
            mirror |= value.mirror_rtl && value.drawable_dir == 1;
            if filter == 0 {
                filter = value.color_filter;
            }
            if tint.is_none() && list == 0 {
                tint = value.tint;
                list = value.tint_list;
                mode = value.tint_mode;
            }
        }
        // 明確濾鏡優先，清除後恢復原本的著色與狀態清單。
        if filter != 0 {
            let f = self.obj(filter)?;
            tint = Some(f.scalar as u32);
            mode = f.listener;
        }
        if list != 0 && tint.is_none() {
            let states = self.drawable_states(id)?;
            let colors = self.obj(list)?;
            tint = if let Some(n) = self.state_match(list, &states)? {
                Some(colors.items[2 * n + 1])
            } else {
                colors.background
            };
        }
        if (mirror || tint.is_some() || alpha < 255) && w > 0 && h > 0 {
            ensure!(w <= self.width && h <= self.height, "著色範圍過大");
            let mut mask = Pixmap::new(w, h).context("圖像尺寸無效")?;
            self.paint_image(&mut mask, drawable, image, [0, 0, w, h], scale)?;
            if mirror {
                for row in mask.pixels_mut().chunks_exact_mut(w as usize) {
                    row.reverse();
                }
            }
            if filter != 0 {
                self.tint(filter)?.apply(&mut mask);
            } else if let Some(color) = tint {
                let mut brush = paint(color);
                brush.blend_mode = self.tint_mode(mode)?;
                mask.fill_rect(
                    Rect::from_xywh(0., 0., w as f32, h as f32).unwrap(),
                    &brush,
                    Transform::identity(),
                    None,
                );
            }
            img.draw_pixmap(
                x as i32,
                y as i32,
                mask.as_ref(),
                &tiny_skia::PixmapPaint {
                    opacity: f32::from(alpha) / 255.,
                    ..Default::default()
                },
                Transform::identity(),
                None,
            );
        } else {
            self.paint_image(img, drawable, image, area, scale)?;
        }
        Ok(())
    }
    fn paint_image(
        &mut self,
        img: &mut Pixmap,
        drawable: u32,
        image: u32,
        area: [u32; 4],
        scale: &str,
    ) -> Result<()> {
        let current = self.selected_drawable(drawable)?;
        if current == 0 && drawable != 0 {
            return Ok(());
        }
        let image = if current != drawable {
            self.obj(current)?.image
        } else {
            image
        };
        let drawable = current;
        if drawable != 0 && self.obj(drawable)?.ty == "Landroid/graphics/drawable/RippleDrawable;" {
            let ripple = self.obj(drawable)?;
            let (content, overlay) = (ripple.listener, ripple.color.filter(|_| ripple.pressed));
            if content != 0 && !self.obj(content)?.hidden {
                ensure!(self.platform_depth < 32, "漣漪圖層巢狀過深");
                self.platform_depth += 1;
                let result = self.paint_image(
                    img,
                    content,
                    self.objects[content as usize].image,
                    area,
                    scale,
                );
                self.platform_depth -= 1;
                result?;
            }
            if let Some(color) = overlay {
                fill(img, area, color);
            }
        } else if drawable != 0
            && self.obj(drawable)?.ty == "Landroid/graphics/drawable/BitmapDrawable;"
        {
            let bmp = self.obj(drawable)?.listener;
            if bmp != 0 {
                self.draw_bitmap_image(img, bmp, area, scale)?;
            }
        } else if drawable != 0
            && let Some(color) = self.obj(drawable)?.background
        {
            fill(img, area, color);
        } else if image != 0 {
            self.drawable(img, image, area, 0, drawable, scale)?
        } else if drawable != 0 {
            if shapes::supported(&self.obj(drawable)?.ty)
                || self.graphics.layers.contains_key(&drawable)
                || self.obj(drawable)?.ty == gradient::TY
                || !Self::platform(&self.obj(drawable)?.ty)
            {
                return self.draw_custom_image(drawable, img, area);
            }
            bail!("尚未支援此 Drawable 繪製 {}", self.obj(drawable)?.ty)
        }

        Ok(())
    }
    fn draw_bitmap_image(
        &self,
        img: &mut Pixmap,
        bitmap: u32,
        bounds: [u32; 4],
        scale: &str,
    ) -> Result<()> {
        let pix = self.graphics.bitmaps.get(&bitmap).context("無效的圖片")?;
        scaled_bitmap(img, pix, bounds, scale)
    }
    // 圖示、投放等自訂 View 也常以 Button 命名。藍底與文字內距只適用於一般按鈕。
    fn text_button(&mut self, id: u32) -> Result<bool> {
        Ok(self.is_type(id, "Landroid/widget/Button;")?
            && !self.is_type(id, "Landroid/widget/CompoundButton;")?)
    }
    fn layout(
        &mut self,
        layers: &mut Vec<Layer>,
        id: u32,
        bounds: [u32; 4],
        parent: usize,
        depth: usize,
    ) -> Result<()> {
        let index = layers.len();
        ensure!(index < 1024 && depth < 48, "畫面過大或循環");
        let [x, y, w, h] = bounds;
        let v = self.obj(id)?;
        if v.hidden || w == 0 || h == 0 {
            return Ok(());
        }
        let button = self.text_button(id)?;
        let v = self.view_mut(id)?;
        v.draw_order = index as u32;
        v.bounds = if button {
            let bw = w.saturating_sub(20).min(410);
            let bh = h.saturating_sub(6).min(56);
            [
                x.wrapping_add((w - bw) / 2),
                y.wrapping_add((h - bh) / 2),
                bw,
                bh,
            ]
        } else {
            bounds
        };
        // 深度優先走訪時已知父層方向，避免為每個子檢視搜尋整個物件表。
        let direction = match v.layout_direction.unwrap_or(2) {
            1 => 1,
            2 => layers.get(parent).map_or(0, |layer| layer.direction),
            _ => 0,
        };
        layers.push(Layer {
            id,
            bounds,
            parent,
            direction,
        });
        let horizontal = v.horizontal;
        let fill_axis = v.viewport_axis;
        let children = v.children.clone();
        let padding = self.padding_for(id, direction)?;
        let frame = !children.is_empty() && self.is_type(id, "Landroid/widget/FrameLayout;")?;
        let visible = children
            .into_iter()
            .filter(|&i| self.obj(i).is_ok_and(|v| !v.hidden || v.invisible))
            .collect::<Vec<_>>();
        let n = visible.len() as u32;
        // 自訂容器的覆蓋層可在 onLayout 前完成量測。若雙軸均指定 MATCH_PARENT
        // 且量測與父層相同，保留全幅尺寸，明確的 layout() 座標仍優先。
        let linear = n > 1 && !frame && self.is_type(id, "Landroid/widget/LinearLayout;")?;
        let axis = usize::from(!horizontal);
        let spans = if linear {
            self.weighted_spans(&visible, axis, bounds[axis + 2], padding, direction == 1)?
        } else {
            None
        };
        let relative =
            if n > 0 && !frame && !linear && self.is_type(id, "Landroid/widget/RelativeLayout;")? {
                Some(self.relative_bounds(id, bounds, padding, direction == 1)?)
            } else {
                None
            };
        let stacked = n > 1 && !frame && !linear;
        for (i, child) in visible.into_iter().enumerate() {
            let i = i as u32;
            let mut rect = if let Some([left, top, width, height]) = self.obj(child)?.layout_rect {
                [x.wrapping_add(left), y.wrapping_add(top), width, height]
            } else if let Some(rect) = relative.as_ref().and_then(|m| m.get(&child)) {
                *rect
            } else if frame || (stacked && self.measured_to_fill(child, [w, h])?) {
                self.measure_wrapped(id, child, w, h)?;
                self.frame_child_bounds(direction, child, bounds, padding)?
            } else if let Some(spans) = &spans {
                let [pos, length] = spans[i as usize];
                let mut child_bounds = bounds;
                child_bounds[axis] = bounds[axis].wrapping_add(pos);
                child_bounds[axis + 2] = length;
                ensure!(
                    child_bounds[2].saturating_mul(child_bounds[3]) <= 4194304,
                    "線性子檢視過大"
                );
                child_bounds
            } else if horizontal {
                [x.wrapping_add(w * i / n), y, w * (i + 1) / n - w * i / n, h]
            } else {
                [x, y.wrapping_add(h * i / n), w, h * (i + 1) / n - h * i / n]
            };
            if let Some(axis) = fill_axis
                && n == 1
            {
                let required = bounds[axis + 2]
                    .saturating_sub(padding[axis])
                    .saturating_sub(padding[axis + 2]);
                if self.obj(child)?.layout_rect.is_none() {
                    rect[axis] = bounds[axis].wrapping_add(padding[axis].min(bounds[axis + 2]));
                    rect[axis + 2] = required;
                } else {
                    rect[axis + 2] = rect[axis + 2].max(required);
                }
            }
            self.layout(layers, child, rect, index, depth + 1)?
        }
        // 被移除的轉場子樹保留最後一次相對座標，不再參與其餘子檢視的量測與觸控。
        for child in self.obj(id)?.transitioning.clone().into_iter().rev() {
            if self.obj(id)?.children.contains(&child) {
                continue;
            }
            let [l, t, r, b] = self.obj(child)?.last_layout;
            let rect = [
                x.wrapping_add(l),
                y.wrapping_add(t),
                r.wrapping_sub(l),
                b.wrapping_sub(t),
            ];
            let first = layers.len();
            self.layout(layers, child, rect, index, depth + 1)?;
            for item in &layers[first..] {
                self.view_mut(item.id)?.disappearing = true;
            }
        }
        Ok(())
    }
    fn position_layers(&mut self, layers: &mut [Layer]) -> Result<()> {
        // Android 的 translation 在量測和 layout 之後生效，並且作用於整棵子樹。
        // 保留原始 bounds 供 getLeft 等 API 使用，畫面、觸控和裁切共用最終偏移。
        for i in 0..layers.len() {
            let layer = layers[i];
            let parent = if i == 0 {
                [0; 2]
            } else {
                self.obj(layers[layer.parent].id)?.screen_offset
            };
            let local = self.view_offset(layer.id);
            let shift = [parent[0] + local[0], parent[1] + local[1]];
            self.view_mut(layer.id)?.screen_offset = shift;
            for (x, dx) in layers[i].bounds.iter_mut().zip(shift) {
                *x = x.wrapping_add_signed(dx);
            }
        }
        Ok(())
    }
    fn draw_layer(
        &mut self,
        img: &mut Pixmap,
        layer: Layer,
        background: u32,
        fallback: bool,
    ) -> Result<()> {
        let Layer { id, bounds, .. } = layer;
        let [x, y, w, h] = bounds;
        let mut area = self.obj(id)?.screen_bounds();
        // 負座標常見於滑動與尚未展開的側欄。子檢視保留完整尺寸，
        // 內建元件在局部座標繪製，再以帶符號原點裁切到桌面。
        if (x as i32) < 0 || (y as i32) < 0 {
            if (x as i32) + w as i32 > 0 && (y as i32) + h as i32 > 0 {
                let cost = w as usize * h as usize * 4;
                self.charge(cost)?;
                let mut tile = Pixmap::new(w, h).context("無法建立局部畫布")?;
                area[0] = area[0].wrapping_sub(x);
                area[1] = area[1].wrapping_sub(y);
                let result =
                    self.paint_widget(&mut tile, id, [0, 0, w, h], area, background, fallback);
                self.allocated -= cost;
                result?;
                img.draw_pixmap(
                    x as i32,
                    y as i32,
                    tile.as_ref(),
                    &Default::default(),
                    Transform::identity(),
                    None,
                );
            }
        } else {
            self.paint_widget(img, id, bounds, area, background, fallback)?;
        }
        if !self.graphics.holders.get(&id).is_some_and(|h| h.on_top) {
            self.draw_surface(id, img, bounds);
        }
        self.draw_view(id, img)
    }
    pub(super) fn paint_widget(
        &mut self,
        img: &mut Pixmap,
        id: u32,
        bounds: [u32; 4],
        area: [u32; 4],
        background: u32,
        fallback: bool,
    ) -> Result<()> {
        let [x, y, w, h] = bounds;
        let res = self.obj(id)?.background_res;
        let backdrop = self.obj(id)?.backdrop;
        // 自訂 Drawable 若繼承系統實作，仍由下方的資源或顏色路徑繪製。
        let custom = backdrop != 0
            && !Self::platform(&self.obj(backdrop)?.ty)
            && self.resolve(&mut Member::new(
                &self.obj(backdrop)?.ty,
                "draw",
                "(Landroid/graphics/Canvas;)V",
            ))?;
        if backdrop != 0
            && (custom
                || self.graphics.layers.contains_key(&backdrop)
                || shapes::supported(&self.obj(backdrop)?.ty)
                || self.graphics.gradients.contains_key(&backdrop)
                    && self.obj(backdrop)?.background.is_none())
            && !self.obj(backdrop)?.hidden
        {
            self.paint_tinted_image(backdrop, img, backdrop, 0, bounds, "FIT_XY", false)?;
        }
        let recolored = backdrop != 0 && self.obj(backdrop)?.background.is_some();
        if res != 0 && !recolored {
            self.drawable(img, res, area, 0, id, "FIT_CENTER")?;
        }
        let method = self.obj(id)?.transformation;
        let transformed = if method == 0 {
            None
        } else {
            let text = self.string(&self.obj(id)?.text.clone())?;
            let callback = Member::new(
                "Landroid/text/method/TransformationMethod;",
                "getTransformation",
                "(Ljava/lang/CharSequence;Landroid/view/View;)Ljava/lang/CharSequence;",
            );
            let shown = self.invoke(&callback, &[method, text, id], 0x72)? as u32;
            Some(if shown == 0 {
                String::new()
            } else {
                self.obj(shown)?.text.clone()
            })
        };
        let text_color = self.text_color_for_state(id, false)?;
        let text_hint_color = self.text_color_for_state(id, true)?;
        let button = self.text_button(id)?;
        let v = self.obj(id)?;
        if v.background.is_some() || recolored {
            fill(img, bounds, background)
        }
        if v.backdrop != 0 {
            let drawable = self.obj(v.backdrop)?;
            if drawable.ty == "Landroid/graphics/drawable/GradientDrawable;"
                && let [thickness, color] = drawable.items.as_slice()
            {
                outline(img, bounds, *thickness, *color);
            }
        }
        let mut text = transformed.unwrap_or_else(|| v.text.clone());
        if !text.is_empty()
            && !v.fields.is_empty()
            && v.fields
                .get(&Member::new("Landroid/widget/TextView;", "AllCaps", "Z"))
                == Some(&1)
        {
            text = text.to_uppercase();
        }
        if button && res == 0 && v.backdrop == 0 && v.background.is_none() {
            fill(img, area, 0xff2258bb);
        }
        let [_, r, g, b] = background.to_be_bytes();
        let dark = r as u32 * 3 + g as u32 * 6 + (b as u32) < 1280;
        let color = text_color.unwrap_or(if button || dark {
            0xffffffff
        } else {
            0xff182238
        });
        let color = if text.is_empty() && !v.hint.is_empty() {
            text = v.hint.clone();
            text_hint_color.unwrap_or(0xff777777)
        } else {
            color
        };
        if v.is_toggle() {
            text = format!("{} {text}", if v.checked { "[x]" } else { "[ ]" });
        }
        // 只有桌面預設底色時才替淺色文字補上底色，不覆蓋 APK 指定的背景。
        if matches!(
            v.ty.as_str(),
            "Landroid/widget/EditText;" | "Landroid/widget/TextView;"
        ) && fallback
            && v.color.is_some()
            && (!text.is_empty() || v.ty == "Landroid/widget/EditText;")
        {
            let [_, r, g, b] = color.to_be_bytes();
            let light = r as u32 * 3 + g as u32 * 6 + b as u32 >= 1280;
            if light != dark {
                fill(img, area, if light { 0xff20232a } else { 0xfff7f8fc });
            }
        }
        let image = v.image;
        let scale = constants::enum_order("Landroid/widget/ImageView$ScaleType;").unwrap()
            [v.image_scale.unwrap_or(3) as usize];
        let drawable = v.image_object;
        let list = if v.ty == "Landroid/widget/ListView;" {
            v.listener
        } else {
            0
        };
        if (v.is_editor() && fallback && v.backdrop == 0 && res == 0)
            || v.ty == "Landroid/widget/NumberPicker;"
        {
            fill(
                img,
                [x, y + h.saturating_sub(2), w, 2],
                if self.focus == id {
                    0xff2258bb
                } else {
                    0xff9caabc
                },
            );
        }
        if list != 0 {
            let mut rows = vec![];
            for &id in self.obj(list)?.items.iter().rev().take(8) {
                rows.push(self.obj(id)?.text.clone())
            }
            text = rows.join("   ");
            self.obj_mut(id)?.text = text.clone();
        }
        if drawable != 0 || image != 0 {
            let ty = self.obj(id)?.ty.clone();
            let mut key = Member::new(&ty, "onDraw", "(Landroid/graphics/Canvas;)V");
            // 覆寫 onDraw 的元件自行決定是否及何時呼叫父類別，不能預先重複填圖。
            if Self::platform(&ty) || !self.resolve(&mut key)? || !self.image_widget(id)? {
                self.paint_tinted_image(id, img, drawable, image, area, scale, false)?;
            }
        }
        let mut text_area = area;
        if self.obj(id)?.icons.drawables != [0; 4] {
            let icons = self.icons_for(id, false)?;
            let mut inset = self.resolved_padding(id)?;
            for n in [0, 2, 1, 3] {
                let d = icons.drawables[n];
                if d == 0 {
                    continue;
                }
                let [iw, ih] = icons.sizes[n];
                let (l, t) = (inset[0].min(w), inset[1].min(h));
                let (width, height) = (
                    w.saturating_sub(l).saturating_sub(inset[2]),
                    h.saturating_sub(t).saturating_sub(inset[3]),
                );
                let (dw, dh) = (iw.min(width), ih.min(height));
                if dw > 0 && dh > 0 {
                    let dx = match n {
                        0 => 0,
                        2 => width - dw,
                        _ => (width - dw) / 2,
                    };
                    let dy = match n {
                        1 => 0,
                        3 => height - dh,
                        _ => (height - dh) / 2,
                    };
                    let bounds = [x + l + dx, y + t + dy, dw, dh];
                    let resource = self.obj(d)?.image;
                    self.paint_tinted_image(id, img, d, resource, bounds, "FIT_XY", true)?;
                }
                inset[n] = inset[n]
                    .saturating_add(icons.sizes[n][n % 2])
                    .saturating_add_signed(icons.gap);
            }
            text_area = [
                x + inset[0].min(w),
                y + inset[1].min(h),
                w.saturating_sub(inset[0]).saturating_sub(inset[2]),
                h.saturating_sub(inset[1]).saturating_sub(inset[3]),
            ];
        }
        let mut pen = self.obj(id)?.text_paint;
        if pen == 0
            && (!self.obj(id)?.spans.is_empty()
                || self.obj(id)?.line_spacing.is_some()
                || (!text.is_empty() && self.text_mode(id, true)? != 1)
                || text.contains('\n'))
        {
            pen = self.view_paint(id)?;
        }
        if pen == 0 {
            label(img, text_area, &text, color)?
        } else {
            self.paint_label(id, pen, img, text_area, &text, color)?
        }
        Ok(())
    }
    pub(super) fn notify_system_ui(&mut self, id: u32, flags: u32) -> Result<()> {
        let listener = self.obj(id)?.ui_listener;
        if listener != 0 {
            let key = Member::new(
                "Landroid/view/View$OnSystemUiVisibilityChangeListener;",
                "onSystemUiVisibilityChange",
                "(I)V",
            );
            self.invoke(&key, &[listener, flags & 0x3ff7], 0x72)?;
        }
        Ok(())
    }
    // 已掛上的容器會在 addView 返回前通知子樹。移除時從末端解除，
    // 還在轉場清單裡的子樹則等 endViewTransition。
    pub(super) fn sync_child_window(&mut self, child: u32, attached: bool) -> Result<()> {
        if self.obj(child)?.attached == attached {
            return Ok(());
        }
        let mut stack = vec![child];
        let mut seen = std::collections::HashSet::new();
        let mut nodes = Vec::new();
        while let Some(id) = stack.pop() {
            if !seen.insert(id) {
                continue;
            }
            ensure!(seen.len() <= 2048, "控制項過多");
            let v = self.obj(id)?;
            nodes.push(id);
            stack.extend(v.transitioning.iter().copied());
            stack.extend(v.children.iter().rev().copied());
        }
        if attached {
            for id in nodes {
                if self.obj(id)?.attached {
                    continue;
                }
                if id != child {
                    let p = self.view_parent(id);
                    if p == 0 || !self.obj(p)?.attached {
                        continue;
                    }
                }
                if !self.attached_views.contains(&id) {
                    ensure!(self.attached_views.len() < 2048, "控制項過多");
                    self.attached_views.push(id);
                }
                self.notify_attached(id, true)?;
            }
        } else {
            self.attached_views.retain(|i| !seen.contains(i));
            for id in nodes.into_iter().rev() {
                if self.obj(id)?.attached {
                    self.notify_attached(id, false)?;
                }
            }
        }
        Ok(())
    }
    fn attach_views(&mut self) -> Result<()> {
        // 以畫面樹的順序掛接，解除時子控制項先離開。
        let mut now = std::collections::HashSet::new();
        let mut order = Vec::new();
        let mut stack = vec![self.root];
        if self.decor != 0 {
            stack.push(self.decor)
        }
        while let Some(id) = stack.pop() {
            if id == 0 || !now.insert(id) {
                continue;
            }
            ensure!(now.len() <= 2048, "控制項過多");
            self.refresh_rows(id)?;
            order.push(id);
            stack.extend(self.obj(id)?.transitioning.iter().copied());
            stack.extend(self.obj(id)?.children.iter().rev().copied());
        }
        let prev = std::mem::replace(&mut self.attached_views, order);
        for id in prev.into_iter().rev().filter(|id| !now.contains(id)) {
            self.notify_attached(id, false)?;
        }
        for id in self.attached_views.clone() {
            if !self.obj(id)?.attached && self.attached_views.contains(&id) {
                self.notify_attached(id, true)?;
            }
        }
        let mut flags = 0;
        for &id in &self.attached_views {
            let v = self.obj(id)?;
            if !v.hidden {
                flags |= v.ui;
            }
        }
        let mut changed = vec![];
        for id in self.attached_views.clone() {
            if self.obj(id)?.window_ui != flags {
                self.view_mut(id)?.window_ui = flags;
                changed.push(id);
            }
        }
        for id in changed {
            self.lifecycle(
                id,
                "onWindowSystemUiVisibilityChanged",
                "(I)V",
                &[id, flags],
            )?;
            self.notify_system_ui(id, flags)?;
        }
        Ok(())
    }
    pub(super) fn notify_layout(
        &mut self,
        id: u32,
        edges: [u32; 4],
        requested: bool,
    ) -> Result<()> {
        let v = self.view_mut(id)?;
        let old = std::mem::replace(&mut v.last_layout, edges);
        if old == edges && !requested || v.layout_listeners.is_empty() {
            return Ok(());
        }
        let listeners = v.layout_listeners.clone();
        let key = Member::new(
            "Landroid/view/View$OnLayoutChangeListener;",
            "onLayoutChange",
            "(Landroid/view/View;IIIIIIII)V",
        );
        let [l, t, r, b] = edges;
        let [pl, pt, pr, pb] = old;
        for callback in listeners {
            self.invoke(&key, &[callback, id, l, t, r, b, pl, pt, pr, pb], 0x72)?;
        }
        Ok(())
    }
    pub(super) fn notify_attached(&mut self, id: u32, attached: bool) -> Result<()> {
        if attached {
            self.merge_observer(id)?;
        } else {
            self.detach_surface(id)?;
        }
        self.view_mut(id)?.attached = attached;
        let (method, event) = if attached {
            ("onAttachedToWindow", "onViewAttachedToWindow")
        } else {
            ("onDetachedFromWindow", "onViewDetachedFromWindow")
        };
        if !Self::platform(&self.obj(id)?.ty) {
            if attached {
                let ty = self.obj(id)?.ty.clone();
                let mut custom = false;
                for op in ["dispatchTouchEvent", "onTouchEvent"] {
                    custom |=
                        self.resolve(&mut Member::new(&ty, op, "(Landroid/view/MotionEvent;)Z"))?;
                }
                self.view_mut(id)?.custom_touch = custom;
                self.view_mut(id)?.custom_editor = self.is_type(id, "Landroid/widget/EditText;")?;
            }
            self.lifecycle(id, method, "()V", &[id])?;
        }
        let key = Member::new(
            "Landroid/view/View$OnAttachStateChangeListener;",
            event,
            "(Landroid/view/View;)V",
        );
        for listener in self.obj(id)?.attach_listeners.clone() {
            self.invoke(&key, &[listener, id], 0x72)?;
        }
        Ok(())
    }
    fn render(&mut self) -> Result<Option<Pixmap>> {
        self.graphics.drawing_time = self.api_wide(
            &Member::new("Landroid/os/SystemClock;", "uptimeMillis", "()J"),
            &[],
        )?;
        let mut layers = Vec::new();
        let bounds = [0, 0, self.width, self.height];
        // onPreDraw 可取消當次繪製。下一輪重新配置，限制連續取消次數。
        let mut relayout_only = false;
        for attempt in 0..8 {
            self.change_screen()?;
            if self.navigation.finished {
                return Ok(None);
            }
            self.attach_views()?;
            // 同一幀重算位置時不可再次消耗下一批背景工作或動畫回呼。
            if !std::mem::take(&mut relayout_only) {
                self.fire_long_press(Instant::now())?;
                // 本輪才由用戶端繫結的服務，在下一輪取得自己的排程時段。
                self.run_services()?;
                self.idle()?;
                self.frame_callbacks()?;
            }
            if self.change_screen()? {
                if self.navigation.finished {
                    return Ok(None);
                }
                ensure!(attempt < 7, "回呼持續切換畫面");
                continue;
            }
            ensure!(self.root != 0 && self.calls > 0, "Activity 未建立畫面");
            for &id in &self.view_ids {
                if let Some(v) = self.objects[id as usize].view.as_mut() {
                    v.bounds = [0; 4];
                    v.disappearing = false;
                }
            }
            if self.decor != 0 {
                self.view_mut(self.decor)?.bounds = bounds;
            }
            self.layout_dirty = false;
            layers.clear();
            self.layout(&mut layers, self.root, bounds, 0, 0)?;
            // 掛接回呼可同步新增子檢視。每一層都收到 onAttachedToWindow 才能送出首幀。
            if layers
                .iter()
                .any(|layer| !self.objects[layer.id as usize].attached)
            {
                ensure!(attempt < 7, "畫面樹在掛接時持續變更");
                continue;
            }
            // onLayout 可在同一輪配置多個獨立分支。位置已過期的子樹留待下一輪，
            // 其他同層容器仍能完成配置，重試次數不隨同層檢視數量增長。
            self.repositioned.clear();
            let mut stale = vec![false; layers.len()];
            for (index, layer) in layers.iter().enumerate() {
                if stale[layer.parent] || self.repositioned.contains(&layer.id) {
                    stale[index] = true;
                    continue;
                }
                let v = self.view_mut(layer.id)?;
                let listener = v.insets_listener;
                if std::mem::take(&mut v.insets_pending) && listener != 0 {
                    if self.insets == 0 {
                        self.insets = self.new_insets([0; 4], false)?;
                    }
                    let key = Member::new(
                        "Landroid/view/View$OnApplyWindowInsetsListener;",
                        "onApplyWindowInsets",
                        "(Landroid/view/View;Landroid/view/WindowInsets;)Landroid/view/WindowInsets;",
                    );
                    self.invoke(&key, &[listener, layer.id, self.insets], 0x72)?;
                }
                let v = self.obj(layer.id)?;
                let [_, _, w, h] = v.bounds;
                let [old_w, old_h] = v.last_size;
                let custom = !Self::platform(&v.ty);
                let changed = [w, h] != [old_w, old_h];
                let [px, py, _, _] = if layer.id == self.root {
                    [0; 4]
                } else {
                    layers[layer.parent].bounds
                };
                let x = v.bounds[0].wrapping_sub(px);
                let y = v.bounds[1].wrapping_sub(py);
                let edges = [x, y, x.wrapping_add(w), y.wrapping_add(h)];
                let requested = v.layout_requested;
                let moved = v.last_layout != edges;
                let relayout = changed || requested || moved;
                let v = self.view_mut(layer.id)?;
                v.layout_requested = false;
                v.last_size = [w, h];
                // 父容器已按原始 MeasureSpec 量測時，保留該次結果，避免改用
                // EXACTLY 使可縮放的選單或橫列在 onLayout 前切換量測模式。
                let measured = std::mem::take(&mut v.measured_by_parent)
                    && v.measured
                        .is_some_and(|size| size.map(|n| n & 0xffffff) == [w, h]);
                if custom && relayout && !measured {
                    self.resolve_child_direction(layer.id)?;
                    self.lifecycle(
                        layer.id,
                        "onMeasure",
                        "(II)V",
                        &[layer.id, w | 0x40000000, h | 0x40000000],
                    )?;
                }
                self.in_layout = true;
                let result = (|| -> Result<()> {
                    if custom && changed {
                        self.lifecycle(
                            layer.id,
                            "onSizeChanged",
                            "(IIII)V",
                            &[layer.id, w, h, old_w, old_h],
                        )?;
                    }
                    if custom && relayout {
                        self.lifecycle(
                            layer.id,
                            "onLayout",
                            "(ZIIII)V",
                            &[
                                layer.id,
                                (moved || changed) as u32,
                                x,
                                y,
                                edges[2],
                                edges[3],
                            ],
                        )?;
                    }
                    self.notify_layout(layer.id, edges, requested)?;

                    Ok(())
                })();
                self.in_layout = false;
                result?;
                if self.layout_dirty {
                    break;
                }
            }
            if self.layout_dirty || !self.repositioned.is_empty() {
                ensure!(attempt < 7, "子檢視配置持續變更");
                relayout_only = true;
                continue;
            }
            if !self.graphics.holders.is_empty() {
                for id in self.attached_views.clone() {
                    self.update_surface(id)?;
                }
            }
            self.window_focus(self.dialogs.is_empty())?;
            // 焦點回呼也能修改文字和內容尺寸，在繪製前重算受影響的版面。
            if self.layout_dirty {
                ensure!(attempt < 7, "視窗回呼持續要求重新配置");
                relayout_only = true;
                continue;
            }
            if self.dispatch_tree(&layers)? {
                break;
            }
            ensure!(attempt < 7, "連續取消畫面繪製");
        }
        self.graphics.child_ranks.clear();
        let mut children = vec![Vec::new(); layers.len()];
        for (index, l) in layers.iter().enumerate().skip(1) {
            ensure!(l.parent < index, "繪圖父層索引無效");
            children[l.parent].push(index);
        }
        self.position_layers(&mut layers)?;
        self.frames.redraw = None;
        self.graphics.plane = None;
        self.graphics.draws = 0;
        self.graphics.drawn_children.clear();
        let mut img = Pixmap::new(self.width, self.height).context("畫面配置失敗")?;
        let window_color = self.obj(self.window).ok().and_then(|o| o.background);
        let bg = window_color.unwrap_or(0xfff7f8fc);
        fill(&mut img, bounds, bg);
        let mut colors = vec![None; layers.len()];
        enum Overlay {
            Clip([usize; 4], Pixmap),
            Foreground([u32; 4], u32),
            Drawable([u32; 4], u32),
            Alpha(Pixmap, f32, Transform),
        }
        let stride = self.width as usize;
        let compose = |app: &mut App, img: &mut Pixmap, overlay: Overlay| -> Result<()> {
            match overlay {
                Overlay::Drawable(rect, drawable) => {
                    let image = app.obj(drawable)?.image;
                    app.paint_image(img, drawable, image, rect, "FIT_XY")?;
                }
                Overlay::Foreground(rect, color) => fill(img, rect, color),
                Overlay::Clip([left, top, right, bottom], mut original) => {
                    for row in top..bottom {
                        let start = row * stride + left;
                        let end = row * stride + right;
                        original.pixels_mut()[start..end]
                            .copy_from_slice(&img.pixels()[start..end]);
                    }
                    *img = original;
                }
                Overlay::Alpha(mut base, alpha, transform) => {
                    base.draw_pixmap(
                        0,
                        0,
                        img.as_ref(),
                        &tiny_skia::PixmapPaint {
                            opacity: alpha,
                            quality: tiny_skia::FilterQuality::Bilinear,
                            ..Default::default()
                        },
                        transform,
                        None,
                    );
                    *img = base;
                }
            }
            Ok(())
        };
        // 子檢視繪圖可能延伸到相鄰工具列。只在子樹實際超出父框時保存
        // 框外的舊像素，不改變子檢視的座標、量測值、圖片比例及繪製回呼。
        let mut limits = Vec::with_capacity(layers.len());
        let mut needs_clip = vec![false; layers.len()];
        for (idx, layer) in layers.iter().enumerate() {
            let [x, y, w, h] = layer.bounds;
            let (x, y) = (x as i32, y as i32);
            let inside = |n: i32, limit: u32| n.clamp(0, limit as i32) as usize;
            let rect = [
                inside(x, self.width),
                inside(y, self.height),
                inside(x.saturating_add_unsigned(w), self.width),
                inside(y.saturating_add_unsigned(h), self.height),
            ];
            limits.push(rect);
            // 純粹由桌面等分的預設佈局不提供精確的裁切界線。
            if idx != 0
                && (self.obj(layer.id)?.layout_rect.is_some()
                    || self.obj(layers[layer.parent].id)?.layout_rect.is_some())
            {
                let p = limits[layer.parent];
                if rect[0] < p[0] || rect[1] < p[1] || rect[2] > p[2] || rect[3] > p[3] {
                    needs_clip[layer.parent] = true;
                }
            }
        }
        let mut top_surfaces = vec![];
        let mut overlays: Vec<(usize, Overlay)> = vec![];
        // 依照實際派送順序走訪。父層的 dispatchDraw 執行完畢，才知道子層排列。
        let mut pending = if layers.is_empty() {
            vec![]
        } else {
            vec![(0usize, 0usize)]
        };
        let mut position = 0;
        while let Some((index, depth)) = pending.pop() {
            let layer = layers[index];
            self.view_mut(layer.id)?.draw_order = position;
            position += 1;
            // 離開子樹時才合成前景，深度相同的兄弟不共用遮罩。
            while overlays.last().is_some_and(|(level, _)| *level >= depth) {
                compose(self, &mut img, overlays.pop().unwrap().1)?;
            }
            let v = self.obj(layer.id)?;
            let parent = if index == 0 {
                Some((bg, window_color.is_none()))
            } else {
                colors[layer.parent]
            };
            let layer_color = if v.backdrop != 0 {
                self.obj(v.backdrop)?.background.or(v.background)
            } else {
                v.background
            };
            // View.alpha 對背景、內容、子樹及前景整組生效，避免逐層重複相乘。
            let alpha = self.view_opacity(layer.id);
            let color = parent
                .filter(|_| !v.hidden && alpha > 0.)
                .map(|(base, fallback)| {
                    (
                        layer_color.unwrap_or(base),
                        fallback && v.background.is_none() && v.background_res == 0,
                    )
                });
            colors[index] = color;
            if let Some((background, fallback)) = color
                && !self.graphics.drawn_children.contains(&layer.id)
            {
                let foreground = v.foreground;
                let (opacity, matrix) = self.sample_view_tween(layer.id)?;
                let opacity = opacity * alpha;
                if opacity < 1. || !matrix.is_identity() {
                    ensure!(
                        overlays
                            .iter()
                            .filter(|(_, v)| matches!(v, Overlay::Alpha(..)))
                            .count()
                            < 8,
                        "透明度動畫巢狀過深"
                    );
                    let empty = Pixmap::new(self.width, self.height).context("動畫圖層配置失敗")?;
                    overlays.push((
                        depth,
                        Overlay::Alpha(std::mem::replace(&mut img, empty), opacity, matrix),
                    ));
                }
                if foreground != 0 {
                    overlays.push((depth, Overlay::Drawable(layer.bounds, foreground)));
                }
                for (rect, tint) in self.scroll_thumbs(layer.id, layer.bounds)? {
                    overlays.push((depth, Overlay::Foreground(rect, tint)));
                }
                self.graphics.allow_plane = self.graphics.gpu
                    && !overlays
                        .iter()
                        .any(|(_, o)| matches!(o, Overlay::Alpha(..)));
                if self
                    .graphics
                    .holders
                    .get(&layer.id)
                    .is_some_and(|h| h.on_top)
                {
                    top_surfaces.push((layer.id, layer.bounds));
                }
                self.draw_layer(&mut img, layer, background, fallback)?;
                if needs_clip[index] && self.obj(layer.id)?.no_clip & 1 == 0 {
                    ensure!(
                        overlays
                            .iter()
                            .filter(|(_, o)| matches!(o, Overlay::Clip(..)))
                            .count()
                            < 12,
                        "巢狀裁切層過多"
                    );
                    overlays.push((depth, Overlay::Clip(limits[index], img.clone())));
                }
            }
            let row = &mut children[index];
            if !row.is_empty() && self.obj(layer.id)?.custom_drawing_order {
                // 未覆寫 dispatchDraw 的容器也要依照 getChildDrawingOrder 排列。
                let ranks = match self.graphics.child_ranks.remove(&layer.id) {
                    Some(r) => r,
                    None => self.ordered_children(layer.id, |_, _| Ok(()))?,
                };
                row.sort_by_key(|&j| ranks.get(&layers[j].id).copied().unwrap_or(usize::MAX));
            }
            pending.extend(row.iter().rev().map(|&i| (i, depth + 1)));
        }
        for (_, overlay) in overlays.into_iter().rev() {
            compose(self, &mut img, overlay)?;
        }
        // 位於視窗上方的 Surface 在一般控制項之後、系統提示之前合成。
        // 禁止交給位於視窗背後的影片層，以免顛倒順序。
        self.graphics.allow_plane = false;
        for (id, bounds) in top_surfaces {
            self.draw_surface(id, &mut img, bounds);
        }
        if !self.notice.is_empty() {
            let rect = [self.width / 6, self.height - 68, self.width * 2 / 3, 48];
            fill(&mut img, rect, 0xee202738);
            label(&mut img, rect, &self.notice, 0xffffffff)?
        }
        Ok(Some(img))
    }
    #[cfg(test)]
    fn target(&self, x: u32, y: u32) -> Option<u32> {
        self.touch_targets(x, y).pop().map(|(_, id)| id)
    }
    fn touch_targets(&self, x: u32, y: u32) -> Vec<(u32, u32)> {
        let mut hit: Vec<_> = self
            .view_ids
            .iter()
            .copied()
            .filter_map(|i| {
                let v = &self.objects[i as usize];
                let [l, t, w, h] = v.screen_bounds();
                (!v.hidden
                    && !v.disappearing
                    && !v.disabled
                    && (v.touch != 0
                        || v.touch_delegate != 0
                        || self.preference_ui.actions.contains_key(&(i as u32))
                        || v.custom_touch
                        || v.custom_editor
                        || v.is_toggle()
                        || self.item_listener(i as u32, false) != 0
                        || self.item_listener(i as u32, true) != 0
                        || v.long_click != 0
                        || v.click.is_some()
                        || matches!(
                            v.ty.as_str(),
                            "Landroid/widget/EditText;" | "Landroid/widget/NumberPicker;"
                        ))
                    && x.wrapping_sub(l) < w
                    && y.wrapping_sub(t) < h)
                    .then_some((v.draw_order, i as u32))
            })
            .collect();
        hit.sort_unstable();
        hit
    }
    pub(super) fn default_touch(&mut self, id: u32, event: u32) -> Result<u32> {
        let listener = self.obj(id)?.touch;
        if listener != 0 {
            let key = Member::new(
                "Landroid/view/View$OnTouchListener;",
                "onTouch",
                "(Landroid/view/View;Landroid/view/MotionEvent;)Z",
            );
            if self.invoke(&key, &[listener, id, event], 0x72)? != 0 {
                return Ok(1);
            }
        }
        let mut key = Member::new(
            &self.obj(id)?.ty,
            "onTouchEvent",
            "(Landroid/view/MotionEvent;)Z",
        );
        if self.resolve(&mut key)? {
            return self.call(key, &[id, event]).map(|v| v as u32);
        }
        self.dispatch_delegate(id, event)
    }
    pub(super) fn dispatch_delegate(&mut self, id: u32, event: u32) -> Result<u32> {
        let d = self.obj(id)?.touch_delegate;
        if d == 0 {
            return Ok(0);
        }
        ensure!(self.platform_depth < 32, "觸控委派循環");
        self.invoke(
            &Member::new(
                "Landroid/view/TouchDelegate;",
                "onTouchEvent",
                "(Landroid/view/MotionEvent;)Z",
            ),
            &[d, event],
            0x6e,
        )
        .map(|v| v as u32)
    }
    pub(super) fn delegate_motion(&mut self, id: u32, event: u32) -> Result<u32> {
        let d = self.obj(id)?;
        let target = d.listener;
        let [l, t, r, b] = self.edges(d.id)?;
        let active = d.scalar != 0;
        let data = self.obj(event)?;
        let act = data.scalar as u32 & 255;
        let [px, py, ..] = data.items.as_slice() else {
            bail!("觸控座標不完整")
        };
        let (x, y) = (f32::from_bits(*px) as i32, f32::from_bits(*py) as i32);
        let inside = |delta: i32| {
            x >= l.saturating_sub(delta)
                && x < r.saturating_add(delta)
                && y >= t.saturating_sub(delta)
                && y < b.saturating_add(delta)
        };
        if act == 0 {
            self.obj_mut(id)?.scalar = inside(0) as u64;
            if !inside(0) {
                return Ok(0);
            }
        } else if !active || !matches!(act, 1 | 2 | 3 | 5 | 6) {
            return Ok(0);
        }
        if act == 1 || act == 3 {
            self.obj_mut(id)?.scalar = 0;
        }
        let slop = view_config::TOUCH_SLOP as i32;
        let hit = inside(slop);
        let view = self.obj(target)?;
        let [_, _, w, h] = view.layout_rect.unwrap_or(view.bounds);
        let location = if hit {
            [(w / 2) as f32, (h / 2) as f32]
        } else {
            [(-2 * slop) as f32; 2]
        };
        self.obj_mut(event)?.items[..2].copy_from_slice(&location.map(f32::to_bits));
        let sent = self.invoke(
            &Member::new(
                "Landroid/view/View;",
                "dispatchTouchEvent",
                "(Landroid/view/MotionEvent;)Z",
            ),
            &[target, event],
            0x6e,
        )?;
        if sent != 0 {
            return Ok(1);
        }
        if self.obj(target)?.click.is_some() && !self.obj(target)?.disabled {
            if act == 1 && hit {
                self.perform_click(target)?;
            }
            return Ok(1);
        }
        Ok(0)
    }
    pub(super) fn motion_api(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let arg = |i: usize| args.get(i).copied().context("缺少觸控參數");
        let this = arg(0)?;
        if name == "obtain" && sig == "(JJIFFI)Landroid/view/MotionEvent;" {
            let down = api::pair(args, 0)?;
            let time = api::pair(args, 2)?;
            let (action, x, y, meta) = (arg(4)?, arg(5)?, arg(6)?, arg(7)?);
            ensure!(
                f32::from_bits(x).is_finite() && f32::from_bits(y).is_finite(),
                "觸控位置無效"
            );
            let event = self.named("Landroid/view/MotionEvent;", "")?;
            let e = self.obj_mut(event)?;
            e.scalar = action.into();
            e.items = vec![
                x,
                y,
                x,
                y,
                time as u32,
                (time >> 32) as u32,
                down as u32,
                (down >> 32) as u32,
                meta,
            ];
            return Ok(event);
        }
        // 桌面單指輸入。getX/Y 以接收檢視為原點，Raw 使用整個視窗的座標。
        let event = self.obj(this)?;
        let pointer = |i: usize| -> Result<()> {
            ensure!(arg(i)? == 0, "只有一個觸控點");
            Ok(())
        };
        let axis = |i: u32| -> Result<u32> {
            match i {
                0 | 1 => event.items.get(i as usize).copied().context("缺少觸控位置"),
                2 => Ok(if event.scalar == 1 { 0 } else { 1f32.to_bits() }),
                _ => Ok(0),
            }
        };
        Ok(match (name, sig) {
            ("setAction", "(I)V") => {
                self.obj_mut(this)?.scalar = arg(1)?.into();
                0
            }
            ("getMetaState", "()I") => event.items.get(8).copied().unwrap_or_default(),
            ("getAction", "()I") => event.scalar as u32,
            ("getActionMasked", "()I") => event.scalar as u32 & 0xff,
            ("getActionIndex", "()I") => (event.scalar as u32 >> 8) & 0xff,
            ("getPointerCount", "()I") => 1,
            ("getSource", "()I") => 0x1002,
            ("getDevice", "()Landroid/view/InputDevice;") => return self.desktop_input(),
            ("isFromSource", "(I)Z") => ((0x1002 & arg(1)?) == arg(1)?).into(),
            (
                "getDeviceId" | "getHistorySize" | "getFlags" | "getButtonState" | "getEdgeFlags"
                | "getClassification",
                "()I",
            ) => 0,
            ("getXPrecision" | "getYPrecision", "()F") => 1f32.to_bits(),
            ("findPointerIndex", "(I)I") => {
                if arg(1)? == 0 {
                    0
                } else {
                    u32::MAX
                }
            }
            ("getPointerId" | "getToolType", "(I)I") => {
                pointer(1)?;
                u32::from(name == "getToolType")
            }
            ("getAxisValue", "(I)F" | "(II)F") => {
                if args.len() > 2 {
                    pointer(2)?;
                }
                axis(arg(1)?)?
            }
            ("getX" | "getY" | "getRawX" | "getRawY" | "getPressure", "()F" | "(I)F") => {
                if args.len() > 1 {
                    pointer(1)?;
                }
                if name == "getPressure" {
                    axis(2)?
                } else {
                    let i = 2 * usize::from(name.starts_with("getRaw"))
                        + usize::from(name.ends_with('Y'));
                    *event.items.get(i).context("缺少觸控座標")?
                }
            }
            (
                "obtainNoHistory" | "obtain",
                "(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;",
            ) => {
                let (action, start, items) = (event.scalar, event.listener, event.items.clone());
                self.charge(items.len() * 4)?;
                let copy = self.named("Landroid/view/MotionEvent;", "")?;
                let e = self.obj_mut(copy)?;
                e.scalar = action;
                e.listener = start;
                e.items = items;
                copy
            }
            ("offsetLocation" | "setLocation", "(FF)V") => {
                let (x, y) = (f32::from_bits(arg(1)?), f32::from_bits(arg(2)?));
                ensure!(x.is_finite() && y.is_finite(), "觸控位置無效");
                let (x, y) = if name == "offsetLocation" {
                    (x + f32::from_bits(axis(0)?), y + f32::from_bits(axis(1)?))
                } else {
                    (x, y)
                };
                self.obj_mut(this)?
                    .items
                    .get_mut(..2)
                    .context("缺少觸控座標")?
                    .copy_from_slice(&[x.to_bits(), y.to_bits()]);
                0
            }
            ("recycle", "()V") => 0,
            _ => bail!("尚未支援此觸控事件操作"),
        })
    }
    fn send_motion(
        &mut self,
        id: u32,
        x: u32,
        y: u32,
        action: u32,
        start: u32,
    ) -> Result<(u32, bool)> {
        let [left, top, _, _] = self.obj(id)?.screen_bounds();
        let event = self.named("Landroid/view/MotionEvent;", "")?;
        let time = self.api_wide(
            &Member::new("Landroid/os/SystemClock;", "uptimeMillis", "()J"),
            &[],
        )?;
        let e = self.obj_mut(event)?;
        e.scalar = action as u64;
        e.items = vec![
            (x as f32 - left as i32 as f32).to_bits(),
            (y as f32 - top as i32 as f32).to_bits(),
            (x as f32).to_bits(),
            (y as f32).to_bits(),
            time as u32,
            (time >> 32) as u32,
        ];
        e.listener = start;
        let mut key = Member::new(
            &self.obj(id)?.ty,
            "dispatchTouchEvent",
            "(Landroid/view/MotionEvent;)Z",
        );
        let handled = if self.resolve(&mut key)? {
            self.call(key, &[id, event])? != 0
        } else {
            self.default_touch(id, event)? != 0
        };
        Ok((event, handled))
    }
    pub(super) fn cancel_long_press(&mut self, id: u32) {
        if let Some(press) = self.down.as_mut().filter(|p| p.id == id) {
            press.deadline = None;
        }
    }
    pub(super) fn cancel_pending_input(&mut self, root: u32) -> Result<()> {
        let callback = Member::new("Landroid/view/View;", "onCancelPendingInputEvents", "()V");
        let mut stack = vec![root];
        let mut seen = std::collections::HashSet::new();
        while let Some(id) = stack.pop() {
            if !seen.insert(id) {
                continue;
            }
            ensure!(seen.len() <= 2048, "待取消事件的檢視過多");
            self.invoke(&callback, &[id], 0x6e)?;
            stack.extend(self.obj(id)?.children.iter().rev().copied());
        }
        Ok(())
    }
    fn fire_long_press(&mut self, now: Instant) -> Result<()> {
        self.fire_gestures(now)?;
        let Some(press) = self.down.as_mut() else {
            return Ok(());
        };
        if !press.deadline.is_some_and(|t| t <= now) {
            return Ok(());
        }
        press.deadline = None;
        let Press {
            id, origin: [x, y], ..
        } = *press;
        if self
            .touch_targets(x, y)
            .iter()
            .any(|&(_, child)| self.hit_path(child, id))
        {
            let method = Member::new("Landroid/view/View;", "performLongClick", "()Z");
            if self.invoke(&method, &[id], 0x6e)? != 0
                && let Some(p) = self.down.as_mut()
            {
                p.handled = true;
            }
        }
        Ok(())
    }
    fn hit_path(&self, mut child: u32, parent: u32) -> bool {
        for _ in 0..128 {
            if child == 0 {
                break;
            }
            if child == parent {
                return true;
            }
            child = self.view_parent(child);
        }
        false
    }
    fn accepts_press(&self, id: u32) -> bool {
        let v = &self.objects[id as usize];
        !v.disabled
            && (v.click.is_some()
                || v.long_click != 0
                || v.is_toggle()
                || v.custom_editor
                || self.preference_ui.actions.contains_key(&id)
                || self.item_listener(id, false) != 0
                || self.item_listener(id, true) != 0
                || matches!(
                    v.ty.as_str(),
                    "Landroid/widget/EditText;" | "Landroid/widget/NumberPicker;"
                ))
    }
    fn pointer(&mut self, x: u32, y: u32, pressed: bool) -> Result<bool> {
        self.begin_input();
        self.set_touch_mode(true)?;
        if let Some(p) = self.down.as_mut() {
            let [ox, oy] = p.origin;
            if ox.abs_diff(x).max(oy.abs_diff(y)) > view_config::TOUCH_SLOP {
                p.deadline = None;
            }
            self.fire_long_press(Instant::now())?;
        }
        if pressed && let Some(p) = self.down {
            if p.event != 0 {
                self.send_motion(p.id, x, y, 2, p.event)?;
                return Ok(self.frames.redraw.is_some());
            }
            return Ok(false);
        }
        if pressed && self.outside_dialog(x, y)? {
            return Ok(true);
        }
        let mut hits = self.touch_targets(x, y);
        let (mut id, start, handled) = if pressed {
            let Some((_, id)) = hits.pop() else {
                return Ok(false);
            };
            (id, 0, false)
        } else {
            let Some(p) = self.down.take() else {
                return Ok(false);
            };
            if p.handled && p.event == 0 {
                return Ok(false);
            }
            (p.id, p.event, p.handled)
        };
        self.notice.clear();
        if !pressed && self.obj(id)?.ty == "Landroid/widget/NumberPicker;" {
            let picker = self.obj_mut(id)?;
            let [lo, hi, val, wrap] = picker.items[..] else {
                return Ok(false);
            };
            if lo > hi {
                return Ok(false);
            }
            let increment =
                (y as i32) < picker.screen_bounds()[1] as i32 + picker.bounds[3] as i32 / 2;
            let next = if increment {
                if val == hi && wrap != 0 {
                    lo
                } else {
                    val.saturating_add(1).min(hi)
                }
            } else if val == lo && wrap != 0 {
                hi
            } else {
                val.saturating_sub(1).max(lo)
            };
            picker.items[2] = next;
            picker.text = next.to_string();
            return Ok(true);
        }
        let mut consumed = false;
        let mut event = 0;
        // 最上層命中項目可能只是觀察觸控的透明檢視。
        // DOWN 未被接收時，按繪製順序繼續檢查下層兄弟與父檢視。後續事件只交給已接收者。
        loop {
            if pressed && self.obj(id)?.is_editor() {
                self.change_focus(id)?;
            }
            let v = self.obj(id)?;
            if (v.touch != 0 || v.custom_touch || v.touch_delegate != 0) && !v.disabled {
                (event, consumed) =
                    self.send_motion(id, x, y, if pressed { 0 } else { 1 }, start)?;
            }
            if !pressed || consumed || self.accepts_press(id) {
                break;
            }
            let Some((_, next)) = hits.pop() else {
                return Ok(false);
            };
            id = next;
            event = 0;
        }
        if pressed {
            let deadline = (!consumed
                && (self.obj(id)?.long_click != 0 || self.item_listener(id, true) != 0))
                .then(|| Instant::now() + Duration::from_millis(view_config::LONG_PRESS_MS.into()));
            self.down = Some(Press {
                id,
                event,
                origin: [x, y],
                deadline,
                handled: false,
            });
            return Ok(false);
        }
        if !consumed && !handled && hits.iter().any(|&(_, child)| self.hit_path(child, id)) {
            self.perform_click(id)?;
        }
        Ok(true)
    }
    fn key(&mut self, sym: u32) -> Result<bool> {
        self.begin_input();
        self.set_touch_mode(false)?;
        if self.dispatch_key_listener(sym)? {
            return Ok(true);
        }
        if sym == 0xff1b
            && let Some(&(dialog, _, Some(_))) = self.dialogs.last()
        {
            self.cancel_dialog(dialog)?;
            return Ok(true);
        }
        if sym == 0xff1b && self.dialogs.is_empty() && self.activity != 0 {
            self.invoke(
                &Member::new("Landroid/app/Activity;", "onBackPressed", "()V"),
                &[self.activity],
                0x6e,
            )?;
            return Ok(true);
        }
        let id = self.focus;
        if id == 0 || !self.obj(id)?.is_editor() {
            if self.activity == 0 || !self.dialogs.is_empty() {
                return Ok(false);
            }
            let mode = self
                .obj(self.activity)?
                .fields
                .get(&Member::new(
                    "Landroid/app/Activity;",
                    "mDefaultKeyMode",
                    "I",
                ))
                .copied()
                .unwrap_or(0);
            if !(3..=4).contains(&mode) || (0xff00..0x01000000).contains(&sym) {
                return Ok(false);
            }
            let Some(ch) = char::from_u32(sym & 0xffffff).filter(|ch| !ch.is_control()) else {
                return Ok(false);
            };
            // 僅呼叫程式自行實作的搜尋，工作階段未提供系統撥號或全域搜尋服務。
            let mut key = Member::new(
                &self.obj(self.activity)?.ty,
                "startSearch",
                "(Ljava/lang/String;ZLandroid/os/Bundle;Z)V",
            );
            if !self.resolve(&mut key)? {
                return Ok(false);
            }
            let query = self.string(&ch.to_string())?;
            self.call(key, &[self.activity, query, 0, 0, (mode == 4).into()])?;
            return Ok(true);
        }
        let obj = self.obj(id)?;
        if obj.key_listener == Some(0) {
            return Ok(false);
        }
        match sym {
            0xff08 => return self.keyboard_edit(id, None),
            0xff0d | 0xff8d
                if obj
                    .fields
                    .get(&Member::new("Landroid/view/View;", "InputType", "I"))
                    .is_some_and(|v| v & 0x20000 != 0) =>
            {
                return self.keyboard_edit(id, Some('\n'));
            }
            0xff0d | 0xff8d => {
                // EditorInfo.IME_MASK_ACTION 排除鍵盤顯示與學習等旗標。
                let (listener, ime) = (obj.listener, obj.ime & 0xff);
                if listener != 0 {
                    let key = Member::new(
                        &self.obj(listener)?.ty,
                        "onEditorAction",
                        "(Landroid/widget/TextView;ILandroid/view/KeyEvent;)Z",
                    );
                    self.invoke(&key, &[listener, id, ime, 0], 0x6e)?;
                }
            }
            _ => {
                let Some(c) = char::from_u32(sym & 0x00ffffff).filter(|c| !c.is_control()) else {
                    return Ok(false);
                };
                if sym >= 0xff00 && sym < 0x01000000 {
                    return Ok(false);
                }
                return self.keyboard_edit(id, Some(c));
            }
        }
        Ok(true)
    }
    pub fn report(&mut self, mut events: &[OsString]) -> Result<Value> {
        let mut frames = vec![];
        let mut previous = 0;
        let mut waited = 0;
        let mut wait_until = None;
        let mut timed_frames = 0;
        loop {
            if !frames.is_empty() || waited != 0 || timed_frames != 0 {
                self.await_frame_boundary();
            }
            let Some(image) = self.render()? else {
                ensure!(
                    !frames.is_empty(),
                    "Activity 在首畫面前主動結束。{}",
                    self.notice
                );
                // 純粹等待後續畫格時，Activity 正常結束即停止等待。不可略過輸入或檔案輸出。
                ensure!(
                    events.iter().all(|s| s == "--next-frame"),
                    "Activity 結束後仍有輸入事件"
                );
                break;
            };
            // 網路和背景佇列的完成時間會變動。等待期間仍執行完整的生命週期與繪製。
            if events.first().is_some_and(|s| s == "--wait-ms") {
                let ms = events
                    .get(1)
                    .and_then(|s| s.to_str())
                    .context("缺少等候毫秒數")?
                    .parse::<u64>()?;
                ensure!((1..=10000).contains(&ms), "等候時間須在 1 到 10000 毫秒內");
                let end =
                    *wait_until.get_or_insert_with(|| Instant::now() + Duration::from_millis(ms));
                let remaining = end.saturating_duration_since(Instant::now());
                if !remaining.is_zero() {
                    ensure!(timed_frames < 640, "累計等候畫格過多");
                    timed_frames += 1;
                    std::thread::sleep(remaining.min(Duration::from_millis(16)));
                    self.begin_input();
                    continue;
                }
                wait_until = None;
                events = &events[2..];
            } else if events.first().is_some_and(|s| s == "--wait-video") {
                let count = events
                    .get(1)
                    .and_then(|s| s.to_str())
                    .context("缺少影片畫格數")?
                    .parse::<u64>()?;
                ensure!(count > 0, "影片畫格數必須大於零");
                if self.codecs.rendered < count {
                    ensure!(
                        waited < 96,
                        "等候影片畫格逾時，已提交 {} 幀，目標 {count} 幀",
                        self.codecs.rendered
                    );
                    waited += 1;
                    std::thread::sleep(Duration::from_millis(16));
                    self.begin_input();
                    continue;
                }
                events = &events[2..];
            } else if events.first().is_some_and(|s| s == "--wait-view") {
                let key = events
                    .get(1)
                    .and_then(|s| s.to_str())
                    .context("缺少等待的資源 ID")?;
                let target = if key == "editor" {
                    None
                } else {
                    Some(if let Some(hex) = key.strip_prefix("0x") {
                        u32::from_str_radix(hex, 16)?
                    } else {
                        key.parse::<u32>()?
                    })
                };
                ensure!(
                    target != Some(0) && target != Some(u32::MAX),
                    "等待的控制項需要有效 ID"
                );
                let ready = self.view_ids.iter().any(|&i| {
                    let v = &self.objects[i as usize];
                    let [x, y, w, h] = v.screen_bounds();
                    let (x, y) = (x as i32 as i64, y as i32 as i64);
                    target.map_or_else(
                        || v.is_editor() && !v.disabled && !v.invisible,
                        |target| v.id == target,
                    ) && v.attached
                        && !v.hidden
                        && !v.disappearing
                        && w > 0
                        && h > 0
                        && x < i64::from(self.width)
                        && y < i64::from(self.height)
                        && x + i64::from(w) > 0
                        && y + i64::from(h) > 0
                });
                if !ready {
                    ensure!(waited < 96, "等候控制項 {key} 逾時");
                    waited += 1;
                    std::thread::sleep(Duration::from_millis(16));
                    self.begin_input();
                    continue;
                }
                events = &events[2..];
            }
            let views=self.view_ids.iter().copied().map(|i|(i,&self.objects[i as usize])).filter(|(i,v)|*i as u32 != self.decor && !v.hidden && v.bounds[2]>0).map(|(i,v)|json!({
                "type":v.ty,"id":v.id,"text":v.text,"editor":v.is_editor(),"focused":self.focus==i as u32,"bounds":v.screen_bounds().map(|n|n as i32),"enabled":!v.disabled,"clickable":v.click.is_some() || self.item_listener(i as u32,false)!=0 || self.preference_ui.actions.contains_key(&(i as u32)),"long_clickable":v.long_click!=0 || self.item_listener(i as u32,true)!=0,"hint":v.hint,"checked":v.checked,"touch":v.touch!=0 || v.custom_touch || v.touch_delegate!=0,
            })).collect::<Vec<_>>();
            frames.push(json!({"activity":self.obj(self.activity)?.ty,"work_units":self.total_work-previous,"pending_tasks":self.pending.len(),"waiting_tasks":self.waits.len(),"object_slots":self.objects.len(),"allocated_bytes":self.allocated,"https":self.web.stats(),"fully_drawn_at_work_unit":self.fully_drawn_at(),"dialog_title":self.dialog_title(),"views":views,"audio":self.audio.report(),"codec":self.codecs.stats(),"canvas_draws":self.graphics.draws,"notice":self.notice,"rgba_crc32":crc32fast::hash(image.data()),"center":image.pixel(self.width/2,self.height/2).map(|p|[p.red(),p.green(),p.blue()])}));
            previous = self.total_work;
            // 僅由宿主命令列指定輸出路徑。保留已完成的畫格，即使下一次輸入導致錯誤。
            if events.first().is_some_and(|flag| flag == "--frame-png") {
                let target = events.get(1).context("缺少畫格輸出路徑")?;
                let bytes = image.encode_png()?;
                let mut file = std::fs::File::create_new(target).context("無法建立新的畫格檔案")?;
                file.write_all(&bytes)?;
                events = &events[2..];
            }
            if events.is_empty() {
                break;
            }
            ensure!(frames.len() <= 128, "輸入事件過多");
            if events[0] == "--wait-view" || events[0] == "--wait-video" || events[0] == "--wait-ms"
            {
                self.begin_input();
                continue;
            }
            if events[0] == "--next-frame" {
                // 等到下一個已排程事件，最長一個畫格。即使沒有外部輸入也推進同一個工作階段。
                if let Some(due) = self.next_redraw() {
                    std::thread::sleep(
                        due.saturating_duration_since(Instant::now())
                            .min(Duration::from_millis(16)),
                    );
                }
                self.begin_input();
                events = &events[1..];
                continue;
            }
            if events[0] == "--back" {
                self.key(0xff1b)?;
                events = &events[1..];
                continue;
            }
            if events[0] == "--text" {
                let s = events.get(1).and_then(|s| s.to_str()).context("缺少文字")?;
                ensure!(s.len() <= 4096, "輸入文字過長");
                for c in s.chars() {
                    self.key(if c == '\n' {
                        0xff0d
                    } else {
                        0x01000000 | c as u32
                    })?;
                }
                events = &events[2..];
                continue;
            }
            let number = |i: usize| -> Result<u32> {
                Ok(events
                    .get(i)
                    .and_then(|v| v.to_str())
                    .context("缺少座標")?
                    .parse()?)
            };
            let (x, y) = (number(1)?, number(2)?);
            let (u, v, n) = match events[0].to_str() {
                Some("--tap" | "--long-press") => (x, y, 3),
                Some("--swipe") => (number(3)?, number(4)?, 5),
                _ => bail!(
                    "請使用 --tap、--long-press、--swipe、--back、--next-frame、--wait-ms、--wait-view、--wait-video 或 --text"
                ),
            };
            ensure!(
                x < self.width && u < self.width && y < self.height && v < self.height,
                "座標超出畫面"
            );
            self.pointer(x, y, true)?;
            if events[0] == "--long-press" {
                self.fire_long_press(
                    Instant::now() + Duration::from_millis(view_config::LONG_PRESS_MS.into()),
                )?;
            }
            if n == 5 {
                self.pointer(u, v, true)?;
            }
            self.pointer(u, v, false)?;
            events = &events[n..];
        }
        Ok(
            json!({"engine":"direct","arch":env::consts::ARCH,"selected_native_abi":self.selected,"loaded_libraries":self.native.len(),"registered_natives":self.native.values().map(|l|l.registered).sum::<u32>(),"executed":true,"finished":self.navigation.finished,"manifest":self.package.metadata,
            "locale":self.locale.tag(),"codec":self.codecs.stats(),"diagnostics":self.diagnostics,"dex_loaded":self.dex.len(),"unavailable_services":self.bindings.unavailable,"remote_binder":self.binder_stats(),"https":self.web.stats(),"loaded_code_packages":self.services.installed.iter().filter_map(|(s,e)|(e.loader!=0).then_some(s)).collect::<std::collections::BTreeSet<_>>(),"verified_packages":self.services.installed.keys().collect::<std::collections::BTreeSet<_>>(),"peak_call_depth":self.peak_depth,"initialized_classes":self.initialized.len(),"object_slots":self.objects.len(),"allocated_bytes":self.allocated,"compiled_methods":self.methods.len(),"method_cache_bytes":self.method_bytes,"method_evictions":self.method_evictions,"class_evictions":self.class_evictions,"class_cache_bytes":self.class_bytes,"calls":self.calls,"width":self.width,"height":self.height,"waited_frames":waited+timed_frames,"frames":frames}),
        )
    }
    pub fn stream(&mut self, channel: &mut UnixStream, pcm: bool) -> Result<()> {
        let send = |s: &mut UnixStream, words: [u32; 5]| {
            s.write_all(words.map(u32::to_le_bytes).as_flattened())
        };
        send(channel, [1, 0, 0, self.width, self.height])?;
        let mut sent = 0;
        loop {
            let Some(mut img) = self.render()? else {
                return Ok(());
            };
            for pixel in img.data_mut().chunks_exact_mut(4) {
                pixel.swap(0, 2)
            }
            let layer = if let Some(video) = self.graphics.plane.take() {
                let [x, y, w, h] = video.bounds;
                let changed = video.serial != sent;
                sent = video.serial;
                send(channel, [9, x, y, w, h])
                    .and_then(|_| {
                        send(
                            channel,
                            [
                                10,
                                video.image.width(),
                                video.image.height(),
                                u32::from(changed),
                                0,
                            ],
                        )
                    })
                    .and_then(|_| {
                        if changed {
                            channel.write_all(video.image.data())
                        } else {
                            Ok(())
                        }
                    })
            } else {
                Ok(())
            };
            if let Err(err) = layer
                .and_then(|_| send(channel, [2, 0, 0, self.width, self.height]))
                .and_then(|_| channel.write_all(img.data()))
                .and_then(|_| send(channel, [4, 0, 0, 0, 0]))
            {
                if matches!(
                    err.kind(),
                    std::io::ErrorKind::BrokenPipe | std::io::ErrorKind::ConnectionReset
                ) {
                    return Ok(());
                }
                return Err(err.into());
            }
            loop {
                let redraw = self.next_redraw();
                // 與畫格使用同一條連線。檢視器也可能在送出下一批 PCM 時關閉。
                let audio = match self.audio.pump(pcm.then_some(&mut *channel)) {
                    Ok(due) => due,
                    Err(err)
                        if pcm
                            && err.downcast_ref::<std::io::Error>().is_some_and(|e| {
                                matches!(
                                    e.kind(),
                                    std::io::ErrorKind::BrokenPipe
                                        | std::io::ErrorKind::ConnectionReset
                                )
                            }) =>
                    {
                        return Ok(());
                    }
                    Err(err) => return Err(err),
                };
                if let Some(due) = redraw.into_iter().chain(audio).min()
                    && frames::timer_due(channel, due)?
                {
                    if redraw.is_none_or(|t| t > Instant::now()) {
                        continue;
                    }
                    self.begin_input();
                    break;
                }
                let mut data = [0; 20];
                if let Err(err) = channel.read_exact(&mut data) {
                    if matches!(
                        err.kind(),
                        std::io::ErrorKind::UnexpectedEof | std::io::ErrorKind::ConnectionReset
                    ) {
                        return Ok(());
                    }
                    return Err(err.into());
                }
                let kind = u32at(&data, 0)?;
                if kind == 2 && u32at(&data, 8)? == 1 {
                    let sym = u32at(&data, 4)?;
                    if self.key(sym)? {
                        // 同一次文字提交（含輸入法與貼上）可包含多個碼點。
                        // 逐字派送監聽器，僅合併重繪。Return、快捷鍵與滑鼠仍各自處理。
                        if sym >= 0x01000000 {
                            for _ in 1..32 {
                                let Some(next) = queued_character(channel)? else {
                                    break;
                                };
                                channel.read_exact(&mut data)?;
                                self.key(next)?;
                            }
                        }
                        break;
                    }
                }
                if kind == 3
                    || kind == 1
                        && self.pointer(
                            u32at(&data, 4)?,
                            u32at(&data, 8)?,
                            u32at(&data, 12)? & 1 != 0,
                        )?
                {
                    break;
                }
            }
        }
    }
}

fn queued_character(channel: &UnixStream) -> Result<Option<u32>> {
    use std::os::fd::AsRawFd;
    let mut packet = [0u8; 20];
    // 通道只有一個讀者，窺看完整封包才讓呼叫者消耗，半包留待下一輪。
    let n = unsafe {
        libc::recv(
            channel.as_raw_fd(),
            packet.as_mut_ptr().cast(),
            packet.len(),
            libc::MSG_PEEK | libc::MSG_DONTWAIT,
        )
    };
    if n < 0 {
        let err = std::io::Error::last_os_error();
        if !matches!(
            err.kind(),
            std::io::ErrorKind::WouldBlock | std::io::ErrorKind::Interrupted
        ) {
            return Err(err.into());
        }
        return Ok(None);
    }
    if n != 20 || u32at(&packet, 0)? != 2 || u32at(&packet, 8)? != 1 {
        return Ok(None);
    }
    let key = u32at(&packet, 4)?;
    Ok((key >= 0x01000000).then_some(key))
}

#[cfg(test)]
#[test]
fn queued_text_preserves_boundaries() -> Result<()> {
    let (mut tx, mut rx) = UnixStream::pair()?;
    let ch = [2u32, 0x01004e2d, 1, 0, 0].map(u32::to_le_bytes);
    tx.write_all(&ch.as_flattened()[..8])?;
    assert_eq!(queued_character(&rx)?, None);
    tx.write_all(&ch.as_flattened()[8..])?;
    tx.write_all([2u32, 0xff0d, 1, 0, 0].map(u32::to_le_bytes).as_flattened())?;
    assert_eq!(queued_character(&rx)?, Some(0x01004e2d));
    let mut buf = [0; 20];
    rx.read_exact(&mut buf)?;
    assert_eq!(queued_character(&rx)?, None);
    rx.read_exact(&mut buf)?;
    assert_eq!(u32at(&buf, 4)?, 0xff0d);
    Ok(())
}

fn scaled_bitmap(img: &mut Pixmap, pix: &Pixmap, bounds: [u32; 4], scale: &str) -> Result<()> {
    let [x, y, w, h] = bounds;
    if w == 0 || h == 0 {
        return Ok(());
    }
    let (pw, ph) = (pix.width() as f32, pix.height() as f32);
    let (uw, uh) = (w as f32, h as f32);
    let (sx, sy) = (uw / pw, uh / ph);
    let s = match scale {
        "CENTER" | "MATRIX" => 1.0,
        "CENTER_CROP" => sx.max(sy),
        "CENTER_INSIDE" => sx.min(sy).min(1.0),
        _ => sx.min(sy),
    };
    let (sx, sy) = if scale == "FIT_XY" { (sx, sy) } else { (s, s) };
    let align = |d: f32| match scale {
        "MATRIX" | "FIT_START" => 0.,
        "FIT_END" => d,
        "CENTER" | "CENTER_INSIDE" | "CENTER_CROP" => (d * 0.5 + 0.5).floor(),
        _ => d * 0.5,
    };
    let dx = x as f32 + align(uw - pw * sx);
    let dy = y as f32 + align(uh - ph * sy);
    let clip =
        if matches!(scale, "CENTER" | "CENTER_CROP" | "MATRIX") && (pw * sx > uw || ph * sy > uh) {
            let mut mask =
                tiny_skia::Mask::new(img.width(), img.height()).context("圖片遮罩尺寸無效")?;
            let area = Rect::from_xywh(x as f32, y as f32, uw, uh).context("圖片範圍無效")?;
            mask.fill_path(
                &PathBuilder::from_rect(area),
                FillRule::Winding,
                false,
                Transform::identity(),
            );
            Some(mask)
        } else {
            None
        };
    img.draw_pixmap(
        0,
        0,
        pix.as_ref(),
        &Default::default(),
        Transform::from_row(sx, 0., 0., sy, dx, dy),
        clip.as_ref(),
    );
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_state_tint() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let view = app.named("Landroid/widget/ImageView;", "")?;
    let editor = app.named("Landroid/widget/EditText;", "A🙂Z")?;
    app.view_mut(editor)?.selection = Some([3, 1]);
    app.keyboard_edit(editor, Some('文'))?;
    assert_eq!(app.obj(editor)?.text, "A文Z");
    assert_eq!(app.obj(editor)?.selection, Some([2, 2]));
    app.keyboard_edit(editor, Some('🙂'))?;
    app.keyboard_edit(editor, None)?;
    assert_eq!(app.obj(editor)?.text, "A文Z");
    let pill = app.named(shapes::PAINT_DRAW, "")?;
    app.shape_api(shapes::PAINT_DRAW, "<init>", "(I)V", &[pill, 0xff885522])?;
    app.shape_api(
        shapes::PAINT_DRAW,
        "setCornerRadius",
        "(F)V",
        &[pill, 6f32.to_bits()],
    )?;
    let mut layer = Pixmap::new(14, 14).unwrap();
    app.paint_tinted_image(view, &mut layer, pill, 0, [1, 1, 12, 12], "FIT_XY", false)?;
    assert_eq!(layer.pixel(1, 1).unwrap().alpha(), 0);
    assert_eq!(layer.pixel(7, 7).unwrap().red(), 0x88);
    let ripple = app.named("Landroid/graphics/drawable/RippleDrawable;", "")?;
    let color = app.named("Landroid/content/res/ColorStateList;", "")?;
    app.view_mut(color)?.background = Some(0xff113355);
    app.api(&Member::new("Landroid/graphics/drawable/RippleDrawable;","<init>","(Landroid/content/res/ColorStateList;Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;)V"),&[ripple,color,pill,0])?;
    for (pressed, red) in [(false, 0x88), (true, 0x11)] {
        let mut dst = Pixmap::new(14, 14).unwrap();
        app.view_mut(ripple)?.pressed = pressed;
        app.paint_image(&mut dst, ripple, 0, [1, 1, 12, 12], "FIT_XY")?;
        assert_eq!(dst.pixel(7, 7).unwrap().red(), red);
    }
    let image = app.named("Landroid/graphics/drawable/ColorDrawable;", "")?;
    app.view_mut(image)?.background = Some(0xffaaaaaa);
    let selected = app.array("[I", 1)?;
    app.obj_mut(selected)?.items[0] = 0x10100a1;
    let fallback = app.array("[I", 0)?;
    let colors = app.named(color_state::TY, "")?;
    app.obj_mut(colors)?.items = vec![selected, 0xffff0000, fallback, 0xff0000ff];
    app.api(
        &Member::new(
            "Landroid/graphics/drawable/Drawable;",
            "setTintList",
            "(Landroid/content/res/ColorStateList;)V",
        ),
        &[image, colors],
    )?;
    for selected in [false, true, false] {
        app.view_mut(view)?.selected = selected;
        let mut dst = Pixmap::new(6, 6).unwrap();
        app.paint_tinted_image(view, &mut dst, image, 0, [1, 1, 4, 4], "FIT_XY", false)?;
        assert_eq!(dst.pixel(0, 0).unwrap().alpha(), 0);
        let c = dst.pixel(3, 3).unwrap();
        assert_eq!(
            (c.red(), c.green(), c.blue(), c.alpha()),
            if selected {
                (255, 0, 0, 255)
            } else {
                (0, 0, 255, 255)
            }
        );
    }
    Ok(())
}

#[test]
fn image_scale_pixels() -> Result<()> {
    let mut source = Pixmap::new(2, 1).unwrap();
    source
        .data_mut()
        .copy_from_slice(&[255, 0, 0, 255, 0, 0, 255, 255]);
    for (mode, count, top) in [
        ("FIT_XY", 16, 1),
        ("FIT_START", 8, 1),
        ("FIT_CENTER", 8, 2),
        ("FIT_END", 8, 3),
        ("CENTER", 2, 3),
        ("CENTER_INSIDE", 2, 3),
        ("CENTER_CROP", 16, 1),
        ("MATRIX", 2, 1),
    ] {
        let mut dst = Pixmap::new(6, 6).unwrap();
        scaled_bitmap(&mut dst, &source, [1, 1, 4, 4], mode)?;
        let painted: Vec<_> = dst
            .pixels()
            .iter()
            .enumerate()
            .filter(|(_, p)| p.alpha() != 0)
            .collect();
        assert_eq!(painted.len(), count, "{mode}");
        assert_eq!(painted[0].0 / 6, top, "{mode}");
        assert_eq!(painted[0].1.red(), 255, "{mode}");
        assert_eq!(painted.last().unwrap().1.blue(), 255, "{mode}");
        assert!(
            painted
                .iter()
                .all(|(i, _)| (1..=4).contains(&(i % 6)) && (1..=4).contains(&(i / 6))),
            "{mode}"
        );
    }
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_clip_and_surface() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let root = app.named("Landroid/widget/FrameLayout;", "")?;
    let group = app.named("Landroid/widget/FrameLayout;", "")?;
    let child = app.named("Landroid/view/View;", "")?;
    app.root = root;
    app.calls = 1;
    app.view_mut(root)?.children.push(group);
    app.view_mut(root)?.background = Some(0xff000000);
    app.view_mut(group)?.layout_rect = Some([4, 4, 12, 10]);
    app.view_mut(group)?.children.push(child);
    app.view_mut(child)?.layout_rect = Some([0, 0, 18, 17]);
    app.view_mut(child)?.background = Some(0xffff0000);
    for (no_clip, red) in [(0, 0), (1, 255)] {
        app.view_mut(group)?.no_clip = no_clip;
        let frame = app.render()?.unwrap();
        assert_eq!(frame.pixel(14, 10).unwrap().red(), 255);
        assert_eq!(frame.pixel(16, 15).unwrap().red(), red);
    }
    // 父層位移應套用至整棵子樹與觸控座標，不得更動原始佈局或偏移兩次。
    app.view_mut(child)?.touch = 1;
    app.view_property(
        &Member::new("Landroid/view/View;", "setTranslationY", "(F)V"),
        &[group, 24f32.to_bits()],
    )?;
    let shifted = app.render()?.unwrap();
    assert_eq!(shifted.pixel(7, 8).unwrap().red(), 0);
    assert_eq!(shifted.pixel(7, 32).unwrap().red(), 255);
    assert_eq!(app.obj(child)?.bounds, [4, 4, 18, 17]);
    assert_eq!(app.target(7, 32), Some(child));
    assert_ne!(app.target(7, 8), Some(child));
    let alpha = Member::new("Landroid/view/View;", "setAlpha", "(F)V");
    app.view_property(&alpha, &[group, 0.5f32.to_bits()])?;
    assert!((126..=129).contains(&app.render()?.unwrap().pixel(7, 32).unwrap().red()));
    app.view_property(&alpha, &[group, 0])?;
    assert_eq!(app.render()?.unwrap().pixel(7, 32).unwrap().red(), 0);
    let view = app.named(surface_view::VIEW, "")?;
    app.view_mut(view)?.attached = true;
    app.view_mut(view)?.bounds = [0, 0, 60, 30];
    let holder = app.holder_api(
        &Member::new(
            surface_view::VIEW,
            "getHolder",
            "()Landroid/view/SurfaceHolder;",
        ),
        &[view],
    )?;
    let rect = app.holder_api(
        &Member::new(
            surface_view::HOLDER,
            "getSurfaceFrame",
            "()Landroid/graphics/Rect;",
        ),
        &[holder],
    )?;
    for (w, h, expected) in [
        (0, 0, [60, 30]),
        (21, u32::MAX, [21, 30]),
        (0, 17, [60, 17]),
        (9, 5, [9, 5]),
    ] {
        app.holder_api(
            &Member::new(surface_view::HOLDER, "setFixedSize", "(II)V"),
            &[holder, w, h],
        )?;
        app.update_surface(view)?;
        let [_, _, r, b] = app.edges(rect)?;
        assert_eq!([r, b], expected);
    }
    // 影片紋理保留解碼尺寸，釋出、軟體備援和 PixelCopy 仍共用同一張來源圖。
    let surface = app.holder_api(
        &Member::new(
            surface_view::HOLDER,
            "getSurface",
            "()Landroid/view/Surface;",
        ),
        &[holder],
    )?;
    app.graphics.gpu = true;
    app.graphics.allow_plane = true;
    let before = app.allocated;
    app.decoded_surface(surface, 2, 1, vec![255, 0, 0, 255, 0, 255, 0, 255])?;
    assert_eq!(app.allocated, before + 8);
    assert_eq!(
        app.front_buffer(surface)
            .unwrap()
            .pixel(1, 0)
            .unwrap()
            .green(),
        255
    );
    let mut frame = Pixmap::new(12, 8).unwrap();
    frame.fill(tiny_skia::Color::WHITE);
    app.draw_surface(view, &mut frame, [1, 2, 8, 4]);
    let plane = app.graphics.plane.take().unwrap();
    assert_eq!(plane.bounds, [1, 2, 8, 4]);
    assert_eq!((plane.image.width(), plane.image.height()), (2, 1));
    assert_eq!(plane.serial, 1);
    assert_eq!(frame.pixel(1, 2).unwrap().alpha(), 0);
    assert_eq!(frame.pixel(9, 5).unwrap().alpha(), 255);
    drop(plane);
    app.graphics.allow_plane = false;
    app.draw_surface(view, &mut frame, [1, 2, 8, 4]);
    assert!(app.graphics.plane.is_none());
    assert_eq!(frame.pixel(7, 4).unwrap().green(), 255);
    assert_eq!(frame.pixel(7, 4).unwrap().red(), 0);
    app.graphics.allow_plane = true;
    app.draw_surface(view, &mut frame, [10, 2, 8, 4]);
    assert!(app.graphics.plane.is_none());
    app.decoded_surface(surface, 1, 1, vec![0, 0, 255, 255])?;
    assert_eq!(app.allocated, before + 4);
    app.detach_surface(view)?;
    assert!(app.front_buffer(surface).is_none());
    assert_eq!(app.allocated, before);
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_signed_layout() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let root = app.named("Landroid/widget/FrameLayout;", "")?;
    let view = app.named("Landroid/view/View;", "")?;
    app.view_mut(root)?.children.push(view);
    app.view_mut(view)?.background = Some(0xffff0000);
    app.view_mut(view)?.touch = 1;
    let mut img = Pixmap::new(8, 8).unwrap();
    app.api(
        &Member::new("Landroid/view/View;", "layout", "(IIII)V"),
        &[view, (-2i32) as u32, (-1i32) as u32, 3, 4],
    )?;
    let mut layers = vec![];
    app.layout(&mut layers, root, [0, 0, 8, 8], 0, 0)?;
    app.draw_layer(&mut img, layers[1], 0xffff0000, false)?;
    assert_eq!(app.target(0, 0), Some(view));
    assert_eq!(app.target(2, 3), Some(view));
    assert_eq!(app.target(3, 3), None);
    assert_eq!(app.target(0, 4), None);
    // 重疊時以這一幀的實際繪製順序選取，不能以配置物件的時間決定。
    let other = app.named("Landroid/widget/TextView;", "")?;
    app.view_mut(root)?.children.push(other);
    app.view_mut(other)?.touch = 1;
    app.api(
        &Member::new("Landroid/view/View;", "layout", "(IIII)V"),
        &[other, 0, 0, 4, 4],
    )?;
    layers.clear();
    app.layout(&mut layers, root, [0, 0, 8, 8], 0, 0)?;
    assert_eq!(app.target(1, 1), Some(other));
    app.api(
        &Member::new("Landroid/view/View;", "bringToFront", "()V"),
        &[view],
    )?;
    layers.clear();
    app.layout(&mut layers, root, [0, 0, 8, 8], 0, 0)?;
    assert_eq!(app.target(1, 1), Some(view));
    assert_eq!(app.target(3, 1), Some(other));

    // FrameLayout 應依內距和版面方向疊放多個子檢視，並在方向改變後重新定位。
    let params = app.named(layout_params::FRAME, "")?;
    app.api(
        &Member::new(layout_params::FRAME, "<init>", "(III)V"),
        &[params, 20, 15, 0x800055],
    )?;
    app.view_mut(other)?.layout_params = params;
    app.view_mut(other)?.layout_rect = None;
    app.view_mut(view)?.layout_rect = None;
    app.view_mut(root)?.relative_padding = [Some(3), Some(7)];
    app.view_mut(root)?.padding = [0, 4, 0, 2];
    for (dir, full, small) in [
        (0, [3, 4, 90, 44], [73, 33, 20, 15]),
        (1, [7, 4, 90, 44], [7, 33, 20, 15]),
    ] {
        app.view_mut(root)?.layout_direction = Some(dir);
        layers.clear();
        app.layout(&mut layers, root, [0, 0, 100, 50], 0, 0)?;
        assert_eq!(app.obj(view)?.bounds, full);
        assert_eq!(app.obj(other)?.bounds, small);
    }
    for y in 0..8 {
        for x in 0..8 {
            assert_eq!(
                img.pixel(x, y).unwrap().red(),
                if x < 3 && y < 4 { 255 } else { 0 }
            );
        }
    }
    Ok(())
}

impl Object {
    pub(super) fn screen_bounds(&self) -> [u32; 4] {
        let [x, y, w, h] = self.bounds;
        let [dx, dy] = self.screen_offset;
        [x.wrapping_add_signed(dx), y.wrapping_add_signed(dy), w, h]
    }
}
