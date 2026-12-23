//! 自訂 View 使用工作階段的繪圖狀態。Paint 的量測與填繪共用同一組字形和縮放比例。
use super::*;
use tiny_skia::{FillRule, Paint, PathBuilder, Pixmap, Rect, Stroke, Transform};
use ttf_parser::Face;
pub(super) mod font;
mod picture;
pub(super) const PICTURE: &str = "Landroid/graphics/Picture;";

pub(super) const PATH: &str = "Landroid/graphics/Path;";
const FILL_TYPE: &str = "Landroid/graphics/Path$FillType;";
pub(super) const CANVAS: &str = "Landroid/graphics/Canvas;";
pub(super) const TYPEFACE: &str = "Landroid/graphics/Typeface;";
pub(super) const PAINT: &str = "Landroid/graphics/Paint;";
pub(super) const TEXT_PAINT: &str = "Landroid/text/TextPaint;";
pub(super) const INT_METRICS: &str = "Landroid/graphics/Paint$FontMetricsInt;";
pub(super) const LINE_METRICS: &str = "Landroid/text/BoringLayout$Metrics;";
pub(super) const METRICS: &str = "Landroid/graphics/Paint$FontMetrics;";
const STYLE: &str = "Landroid/graphics/Paint$Style;";
const ALIGN: &str = "Landroid/graphics/Paint$Align;";

pub(super) const XFER: &str = "Landroid/graphics/PorterDuffXfermode;";
pub(super) const BLEND_FILTER: &str = "Landroid/graphics/BlendModeColorFilter;";
const BLEND: &str = "Landroid/graphics/BlendMode;";
pub(super) const LIGHTING: &str = "Landroid/graphics/LightingColorFilter;";
pub(super) const PORTER: &str = "Landroid/graphics/PorterDuffColorFilter;";
#[derive(Clone, Copy)]
pub(super) struct Tint {
    id: u32,
    lighting: Option<u32>,
    color: u32,
    mode: tiny_skia::BlendMode,
}
impl Tint {
    pub(super) fn apply(self, image: &mut Pixmap) {
        if let Some(add) = self.lighting {
            let mul = self.color.to_be_bytes();
            let plus = add.to_be_bytes();
            for p in image.pixels_mut() {
                let c = p.demultiply();
                let channel = |i: usize, v: u8| {
                    ((u32::from(v) * u32::from(mul[i]) + 127) / 255 + u32::from(plus[i])).min(255)
                        as u8
                };
                *p = tiny_skia::ColorU8::from_rgba(
                    channel(1, c.red()),
                    channel(2, c.green()),
                    channel(3, c.blue()),
                    c.alpha(),
                )
                .premultiply();
            }
            return;
        }
        let mut paint = display::paint(self.color);
        paint.blend_mode = self.mode;
        paint.anti_alias = false;
        let r = Rect::from_xywh(0., 0., image.width() as f32, image.height() as f32).unwrap();
        image.fill_rect(r, &paint, Transform::identity(), None);
    }
    fn solid(self, color: u32) -> u32 {
        let mut dot = Pixmap::new(1, 1).unwrap();
        let [a, r, g, b] = color.to_be_bytes();
        dot.fill(tiny_skia::Color::from_rgba8(r, g, b, a));
        self.apply(&mut dot);
        let out = dot.pixels()[0].demultiply();
        u32::from_be_bytes([out.alpha(), out.red(), out.green(), out.blue()])
    }
}

#[derive(Clone, Copy)]
struct Brush {
    mask_filter: u32,
    shadow: (f32, f32, f32, u32),
    shader: u32,
    tint: Option<Tint>,
    xfer: Option<(u32, tiny_skia::BlendMode)>,
    color: u32,
    flags: u32,
    hinting: u32,
    spacing: f32,
    skew: f32,
    features: u32,
    variations: u32,
    axes: [Option<(ttf_parser::Tag, f32)>; 8],
    locales: u32,
    tabular: bool,
    typeface: u32,
    weight: u32,
    italic: bool,
    cap: tiny_skia::LineCap,
    join: tiny_skia::LineJoin,
    miter: f32,
    width: f32,
    size: f32,
    scale: f32,
    style: &'static str,
    align: &'static str,
}
impl Default for Brush {
    fn default() -> Self {
        Self {
            mask_filter: 0,
            shadow: (0., 0., 0., 0),
            shader: 0,
            color: 0xff000000,
            tint: None,
            xfer: None,
            flags: 0,
            hinting: 1,
            spacing: 0.,
            skew: 0.,
            features: 0,
            variations: 0,
            axes: [None; 8],
            locales: 0,
            tabular: false,
            typeface: 0,
            weight: 400,
            italic: false,
            cap: tiny_skia::LineCap::Butt,
            join: tiny_skia::LineJoin::Miter,
            miter: 4.,
            width: 0.,
            size: 16.,
            scale: 1.,
            style: "FILL",
            align: "LEFT",
        }
    }
}
impl Brush {
    fn paint(self) -> Paint<'static> {
        let mut paint = display::paint(self.tint.map_or(self.color, |t| t.solid(self.color)));
        paint.anti_alias = self.flags & 1 != 0;
        if let Some((_, mode)) = self.xfer {
            paint.blend_mode = mode;
        }
        paint
    }
    fn face(self, data: Option<&[u8]>) -> Result<(Face<'_>, f32)> {
        let mut face = Face::parse(
            match data {
                Some(raw) => raw,
                None => display::font()?,
            },
            0,
        )
        .map_err(|_| anyhow::anyhow!("字型無效"))?;
        if self.weight != 400 {
            face.set_variation(ttf_parser::Tag::from_bytes(b"wght"), self.weight as f32);
        }
        for (tag, value) in self.axes.into_iter().flatten() {
            face.set_variation(tag, value);
        }
        let scale = self.size / face.units_per_em() as f32;
        Ok((face, scale))
    }
    // tnum 以最大數字寬度建立固定字格，量測與實際筆位共用同一個值。
    fn digit_width(self, face: &Face) -> Option<f32> {
        self.tabular.then(|| {
            ('0'..='9')
                .filter_map(|c| face.glyph_index(c).and_then(|g| face.glyph_hor_advance(g)))
                .max()
                .unwrap_or_default() as f32
        })
    }
    fn glyphs(
        self,
        data: Option<&[u8]>,
        text: &str,
        mut left: f32,
        top: f32,
        mut visit: impl FnMut(&tiny_skia::Path),
    ) -> Result<()> {
        ensure!(text.len() <= 16384, "繪圖字串過長");
        let (face, scale) = self.face(data)?;
        let fallback = if data.is_some() {
            self.face(None).ok()
        } else {
            None
        };
        let sx = scale * self.scale;
        if sx == 0. {
            return Ok(());
        }
        let digit = self.digit_width(&face);
        let origin = left;
        for ch in text.chars() {
            if ch == '\t' {
                left = origin + (((left - origin) / 20.).floor() + 1.) * 20.;
                continue;
            }
            let (face, scale) = match &fallback {
                Some((other, size)) if face.glyph_index(ch).is_none() => (other, *size),
                _ => (&face, scale),
            };
            let sx = scale * self.scale;
            let glyph = face.glyph_index(ch).unwrap_or(ttf_parser::GlyphId(0));
            let natural = f32::from(face.glyph_hor_advance(glyph).unwrap_or(0));
            let advance = digit.filter(|_| ch.is_ascii_digit()).unwrap_or(natural);
            let mut g = display::Glyph(PathBuilder::new());
            if face.outline_glyph(glyph, &mut g).is_some()
                && let Some(path) = g.0.finish()
            {
                let glyph_to_view = Transform::from_row(
                    sx,
                    0.,
                    ((if self.italic { 0.2 } else { 0. }) - self.skew) * scale,
                    -scale,
                    left + (advance - natural) * sx * 0.5,
                    top,
                );
                if let Some(path) = path.transform(glyph_to_view) {
                    visit(&path);
                }
            }
            left += sx * advance + self.spacing * self.size * self.scale;
        }

        Ok(())
    }
    fn bounds(self, data: Option<&[u8]>, text: &str) -> Result<[u32; 4]> {
        let (mut l, mut t, mut r, mut b) = (
            f32::INFINITY,
            f32::INFINITY,
            f32::NEG_INFINITY,
            f32::NEG_INFINITY,
        );
        self.glyphs(data, text, 0., 0., |path| {
            let rect = path.compute_tight_bounds().unwrap_or(path.bounds());
            l = l.min(rect.left());
            t = t.min(rect.top());
            r = r.max(rect.right());
            b = b.max(rect.bottom());
        })?;
        if r <= l || b <= t {
            return Ok([0; 4]);
        }
        Ok([l.floor(), t.floor(), r.ceil(), b.ceil()].map(|x| x as i32 as u32))
    }
    fn width_of(self, data: Option<&[u8]>, text: &str) -> Result<f32> {
        ensure!(text.len() <= 16384, "量測字串過長");
        Ok(self.measurer(data)?.0(text))
    }
    fn measurer<'a>(self, data: Option<&'a [u8]>) -> Result<(impl Fn(&str) -> f32 + use<'a>, f32)> {
        let b = self;
        let (face, scale) = b.face(data)?;
        let fallback = if data.is_some() {
            b.face(None).ok()
        } else {
            None
        };
        let digit = b.digit_width(&face);
        let spacing = b.spacing * b.size * b.scale;
        Ok((
            move |s: &str| {
                let mut width = 0f32;
                for (i, ch) in s.chars().enumerate() {
                    if ch == '\t' {
                        width = ((width / 20.).floor() + 1.) * 20.;
                        continue;
                    }
                    let (face, scale) = match &fallback {
                        Some((other, size)) if face.glyph_index(ch).is_none() => (other, *size),
                        _ => (&face, scale),
                    };
                    let glyph = face.glyph_index(ch).unwrap_or(ttf_parser::GlyphId(0));
                    if i > 0 {
                        width += spacing;
                    }
                    width += digit
                        .filter(|_| ch.is_ascii_digit())
                        .unwrap_or_else(|| f32::from(face.glyph_hor_advance(glyph).unwrap_or(0)))
                        * scale
                        * b.scale;
                }
                width
            },
            spacing,
        ))
    }
}
// save 只複製座標系並共用當前裁切，下一次 clip 才配置新的裝置座標遮罩。
struct SavedSurface {
    parent: Pixmap,
    paint: tiny_skia::PixmapPaint,
    tint: Option<Tint>,
    mask: Option<Rc<tiny_skia::Mask>>,
}
#[derive(Default)]
pub(super) struct CanvasState {
    saved: Option<Box<SavedSurface>>,
    pub(super) matrix: Transform,
    pub(super) clip: Option<Rc<tiny_skia::Mask>>,
}
impl From<Transform> for CanvasState {
    fn from(matrix: Transform) -> Self {
        Self {
            matrix,
            clip: None,
            saved: None,
        }
    }
}

#[derive(Clone, Default)]
struct Contour {
    start: (f32, f32),
    closed: bool,
}
enum ShaderSource {
    Bitmap(u32, tiny_skia::SpreadMode),
    Gradient(tiny_skia::Shader<'static>),
}
struct Shader {
    source: ShaderSource,
    local: Transform,
}
#[derive(Default)]
pub(super) struct Graphics {
    pub(super) gpu: bool,
    pub(super) allow_plane: bool,
    pub(super) plane: Option<super::surface_view::VideoPlane>,
    pub(super) layers: HashMap<u32, Vec<layer_drawable::Layer>>,
    pub(super) regions: HashMap<u32, Vec<(i32, i32, i32)>>,
    pub(super) textures: HashMap<u32, super::surface::Texture>,
    pub(super) holders: HashMap<u32, super::surface_view::Holder>,
    pub(super) gradients: HashMap<u32, super::gradient::Gradient>,
    pub(super) vector_playback: HashMap<u32, super::vector::Playback>,
    brushes: HashMap<u32, Brush>,
    ripple_paint: u32,
    label_paint: u32,
    pub(super) lines: HashMap<u32, Rc<text_layout::Layout>>,
    pub(super) builders: HashMap<u32, text_layout::Options>,
    fonts: HashMap<(String, u32, bool), u32>,
    asset_fonts: HashMap<u32, Rc<[u8]>>,
    font_paths: HashMap<String, u32>,
    view_matrices: HashMap<u32, u32>,
    paths: HashMap<u32, (PathBuilder, FillRule, Contour)>,
    measures: HashMap<u32, path_ops::Measure>,
    pub(super) bitmaps: HashMap<u32, Pixmap>,
    pub(super) bitmap_configs: HashMap<u32, u32>,
    // Android 報告的原始位元組數和實際保留的 RGBA 配額分別計算。
    bitmap_allocations: HashMap<u32, (u32, usize)>,
    immutable_alpha: HashMap<u32, bool>,
    straight_alpha: std::collections::HashSet<u32>,
    recycled: HashMap<u32, [u32; 2]>,
    pub(super) densities: HashMap<u32, u32>,
    pictures: HashMap<u32, picture::Picture>,
    bitmap_canvases: HashMap<u32, (u32, Vec<CanvasState>)>,
    pub(super) bitmap_ids: HashMap<u32, u32>,
    pub(super) matrices: HashMap<u32, Transform>,
    shaders: HashMap<u32, Shader>,
    pub(super) outlines: HashMap<u32, render_node::Outline>,
    pub(super) nodes: HashMap<u32, render_node::Node>,
    pub(super) surface: Option<Pixmap>,
    pub(super) canvas: u32,
    pub(super) stack: Vec<CanvasState>,
    pub(super) recording: Vec<render_node::Recording>,
    pub(super) draws: u32,
    pub(super) drawing_time: u64,
    pub(super) drawn_children: std::collections::HashSet<u32>,
    pub(super) child_ranks: HashMap<u32, HashMap<u32, usize>>,
}
pub(super) fn number(bits: u32) -> Result<f32> {
    let value = f32::from_bits(bits);
    ensure!(value.is_finite() && value.abs() <= 1e7, "繪圖數值超出範圍");
    Ok(value)
}
impl App {
    pub(super) fn transform_view_matrix(
        &mut self,
        id: u32,
        matrix: u32,
        local: bool,
    ) -> Result<u32> {
        let previous = self.matrix_value(matrix)?;
        let mut transform = Transform::identity();
        let mut child = id;
        for _ in 0..64 {
            let [x, y, ..] = self.obj(child)?.bounds;
            let parent = self.view_parent(child);
            let (mut dx, mut dy) = (x as f32, y as f32);
            if parent != 0 {
                let p = self.obj(parent)?;
                dx -= p.bounds[0] as f32 + p.scroll[0] as i32 as f32;
                dy -= p.bounds[1] as f32 + p.scroll[1] as i32 as f32;
            }
            let (view, _) = self.view_transform(child)?;
            transform = Transform::from_translate(dx, dy)
                .pre_concat(view)
                .pre_concat(transform);
            if parent == 0 {
                let result = if local {
                    previous.post_concat(transform.invert().context("檢視矩陣不可逆")?)
                } else {
                    previous.pre_concat(transform)
                };
                ensure!(result.is_finite(), "無效的檢視矩陣");
                self.graphics.matrices.insert(matrix, result);
                return Ok(0);
            }
            child = parent;
        }
        bail!("檢視層次過深或循環")
    }
    pub(super) fn view_matrix(&mut self, id: u32) -> Result<u32> {
        let (value, _) = self.view_transform(id)?;
        let matrix = if let Some(&id) = self.graphics.view_matrices.get(&id) {
            id
        } else {
            let matrix = self.named(MATRIX, "")?;
            self.graphics.view_matrices.insert(id, matrix);
            matrix
        };
        self.graphics.matrices.insert(matrix, value);
        Ok(matrix)
    }
    pub(super) fn view_paint(&mut self, view: u32) -> Result<u32> {
        let v = self.obj(view)?;
        if v.text_paint != 0 {
            return Ok(v.text_paint);
        }
        let color = v.color.unwrap_or(0xff000000);
        let id = self.named(TEXT_PAINT, "")?;
        self.charge(size_of::<Brush>())?;
        self.graphics.brushes.insert(
            id,
            Brush {
                color,
                flags: 1,
                ..Default::default()
            },
        );
        self.view_mut(view)?.text_paint = id;
        Ok(id)
    }
    // 與 paint_text_row 採用相同的字型縮放和單行基線，供橫列容器對齊文字。
    // 沿用 Paint.FontMetricsInt 的捨入方式。只在首行上方與末行下方加入字型外框的差距。
    pub(super) fn font_padding(&self, view: u32, pen: u32) -> Result<[u32; 2]> {
        if self.obj(view)?.omit_font_padding {
            return Ok([0, 0]);
        }
        let data = self.font_bytes(pen);
        let brush = self.graphics.brushes.get(&pen).context("缺少文字畫筆")?;
        let (face, scale) = brush.face(data.as_deref())?;
        let bounds = face.global_bounding_box();
        let ascent = (-f32::from(face.ascender()) * scale).round();
        let descent = (-f32::from(face.descender()) * scale).round();
        Ok([
            (ascent - (-f32::from(bounds.y_max) * scale).floor()) as u32,
            ((-f32::from(bounds.y_min) * scale).ceil() - descent) as u32,
        ])
    }
    pub(super) fn widget_baseline(&mut self, id: u32) -> Result<u32> {
        if !self.is_type(id, "Landroid/widget/TextView;")? {
            return Ok(u32::MAX);
        }
        let pen = self.view_paint(id)?;
        let [_, t, _, b] = self.resolved_padding(id)?;
        let v = self.obj(id)?;
        let height = v.measured.map_or(v.bounds[3], |s| s[1] & 0xffffff);
        let [top, bottom] = self.font_padding(id, pen)?;
        let t = t.saturating_add(top);
        let h = height
            .saturating_sub(t)
            .saturating_sub(b)
            .saturating_sub(bottom);
        let brush = self.graphics.brushes.get(&pen).context("缺少文字畫筆")?;
        let font = brush.size.min(0.85 * h as f32);
        Ok(t.saturating_add((h as f32 * 0.5 + font * 0.34).round() as u32))
    }
    pub(super) fn paint_label(
        &mut self,
        view: u32,
        id: u32,
        img: &mut Pixmap,
        [x, y, w, h]: [u32; 4],
        text: &str,
        color: u32,
    ) -> Result<()> {
        if w < 4 || h < 4 || text.is_empty() {
            return Ok(());
        }
        let [top, bottom] = self.font_padding(view, id)?;
        let (y, h) = if h > top.saturating_add(bottom).saturating_add(3) {
            (y.saturating_add(top), h - top - bottom)
        } else {
            (y, h)
        };
        let text = text.chars().take(160).collect::<String>();
        let v = self.obj(view)?;
        let field = |key: &str| {
            v.fields
                .get(&Member::new("Landroid/view/View;", key, "I"))
                .copied()
                .unwrap_or(i32::MAX as u64) as u32
        };
        let single = field("MaxLines") == 1
            || v.fields
                .get(&Member::new("Landroid/widget/TextView;", "singleLine", "Z"))
                .copied()
                == Some(1);
        if !single && (text.contains('\n') || v.line_spacing.is_some()) {
            let max = field("MaxLines").min(160) as usize;
            let data = self.font_bytes(id);
            let (measure, _) = self.line_measure(id, data.as_deref())?;
            let mut rows = Vec::new();
            let mut start = 0;
            use unicode_segmentation::UnicodeSegmentation;
            for (i, part) in text.grapheme_indices(true) {
                if part.ends_with('\n') {
                    rows.push(start..i);
                    start = i + part.len();
                } else if !v.horizontal_text
                    && i > start
                    && measure(&text[start..i + part.len()]) > w as f32
                {
                    rows.push(start..i);
                    start = i;
                }
            }
            rows.push(start..text.len());
            rows.truncate(max);
            if rows.len() != 1 || rows[0].len() != text.len() {
                let line = self.text_line_height(id)?;
                let step = self.line_step(view, line)?;
                let total = step
                    .saturating_mul(rows.len().saturating_sub(1) as u32)
                    .saturating_add(line);
                let mut offset = h.saturating_sub(total) / 2;
                for row in rows {
                    if offset >= h {
                        break;
                    }
                    let units = text[..row.start].encode_utf16().count() as u32;
                    let row = &text[row];
                    self.paint_text_row(
                        view,
                        id,
                        img,
                        [x, y.saturating_add(offset), w, line.min(h - offset)],
                        row,
                        color,
                        units,
                    )?;
                    offset = offset.saturating_add(step);
                }
                return Ok(());
            }
        }
        self.paint_text_row(view, id, img, [x, y, w, h], &text, color, 0)
    }
    fn paint_text_row(
        &mut self,
        view: u32,
        id: u32,
        img: &mut Pixmap,
        [x, y, w, h]: [u32; 4],
        text: &str,
        color: u32,
        offset: u32,
    ) -> Result<()> {
        if text.is_empty() {
            return Ok(());
        }
        let mut base = *self.graphics.brushes.get(&id).context("缺少文字畫筆")?;
        base.color = color;
        let mut spans = Vec::new();
        for &(tag, from, to, _) in &self.obj(view)?.spans {
            if tag == 0 || from >= to || from >= 320 {
                continue;
            }
            let ty = &self.obj(tag)?.ty;
            if matches!(
                ty.as_str(),
                text_style::FG
                    | text_style::BG
                    | text_style::ABS
                    | text_style::REL
                    | text_style::STYLE
                    | text_style::FACE
                    | text_style::UNDER
                    | text_style::STRIKE
                    | text_style::SUB
                    | text_style::SUPER
            ) {
                spans.push((tag, from, to));
            }
        }
        ensure!(spans.len() <= 2048, "文字樣式過多");
        // 範圍是 UTF-16 碼元，分段時不能直接用作 UTF-8 位移。
        let mut cuts = vec![(0usize, offset)];
        let mut unit = offset;
        for (i, c) in text.char_indices() {
            if i != 0 && spans.iter().any(|&(_, l, r)| unit == l || unit == r) {
                cuts.push((i, unit));
            }
            unit += c.len_utf16() as u32;
        }
        cuts.push((text.len(), unit));
        let mut runs = Vec::new();
        let mut width = 0f32;
        let mut height = base.size;
        if !spans.is_empty() && self.graphics.label_paint == 0 {
            self.graphics.label_paint = self.named(TEXT_PAINT, "")?;
        }
        let p = self.graphics.label_paint;
        for chunk in cuts.windows(2) {
            let [(from, lo), (to, hi)] = [chunk[0], chunk[1]];
            let part = &text[from..to];
            let (mut brush, mut shift, mut bg) = (base, 0f32, 0u32);
            if !spans.is_empty() {
                self.graphics.brushes.insert(p, base);
                self.obj_mut(p)?.fields = Default::default();
                for &(tag, l, r) in &spans {
                    if r <= lo || l >= hi {
                        continue;
                    }
                    self.tick()?;
                    let key = Member::new(
                        &self.obj(tag)?.ty,
                        "updateDrawState",
                        "(Landroid/text/TextPaint;)V",
                    );
                    self.style_span(&key, &[tag, p])?;
                }
                brush = self.graphics.brushes[&p];
                let attr = |key| {
                    self.objects[p as usize]
                        .fields
                        .get(&Member::new(TEXT_PAINT, key, "I"))
                        .copied()
                        .unwrap_or_default() as u32
                };
                shift = attr("baselineShift") as i32 as f32;
                bg = attr("bgColor");
            }
            let advance = brush.width_of(
                self.graphics
                    .asset_fonts
                    .get(&brush.typeface)
                    .map(AsRef::as_ref),
                part,
            )?;
            width += advance;
            height = height.max(brush.size + shift.abs());
            runs.push((part, brush, shift, bg, advance));
        }
        let scale = 1f32
            .min(0.85 * h as f32 / height.max(1.))
            .min(w as f32 * 0.98 / width.max(1.));
        let v = self.obj(view)?;
        let gravity = v.gravity.or_else(|| v.is_editor().then_some(0x00800013));
        let mode = self.text_mode(view, true)?;
        let align = match mode {
            4 => 1,
            5 | 6 => {
                if (mode == 5) == (self.layout_dir(view)? == 1) {
                    5
                } else {
                    3
                }
            }
            2 | 3 => {
                let direction = match self.text_mode(view, false)? {
                    2 => "ANYRTL_LTR",
                    3 => "LTR",
                    4 => "RTL",
                    5 => {
                        if configuration::locale_direction(&self.locale.java) != 0 {
                            "RTL"
                        } else {
                            "LTR"
                        }
                    }
                    6 => "FIRSTSTRONG_LTR",
                    7 => "FIRSTSTRONG_RTL",
                    _ => {
                        if self.layout_dir(view)? != 0 {
                            "FIRSTSTRONG_RTL"
                        } else {
                            "FIRSTSTRONG_LTR"
                        }
                    }
                };
                if (mode == 2) == configuration::direction(direction, text.encode_utf16())? {
                    5
                } else {
                    3
                }
            }
            _ => {
                if let Some(g) = gravity {
                    api::absolute_gravity(g, self.layout_dir(view)?) & 7
                } else {
                    1
                }
            }
        };
        let free = (w as f32 - width * scale).max(0.);
        let mut left = x as f32
            + match align {
                5 => free,
                1 => free * 0.5,
                _ => 0.,
            };
        for (part, mut b, shift, bg, advance) in runs {
            b.size *= scale;
            let top = y as f32 + h as f32 * 0.5 + (base.size.min(height) * 0.34 + shift) * scale;
            let width = advance * scale;
            let paint = b.paint();
            if bg >> 24 != 0
                && let Some(r) =
                    tiny_skia::Rect::from_xywh(left, top - b.size * 0.85, width, b.size)
            {
                img.fill_rect(r, &display::paint(bg), Transform::identity(), None);
            }
            b.glyphs(
                self.graphics
                    .asset_fonts
                    .get(&b.typeface)
                    .map(AsRef::as_ref),
                part,
                left,
                top,
                |p| {
                    img.fill_path(
                        p,
                        &paint,
                        tiny_skia::FillRule::Winding,
                        Transform::identity(),
                        None,
                    )
                },
            )?;
            for (flag, line) in [(8, 0.1f32), (16, -0.3f32)] {
                if b.flags & flag != 0
                    && let Some(r) = tiny_skia::Rect::from_xywh(
                        left,
                        top + line * b.size,
                        width,
                        (b.size / 16.).max(1.),
                    )
                {
                    img.fill_rect(r, &paint, Transform::identity(), None);
                }
            }
            left += width;
        }
        Ok(())
    }
    pub(super) fn typeface(&mut self, family: &str, weight: u32, italic: bool) -> Result<u32> {
        if weight > 1000 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "字重超過範圍");
        }
        // 名稱只用於選取字族。外部名稱不能當成檔名或 URL。
        let family = match family {
            "monospace"
            | "serif"
            | "sans-serif-condensed"
            | "sans-serif-medium"
            | "sans-serif-light" => family,
            _ => "sans-serif",
        };
        self.font_variant(family, weight, italic, None)
    }
    fn font_variant(
        &mut self,
        family: &str,
        weight: u32,
        italic: bool,
        asset: Option<Rc<[u8]>>,
    ) -> Result<u32> {
        if weight > 1000 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "字重超過範圍");
        }
        let key = (family.to_owned(), weight, italic);
        if let Some(&id) = self.graphics.fonts.get(&key) {
            return Ok(id);
        }
        let id = self.named(TYPEFACE, family)?;
        self.obj_mut(id)?.scalar = (u64::from(weight) << 1) | u64::from(italic);
        if let Some(data) = asset {
            self.graphics.asset_fonts.insert(id, data);
        }
        self.graphics.fonts.insert(key, id);
        Ok(id)
    }
    fn asset_font(&mut self, manager: u32, path: u32) -> Result<u32> {
        if manager == 0 || path == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "未指定字型資產");
        }
        ensure!(
            manager == self.asset_manager && self.obj(manager)?.ty == archive::ASSET_MANAGER,
            "無效資產管理器"
        );
        let name = self.obj(path)?.text.clone();
        let key = format!("assets/{name}");
        if let Some(id) = self.graphics.font_paths.get(&key) {
            return Ok(*id);
        }
        let Some(asset) = self.asset_file(&name)? else {
            return self.exception("Ljava/lang/RuntimeException;", "找不到指定的字型資產");
        };
        ensure!(
            asset.len <= 16 * 1024 * 1024 && self.graphics.font_paths.len() < 128,
            "字型資產超限"
        );
        self.charge(asset.len)?;
        let mut raw = Vec::with_capacity(asset.len);
        self.send_asset(asset, &mut raw)?;
        self.decode_font(key, raw)
    }
    fn decode_font(&mut self, name: String, raw: Vec<u8>) -> Result<u32> {
        let Ok(face) = Face::parse(&raw, 0) else {
            return self.exception("Ljava/lang/RuntimeException;", "字型格式不符");
        };
        let italic = face.is_italic();
        let weight = u32::from(face.weight().to_number());
        let family = format!("asset:{}", self.graphics.font_paths.len());
        let id = self.font_variant(&family, weight, italic, Some(Rc::from(raw)))?;
        self.graphics.font_paths.insert(name, id);
        Ok(id)
    }
    // 字族名稱由呼叫端以 Typeface.create 處理。只從本套件 res/ 讀取實際字型檔。
    pub(super) fn resource_font(&mut self, path: &str) -> Result<u32> {
        if !path.starts_with("res/") {
            return Ok(0);
        }
        if let Some(&id) = self.graphics.font_paths.get(path) {
            return Ok(id);
        }
        ensure!(self.graphics.font_paths.len() < 128, "字型資源過多");
        let raw = self.file(path)?;
        self.charge(raw.len())?;
        if !path.ends_with(".xml") {
            return self.decode_font(path.to_owned(), raw);
        }
        // 靜態字族以一般字重與正體為目標。沒有本地檔案的提供者不可直接存取網路。
        let mut choices = Vec::new();
        xml::walk_layout(&raw, |tag| {
            if tag.name == "font"
                && let Some(file) = tag.attrs.get("font").filter(|a| a.kind == 1)
            {
                if choices.len() >= 64 {
                    return None;
                }
                let weight = tag.data("fontWeight").filter(|n| (1..=1000).contains(n));
                let italic = tag.data("fontStyle").map(|n| n == 1);
                choices.push((file.data, weight, italic));
            }
            Some(())
        })
        .context("字族 XML 無效")?;
        let Some((file, weight, italic)) = choices.into_iter().min_by_key(|&(_, w, i)| {
            w.unwrap_or(400).abs_diff(400) * 2 + u32::from(i.unwrap_or(false))
        }) else {
            return Ok(0);
        };
        let child = self.res_text(file)?;
        ensure!(!child.ends_with(".xml"), "字族成員必須是字型檔");
        let base = self.resource_font(&child)?;
        if base == 0 {
            return Ok(0);
        }
        let obj = self.obj(base)?;
        let weight = weight.unwrap_or((obj.scalar >> 1) as u32);
        let italic = italic.unwrap_or(obj.scalar & 1 != 0);
        let family = obj.text.clone();
        let data = self.graphics.asset_fonts.get(&base).cloned();
        let id = self.font_variant(&family, weight, italic, data)?;
        ensure!(self.graphics.font_paths.len() < 128, "字型資源過多");
        self.graphics.font_paths.insert(path.to_owned(), id);
        Ok(id)
    }
    pub(super) fn typeface_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少字型")?;
        match (m.name.as_str(), m.sig.as_str(), params) {
            (
                "createFromAsset",
                "(Landroid/content/res/AssetManager;Ljava/lang/String;)Landroid/graphics/Typeface;",
                [path],
            ) => self.asset_font(id, *path),
            (
                "create",
                "(Ljava/lang/String;I)Landroid/graphics/Typeface;"
                | "(Landroid/graphics/Typeface;I)Landroid/graphics/Typeface;",
                [style],
            ) => {
                let family = if id == 0 {
                    String::new()
                } else {
                    self.obj(id)?.text.clone()
                };
                let weight = if style & 1 != 0 {
                    700
                } else {
                    match family.as_str() {
                        "sans-serif-medium" => 500,
                        "sans-serif-light" => 300,
                        _ => 400,
                    }
                };
                if let Some(data) = self.graphics.asset_fonts.get(&id).cloned() {
                    return self.font_variant(&family, weight, style & 2 != 0, Some(data));
                }
                self.typeface(&family, weight, style & 2 != 0)
            }
            ("defaultFromStyle", "(I)Landroid/graphics/Typeface;", []) => self.typeface(
                "sans-serif",
                if id & 1 != 0 { 700 } else { 400 },
                id & 2 != 0,
            ),
            (
                "create",
                "(Landroid/graphics/Typeface;IZ)Landroid/graphics/Typeface;",
                [weight, italic],
            ) => {
                let family = if id == 0 {
                    String::new()
                } else {
                    self.obj(id)?.text.clone()
                };
                if let Some(data) = self.graphics.asset_fonts.get(&id).cloned() {
                    return self.font_variant(&family, *weight, *italic != 0, Some(data));
                }
                self.typeface(&family, *weight, *italic != 0)
            }
            ("equals", "(Ljava/lang/Object;)Z", [other]) => Ok((id == *other).into()),
            ("hashCode", "()I", []) => Ok(id),
            (name, "()Z" | "()I", []) => {
                let packed = self.obj(id)?.scalar as u32;
                let weight = packed >> 1;
                let bold = u32::from(weight >= 600);
                match name {
                    "getStyle" => Ok(bold | ((packed & 1) << 1)),
                    "getWeight" => Ok(weight),
                    "isBold" => Ok(bold),
                    "isItalic" => Ok(packed & 1),
                    _ => bail!("未支援此字型屬性"),
                }
            }
            _ => bail!("未支援此字型操作"),
        }
    }
    pub(super) fn snapshot_outline_path(
        &mut self,
        id: u32,
    ) -> Result<Option<(Rc<tiny_skia::Path>, FillRule)>> {
        let (path, rule, _) = self.graphics.paths.get(&id).context("缺少輪廓路徑")?;
        let Some(shape) = path.clone().finish() else {
            return Ok(None);
        };
        let rule = *rule;
        self.charge(path.len() * 32)?;
        Ok(Some((Rc::new(shape), rule)))
    }
    pub(super) fn path_measure(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少路徑量測器")?;
        match (m.name.as_str(), rest) {
            ("<init>", []) | ("<init>" | "setPath", [_, _]) => {
                let path = rest.first().copied().unwrap_or(0);
                let state = if path == 0 {
                    path_ops::Measure::default()
                } else {
                    let src = &self.graphics.paths.get(&path).context("缺少待量測路徑")?.0;
                    path_ops::Measure::new(src, rest[1] != 0).context("量測路徑過長")?
                };
                if let Some(old) = self.graphics.measures.remove(&id) {
                    self.allocated -= old.bytes();
                } else {
                    self.charge(64)?;
                }
                self.charge(state.bytes())?;
                self.graphics.measures.insert(id, state);
                return Ok(0);
            }
            ("nextContour", []) => {
                return Ok(self
                    .graphics
                    .measures
                    .get_mut(&id)
                    .context("路徑量測器不存在")?
                    .next()
                    .into());
            }
            _ => (),
        }
        let row = self
            .graphics
            .measures
            .get(&id)
            .context("路徑量測器不存在")?
            .row();
        match (m.name.as_str(), rest) {
            ("getLength", []) => Ok(row.map_or(0., |r| r.length() as f32).to_bits()),
            ("isClosed", []) => Ok(row.is_some_and(|r| r.closed).into()),
            ("getPosTan", [d, pos, tan]) => {
                for a in [*pos, *tan] {
                    if a != 0 && (self.obj(a)?.ty != "[F" || self.obj(a)?.items.len() < 2) {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "路徑座標需要兩個元素",
                        );
                    }
                }
                let Some(row) = row else { return Ok(0) };
                let (p, t) = row.sample(number(*d)? as f64);
                for (a, v) in [(*pos, p), (*tan, t)] {
                    if a != 0 {
                        self.obj_mut(a)?.items[..2].copy_from_slice(&v.map(f32::to_bits));
                    }
                }
                Ok(1)
            }
            ("getSegment", [a, b, dst, mov]) => {
                let Some(row) = row else { return Ok(0) };
                let from = (number(*a)? as f64).max(0.);
                let to = (number(*b)? as f64).min(row.length());
                if from >= to {
                    return Ok(0);
                }
                let points = row.segment(from, to);
                let (path, _, cur) = self.graphics.paths.get_mut(dst).context("缺少輸出路徑")?;
                let before = path.len();
                ensure!(before + points.len() + 1 <= 16384, "輸出路徑過長");
                if *mov != 0 {
                    cur.start = (points[0][0], points[0][1]);
                    path.move_to(cur.start.0, cur.start.1);
                }
                cur.closed = false;
                for &[x, y] in &points[1..] {
                    path.line_to(x, y);
                }
                let added = path.len() - before;
                self.charge(added * 32)?;
                Ok(1)
            }
            _ => bail!("尚未支援路徑量測 {}", m.name),
        }
    }
    pub(super) fn path_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少路徑")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let arg = |i: usize| args.get(i).copied().context("缺少路徑參數");
        let f = |i| number(arg(i)?);
        if name == "<init>" && sig == "()V" {
            self.graphics.paths.insert(
                id,
                (PathBuilder::new(), FillRule::Winding, Contour::default()),
            );
            return Ok(0);
        }
        if matches!(name, "<init>" | "set") && sig == "(Landroid/graphics/Path;)V" {
            let source = arg(1)?;
            let bytes = self
                .graphics
                .paths
                .get(&source)
                .context("缺少來源路徑")?
                .0
                .len()
                * 32;
            if let Some((old, _, _)) = self.graphics.paths.get(&id) {
                self.allocated -= old.len() * 32;
            }
            self.charge(bytes)?;
            self.graphics
                .paths
                .insert(id, self.graphics.paths[&source].clone());
            return Ok(0);
        }
        if name == "op" {
            let (a, b, op) = match sig {
                "(Landroid/graphics/Path;Landroid/graphics/Path$Op;)Z" => (id, arg(1)?, arg(2)?),
                "(Landroid/graphics/Path;Landroid/graphics/Path;Landroid/graphics/Path$Op;)Z" => {
                    (arg(1)?, arg(2)?, arg(3)?)
                }
                _ => bail!("未知路徑運算簽章"),
            };
            if a == 0 || b == 0 || op == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少路徑或運算");
            }
            let paths = &self.graphics.paths;
            let (a, ar, _) = paths.get(&a).context("缺少第一條路徑")?;
            let (b, br, _) = paths.get(&b).context("缺少第二條路徑")?;
            let Some(result) = path_ops::combine(a, *ar, b, *br, &self.obj(op)?.text) else {
                return Ok(0);
            };
            // 另一條路徑可能與輸出共用同一物件。運算成功後才替換，失敗時保留原內容。
            let old = paths.get(&id).context("缺少結果路徑")?.0.len();
            self.charge(result.len().saturating_sub(old) * 32)?;
            self.allocated -= old.saturating_sub(result.len()) * 32;
            let start = result.last_point().map_or((0., 0.), |p| (p.x, p.y));
            let closed = result.len() != 0;
            self.graphics
                .paths
                .insert(id, (result, FillRule::EvenOdd, Contour { start, closed }));
            return Ok(1);
        }
        if name == "setFillType" && sig == "(Landroid/graphics/Path$FillType;)V" {
            let rule = match self.obj(arg(1)?)?.text.as_str() {
                "WINDING" => FillRule::Winding,
                "EVEN_ODD" => FillRule::EvenOdd,
                _ => bail!("不支援反向路徑填色"),
            };
            self.graphics.paths.get_mut(&id).context("路徑尚未建立")?.1 = rule;
            return Ok(0);
        }
        if matches!(name, "addPath" | "transform" | "offset") {
            let (src, dst, transform) = match (name, sig) {
                ("addPath", "(Landroid/graphics/Path;)V") => (arg(1)?, id, Transform::identity()),
                ("addPath", "(Landroid/graphics/Path;FF)V") => {
                    (arg(1)?, id, Transform::from_translate(f(2)?, f(3)?))
                }
                ("addPath", "(Landroid/graphics/Path;Landroid/graphics/Matrix;)V") => {
                    (arg(1)?, id, self.matrix_value(arg(2)?)?)
                }
                ("offset", "(FF)V" | "(FFLandroid/graphics/Path;)V") => (
                    id,
                    args.get(3).copied().unwrap_or(id),
                    Transform::from_translate(f(1)?, f(2)?),
                ),
                (
                    "transform",
                    "(Landroid/graphics/Matrix;)V"
                    | "(Landroid/graphics/Matrix;Landroid/graphics/Path;)V",
                ) => (
                    id,
                    args.get(2).copied().unwrap_or(id),
                    self.matrix_value(arg(1)?)?,
                ),
                _ => bail!("路徑轉換參數有誤"),
            };
            let dst = if dst == 0 { id } else { dst };
            let (source, fill, source_contour) =
                self.graphics.paths.get(&src).context("缺少來源路徑")?;
            let (fill, mut contour) = (*fill, source_contour.clone());
            let mut start = tiny_skia::Point::from_xy(contour.start.0, contour.start.1);
            transform.map_point(&mut start);
            contour.start = (start.x, start.y);
            let shape = source
                .clone()
                .finish()
                .map(|p| p.transform(transform).context("路徑轉換超限"))
                .transpose()?;
            let (dest, rule, current) =
                self.graphics.paths.get_mut(&dst).context("缺少目的路徑")?;
            let before = dest.len();
            if name != "addPath" {
                *dest = PathBuilder::new();
                *rule = fill;
                *current = Contour::default();
            }
            if let Some(p) = shape {
                dest.push_path(&p);
                *current = contour;
            }
            let n = dest.len();
            ensure!(n <= 16384, "路徑過長");
            self.allocated -= before.saturating_sub(n) * 32;
            self.charge(n.saturating_sub(before) * 32)?;
            return Ok(0);
        }
        if matches!(name, "arcTo" | "addArc") {
            let (rect, start, sweep, force) = match sig {
                "(Landroid/graphics/RectF;FF)V" | "(Landroid/graphics/RectF;FFZ)V" => (
                    self.edges_f(arg(1)?)?,
                    f(2)?,
                    f(3)?,
                    args.get(4).copied().unwrap_or(0) != 0,
                ),
                "(FFFFFFZ)V" | "(FFFFFF)V" => (
                    [f(1)?, f(2)?, f(3)?, f(4)?],
                    f(5)?,
                    f(6)?,
                    args.get(7).copied().unwrap_or(0) != 0,
                ),
                _ => bail!("橢圓弧參數有誤"),
            };
            let Some(shape) = arc(rect, start, sweep, false) else {
                return Ok(0);
            };
            let (path, _, contour) = self.graphics.paths.get_mut(&id).context("缺少路徑")?;
            let before = path.len();
            ensure!(before + 16 <= 16384, "路徑過長");
            let p = shape.points()[0];
            contour.closed = false;
            if name == "addArc" || force || before == 0 {
                contour.start = (p.x, p.y);
                path.push_path(&shape);
                contour.closed = sweep.abs() >= 360.;
            } else {
                path.line_to(p.x, p.y);
                for s in shape.segments().skip(1) {
                    use tiny_skia::PathSegment::*;
                    match s {
                        MoveTo(p) => path.move_to(p.x, p.y),
                        LineTo(p) => path.line_to(p.x, p.y),
                        QuadTo(c, p) => path.quad_to(c.x, c.y, p.x, p.y),
                        CubicTo(a, b, p) => path.cubic_to(a.x, a.y, b.x, b.y, p.x, p.y),
                        Close => {
                            path.close();
                            contour.closed = true;
                        }
                    }
                }
            }
            let added = path.len() - before;
            self.charge(added * 32)?;
            return Ok(0);
        }
        if matches!(name, "addRoundRect" | "addRect" | "addOval" | "addCircle") {
            let (rect, radii, dir) = match sig {
                "(Landroid/graphics/RectF;[FLandroid/graphics/Path$Direction;)V" => {
                    let values = self.obj(arg(2)?)?;
                    ensure!(
                        values.ty == "[F" && values.items.len() >= 8,
                        "圓角半徑數量不足"
                    );
                    let mut radii = [0.; 8];
                    for (out, v) in radii.iter_mut().zip(&values.items) {
                        *out = number(*v)?;
                    }
                    (self.edges_f(arg(1)?)?, radii, arg(3)?)
                }
                "(Landroid/graphics/RectF;FFLandroid/graphics/Path$Direction;)V" => (
                    self.edges_f(arg(1)?)?,
                    {
                        let rs = [f(2)?, f(3)?];
                        std::array::from_fn(|i| rs[i % 2])
                    },
                    arg(4)?,
                ),
                "(FFFLandroid/graphics/Path$Direction;)V" if name == "addCircle" => {
                    let (x, y, r) = (f(1)?, f(2)?, f(3)?);
                    ([x - r, y - r, x + r, y + r], [r; 8], arg(4)?)
                }
                "(FFFFFFLandroid/graphics/Path$Direction;)V" => {
                    let radii = [f(5)?, f(6)?];
                    (
                        [f(1)?, f(2)?, f(3)?, f(4)?],
                        std::array::from_fn(|i| radii[i % 2]),
                        arg(7)?,
                    )
                }
                "(FFFF[FLandroid/graphics/Path$Direction;)V" => {
                    let v = self.obj(arg(5)?)?;
                    ensure!(v.ty == "[F" && v.items.len() >= 8, "圓角半徑數量不足");
                    let mut radii = [0.; 8];
                    for (a, b) in radii.iter_mut().zip(&v.items) {
                        *a = number(*b)?;
                    }
                    ([f(1)?, f(2)?, f(3)?, f(4)?], radii, arg(6)?)
                }
                "(FFFFLandroid/graphics/Path$Direction;)V" => {
                    ([f(1)?, f(2)?, f(3)?, f(4)?], [0.; 8], arg(5)?)
                }
                "(Landroid/graphics/RectF;Landroid/graphics/Path$Direction;)V" => {
                    (self.edges_f(arg(1)?)?, [0.; 8], arg(2)?)
                }
                _ => bail!("不支援此矩形路徑參數"),
            };
            let cw = match self.obj(dir)?.text.as_str() {
                "CW" => true,
                "CCW" => false,
                _ => bail!("無效的路徑方向"),
            };
            let radii = if name == "addOval" {
                let [l, t, r, b] = rect;
                std::array::from_fn(|i| {
                    if i % 2 == 0 {
                        (r - l) * 0.5
                    } else {
                        (b - t) * 0.5
                    }
                })
            } else {
                radii
            };
            if let Some(shape) = rounded(rect, radii, cw) {
                let (path, _, contour) = self.graphics.paths.get_mut(&id).context("缺少路徑")?;
                let before = path.len();
                ensure!(before < 16384, "路徑過長");
                let p = shape.points()[0];
                contour.start = (p.x, p.y);
                contour.closed = true;
                path.push_path(&shape);
                let added = path.len() - before;
                self.charge(added * 32)?;
            }
            return Ok(0);
        }
        let (path, rule, contour) = self.graphics.paths.get_mut(&id).context("路徑尚未建立")?;
        match (name, sig) {
            ("getFillType", "()Landroid/graphics/Path$FillType;") => {
                let value = if *rule == FillRule::EvenOdd {
                    "EVEN_ODD"
                } else {
                    "WINDING"
                };
                return self
                    .static_field(&Member::new(FILL_TYPE, value, FILL_TYPE))
                    .map(|v| v as u32);
            }
            ("reset" | "rewind", "()V") => {
                self.allocated -= path.len() * 32;
                *path = PathBuilder::new();
                *contour = Contour::default();
                return Ok(0);
            }
            ("computeBounds", "(Landroid/graphics/RectF;Z)V" | "(Landroid/graphics/RectF;)V") => {
                // Android 要求所有控制點的外框，包含曲線未實際通過的控制點。
                let bounds = path.clone().finish().map_or([0.; 4], |p| {
                    let rect = p.bounds();
                    [rect.left(), rect.top(), rect.right(), rect.bottom()]
                });
                let out = arg(1)?;
                if out == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少路徑邊界");
                }
                ensure!(self.obj(out)?.ty == RECT_F, "需要 RectF");
                let [l, t, r, b] = bounds.map(f32::to_bits);
                return self.rect_f_api(&Member::new(RECT_F, "set", "(FFFF)V"), &[out, l, t, r, b]);
            }
            ("isEmpty", "()Z") => return Ok((path.len() < 2) as u32),
            _ => (),
        }
        let before = path.len();
        ensure!(before < 16384, "路徑過長");
        let (x, y) = if contour.closed {
            contour.start
        } else {
            path.last_point().map_or((0., 0.), |p| (p.x, p.y))
        };
        contour.closed = false;
        match (name, sig) {
            ("moveTo" | "rMoveTo", "(FF)V") => {
                let (dx, dy) = if name == "rMoveTo" { (x, y) } else { (0., 0.) };
                contour.start = (dx + f(1)?, dy + f(2)?);
                path.move_to(contour.start.0, contour.start.1);
            }
            ("rLineTo", "(FF)V") => path.line_to(x + f(1)?, y + f(2)?),
            ("rQuadTo", "(FFFF)V") => path.quad_to(x + f(1)?, y + f(2)?, x + f(3)?, y + f(4)?),
            ("rCubicTo", "(FFFFFF)V") => path.cubic_to(
                x + f(1)?,
                y + f(2)?,
                x + f(3)?,
                y + f(4)?,
                x + f(5)?,
                y + f(6)?,
            ),
            ("lineTo", "(FF)V") => path.line_to(f(1)?, f(2)?),
            ("quadTo", "(FFFF)V") => path.quad_to(f(1)?, f(2)?, f(3)?, f(4)?),
            ("cubicTo", "(FFFFFF)V") => path.cubic_to(f(1)?, f(2)?, f(3)?, f(4)?, f(5)?, f(6)?),
            ("close", "()V") => {
                path.close();
                contour.closed = true;
            }
            _ => bail!("不支援此路徑操作"),
        }
        let added = path.len().saturating_sub(before);
        self.charge(added * 32)?;
        Ok(0)
    }
    pub(super) fn font_bytes(&self, paint: u32) -> Option<Rc<[u8]>> {
        let b = self.graphics.brushes.get(&paint)?;
        self.graphics.asset_fonts.get(&b.typeface).cloned()
    }
    pub(super) fn line_measure<'a>(
        &self,
        paint: u32,
        data: Option<&'a [u8]>,
    ) -> Result<(impl Fn(&str) -> f32 + use<'a>, f32)> {
        let b = *self.graphics.brushes.get(&paint).context("缺少文字畫筆")?;
        b.measurer(data)
    }
    pub(super) fn desired_width(
        &mut self,
        source: u32,
        range: Option<(u32, u32)>,
        paint: u32,
    ) -> Result<u32> {
        let obj = self.obj(source)?;
        ensure!(obj.text.len() <= 16384, "量測字串過長");
        let fragment;
        let text = if let Some((start, end)) = range {
            let units: Vec<_> = obj.text.encode_utf16().collect();
            let Some(part) = units.get(start as usize..end as usize) else {
                return self.exception("Ljava/lang/IndexOutOfBoundsException;", "文字量測範圍越界");
            };
            fragment = String::from_utf16_lossy(part);
            fragment.as_str()
        } else {
            &obj.text
        };
        let brush = self.graphics.brushes.get(&paint).context("缺少文字畫筆")?;
        let mut widest = 0f32;
        for line in text.split('\n') {
            let mut width = 0f32;
            for (i, part) in line.split('\t').enumerate() {
                if i != 0 {
                    width = ((width / 20.).floor() + 1.) * 20.;
                }
                if !part.is_empty() {
                    width += brush.width_of(
                        self.graphics
                            .asset_fonts
                            .get(&brush.typeface)
                            .map(AsRef::as_ref),
                        part,
                    )?;
                }
            }
            widest = widest.max(width);
        }
        Ok(widest.to_bits())
    }
    // API 28 的單行快速路徑不處理段落樣式、控制字元、雙向文字或代理對。
    pub(super) fn single_line_metrics(
        &mut self,
        source: u32,
        paint: u32,
        reuse: u32,
    ) -> Result<u32> {
        let obj = self.obj(source)?;
        if obj.text.encode_utf16().any(|v| matches!(v,9|10|0x590..=0x8ff|0x200e|0x200f|0x202a..=0x202e|0x2066..=0x2069|0xd800..=0xdfff|0xfb1d..=0xfdff|0xfe70..=0xfefe)){
            return Ok(0);
        }
        let spans: Vec<_> = obj.spans.iter().map(|s| s.0).collect();
        for span in spans {
            if self.is_type(span, "Landroid/text/style/ParagraphStyle;")?
                || self.is_type(span, "Landroid/text/style/MetricAffectingSpan;")?
            {
                return Ok(0);
            }
        }
        let brush = *self
            .graphics
            .brushes
            .get(&paint)
            .context("缺少單行文字畫筆")?;
        let width = brush
            .width_of(
                self.graphics
                    .asset_fonts
                    .get(&brush.typeface)
                    .map(AsRef::as_ref),
                &self.obj(source)?.text,
            )?
            .ceil() as i32;
        let out = if reuse == 0 {
            self.named(LINE_METRICS, "")?
        } else {
            ensure!(self.obj(reuse)?.ty == LINE_METRICS, "單行量測物件型別不符");
            reuse
        };
        self.brush_api(
            &Member::new(
                PAINT,
                "getFontMetricsInt",
                "(Landroid/graphics/Paint$FontMetricsInt;)I",
            ),
            &[paint, out],
        )?;
        self.obj_mut(out)?
            .fields
            .insert(Member::new(LINE_METRICS, "width", "I"), width as u32 as u64);
        Ok(out)
    }
    pub(super) fn tint(&self, id: u32) -> Result<Tint> {
        let f = self.obj(id)?;
        if f.ty == LIGHTING {
            return Ok(Tint {
                id,
                color: f.scalar as u32,
                lighting: Some((f.scalar >> 32) as u32),
                mode: tiny_skia::BlendMode::SourceIn,
            });
        }
        ensure!(
            matches!(
                f.ty.as_str(),
                PORTER | XFER | BLEND_FILTER | "Landroid/graphics/Xfermode;"
            ),
            "尚未支援這種混色操作"
        );
        let mode = self.obj(f.listener)?;
        ensure!(
            mode.ty
                == if matches!(f.ty.as_str(), PORTER | XFER) {
                    "Landroid/graphics/PorterDuff$Mode;"
                } else {
                    BLEND
                },
            "混色模式類別不符"
        );
        Ok(Tint {
            id,
            lighting: None,
            color: f.scalar as u32,
            mode: self.tint_mode(f.listener)?,
        })
    }
    pub(super) fn tint_mode(&self, id: u32) -> Result<tiny_skia::BlendMode> {
        use tiny_skia::BlendMode::*;
        if id == 0 {
            return Ok(SourceIn);
        }
        let mode = self.obj(id)?;
        let mode = match mode.text.as_str() {
            "CLEAR" => Clear,
            "SRC" => Source,
            "DST" => Destination,
            "SRC_OVER" => SourceOver,
            "DST_OVER" => DestinationOver,
            "SRC_IN" => SourceIn,
            "DST_IN" => DestinationIn,
            "SRC_OUT" => SourceOut,
            "DST_OUT" => DestinationOut,
            "SRC_ATOP" => SourceAtop,
            "DST_ATOP" => DestinationAtop,
            "XOR" => Xor,
            "ADD" | "PLUS" => Plus,
            "SCREEN" => Screen,
            "OVERLAY" => Overlay,
            // 舊的 PorterDuff.MULTIPLY 連透明度一起相乘，新版將此操作命名為 MODULATE。
            "MULTIPLY" if mode.ty == BLEND => Multiply,
            "MODULATE" | "MULTIPLY" => Modulate,
            "COLOR_DODGE" => ColorDodge,
            "COLOR_BURN" => ColorBurn,
            "HARD_LIGHT" => HardLight,
            "SOFT_LIGHT" => SoftLight,
            "DIFFERENCE" => Difference,
            "EXCLUSION" => Exclusion,
            "HUE" => Hue,
            "SATURATION" => Saturation,
            "COLOR" => Color,
            "LUMINOSITY" => Luminosity,
            "DARKEN" => Darken,
            "LIGHTEN" => Lighten,
            _ => bail!("未知的混色模式"),
        };
        Ok(mode)
    }
    pub(super) fn filter_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("<init>", "(II)V", [id, mul, add]) if m.owner == LIGHTING => {
                self.obj_mut(*id)?.scalar = u64::from(*mul) | (u64::from(*add) << 32);
                Ok(0)
            }
            ("getColorMultiply", "()I", [id]) if m.owner == LIGHTING => {
                Ok(self.obj(*id)?.scalar as u32)
            }
            ("getColorAdd", "()I", [id]) if m.owner == LIGHTING => {
                Ok((self.obj(*id)?.scalar >> 32) as u32)
            }
            ("<init>", "(Landroid/graphics/PorterDuff$Mode;)V", [id, mode]) if m.owner == XFER => {
                self.obj_mut(*id)?.listener = *mode;
                self.tint(*id)?;
                Ok(0)
            }
            (
                "<init>",
                "(ILandroid/graphics/PorterDuff$Mode;)V" | "(ILandroid/graphics/BlendMode;)V",
                [id, color, mode],
            ) if matches!(m.owner.as_str(), PORTER | BLEND_FILTER) => {
                let f = self.obj_mut(*id)?;
                f.scalar = (*color).into();
                f.listener = *mode;
                self.tint(*id)?;
                Ok(0)
            }
            ("getMode", "()Landroid/graphics/BlendMode;", [id]) if m.owner == BLEND_FILTER => {
                Ok(self.obj(*id)?.listener)
            }
            ("getColor", "()I", [id]) if m.owner == BLEND_FILTER => {
                Ok(self.obj(*id)?.scalar as u32)
            }
            ("equals", "(Ljava/lang/Object;)Z", [id, other]) => {
                if *other == 0 || self.obj(*other)?.ty != m.owner {
                    return Ok(0);
                }
                let (a, b) = (self.tint(*id)?, self.tint(*other)?);
                Ok((a.color == b.color && a.mode == b.mode && a.lighting == b.lighting).into())
            }
            ("hashCode", "()I", [id]) => Ok(self
                .obj(*id)?
                .listener
                .wrapping_mul(31)
                .wrapping_add(self.obj(*id)?.scalar as u32)),
            _ => bail!("尚未支援的色彩濾鏡操作"),
        }
    }
    pub(super) fn replace_text_color(&mut self, paint: u32, color: u32) -> u32 {
        let brush = self.graphics.brushes.entry(paint).or_default();
        std::mem::replace(&mut brush.color, color)
    }
    pub(super) fn brush_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少畫筆")?;
        let arg = |i: usize| args.get(i).copied().context("缺少畫筆參數");
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let mut brush = self.graphics.brushes.get(&id).copied().unwrap_or_default();
        match (name, sig) {
            ("<init>" | "reset", "()V") => brush = Brush::default(),
            ("<init>", "(I)V") => {
                brush = Brush {
                    flags: arg(1)?,
                    ..Default::default()
                }
            }
            ("<init>" | "set", "(Landroid/graphics/Paint;)V" | "(Landroid/text/TextPaint;)V") => {
                brush = *self
                    .graphics
                    .brushes
                    .get(&arg(1)?)
                    .context("缺少來源畫筆")?;
            }
            ("setColor", "(I)V") => brush.color = arg(1)?,
            ("setColor", "(J)V") => brush.color = srgb_argb(api::pair(args, 1)?)?,
            ("getColor", "()I") => return Ok(brush.color),
            ("setAlpha", "(I)V") => {
                brush.color =
                    (brush.color & 0xffffff) | ((arg(1)? as i32).clamp(0, 255) as u32) << 24
            }
            ("getAlpha", "()I") => return Ok(brush.color >> 24),
            ("setARGB", "(IIII)V") => {
                brush.color =
                    u32::from_be_bytes([arg(1)? as u8, arg(2)? as u8, arg(3)? as u8, arg(4)? as u8])
            }
            ("setHinting", "(I)V") => {
                let value = arg(1)?;
                ensure!(value <= 1, "錯誤的字型微調選項");
                brush.hinting = value;
            }
            ("getTypeface", "()Landroid/graphics/Typeface;") => return Ok(brush.typeface),
            ("setTypeface", "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;") => {
                brush.typeface = arg(1)?;
                let packed = if brush.typeface == 0 {
                    800
                } else {
                    let face = self.obj(brush.typeface)?;
                    ensure!(face.ty == TYPEFACE, "字型物件不符");
                    face.scalar as u32
                };
                brush.italic = packed & 1 != 0;
                brush.weight = packed >> 1;
                self.graphics.brushes.insert(id, brush);
                return Ok(brush.typeface);
            }
            ("getTextLocale", "()Ljava/util/Locale;")
            | ("getTextLocales", "()Landroid/os/LocaleList;") => {
                let list = if brush.locales == 0 {
                    let locale = self.default_locale()?;
                    self.single_locale(locale)?
                } else {
                    brush.locales
                };
                return if name == "getTextLocale" {
                    self.obj(list)?
                        .items
                        .first()
                        .copied()
                        .context("缺少文字語系")
                } else {
                    Ok(list)
                };
            }
            ("setTextLocale", "(Ljava/util/Locale;)V")
            | ("setTextLocales", "(Landroid/os/LocaleList;)V") => {
                let value = arg(1)?;
                if value == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "文字語系不可為空");
                }
                brush.locales = if name == "setTextLocale" {
                    self.single_locale(value)?
                } else {
                    let list = self.obj(value)?;
                    if list.ty != configuration::LIST || list.items.is_empty() {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "文字語系列表不可為空",
                        );
                    }
                    value
                };
            }
            ("getFontVariationSettings", "()Ljava/lang/String;") => return Ok(brush.variations),
            ("setFontVariationSettings", "(Ljava/lang/String;)Z") => {
                let value = arg(1)?;
                let text = if value == 0 {
                    ""
                } else {
                    self.obj(value)?.text.trim()
                };
                let mut axes = [None; 8];
                if !text.is_empty() {
                    let (face, _) = brush.face(
                        self.graphics
                            .asset_fonts
                            .get(&brush.typeface)
                            .map(AsRef::as_ref),
                    )?;
                    let mut count = 0;
                    for spec in text.split(',') {
                        let item = spec.trim();
                        let bytes = item.as_bytes();
                        if bytes.len() < 7
                            || !matches!(bytes[0], 39 | 34)
                            || bytes[5] != bytes[0]
                            || !bytes[1..5].iter().all(|c| (32..=126).contains(c))
                        {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "字型變化軸格式錯誤",
                            );
                        }
                        let tag = ttf_parser::Tag::from_bytes(bytes[1..5].try_into().unwrap());
                        let Some(axis) = item[6..]
                            .trim()
                            .parse::<f32>()
                            .ok()
                            .filter(|v| v.is_finite())
                        else {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "字型變化軸數值無效",
                            );
                        };
                        if face.variation_axes().into_iter().any(|a| a.tag == tag) {
                            ensure!(count < axes.len(), "字型變化軸過多");
                            axes[count] = Some((tag, axis));
                            count += 1;
                        }
                    }
                    if count == 0 {
                        return Ok(0);
                    }
                }
                brush.axes = axes;
                brush.variations = if text.is_empty() { 0 } else { value };
                self.graphics.brushes.insert(id, brush);
                return Ok(1);
            }
            ("setFontFeatureSettings", "(Ljava/lang/String;)V") => {
                let id = arg(1)?;
                let text = if id == 0 {
                    ""
                } else {
                    self.obj(id)?.text.trim()
                };
                brush.tabular = match text.replace(['\'', '"'], "").as_str() {
                    "" | "tnum 0" | "tnum off" => false,
                    "tnum" | "tnum 1" | "tnum on" => true,
                    _ => bail!("尚未支援此字型功能設定"),
                };
                brush.features = if text.is_empty() { 0 } else { id };
            }
            ("getFontFeatureSettings", "()Ljava/lang/String;") => return Ok(brush.features),
            ("getStrokeCap", "()Landroid/graphics/Paint$Cap;") => {
                use tiny_skia::LineCap::*;
                let ty = "Landroid/graphics/Paint$Cap;";
                let cap = match brush.cap {
                    Butt => "BUTT",
                    Round => "ROUND",
                    Square => "SQUARE",
                };
                return Ok(self.static_field(&Member::new(ty, cap, ty))? as u32);
            }
            ("setStrokeCap", "(Landroid/graphics/Paint$Cap;)V") => {
                use tiny_skia::LineCap::*;
                brush.cap = match self.obj(arg(1)?)?.text.as_str() {
                    "BUTT" => Butt,
                    "ROUND" => Round,
                    "SQUARE" => Square,
                    _ => bail!("未知端點形狀"),
                };
            }
            ("getStrokeJoin", "()Landroid/graphics/Paint$Join;") => {
                use tiny_skia::LineJoin::*;
                let ty = "Landroid/graphics/Paint$Join;";
                let join = match brush.join {
                    Bevel => "BEVEL",
                    Round => "ROUND",
                    _ => "MITER",
                };
                return Ok(self.static_field(&Member::new(ty, join, ty))? as u32);
            }
            ("setStrokeJoin", "(Landroid/graphics/Paint$Join;)V") => {
                use tiny_skia::LineJoin::*;
                brush.join = match self.obj(arg(1)?)?.text.as_str() {
                    "MITER" => Miter,
                    "ROUND" => Round,
                    "BEVEL" => Bevel,
                    _ => bail!("未知線段連接方式"),
                };
            }
            ("getStrokeMiter", "()F") => return Ok(brush.miter.to_bits()),
            ("setStrokeMiter", "(F)V") => brush.miter = number(arg(1)?)?.max(0.),
            ("getMaskFilter", "()Landroid/graphics/MaskFilter;") => return Ok(brush.mask_filter),
            ("setMaskFilter", "(Landroid/graphics/MaskFilter;)Landroid/graphics/MaskFilter;") => {
                brush.mask_filter = arg(1)?;
                self.graphics.brushes.insert(id, brush);
                return Ok(brush.mask_filter);
            }
            ("getHinting", "()I") => return Ok(brush.hinting),
            (
                "setColorFilter",
                "(Landroid/graphics/ColorFilter;)Landroid/graphics/ColorFilter;",
            ) => {
                let filter = arg(1)?;
                brush.tint = if filter == 0 {
                    None
                } else {
                    Some(self.tint(filter)?)
                };
                self.graphics.brushes.insert(id, brush);
                return Ok(filter);
            }
            ("getColorFilter", "()Landroid/graphics/ColorFilter;") => {
                return Ok(brush.tint.map_or(0, |f| f.id));
            }
            ("setShader", "(Landroid/graphics/Shader;)Landroid/graphics/Shader;") => {
                let shader = arg(1)?;
                ensure!(
                    shader == 0 || self.graphics.shaders.contains_key(&shader),
                    "未支援此著色器"
                );
                brush.shader = shader;
                self.graphics.brushes.insert(id, brush);
                return Ok(shader);
            }
            ("setPathEffect", "(Landroid/graphics/PathEffect;)Landroid/graphics/PathEffect;")
                if arg(1)? == 0 =>
            {
                return Ok(0);
            }
            ("getShader", "()Landroid/graphics/Shader;") => return Ok(brush.shader),
            ("getPathEffect", "()Landroid/graphics/PathEffect;") => return Ok(0),
            ("setBlendMode", "(Landroid/graphics/BlendMode;)V") => {
                let mode = arg(1)?;
                brush.xfer = if mode == 0 {
                    None
                } else {
                    let id = self.named("Landroid/graphics/Xfermode;", "")?;
                    self.obj_mut(id)?.listener = mode;
                    Some((id, self.tint(id)?.mode))
                };
            }
            ("getBlendMode", "()Landroid/graphics/BlendMode;") => {
                let Some((id, _)) = brush.xfer else {
                    return Ok(0);
                };
                let mode = self.obj(id)?.listener;
                let m = self.obj(mode)?;
                if m.ty == BLEND {
                    return Ok(mode);
                }
                let name = match m.text.as_str() {
                    "ADD" => "PLUS",
                    "MULTIPLY" => "MODULATE",
                    n => n,
                };
                return self
                    .static_field(&Member::new(BLEND, name, BLEND))
                    .map(|v| v as u32);
            }
            ("getXfermode", "()Landroid/graphics/Xfermode;") => {
                return Ok(brush.xfer.map_or(0, |v| v.0));
            }
            ("setXfermode", "(Landroid/graphics/Xfermode;)Landroid/graphics/Xfermode;") => {
                let xfer = arg(1)?;
                brush.xfer = if xfer == 0 {
                    None
                } else {
                    ensure!(
                        matches!(
                            self.obj(xfer)?.ty.as_str(),
                            XFER | "Landroid/graphics/Xfermode;"
                        ),
                        "混合模式型別錯誤"
                    );
                    Some((xfer, self.tint(xfer)?.mode))
                };
                self.graphics.brushes.insert(id, brush);
                return Ok(xfer);
            }
            ("getFlags", "()I") => return Ok(brush.flags),
            ("setFlags", "(I)V") => brush.flags = arg(1)?,
            (name, "(Z)V" | "()Z") if name.starts_with("set") || name.starts_with("is") => {
                let (field, set) = if let Some(field) = name.strip_prefix("set") {
                    (field, true)
                } else {
                    (&name[2..], false)
                };
                let flag = match field {
                    "AntiAlias" => 1,
                    "FilterBitmap" => 2,
                    "Dither" => 4,
                    "UnderlineText" => 8,
                    "StrikeThruText" => 16,
                    "FakeBoldText" => 32,
                    "LinearText" => 64,
                    "SubpixelText" => 128,
                    _ => bail!("不支援此畫筆旗標"),
                };
                if !set && sig == "()Z" {
                    return Ok((brush.flags & flag != 0).into());
                }
                ensure!(set && sig == "(Z)V", "畫筆旗標原型錯誤");
                brush.flags = (brush.flags & !flag) | if arg(1)? == 0 { 0 } else { flag };
            }
            ("setShadowLayer", "(FFFI)V") => {
                // 折疊範圍為零時，動畫的進度可能是 NaN。只有正半徑才建立
                // 陰影圖層，送入繪圖器前仍須檢查各項座標和半徑上限。
                let radius = f32::from_bits(arg(1)?);
                brush.shadow = if radius > 0. {
                    (
                        number(arg(1)?)?,
                        number(arg(2)?)?,
                        number(arg(3)?)?,
                        arg(4)?,
                    )
                } else {
                    Default::default()
                };
            }
            ("clearShadowLayer", "()V") => brush.shadow = Default::default(),
            ("getShadowLayerRadius", "()F") => return Ok(brush.shadow.0.to_bits()),
            ("getShadowLayerDx", "()F") => return Ok(brush.shadow.1.to_bits()),
            ("getShadowLayerDy", "()F") => return Ok(brush.shadow.2.to_bits()),
            ("getShadowLayerColor", "()I") => return Ok(brush.shadow.3),
            ("getStrikeThruThickness" | "getUnderlineThickness", "()F") => {
                return Ok((brush.size / 16.).to_bits());
            }
            ("getStrikeThruPosition", "()F") => return Ok((-0.3 * brush.size).to_bits()),
            ("getUnderlinePosition", "()F") => return Ok((0.1 * brush.size).to_bits()),
            ("setLetterSpacing", "(F)V") => brush.spacing = number(arg(1)?)?,
            ("getLetterSpacing", "()F") => return Ok(brush.spacing.to_bits()),
            ("setTextSkewX", "(F)V") => brush.skew = number(arg(1)?)?,
            ("getTextSkewX", "()F") => return Ok(brush.skew.to_bits()),
            ("setStrokeWidth", "(F)V") => brush.width = number(arg(1)?)?.max(0.),
            ("getStrokeWidth", "()F") => return Ok(brush.width.to_bits()),
            ("setTextSize", "(F)V") => brush.size = number(arg(1)?)?.max(0.),
            ("getTextSize", "()F") => return Ok(brush.size.to_bits()),
            ("setTextScaleX", "(F)V") => brush.scale = number(arg(1)?)?,
            ("getTextScaleX", "()F") => return Ok(brush.scale.to_bits()),
            ("setStyle", "(Landroid/graphics/Paint$Style;)V") => {
                let value = &self.obj(arg(1)?)?.text;
                brush.style = ["FILL", "STROKE", "FILL_AND_STROKE"]
                    .into_iter()
                    .find(|s| s == value)
                    .context("無效畫筆樣式")?;
            }
            ("getStyle", "()Landroid/graphics/Paint$Style;") => {
                return self
                    .static_field(&Member::new(STYLE, brush.style, STYLE))
                    .map(|x| x as u32);
            }
            ("setTextAlign", "(Landroid/graphics/Paint$Align;)V") => {
                let value = &self.obj(arg(1)?)?.text;
                brush.align = ["LEFT", "CENTER", "RIGHT"]
                    .into_iter()
                    .find(|s| s == value)
                    .context("無效對齊方式")?;
            }
            ("getTextAlign", "()Landroid/graphics/Paint$Align;") => {
                return self
                    .static_field(&Member::new(ALIGN, brush.align, ALIGN))
                    .map(|x| x as u32);
            }
            (
                "getTextBounds",
                "(Ljava/lang/String;IILandroid/graphics/Rect;)V"
                | "(Ljava/lang/CharSequence;IILandroid/graphics/Rect;)V"
                | "([CIILandroid/graphics/Rect;)V",
            )
            | (
                "measureText",
                "(Ljava/lang/String;II)F" | "(Ljava/lang/CharSequence;II)F" | "([CII)F",
            ) => {
                let source = self.obj(arg(1)?)?;
                let start = arg(2)? as usize;
                let last = arg(3)? as usize;
                let (units, end) = if sig.starts_with("([C") {
                    ensure!(source.ty == "[C", "文字邊界需要字元陣列");
                    (
                        source.items.iter().map(|c| *c as u16).collect::<Vec<_>>(),
                        start.saturating_add(last),
                    )
                } else {
                    ensure!(source.text.len() <= 16384, "量測字串過長");
                    (source.text.encode_utf16().collect::<Vec<_>>(), last)
                };
                let Some(part) = units.get(start..end) else {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "文字邊界範圍越界");
                };
                if name == "measureText" {
                    return Ok(brush
                        .width_of(
                            self.graphics
                                .asset_fonts
                                .get(&brush.typeface)
                                .map(AsRef::as_ref),
                            &String::from_utf16_lossy(part),
                        )?
                        .ceil()
                        .to_bits());
                }
                let out = arg(4)?;
                ensure!(self.obj(out)?.ty == RECT, "缺少文字邊界矩形");
                let [l, t, r, b] = brush.bounds(
                    self.graphics
                        .asset_fonts
                        .get(&brush.typeface)
                        .map(AsRef::as_ref),
                    &String::from_utf16_lossy(part),
                )?;
                return self.rect_api(&Member::new(RECT, "set", "(IIII)V"), &[out, l, t, r, b]);
            }
            ("measureText", "(Ljava/lang/String;)F") => {
                return Ok(brush
                    .width_of(
                        self.graphics
                            .asset_fonts
                            .get(&brush.typeface)
                            .map(AsRef::as_ref),
                        &self.obj(arg(1)?)?.text,
                    )?
                    .ceil()
                    .to_bits());
            }
            (
                "getFontMetrics",
                "()Landroid/graphics/Paint$FontMetrics;"
                | "(Landroid/graphics/Paint$FontMetrics;)F",
            )
            | (
                "getFontMetricsInt",
                "()Landroid/graphics/Paint$FontMetricsInt;"
                | "(Landroid/graphics/Paint$FontMetricsInt;)I",
            )
            | ("ascent" | "descent" | "getFontSpacing", "()F") => {
                let (face, scale) = brush.face(
                    self.graphics
                        .asset_fonts
                        .get(&brush.typeface)
                        .map(AsRef::as_ref),
                )?;
                let ascent = -f32::from(face.ascender()) * scale;
                let descent = -f32::from(face.descender()) * scale;
                let leading = f32::from(face.line_gap()) * scale;
                if name == "ascent" {
                    return Ok(ascent.to_bits());
                }
                if name == "descent" {
                    return Ok(descent.to_bits());
                }
                let bounds = face.global_bounding_box();
                let integer = name == "getFontMetricsInt";
                let metrics_type = if integer { INT_METRICS } else { METRICS };
                let out = if sig.ends_with(';') {
                    self.named(metrics_type, "")?
                } else {
                    args.get(1).copied().unwrap_or_default()
                };
                if out != 0 {
                    let metrics = self.obj_mut(out)?;
                    ensure!(
                        metrics.ty == metrics_type || (integer && metrics.ty == LINE_METRICS),
                        "字型度量物件不符"
                    );
                    for (field, value) in [
                        ("ascent", ascent),
                        ("descent", descent),
                        ("leading", leading),
                        ("top", -f32::from(bounds.y_max) * scale),
                        ("bottom", -f32::from(bounds.y_min) * scale),
                    ] {
                        let (sig, bits) = if integer {
                            let n = match field {
                                "top" => value.floor(),
                                "bottom" => value.ceil(),
                                _ => value.round(),
                            };
                            ("I", n as i32 as u32)
                        } else {
                            ("F", value.to_bits())
                        };
                        metrics
                            .fields
                            .insert(Member::new(metrics_type, field, sig), bits.into());
                    }
                }
                return Ok(if sig.ends_with(';') {
                    out
                } else {
                    if integer {
                        (descent.round() - ascent.round() + leading.round()) as i32 as u32
                    } else {
                        (descent - ascent + leading).to_bits()
                    }
                });
            }
            _ => bail!("尚未支援此畫筆操作"),
        }
        self.graphics.brushes.insert(id, brush);
        Ok(0)
    }
    // View.draw 可能由應用直接呼叫，必須在傳入的畫布執行回呼。
    pub(super) fn image_widget(&mut self, id: u32) -> Result<bool> {
        Ok(self.is_type(id, "Landroid/widget/ImageView;")?
            || self.is_type(id, "Landroid/widget/ProgressBar;")?)
    }
    pub(super) fn draw_image_content(&mut self, id: u32, canvas: u32) -> Result<u32> {
        let v = self.obj(id)?;
        let (x, y, w, h, drawable) = if v.ty.starts_with("Landroid/graphics/drawable/") {
            if v.drawable_rect == 0 {
                return Ok(0);
            }
            let [l, t, r, b] = self.edges(v.drawable_rect)?;
            if l >= r || t >= b {
                return Ok(0);
            }
            (l, t, r.wrapping_sub(l) as u32, b.wrapping_sub(t) as u32, id)
        } else {
            let [_, _, w, h] = v.layout_rect.unwrap_or(v.bounds);
            (0, 0, w, h, v.image_object)
        };
        let res = v.image;
        let scale = constants::enum_order("Landroid/widget/ImageView$ScaleType;").unwrap()
            [v.image_scale.unwrap_or(3) as usize];
        if w == 0 || h == 0 || (drawable == 0 && res == 0) {
            return Ok(0);
        }
        ensure!(w <= 16384 && h <= 16384 && w * h <= 4194304, "圖片檢視過大");
        let cost = (w * h * 4) as usize;
        self.charge(cost)?;
        let mut layer = Pixmap::new(w, h).context("圖片圖層尺寸錯誤")?;
        // 自訂 Drawable 可以在 onDraw 中再次呼叫 DEX，需完整保存父畫布。
        let surface = self.graphics.surface.take();
        let stack = std::mem::take(&mut self.graphics.stack);
        let recording = std::mem::take(&mut self.graphics.recording);
        let active = self.graphics.canvas;
        let result =
            self.paint_tinted_image(id, &mut layer, drawable, res, [0, 0, w, h], scale, false);
        self.graphics.surface = surface;
        self.graphics.stack = stack;
        self.graphics.recording = recording;
        self.graphics.canvas = active;
        self.allocated -= cost;
        result?;
        self.with_canvas(canvas, |app| {
            ensure!(app.graphics.canvas == canvas, "圖片畫布未連接");
            let state = app.graphics.stack.last().context("畫布沒有座標系")?;
            app.graphics
                .surface
                .as_mut()
                .context("缺少圖片畫布")?
                .draw_pixmap(
                    0,
                    0,
                    layer.as_ref(),
                    &Default::default(),
                    state.matrix.pre_translate(x as f32, y as f32),
                    state.clip.as_deref(),
                );
            app.pixel_budget((w * h) as usize);
            Ok(0)
        })
    }
    pub(super) fn draw_into_canvas(&mut self, id: u32, canvas: u32) -> Result<()> {
        let view = self.obj(id)?;
        let [_, _, w, h] = view.layout_rect.unwrap_or(view.bounds);
        let backdrop = view.backdrop;
        let background = if backdrop != 0 {
            self.obj(backdrop)?.background.or(view.background)
        } else {
            view.background
        };
        let visible = backdrop == 0 || !self.obj(backdrop)?.hidden;
        if visible && w > 0 && h > 0 && (background.is_some() || backdrop != 0) {
            let save = self.canvas_api(&Member::new(CANVAS, "save", "()I"), &[canvas])?;
            let result = (|| -> Result<()> {
                self.canvas_api(
                    &Member::new(CANVAS, "clipRect", "(IIII)Z"),
                    &[canvas, 0, 0, w, h],
                )?;
                if let Some(color) = background {
                    self.canvas_api(&Member::new(CANVAS, "drawColor", "(I)V"), &[canvas, color])?;
                }
                if backdrop == 0 {
                    return Ok(());
                }
                let bg = self.obj(backdrop)?;
                if let Some(color) = bg
                    .color
                    .filter(|_| bg.ty == "Landroid/graphics/drawable/RippleDrawable;" && bg.pressed)
                {
                    let (x, y) = match bg.items.as_slice() {
                        [x, y] => (*x, *y),
                        _ => ((w as f32 * 0.5).to_bits(), (h as f32 * 0.5).to_bits()),
                    };
                    let radius = if (bg.scalar as i32) < 0 {
                        (w as f32).hypot(h as f32) * 0.5
                    } else {
                        bg.scalar as f32
                    };
                    if self.graphics.ripple_paint == 0 {
                        self.graphics.ripple_paint = self.named(PAINT, "")?;
                    }
                    let paint = self.graphics.ripple_paint;
                    self.graphics.brushes.insert(
                        paint,
                        Brush {
                            color,
                            ..Default::default()
                        },
                    );
                    self.canvas_api(
                        &Member::new(CANVAS, "drawCircle", "(FFFLandroid/graphics/Paint;)V"),
                        &[canvas, x, y, radius.to_bits(), paint],
                    )?;
                }
                Ok(())
            })();
            self.canvas_api(
                &Member::new(CANVAS, "restoreToCount", "(I)V"),
                &[canvas, save],
            )?;
            result?;
        }
        let ty = self.obj(id)?.ty.clone();
        for name in ["onDraw", "dispatchDraw"] {
            if name == "onDraw" && self.obj(id)?.no_draw {
                continue;
            }
            let mut key = Member::new(&ty, name, "(Landroid/graphics/Canvas;)V");
            if self.resolve(&mut key)? {
                self.call(key, &[id, canvas])?;
            } else if name == "onDraw" && self.image_widget(id)? {
                self.draw_image_content(id, canvas)?;
            } else if name == "dispatchDraw" {
                self.dispatch_child_callbacks(id, canvas)?;
            }
        }
        Ok(())
    }

    fn tile_mode(&self, id: u32) -> Result<tiny_skia::SpreadMode> {
        match self.obj(id)?.text.as_str() {
            "CLAMP" => Ok(tiny_skia::SpreadMode::Pad),
            "REPEAT" => Ok(tiny_skia::SpreadMode::Repeat),
            "MIRROR" => Ok(tiny_skia::SpreadMode::Reflect),
            _ => bail!("未知的重複模式"),
        }
    }
    pub(super) fn shader_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        use tiny_skia::{Color, GradientStop, LinearGradient, Point, RadialGradient};
        let (&id, tail) = args.split_first().context("缺少著色器")?;
        if m.name == "setLocalMatrix" {
            let [matrix] = tail else {
                bail!("缺少著色器矩陣")
            };
            let transform = if *matrix == 0 {
                Transform::identity()
            } else {
                self.matrix_value(*matrix)?
            };
            self.graphics
                .shaders
                .get_mut(&id)
                .context("尚未建立著色器")?
                .local = transform;
            return Ok(0);
        }
        let source = if m.owner == "Landroid/graphics/BitmapShader;" {
            let [bitmap, x, y] = tail else {
                bail!("缺少點陣圖著色器參數")
            };
            ensure!(
                self.graphics.bitmaps.contains_key(bitmap),
                "著色器缺少點陣圖"
            );
            ensure!(x == y, "尚未支援不同方向的重複模式");
            ShaderSource::Bitmap(*bitmap, self.tile_mode(*x)?)
        } else {
            let radial = m.owner == "Landroid/graphics/RadialGradient;";
            let size = if radial { 3 } else { 4 };
            ensure!(
                tail.len() == size + 3
                    && types::methods(&m.owner)
                        .any(|(name, sig, _)| name == "<init>" && sig == m.sig),
                "漸層建構參數不符"
            );
            let (first, second, tile) =
                (tail[size], tail[size + 1], self.tile_mode(tail[size + 2])?);
            let pair = [first, second];
            let (colors, positions) = if m.sig.contains("[I[F") {
                if first == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少漸層顏色");
                }
                ensure!(self.obj(first)?.ty == "[I", "漸層顏色格式不符");
                let positions = if second == 0 {
                    None
                } else {
                    ensure!(self.obj(second)?.ty == "[F", "漸層位置格式不符");
                    Some(self.obj(second)?.items.as_slice())
                };
                (self.obj(first)?.items.as_slice(), positions)
            } else {
                ensure!(
                    m.sig.contains("IILandroid/graphics/Shader$TileMode;"),
                    "不支援此漸層色彩格式"
                );
                (&pair[..], None)
            };
            if !(2..=4096).contains(&colors.len())
                || positions.is_some_and(|p| p.len() != colors.len())
            {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "漸層顏色或位置數量錯誤",
                );
            }
            let mut stops = Vec::with_capacity(colors.len());
            for (i, argb) in colors.iter().enumerate() {
                let at = if let Some(p) = positions {
                    number(p[i])?
                } else {
                    i as f32 / (colors.len() - 1) as f32
                };
                let [a, r, g, b] = argb.to_be_bytes();
                stops.push(GradientStop::new(at, Color::from_rgba8(r, g, b, a)));
            }
            self.charge(stops.len() * std::mem::size_of::<GradientStop>())?;
            let p = Point::from_xy(number(tail[0])?, number(tail[1])?);
            let shader = if radial {
                let radius = number(tail[2])?;
                if radius <= 0. {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "漸層半徑需為正數");
                }
                RadialGradient::new(p, 0., p, radius, stops, tile, Transform::identity())
            } else {
                let q = Point::from_xy(number(tail[2])?, number(tail[3])?);
                LinearGradient::new(p, q, stops, tile, Transform::identity())
            };
            ShaderSource::Gradient(shader.context("無效的漸層參數")?)
        };
        self.graphics.shaders.insert(
            id,
            Shader {
                source,
                local: Transform::identity(),
            },
        );
        Ok(0)
    }
    pub(super) fn draw_custom_image(
        &mut self,
        id: u32,
        dest: &mut Pixmap,
        [x, y, w, h]: [u32; 4],
    ) -> Result<()> {
        let mut size = [0, 0];
        for (i, op) in ["getIntrinsicWidth", "getIntrinsicHeight"]
            .into_iter()
            .enumerate()
        {
            let mut key = Member::new(&self.obj(id)?.ty, op, "()I");
            if self.resolve(&mut key)? {
                size[i] = self.call(key, &[id])? as i32;
            }
        }
        let (dw, dh) = if size.iter().all(|n| *n > 0) {
            let [iw, ih] = size.map(|n| n as f64);
            let scale = (w as f64 / iw).min(h as f64 / ih);
            ((scale * iw).round() as u32, (scale * ih).round() as u32)
        } else {
            (w, h)
        };
        if dw == 0 || dh == 0 {
            return Ok(());
        }
        self.invoke(
            &Member::new(
                "Landroid/graphics/drawable/Drawable;",
                "setBounds",
                "(IIII)V",
            ),
            &[id, 0, 0, dw, dh],
            0x6e,
        )?;
        let layer = self
            .object_layer(id, dw, dh, true)?
            .context("自訂 Drawable 缺少 draw")?;
        dest.draw_pixmap(
            (x + (w - dw) / 2) as i32,
            (y + (h - dh) / 2) as i32,
            layer.as_ref(),
            &Default::default(),
            Transform::identity(),
            None,
        );
        Ok(())
    }

    fn view_layer(&mut self, id: u32, w: u32, h: u32) -> Result<Option<Pixmap>> {
        self.object_layer(id, w, h, false)
    }
    fn object_layer(&mut self, id: u32, w: u32, h: u32, drawable: bool) -> Result<Option<Pixmap>> {
        let view = self.obj(id)?;
        let layered =
            drawable && self.graphics.layers.contains_key(&id) && view.ty == layer_drawable::TY;
        let shape = drawable && (layered || shapes::supported(&view.ty) || view.ty == gradient::TY);
        if Self::platform(&view.ty) && !shape {
            return Ok(None);
        }
        let mut key = Member::new(
            &view.ty,
            if drawable { "draw" } else { "onDraw" },
            "(Landroid/graphics/Canvas;)V",
        );
        let mut children = Member::new(&view.ty, "dispatchDraw", "(Landroid/graphics/Canvas;)V");
        let child_key =
            (!drawable && !view.children.is_empty()).then(|| Self::child_draw_key(&view.ty));
        let draw = !view.no_draw && (shape || self.resolve(&mut key)?);
        let dispatch = !drawable && self.resolve(&mut children)?;
        let child_override = if !dispatch
            && let Some(mut k) = child_key
            && self.resolve(&mut k)?
        {
            Some(k)
        } else {
            None
        };
        if w == 0 || h == 0 || !(draw || dispatch || child_override.is_some()) {
            return Ok(None);
        }
        ensure!(
            w <= 16384 && h <= 16384 && w * h <= 4194304,
            "子檢視畫布過大"
        );
        ensure!(self.graphics.surface.is_none(), "不可巢狀派發 onDraw");
        if self.graphics.canvas == 0 {
            self.graphics.canvas = self.named(CANVAS, "")?;
        }
        let canvas = self.graphics.canvas;
        // 每個 View 以自身左上角為原點，畫布大小等同裁切界線。回呼結束立即解除繪圖目標。
        self.truncate_canvas(0);
        let [sx, sy] = self.obj(id)?.scroll;
        self.graphics
            .stack
            .push(Transform::from_translate(-(sx as i32 as f32), -(sy as i32 as f32)).into());
        self.graphics.surface = Some(Pixmap::new(w, h).context("畫布尺寸無效")?);
        let result = (|| -> Result<()> {
            if let Some([l, t, r, b]) = self.obj(id)?.clip_rect {
                let path = Rect::from_ltrb(l as f32, t as f32, r as f32, b as f32)
                    .filter(|r| r.width() > 0. && r.height() > 0.)
                    .map(PathBuilder::from_rect);
                self.clip_shape(path, FillRule::Winding, false)?;
            }
            if layered {
                self.draw_layers(id, canvas)?;
            } else if shape && self.obj(id)?.ty == gradient::TY {
                self.draw_gradient(id, canvas, 255)?;
            } else if shape && matches!(self.obj(id)?.ty.as_str(), shapes::INSET | shapes::WRAPPER)
            {
                self.wrapper_api(
                    &Member::new(shapes::WRAPPER, "draw", "(Landroid/graphics/Canvas;)V"),
                    &[id, canvas],
                )?;
            } else if shape {
                self.shape_api(
                    shapes::DRAW,
                    "draw",
                    "(Landroid/graphics/Canvas;)V",
                    &[id, canvas],
                )?;
            } else if draw {
                self.call(key, &[id, canvas])?;
            }
            if dispatch {
                self.call(children, &[id, canvas])?;
            } else if let Some(k) = child_override {
                self.call_draw_children(id, canvas, Some(k))?;
            }
            Ok(())
        })();
        self.truncate_canvas(0);
        let layer = self.graphics.surface.take().context("遺失畫布")?;
        result?;
        ensure!(self.graphics.recording.is_empty(), "節點繪製尚未結束");
        Ok(Some(layer))
    }
    fn child_draw_key(ty: &str) -> Member {
        Member::new(
            ty,
            "drawChild",
            "(Landroid/graphics/Canvas;Landroid/view/View;J)Z",
        )
    }
    // getChildDrawingOrder 可以使用 dispatchDraw 暫存的 Canvas 在各子檢視之間繪製。
    // 按順序逐一呼叫，不可在進入 dispatchDraw 前一次取得整份排列。
    pub(super) fn ordered_children(
        &mut self,
        parent: u32,
        mut visit: impl FnMut(&mut Self, u32) -> Result<()>,
    ) -> Result<HashMap<u32, usize>> {
        let ids = self.obj(parent)?.children.clone();
        ensure!(ids.len() <= 4096, "自訂繪製順序過大");
        let order = Member::new("Landroid/view/ViewGroup;", "getChildDrawingOrder", "(II)I");
        let mut ranks = HashMap::with_capacity(ids.len());
        for i in 0..ids.len() {
            let n = self.invoke(&order, &[parent, ids.len() as u32, i as u32], 0x6e)? as u32;
            let Some(&child) = ids.get(n as usize) else {
                return self.exception(
                    "Ljava/lang/IndexOutOfBoundsException;",
                    "子檢視繪製順序超出範圍",
                );
            };
            ensure!(ranks.insert(child, i).is_none(), "子檢視繪製順序重複");
            visit(self, child)?;
        }
        Ok(ranks)
    }
    pub(super) fn dispatch_child_callbacks(&mut self, parent: u32, canvas: u32) -> Result<()> {
        let v = self.obj(parent)?;
        if v.children.is_empty() || Self::platform(&v.ty) {
            return Ok(());
        }
        let ordered = v.custom_drawing_order;
        let mut key = Self::child_draw_key(&v.ty);
        if self.resolve(&mut key)? {
            self.call_draw_children(parent, canvas, Some(key))?;
        } else if ordered {
            self.call_draw_children(parent, canvas, None)?;
        }
        Ok(())
    }
    fn call_draw_children(&mut self, parent: u32, canvas: u32, key: Option<Member>) -> Result<()> {
        let time = self.graphics.drawing_time;
        let visit = |app: &mut Self, child: u32| -> Result<()> {
            let c = app.obj(child)?;
            if c.hidden || c.invisible || !app.obj(parent)?.children.contains(&child) {
                return Ok(());
            }
            if let Some(ref key) = key {
                app.call(
                    key.clone(),
                    &[parent, canvas, child, time as u32, (time >> 32) as u32],
                )?;
            } else {
                app.draw_child(parent, canvas, child)?;
            }
            Ok(())
        };
        if self.obj(parent)?.custom_drawing_order {
            let ranks = self.ordered_children(parent, visit)?;
            self.graphics.child_ranks.insert(parent, ranks);
        } else {
            for child in self.obj(parent)?.children.clone() {
                visit(self, child)?;
            }
        }
        Ok(())
    }
    pub(super) fn draw_child(&mut self, parent: u32, canvas: u32, id: u32) -> Result<u32> {
        ensure!(
            self.obj(parent)?.children.contains(&id) && self.graphics.canvas == canvas,
            "子檢視父層或畫布不符"
        );
        let child = self.obj(id)?;
        let [x, y, w, h] = if let Some(rect) = child.layout_rect {
            rect
        } else {
            let [x, y, w, h] = child.bounds;
            let p = self.obj(parent)?.bounds;
            [x.wrapping_sub(p[0]), y.wrapping_sub(p[1]), w, h]
        };
        if w == 0 || h == 0 {
            return Ok(0);
        }
        let widget = child.children.is_empty()
            && (child.image != 0
                || child.image_object != 0
                || child.background.is_some()
                || child.backdrop != 0
                || child.background_res != 0
                || !child.text.is_empty());
        ensure!(
            w <= 16384 && h <= 16384 && w * h <= 4194304,
            "子檢視繪製過大"
        );
        let bytes = w as usize * h as usize * 4;
        self.charge(bytes)?;
        let surface = self.graphics.surface.take();
        let stack = std::mem::take(&mut self.graphics.stack);
        let recording = std::mem::take(&mut self.graphics.recording);
        let result = (|| -> Result<Option<Pixmap>> {
            if !widget {
                return self.view_layer(id, w, h);
            }
            let mut pixels = Pixmap::new(w, h).context("無法建立子檢視畫布")?;
            let o = self.obj(id)?;
            let color = if o.backdrop != 0 {
                self.obj(o.backdrop)?.background.or(o.background)
            } else {
                o.background
            };
            let rect = [0, 0, w, h];
            self.paint_widget(&mut pixels, id, rect, rect, color.unwrap_or(0), false)?;
            if let Some(custom) = self.view_layer(id, w, h)? {
                pixels.draw_pixmap(
                    0,
                    0,
                    custom.as_ref(),
                    &Default::default(),
                    Transform::identity(),
                    None,
                );
            }
            Ok(Some(pixels))
        })();
        self.graphics.surface = surface;
        self.graphics.stack = stack;
        self.graphics.recording = recording;
        self.graphics.canvas = canvas;
        self.allocated -= bytes;
        if let Some(layer) = result? {
            let (local, opacity) = self.view_transform(id)?;
            let state = self.graphics.stack.last().context("父畫布未連接")?;
            let transform = state
                .matrix
                .pre_translate(x as i32 as f32, y as i32 as f32)
                .pre_concat(local);
            self.graphics
                .surface
                .as_mut()
                .context("缺少父畫布")?
                .draw_pixmap(
                    0,
                    0,
                    layer.as_ref(),
                    &tiny_skia::PixmapPaint {
                        opacity,
                        ..Default::default()
                    },
                    transform,
                    state.clip.as_deref(),
                );
            self.graphics.drawn_children.insert(id);
        }
        // 布林回傳值表示動畫是否還需下一幀，重繪由 Choreographer 管理。
        Ok(0)
    }
    pub(super) fn draw_view(&mut self, id: u32, dest: &mut Pixmap) -> Result<()> {
        let [x, y, w, h] = self.obj(id)?.screen_bounds();
        let Some(layer) = self.view_layer(id, w, h)? else {
            return Ok(());
        };
        let (mut transform, _) = self.view_transform(id)?;
        // 整數位移已與祖先位移合併，保留局部矩陣的旋轉、縮放和次像素位移。
        let [tx, ty] = self.view_offset(id);
        transform.tx -= tx as f32;
        transform.ty -= ty as f32;
        dest.draw_pixmap(
            0,
            0,
            layer.as_ref(),
            &Default::default(),
            Transform::from_translate(x as i32 as f32, y as i32 as f32).pre_concat(transform),
            None,
        );
        Ok(())
    }
    // 以資源編號快取解碼像素，ImageView 與 Canvas 共用，先驗尺寸才配置。
    pub(super) fn cache_bitmap(&mut self, res: u32, data: &[u8]) -> Result<u32> {
        if let Some(id) = self.graphics.bitmap_ids.get(&res) {
            return Ok(*id);
        }
        ensure!(
            data.len() >= 24 && &data[..8] == b"\x89PNG\r\n\x1a\n",
            "目前僅支援 PNG 圖片"
        );
        let w = u32::from_be_bytes(data[16..20].try_into()?);
        let h = u32::from_be_bytes(data[20..24].try_into()?);
        ensure!(
            (1..=2048).contains(&w) && (1..=2048).contains(&h),
            "圖片尺寸超限"
        );
        self.charge((w * h * 4) as usize)?;
        let pix = Pixmap::decode_png(data)?;
        let id = self.named("Landroid/graphics/Bitmap;", "")?;
        self.view_mut(id)?.image = res;
        self.graphics.bitmap_ids.insert(res, id);
        self.graphics.bitmaps.insert(id, pix);
        Ok(id)
    }
    pub(super) fn image_drawable(&mut self, res: u32) -> Result<u32> {
        if resources::item_background(res) {
            return self.item_selector();
        }
        let attr = self.resource(res)?;
        let id = if let Some(name) = attr.text.as_deref().filter(|s| s.ends_with(".png")) {
            let bitmap = if let Some(&id) = self.graphics.bitmap_ids.get(&res) {
                id
            } else {
                let data = self.file(&name)?;
                self.cache_bitmap(res, &data)?
            };
            let drawable = self.named("Landroid/graphics/drawable/BitmapDrawable;", "")?;
            self.obj_mut(drawable)?.listener = bitmap;
            drawable
        } else if (28..=31).contains(&attr.kind) {
            let drawable = self.named("Landroid/graphics/drawable/ColorDrawable;", "")?;
            self.view_mut(drawable)?.background = Some(attr.data);
            drawable
        } else if let Some(path) = attr.text.as_deref().filter(|s| s.ends_with(".xml")) {
            let data = self.file(path)?;
            let mut class = "Landroid/graphics/drawable/Drawable;";
            let mut dims = [None, None];
            let mut base = None;
            xml::walk(&data, |tag| {
                if tag.depth == 1 {
                    class = match tag.name.as_str() {
                        "vector" => "Landroid/graphics/drawable/VectorDrawable;",
                        "animated-vector" => {
                            base = tag.data("drawable");
                            super::vector::ANIMATED
                        }
                        "selector" => "Landroid/graphics/drawable/StateListDrawable;",
                        "layer-list" => "Landroid/graphics/drawable/LayerDrawable;",
                        "shape" => "Landroid/graphics/drawable/GradientDrawable;",
                        _ => class,
                    };
                }
                if (tag.depth == 1 && tag.name == "vector")
                    || (tag.depth == 2 && tag.name == "size" && class == gradient::TY)
                {
                    dims = ["width", "height"].map(|key| tag.attrs.get(key).cloned());
                }
                Some(())
            })
            .context("Drawable XML 無效")?;
            if let Some(res) = base {
                let inner = self.vector_xml(res)?;
                xml::walk(&inner, |tag| {
                    if tag.depth == 1 {
                        if tag.name != "vector" {
                            return None;
                        }
                        dims = ["width", "height"].map(|k| tag.attrs.get(k).cloned());
                    }
                    Some(())
                })
                .context("向量動畫的原始圖形無效")?;
            }
            let drawable = self.named(class, "")?;
            let mut size = [u32::MAX; 2];
            for (i, dim) in dims.into_iter().enumerate() {
                if let Some(attr) = dim
                    && let Ok(attr) = self.resolve_attr(attr)
                    && attr.kind == 5
                {
                    size[i] = Self::dimension(&attr, "getDimensionPixelSize")?;
                }
            }
            if size != [u32::MAX; 2] {
                self.view_mut(drawable)?.measured = Some(size);
            }
            drawable
        } else {
            self.named("Landroid/graphics/drawable/Drawable;", "")?
        };
        self.view_mut(id)?.image = res;
        Ok(id)
    }
    pub(super) fn srgb(&mut self) -> Result<u32> {
        let ty = "Landroid/graphics/ColorSpace;";
        let key = Member::new(ty, "SRGB", ty);
        if let Some(v) = self.statics.get(&key) {
            return Ok(*v as u32);
        }
        let id = self.named(ty, "sRGB IEC61966-2.1")?;
        self.statics.insert(key, id.into());
        Ok(id)
    }
    fn bitmap_transfer(
        &mut self,
        id: u32,
        write: bool,
        args: &[u32],
        rgb565: bool,
        alpha_only: bool,
    ) -> Result<u32> {
        let &[_, array, offset, stride, x, y, w, h] = args else {
            bail!("缺少像素範圍")
        };
        if write && self.obj(id)?.listener == 0 {
            return self.exception("Ljava/lang/IllegalStateException;", "點陣圖不可寫入");
        }
        if w == 0 || h == 0 {
            return Ok(0);
        }
        let pix = &self.graphics.bitmaps[&id];
        let (bw, bh) = (pix.width(), pix.height());
        if w > bw || h > bh || x > bw - w || y > bh - h || (stride as i32).unsigned_abs() < w {
            return self.exception("Ljava/lang/IllegalArgumentException;", "像素範圍或列距錯誤");
        }
        if array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "像素陣列不可為空");
        }
        let a = self.obj(array)?;
        ensure!(a.ty == "[I", "像素必須為 int[]");
        let (offset, stride) = (offset as i32 as i64, stride as i32 as i64);
        let last = offset + (h - 1) as i64 * stride;
        if last.min(offset) < 0 || last.max(offset) + w as i64 > a.items.len() as i64 {
            return self.exception(
                "Ljava/lang/ArrayIndexOutOfBoundsException;",
                "像素陣列超出範圍",
            );
        }
        let alpha = self.obj(id)?.scalar != 0;
        let pixels = self.graphics.bitmaps.get_mut(&id).unwrap().pixels_mut();
        let values = &mut self.objects[array as usize].items;
        for line in 0..h {
            let begin = (offset + line as i64 * stride) as usize;
            let base = ((line + y) * bw + x) as usize;
            for (dest, src) in pixels[base..base + w as usize]
                .iter_mut()
                .zip(&mut values[begin..begin + w as usize])
            {
                if write {
                    *dest = bitmap_color(*src, rgb565, alpha_only, alpha).premultiply();
                } else {
                    let p = dest.demultiply();
                    *src = if alpha_only {
                        (p.alpha() as u32) << 24
                    } else {
                        u32::from_be_bytes([p.alpha(), p.red(), p.green(), p.blue()])
                    };
                }
            }
        }
        Ok(0)
    }

    fn bitmap_alpha(&self, id: u32) -> Result<bool> {
        if self.obj(id)?.listener != 0 {
            return Ok(self.obj(id)?.scalar != 0);
        }
        if let Some(&alpha) = self.graphics.immutable_alpha.get(&id) {
            return Ok(alpha);
        }
        Ok(self
            .graphics
            .bitmaps
            .get(&id)
            .context("無效的點陣圖")?
            .pixels()
            .iter()
            .any(|p| p.alpha() != 255))
    }
    pub(super) fn bitmap_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        if m.name == "createBitmap" {
            let sig = m.sig.as_str();
            let params = if sig.starts_with("(Landroid/util/DisplayMetrics;II") {
                args.get(1..).context("缺少點陣圖參數")?
            } else {
                args
            };
            ensure!(
                (sig.starts_with("(II") || sig.starts_with("(Landroid/util/DisplayMetrics;II"))
                    && types::methods("Landroid/graphics/Bitmap;")
                        .any(|(name, s, _)| name == "createBitmap" && sig == s),
                "尚未支援此點陣圖建立形式"
            );
            let &[w, h, config, ref more @ ..] = params else {
                bail!("缺少點陣圖尺寸")
            };
            if (w as i32) <= 0 || (h as i32) <= 0 {
                return self
                    .exception("Ljava/lang/IllegalArgumentException;", "點陣圖尺寸必須為正");
            }
            ensure!(
                w <= 8192 && h <= 8192 && w * h <= 4 * 1024 * 1024,
                "點陣圖尺寸超限"
            );
            let kind = self.obj(config)?;
            ensure!(
                kind.ty == "Landroid/graphics/Bitmap$Config;"
                    && matches!(kind.text.as_str(), "ARGB_8888" | "ALPHA_8" | "RGB_565"),
                "尚未支援點陣圖格式 {}",
                kind.text
            );
            let alpha_only = kind.text == "ALPHA_8";
            let rgb565 = kind.text == "RGB_565";
            if let [_, space] = more {
                ensure!(
                    (alpha_only && *space == 0) || *space == self.srgb()?,
                    "不支援此點陣圖色彩空間"
                );
            }
            let alpha = alpha_only || !rgb565 && more.first().copied().unwrap_or(1) != 0;
            self.charge((w * h * 4) as usize)?;
            let mut pix = Pixmap::new(w, h).context("點陣圖尺寸無效")?;
            if !alpha {
                pix.fill(tiny_skia::Color::BLACK);
            }
            let id = self.named("Landroid/graphics/Bitmap;", "")?;
            let bitmap = self.obj_mut(id)?;
            bitmap.listener = config;
            bitmap.scalar = alpha.into();
            self.graphics.bitmaps.insert(id, pix);
            self.pixel_budget((w * h) as usize);
            return Ok(id);
        }
        let id = *args.first().context("缺少點陣圖物件")?;
        if let Some(&[w, h]) = self.graphics.recycled.get(&id) {
            return match (m.name.as_str(), m.sig.as_str()) {
                ("isRecycled", "()Z") => Ok(1),
                ("getWidth", "()I") => Ok(w),
                ("getHeight", "()I") => Ok(h),
                ("getByteCount" | "getAllocationByteCount", "()I")
                | ("recycle", "()V")
                | ("isMutable", "()Z") => Ok(0),
                _ => self.exception("Ljava/lang/IllegalStateException;", "點陣圖已回收"),
            };
        }
        if m.name == "recycle" && m.sig == "()V" {
            let bound = self
                .graphics
                .bitmap_canvases
                .iter()
                .filter_map(|(&c, (b, _))| (*b == id).then_some(c))
                .collect::<Vec<_>>();
            for canvas in bound {
                self.canvas_api(
                    &Member::new(CANVAS, "setBitmap", "(Landroid/graphics/Bitmap;)V"),
                    &[canvas, 0],
                )?;
            }
            let Some(pixels) = self.graphics.bitmaps.remove(&id) else {
                return self.exception("Ljava/lang/IllegalStateException;", "點陣圖繪製中或無效");
            };
            let bytes = self
                .graphics
                .bitmap_allocations
                .remove(&id)
                .map_or(pixels.data().len(), |(_, n)| n);
            let size = [pixels.width(), pixels.height()];
            drop(pixels);
            self.allocated = self
                .allocated
                .checked_sub(bytes)
                .context("點陣圖配額不符")?;
            self.charge(32)?;
            self.graphics.recycled.insert(id, size);
            let res = self.obj(id)?.image;
            if self.graphics.bitmap_ids.get(&res) == Some(&id) {
                self.graphics.bitmap_ids.remove(&res);
            }
            self.graphics.immutable_alpha.remove(&id);
            self.graphics.straight_alpha.remove(&id);
            self.graphics.bitmap_configs.remove(&id);
            self.graphics.densities.remove(&id);
            self.obj_mut(id)?.listener = 0;
            return Ok(0);
        }
        let pix = self.graphics.bitmaps.get(&id).context("點陣圖不存在")?;
        let config = self
            .graphics
            .bitmap_configs
            .get(&id)
            .copied()
            .unwrap_or(self.obj(id)?.listener);
        let source_density = self.graphics.densities.get(&id).copied().unwrap_or(160);
        let alpha_only = config != 0 && self.obj(config)?.text == "ALPHA_8";
        let rgb565 = config != 0 && self.obj(config)?.text == "RGB_565";
        let stride = pix.width()
            * if alpha_only {
                1
            } else if rgb565 {
                2
            } else {
                4
            };
        let (capacity, held) = self
            .graphics
            .bitmap_allocations
            .get(&id)
            .copied()
            .unwrap_or((stride * pix.height(), pix.data().len()));
        match (m.name.as_str(), m.sig.as_str()) {
            ("reconfigure", "(IILandroid/graphics/Bitmap$Config;)V")
            | ("setWidth" | "setHeight", "(I)V")
            | ("setConfig", "(Landroid/graphics/Bitmap$Config;)V") => {
                if self.obj(id)?.listener == 0 {
                    return self.exception(
                        "Ljava/lang/IllegalStateException;",
                        "無法調整不可寫入的點陣圖",
                    );
                }
                let (w, h, fmt) = match (m.name.as_str(), args) {
                    ("reconfigure", [_, w, h, f]) => (*w, *h, *f),
                    ("setWidth", [_, w]) => (*w, pix.height(), config),
                    ("setHeight", [_, h]) => (pix.width(), *h, config),
                    ("setConfig", [_, f]) => (pix.width(), pix.height(), *f),
                    _ => bail!("點陣圖參數不符"),
                };
                if fmt == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定像素格式");
                }
                let bpp = match self.obj(fmt)?.text.as_str() {
                    "ARGB_8888" => 4,
                    "RGB_565" => 2,
                    "ALPHA_8" => 1,
                    _ => {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "不支援此點陣圖格式",
                        );
                    }
                };
                if !(1..=8192).contains(&w)
                    || !(1..=8192).contains(&h)
                    || w * h > 4 * 1024 * 1024
                    || w * h * bpp > capacity
                {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "點陣圖尺寸超出原始配置",
                    );
                }
                let alpha = bpp != 2 && (rgb565 || self.obj(id)?.scalar != 0 || bpp == 1);
                let len = (w * h * 4) as usize;
                self.charge(len.saturating_sub(held))?;
                let mut raw = self
                    .graphics
                    .bitmaps
                    .remove(&id)
                    .context("缺少點陣圖")?
                    .take();
                raw.reserve_exact(len.saturating_sub(raw.len()));
                raw.resize(len, 0);
                // 改換格式後舊像素未定義。只保留相同格式下可重用的部分。
                if config != fmt {
                    raw.fill(0)
                }
                if !alpha {
                    for p in raw.chunks_exact_mut(4) {
                        p[3] = 255
                    }
                }
                let size = tiny_skia::IntSize::from_wh(w, h).context("點陣圖尺寸錯誤")?;
                let pix = Pixmap::from_vec(raw, size).context("點陣圖緩衝區錯誤")?;
                self.graphics.bitmaps.insert(id, pix);
                self.graphics.bitmap_configs.insert(id, fmt);
                self.graphics
                    .bitmap_allocations
                    .insert(id, (capacity, held.max(len)));
                self.obj_mut(id)?.listener = fmt;
                self.obj_mut(id)?.scalar = alpha.into();
                self.pixel_budget((w * h) as usize);
                Ok(0)
            }
            ("extractAlpha", "()Landroid/graphics/Bitmap;") => {
                let (w, h) = (pix.width(), pix.height());
                self.charge((w * h * 4) as usize)?;
                let mut alpha = self.graphics.bitmaps[&id].clone();
                for p in alpha.pixels_mut() {
                    *p = tiny_skia::PremultipliedColorU8::from_rgba(0, 0, 0, p.alpha()).unwrap();
                }
                let ty = "Landroid/graphics/Bitmap$Config;";
                let cfg = self.static_field(&Member::new(ty, "ALPHA_8", ty))? as u32;
                let out = self.named("Landroid/graphics/Bitmap;", "")?;
                self.obj_mut(out)?.listener = cfg;
                self.obj_mut(out)?.scalar = 1;
                self.graphics.bitmaps.insert(out, alpha);
                self.graphics.densities.insert(out, source_density);
                self.pixel_budget((w * h) as usize);
                Ok(out)
            }
            ("createScaledBitmap", "(Landroid/graphics/Bitmap;IIZ)Landroid/graphics/Bitmap;") => {
                let &[_, w, h, filter] = args else {
                    bail!("缺少縮放參數")
                };
                if w as i32 <= 0 || h as i32 <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "縮放尺寸必須為正");
                }
                ensure!(
                    w <= 8192 && h <= 8192 && w * h <= 4 * 1024 * 1024,
                    "點陣圖尺寸超限"
                );
                let (sw, sh) = (pix.width(), pix.height());
                if (sw, sh) == (w, h) && self.obj(id)?.listener == 0 {
                    return Ok(id);
                }
                let fmt = if config != 0 {
                    config
                } else {
                    let ty = "Landroid/graphics/Bitmap$Config;";
                    self.static_field(&Member::new(ty, "ARGB_8888", ty))? as u32
                };
                self.charge((w * h * 4) as usize)?;
                let mut dest = Pixmap::new(w, h).context("無法配置縮放影像")?;
                let style = tiny_skia::PixmapPaint {
                    quality: if filter == 0 {
                        tiny_skia::FilterQuality::Nearest
                    } else {
                        tiny_skia::FilterQuality::Bilinear
                    },
                    ..Default::default()
                };
                let tr = Transform::from_scale(w as f32 / sw as f32, h as f32 / sh as f32);
                dest.draw_pixmap(0, 0, self.graphics.bitmaps[&id].as_ref(), &style, tr, None);
                if rgb565 {
                    for p in dest.pixels_mut() {
                        let c = p.demultiply();
                        *p = bitmap_color(
                            u32::from_be_bytes([255, c.red(), c.green(), c.blue()]),
                            true,
                            false,
                            false,
                        )
                        .premultiply();
                    }
                }
                let result = self.named("Landroid/graphics/Bitmap;", "")?;
                self.graphics.bitmaps.insert(result, dest);
                self.graphics.bitmap_configs.insert(result, fmt);
                self.graphics.densities.insert(result, source_density);
                self.pixel_budget((w * h) as usize);
                Ok(result)
            }
            ("getWidth", "()I") => Ok(pix.width()),
            ("getHeight", "()I") => Ok(pix.height()),
            ("copy", "(Landroid/graphics/Bitmap$Config;Z)Landroid/graphics/Bitmap;") => {
                let &[_, format, mutable] = args else {
                    bail!("點陣圖複製參數不足")
                };
                if format == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定目標格式");
                }
                let target = self.obj(format)?;
                ensure!(
                    target.ty == "Landroid/graphics/Bitmap$Config;",
                    "點陣圖格式型別不符"
                );
                let kind = target.text.as_str();
                if kind == "HARDWARE" && mutable != 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "硬體點陣圖無法寫入");
                }
                if !matches!(kind, "ARGB_8888" | "RGB_565" | "ALPHA_8") {
                    return Ok(0);
                }
                let (rgb, mask) = (kind == "RGB_565", kind == "ALPHA_8");
                let (w, h) = (pix.width(), pix.height());
                let alpha = mask || !rgb && self.bitmap_alpha(id)?;
                self.charge((w * h * 4) as usize)?;
                let mut copy = self.graphics.bitmaps[&id].clone();
                if rgb || mask {
                    for px in copy.pixels_mut() {
                        let v = px.demultiply();
                        *px = bitmap_color(
                            u32::from_be_bytes([v.alpha(), v.red(), v.green(), v.blue()]),
                            rgb,
                            mask,
                            alpha,
                        )
                        .premultiply();
                    }
                }
                let dest = self.named("Landroid/graphics/Bitmap;", "")?;
                if mutable != 0 {
                    self.obj_mut(dest)?.listener = format;
                    self.obj_mut(dest)?.scalar = alpha.into();
                }
                if mutable == 0 {
                    self.graphics.immutable_alpha.insert(dest, alpha);
                }
                if self.graphics.straight_alpha.contains(&id) {
                    self.graphics.straight_alpha.insert(dest);
                }
                self.graphics.bitmaps.insert(dest, copy);
                self.graphics.bitmap_configs.insert(dest, format);
                self.graphics.densities.insert(dest, source_density);
                self.pixel_budget((w * h) as usize);
                Ok(dest)
            }
            ("getDensity", "()I") => Ok(source_density),
            ("setDensity", "(I)V") => {
                self.graphics
                    .densities
                    .insert(id, *args.get(1).context("缺少像素密度")?);
                Ok(0)
            }
            ("getScaledWidth" | "getScaledHeight", "(I)I") => {
                let n = if m.name == "getScaledWidth" {
                    pix.width()
                } else {
                    pix.height()
                };
                let density = *args.get(1).context("缺少目標密度")?;
                Ok(if density == 0 || source_density == 0 {
                    n
                } else {
                    ((n as u64 * density as u64 + source_density as u64 / 2)
                        / source_density as u64) as u32
                })
            }
            ("getRowBytes", "()I") => Ok(stride),
            ("getByteCount", "()I") => Ok(stride * pix.height()),
            ("getAllocationByteCount", "()I") => Ok(capacity),
            ("isMutable", "()Z") => Ok((self.obj(id)?.listener != 0).into()),
            ("isRecycled", "()Z") => Ok(0),
            ("getColorSpace", "()Landroid/graphics/ColorSpace;") if alpha_only => Ok(0),
            ("getColorSpace", "()Landroid/graphics/ColorSpace;") => self.srgb(),
            ("hasAlpha", "()Z") => Ok(self.bitmap_alpha(id)?.into()),
            ("setHasAlpha", "(Z)V") => {
                let alpha = !rgb565 && *args.get(1).context("缺少透明度旗標")? != 0;
                if self.obj(id)?.listener != 0 {
                    self.obj_mut(id)?.scalar = alpha.into();
                } else {
                    self.graphics.immutable_alpha.insert(id, alpha);
                }
                Ok(0)
            }
            ("setPremultiplied", "(Z)V") => {
                if *args.get(1).context("缺少預乘旗標")? == 0 {
                    self.graphics.straight_alpha.insert(id);
                } else {
                    self.graphics.straight_alpha.remove(&id);
                }
                Ok(0)
            }
            ("isPremultiplied", "()Z") => {
                Ok((self.bitmap_alpha(id)? && !self.graphics.straight_alpha.contains(&id)).into())
            }
            ("eraseColor", "(I)V") if self.obj(id)?.listener != 0 => {
                let c = bitmap_color(
                    *args.get(1).context("缺少顏色")?,
                    rgb565,
                    alpha_only,
                    self.obj(id)?.scalar != 0,
                );
                let (a, r, g, b) = (c.alpha(), c.red(), c.green(), c.blue());
                self.graphics
                    .bitmaps
                    .get_mut(&id)
                    .unwrap()
                    .fill(tiny_skia::Color::from_rgba8(r, g, b, a));
                Ok(0)
            }
            ("getConfig", "()Landroid/graphics/Bitmap$Config;") if config != 0 => Ok(config),
            ("getConfig", "()Landroid/graphics/Bitmap$Config;") => {
                let ty = "Landroid/graphics/Bitmap$Config;";
                self.static_field(&Member::new(ty, "ARGB_8888", ty))
                    .map(|v| v as u32)
            }
            ("prepareToDraw", "()V") => Ok(0),
            ("setPixels" | "getPixels", "([IIIIIII)V") => {
                self.bitmap_transfer(id, m.name == "setPixels", args, rgb565, alpha_only)
            }
            ("setPixel", "(III)V") => {
                let &[_, x, y, color] = args else {
                    bail!("缺少像素資料")
                };
                if self.obj(id)?.listener == 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "點陣圖不可寫入");
                }
                if x >= pix.width() || y >= pix.height() {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "像素座標越界");
                }
                let index = (y * pix.width() + x) as usize;
                let pixel = bitmap_color(color, rgb565, alpha_only, self.obj(id)?.scalar != 0);
                self.graphics.bitmaps.get_mut(&id).unwrap().pixels_mut()[index] =
                    pixel.premultiply();
                Ok(0)
            }
            ("getPixel", "(II)I") => {
                let [_, x, y] = *args else {
                    bail!("缺少點陣圖座標")
                };
                let Some(pixel) = pix.pixel(x, y) else {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "像素座標越界");
                };
                if alpha_only {
                    return Ok((pixel.alpha() as u32) << 24);
                }
                let p = pixel.demultiply();
                Ok(u32::from_be_bytes([
                    p.alpha(),
                    p.red(),
                    p.green(),
                    p.blue(),
                ]))
            }
            _ => bail!("未支援的點陣圖操作"),
        }
    }
    pub(super) fn truncate_canvas(&mut self, count: usize) {
        while self.graphics.stack.len() > count {
            let mut state = self.graphics.stack.pop().unwrap();
            if let Some(saved) = state.saved.take() {
                let SavedSurface {
                    mut parent,
                    paint,
                    tint,
                    mask,
                } = *saved;
                if let Some(mut layer) = self.graphics.surface.take() {
                    if let Some(tint) = tint {
                        tint.apply(&mut layer);
                    }
                    parent.draw_pixmap(
                        0,
                        0,
                        layer.as_ref(),
                        &paint,
                        Transform::identity(),
                        mask.as_deref(),
                    );
                    self.allocated -= layer.data().len();
                }
                if let Some(mask) = mask
                    && Rc::strong_count(&mask) == 1
                {
                    self.allocated -= mask.data().len();
                }
                self.graphics.surface = Some(parent);
            }
            if let Some(mask) = state.clip
                && Rc::strong_count(&mask) == 1
            {
                self.allocated -= mask.data().len();
            }
        }
    }
    fn clip_shape(
        &mut self,
        path: Option<tiny_skia::Path>,
        rule: FillRule,
        subtract: bool,
    ) -> Result<u32> {
        let surface = self.graphics.surface.as_ref().context("畫布未連接")?;
        let (w, h) = (surface.width(), surface.height());
        self.graphics.draws += 1;
        ensure!(self.graphics.draws <= 4096, "單一畫格繪製操作過多");
        let prior = self.graphics.stack.last().context("缺少畫布狀態")?;
        let replace = prior
            .clip
            .as_ref()
            .is_some_and(|m| Rc::strong_count(m) == 1);
        if !replace {
            self.charge(w as usize * h as usize)?;
        }
        let state = self.graphics.stack.last_mut().unwrap();
        let mut mask = tiny_skia::Mask::new(w, h).context("無法配置裁切遮罩")?;
        if let Some(shape) = path {
            mask.fill_path(&shape, rule, false, state.matrix);
        }
        if subtract {
            mask.invert();
        }
        if let Some(old) = &state.clip {
            for (to, from) in mask.data_mut().iter_mut().zip(old.data()) {
                *to = (*to).min(*from);
            }
        }
        let nonempty = mask.data().iter().any(|v| *v != 0);
        state.clip = Some(Rc::new(mask));
        Ok(nonempty.into())
    }
    fn clip_bounds(&mut self, rect: u32) -> Result<u32> {
        let state = self.graphics.stack.last().context("缺少畫布狀態")?;
        let surface = self.graphics.surface.as_ref().context("畫布未連接")?;
        let (w, h) = (surface.width(), surface.height());
        let device = if let Some(mask) = &state.clip {
            let (mut left, mut top, mut right, mut bottom) = (w, h, 0, 0);
            for (y, row) in mask.data().chunks_exact(w as usize).enumerate() {
                if let Some(x) = row.iter().position(|v| *v != 0) {
                    left = left.min(x as u32);
                    right = right.max(row.iter().rposition(|v| *v != 0).unwrap() as u32 + 1);
                    top = top.min(y as u32);
                    bottom = y as u32 + 1;
                }
            }
            Rect::from_ltrb(left as f32, top as f32, right as f32, bottom as f32)
        } else {
            Rect::from_xywh(0., 0., w as f32, h as f32)
        };
        let local = state
            .matrix
            .invert()
            .and_then(|inv| device?.transform(inv))
            .filter(|r| r.width() > 0. && r.height() > 0.);
        if rect != 0 {
            let [l, t, r, b] = local
                .map(|r| {
                    [
                        r.left().floor(),
                        r.top().floor(),
                        r.right().ceil(),
                        r.bottom().ceil(),
                    ]
                    .map(|x| x as i32 as u32)
                })
                .unwrap_or_default();
            self.rect_api(&Member::new(RECT, "set", "(IIII)V"), &[rect, l, t, r, b])?;
        }
        Ok(local.is_some().into())
    }
    fn clip_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let args = args.get(1..).context("缺少裁切畫布")?;
        let (params, subtract) = if sig.ends_with("Landroid/graphics/Region$Op;)Z") {
            let (op, params) = args.split_last().context("缺少區域操作")?;
            let op = self.obj(*op)?;
            ensure!(
                op.ty == "Landroid/graphics/Region$Op;",
                "錯誤的區域操作型別"
            );
            let difference = match op.text.as_str() {
                "INTERSECT" => false,
                "DIFFERENCE" => true,
                _ => {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "僅支援交集與扣除");
                }
            };
            (params, difference)
        } else {
            (args, name.starts_with("clipOut"))
        };
        if matches!(name, "clipPath" | "clipOutPath")
            && let [id] = params
        {
            let (path, rule, _) = self.graphics.paths.get(id).context("裁切路徑不存在")?;
            return self.clip_shape(path.clone().finish(), *rule, subtract);
        }
        let [l, t, r, b] = match params {
            [l, t, r, b] if sig.starts_with("(FFFF") => {
                [number(*l)?, number(*t)?, number(*r)?, number(*b)?]
            }
            [l, t, r, b] if sig == "(IIII)Z" => [*l, *t, *r, *b].map(|x| x as i32 as f32),
            [id] if sig.starts_with("(Landroid/graphics/RectF;") => self.edges_f(*id)?,
            [id] if sig.starts_with("(Landroid/graphics/Rect;") => {
                self.edges(*id)?.map(|v| v as f32)
            }
            _ => bail!("尚未支援此裁切參數"),
        };
        let path = Rect::from_ltrb(l, t, r, b)
            .filter(|r| r.width() > 0. && r.height() > 0.)
            .map(PathBuilder::from_rect);
        self.clip_shape(path, FillRule::Winding, subtract)
    }
    pub(super) fn canvas_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少畫布")?;
        if matches!(m.name.as_str(), "<init>" | "setBitmap")
            && m.sig == "(Landroid/graphics/Bitmap;)V"
        {
            if self.graphics.pictures.contains_key(&self.obj(id)?.listener) {
                return self.exception("Ljava/lang/RuntimeException;", "記錄畫布不可更換點陣圖");
            }
            let dest = *args.get(1).context("缺少點陣圖")?;
            if dest != 0 {
                ensure!(
                    self.graphics.bitmaps.contains_key(&dest) && self.obj(dest)?.listener != 0,
                    "點陣圖不存在或唯讀"
                );
            }
            if self.graphics.bitmap_canvases.contains_key(&id) {
                self.with_canvas(id, |app| {
                    app.truncate_canvas(0);
                    Ok(0)
                })?;
                self.graphics.bitmap_canvases.remove(&id);
            }
            if dest != 0 {
                self.graphics
                    .bitmap_canvases
                    .insert(id, (dest, vec![Transform::identity().into()]));
            }
            return Ok(0);
        }
        self.with_canvas(id, |app| app.active_canvas(m, args))
    }
    pub(super) fn with_canvas(
        &mut self,
        id: u32,
        draw: impl FnOnce(&mut Self) -> Result<u32>,
    ) -> Result<u32> {
        // 借用點陣圖本體，不複製像素。即使畫筆或繪製參數出錯也必須復原父畫布。
        let Some((dest, mut stack)) = self.graphics.bitmap_canvases.remove(&id) else {
            return draw(self);
        };
        let bitmap = self
            .graphics
            .bitmaps
            .remove(&dest)
            .context("離屏畫布沒有點陣圖")?;
        let surface = self.graphics.surface.replace(bitmap);
        let canvas = std::mem::replace(&mut self.graphics.canvas, id);
        std::mem::swap(&mut stack, &mut self.graphics.stack);
        let result = draw(self);
        std::mem::swap(&mut stack, &mut self.graphics.stack);
        self.graphics.canvas = canvas;
        let bitmap =
            std::mem::replace(&mut self.graphics.surface, surface).context("離屏畫布遺失")?;
        self.graphics.bitmaps.insert(dest, bitmap);
        self.graphics.bitmap_canvases.insert(id, (dest, stack));
        result
    }
    fn active_canvas(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少畫布")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let arg = |i: usize| args.get(i).copied().context("缺少繪圖參數");
        let f = |i| number(arg(i)?);
        let target = self
            .graphics
            .surface
            .as_ref()
            .filter(|_| id == self.graphics.canvas);
        match (name, sig) {
            ("<init>", "()V") | ("isHardwareAccelerated", "()Z") => return Ok(0),
            // 與 Android 的軟體 Canvas 一致，不重新排列提交的圖層。
            ("enableZ" | "disableZ", "()V") if target.is_some() => return Ok(0),
            ("getClipBounds", "(Landroid/graphics/Rect;)Z") if target.is_some() => {
                return self.clip_bounds(arg(1)?);
            }
            ("getClipBounds", "()Landroid/graphics/Rect;") if target.is_some() => {
                let rect = self.named(RECT, "")?;
                self.clip_bounds(rect)?;
                return Ok(rect);
            }
            ("getWidth", "()I") => return Ok(target.map_or(0, Pixmap::width)),
            ("getHeight", "()I") => return Ok(target.map_or(0, Pixmap::height)),
            _ => (),
        }
        let target = target.context("畫布未連接至檢視")?;
        if name == "drawPicture" {
            let rect = match sig {
                "(Landroid/graphics/Picture;)V" => None,
                "(Landroid/graphics/Picture;Landroid/graphics/Rect;)V" => {
                    Some(self.edges(arg(2)?)?.map(|v| v as f32))
                }
                "(Landroid/graphics/Picture;Landroid/graphics/RectF;)V" => {
                    Some(self.edges_f(arg(2)?)?)
                }
                _ => bail!("無效的記錄繪圖參數"),
            };
            return self.play_picture(id, arg(1)?, rect);
        }
        let (w, h) = (target.width(), target.height());
        if matches!(name, "saveLayer" | "saveLayerAlpha") {
            let prev = self.graphics.stack.len();
            ensure!(prev < 128, "繪圖狀態過深");
            let (bounds, value) = if sig.starts_with("(Landroid/graphics/RectF;") {
                let rect = arg(1)?;
                (
                    if rect == 0 {
                        None
                    } else {
                        Some(self.edges_f(rect)?)
                    },
                    arg(2)?,
                )
            } else if sig.starts_with("(FFFF") {
                (Some([f(1)?, f(2)?, f(3)?, f(4)?]), arg(5)?)
            } else {
                bail!("無效的離屏圖層參數")
            };
            let mut paint = tiny_skia::PixmapPaint::default();
            let mut tint = None;
            if name == "saveLayerAlpha" {
                paint.opacity = (value as i32).clamp(0, 255) as f32 / 255.;
            } else if value != 0 {
                let brush = self.graphics.brushes.get(&value).context("缺少合成畫筆")?;
                paint.opacity = (brush.color >> 24) as f32 / 255.;
                tint = brush.tint;
                if let Some((_, mode)) = brush.xfer {
                    paint.blend_mode = mode;
                }
            }
            self.graphics.draws += 1;
            ensure!(self.graphics.draws <= 4096, "單一畫格繪製操作過多");
            self.charge(w as usize * h as usize * 4)?;
            let layer = Pixmap::new(w, h).context("無法配置畫布圖層")?;
            let state = self.graphics.stack.last().context("畫布沒有座標系")?;
            self.graphics.stack.push(CanvasState {
                matrix: state.matrix,
                clip: state.clip.clone(),
                saved: None,
            });
            if let Some([l, t, r, b]) = bounds {
                let path = Rect::from_ltrb(l, t, r, b)
                    .filter(|r| r.width() > 0. && r.height() > 0.)
                    .map(PathBuilder::from_rect);
                self.clip_shape(path, FillRule::Winding, false)?;
            }
            let state = self.graphics.stack.last_mut().unwrap();
            let parent = self
                .graphics
                .surface
                .replace(layer)
                .context("缺少圖層畫布")?;
            state.saved = Some(Box::new(SavedSurface {
                parent,
                paint,
                tint,
                mask: state.clip.clone(),
            }));
            return Ok(prev as u32);
        }
        if matches!(
            name,
            "clipRect" | "clipOutRect" | "clipPath" | "clipOutPath"
        ) && sig.ends_with(")Z")
        {
            return self.clip_api(m, args);
        }
        if name == "getMatrix"
            && matches!(
                sig,
                "(Landroid/graphics/Matrix;)V" | "()Landroid/graphics/Matrix;"
            )
        {
            let change = self.graphics.stack.last().context("畫布沒有座標系")?.matrix;
            let create = sig.starts_with("()");
            let dst = if create {
                self.named(MATRIX, "")?
            } else {
                arg(1)?
            };
            if dst == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少輸出矩陣");
            }
            self.graphics.matrices.insert(dst, change);
            return Ok(if create { dst } else { 0 });
        }
        if matches!(name, "concat" | "setMatrix") && sig == "(Landroid/graphics/Matrix;)V" {
            let change = if arg(1)? == 0 {
                Transform::identity()
            } else {
                self.matrix_value(arg(1)?)?
            };
            let top = self.graphics.stack.last_mut().context("畫布沒有座標系")?;
            let next = if name == "setMatrix" {
                change
            } else {
                top.matrix.pre_concat(change)
            };
            ensure!(next.is_finite(), "無效的矩陣值");
            top.matrix = next;
            return Ok(0);
        }
        let stack = &mut self.graphics.stack;
        let state = stack.last().context("畫布沒有座標系")?;
        let transform = state.matrix;
        match (name, sig) {
            (
                "drawRenderNode",
                "(Landroid/view/RenderNode;)V" | "(Landroid/graphics/RenderNode;)V",
            ) => {
                return self.draw_node(arg(1)?, transform);
            }
            (
                "drawBitmap",
                "(Landroid/graphics/Bitmap;FFLandroid/graphics/Paint;)V"
                | "(Landroid/graphics/Bitmap;Landroid/graphics/Matrix;Landroid/graphics/Paint;)V"
                | "(Landroid/graphics/Bitmap;Landroid/graphics/Rect;Landroid/graphics/RectF;Landroid/graphics/Paint;)V"
                | "(Landroid/graphics/Bitmap;Landroid/graphics/Rect;Landroid/graphics/Rect;Landroid/graphics/Paint;)V",
            ) => {
                let matrix = sig.contains("Landroid/graphics/Matrix;");
                let paint = arg(if matrix { 3 } else { 4 })?;
                let bitmap = self
                    .graphics
                    .bitmaps
                    .get(&arg(1)?)
                    .context("無效的點陣圖")?;
                if self.graphics.straight_alpha.contains(&arg(1)?) && self.bitmap_alpha(arg(1)?)? {
                    return self.exception(
                        "Ljava/lang/RuntimeException;",
                        "不可直接繪製未預乘透明度的點陣圖",
                    );
                }
                let mut crop = None;
                let draw = if sig.contains("Bitmap;FF") {
                    transform.pre_translate(f(2)?, f(3)?)
                } else if matrix {
                    transform.pre_concat(self.matrix_value(arg(2)?)?)
                } else {
                    let [l, t, r, b] = if sig.contains("Landroid/graphics/RectF;") {
                        self.edges_f(arg(3)?)?
                    } else {
                        self.edges(arg(3)?)?.map(|n| n as f32)
                    };
                    if r <= l || b <= t {
                        return Ok(0);
                    }
                    let (mut sw, mut sh) = (bitmap.width(), bitmap.height());
                    if arg(2)? != 0 {
                        let [x, y, u, v] = self.edges(arg(2)?)?;
                        if x >= u || y >= v {
                            return Ok(0);
                        }
                        ensure!(
                            x >= 0 && y >= 0 && u <= sw as i32 && v <= sh as i32,
                            "點陣圖來源範圍超限"
                        );
                        let rect =
                            tiny_skia::IntRect::from_ltrb(x, y, u, v).context("來源矩形無效")?;
                        if rect.width() != sw || rect.height() != sh {
                            crop = Some(bitmap.clone_rect(rect).context("無法取得點陣圖子區域")?);
                        }
                        (sw, sh) = (rect.width(), rect.height());
                    }
                    transform
                        .pre_translate(l, t)
                        .pre_scale((r - l) / sw as f32, (b - t) / sh as f32)
                };
                let mut style = tiny_skia::PixmapPaint::default();
                let config = self.obj(arg(1)?)?.listener;
                let alpha_only = config != 0 && self.obj(config)?.text == "ALPHA_8";
                if paint != 0 || alpha_only {
                    let brush = if paint == 0 {
                        Brush::default()
                    } else {
                        *self.graphics.brushes.get(&paint).context("畫筆不存在")?
                    };
                    if alpha_only && brush.mask_filter != 0 {
                        let filter = self.obj(brush.mask_filter)?;
                        ensure!(
                            filter.ty == "Landroid/graphics/BlurMaskFilter;",
                            "未知的遮罩濾鏡"
                        );
                        let kind = self.obj(filter.listener)?.text.as_str();
                        let sigma = f32::from_bits(filter.scalar as u32) * 0.57735 + 0.5;
                        let temp = crop.get_or_insert_with(|| bitmap.clone());
                        ensure!(
                            sigma <= 64.
                                && (temp.width() * temp.height()) as f32 * sigma <= 16777216.,
                            "遮罩模糊運算超限"
                        );
                        let gray =
                            image::GrayImage::from_fn(temp.width(), temp.height(), |x, y| {
                                image::Luma([temp.pixel(x, y).unwrap().alpha()])
                            });
                        let blurred = image::imageops::blur(&gray, sigma);
                        for (px, &blur) in temp.pixels_mut().iter_mut().zip(blurred.as_raw()) {
                            let a = px.alpha() as u32;
                            let b = blur as u32;
                            let alpha = match kind {
                                "SOLID" => a + b * (255 - a) / 255,
                                "OUTER" => b * (255 - a) / 255,
                                "INNER" => a * b / 255,
                                _ => b,
                            };
                            *px = tiny_skia::PremultipliedColorU8::from_rgba(0, 0, 0, alpha as u8)
                                .unwrap();
                        }
                    }
                    if alpha_only {
                        Tint {
                            id: 0,
                            lighting: None,
                            color: brush.color,
                            mode: tiny_skia::BlendMode::SourceIn,
                        }
                        .apply(crop.get_or_insert_with(|| bitmap.clone()));
                    }
                    if let Some((_, mode)) = brush.xfer {
                        style.blend_mode = mode;
                    }
                    if let Some(filter) = brush.tint {
                        filter.apply(crop.get_or_insert_with(|| bitmap.clone()));
                    }
                    if !alpha_only {
                        style.opacity = (brush.color >> 24) as f32 / 255.;
                    }
                    if brush.flags & 2 != 0 {
                        style.quality = tiny_skia::FilterQuality::Bilinear;
                    }
                }
                let bitmap = crop.as_ref().unwrap_or(bitmap);
                self.graphics.draws += 1;
                ensure!(self.graphics.draws <= 4096, "單一畫格繪製操作過多");
                self.graphics
                    .surface
                    .as_mut()
                    .context("缺少畫布")?
                    .draw_pixmap(
                        0,
                        0,
                        bitmap.as_ref(),
                        &style,
                        draw,
                        self.graphics
                            .stack
                            .last()
                            .and_then(|state| state.clip.as_deref()),
                    );
                return Ok(0);
            }
            ("getSaveCount", "()I") => return Ok(stack.len() as u32),
            ("save", "()I") => {
                let prev = stack.len();
                ensure!(prev < 128, "繪圖狀態過深");
                stack.push(CanvasState {
                    matrix: state.matrix,
                    clip: state.clip.clone(),
                    saved: None,
                });
                return Ok(prev as u32);
            }
            ("restore", "()V") | ("restoreToCount", "(I)V") => {
                let n = if name == "restore" {
                    stack.len() - 1
                } else {
                    arg(1)? as usize
                };
                ensure!(n > 0 && n <= stack.len(), "繪圖狀態編號無效");
                self.truncate_canvas(n);
                return Ok(0);
            }
            ("translate" | "scale" | "skew", "(FF)V")
            | ("scale", "(FFFF)V")
            | ("rotate", "(F)V" | "(FFF)V") => {
                let mut change = match name {
                    "translate" => Transform::from_translate(f(1)?, f(2)?),
                    "scale" => Transform::from_scale(f(1)?, f(2)?),
                    "skew" => Transform::from_row(1., f(2)?, f(1)?, 1., 0., 0.),
                    _ => Transform::from_rotate(f(1)?),
                };
                if matches!(sig, "(FFFF)V" | "(FFF)V") {
                    let (x, y) = (f(args.len() - 2)?, f(args.len() - 1)?);
                    change.tx = x - x * change.sx - y * change.kx;
                    change.ty = y - x * change.ky - y * change.sy;
                }
                let next = transform.pre_concat(change);
                ensure!(next.is_finite(), "畫布轉換超出範圍");
                stack.last_mut().unwrap().matrix = next;
                return Ok(0);
            }
            _ => (),
        }
        let color = match (name, sig) {
            ("drawColor", "(I)V") => Some(arg(1)?),
            ("drawARGB", "(IIII)V") => Some(u32::from_be_bytes([
                arg(1)? as u8,
                arg(2)? as u8,
                arg(3)? as u8,
                arg(4)? as u8,
            ])),
            ("drawRGB", "(III)V") => Some(u32::from_be_bytes([
                255,
                arg(1)? as u8,
                arg(2)? as u8,
                arg(3)? as u8,
            ])),
            _ => None,
        };
        let brush = if let Some(color) = color {
            Brush {
                color,
                ..Default::default()
            }
        } else {
            *self
                .graphics
                .brushes
                .get(args.last().context("缺少畫筆")?)
                .with_context(|| format!("尚未支援畫布操作或缺少畫筆 {name}"))?
        };
        let mut text = None;
        let mut line = false;
        let mut fill_rule = FillRule::Winding;
        let path = match (name, sig) {
            ("drawPaint", "(Landroid/graphics/Paint;)V")
            | ("drawColor" | "drawARGB" | "drawRGB", _)
                if name == "drawPaint" || color.is_some() =>
            {
                None
            }
            ("drawPath", "(Landroid/graphics/Path;Landroid/graphics/Paint;)V") => {
                let (path, rule, _) = self.graphics.paths.get(&arg(1)?).context("路徑不存在")?;
                fill_rule = *rule;
                path.clone().finish()
            }
            ("drawCircle", "(FFFLandroid/graphics/Paint;)V") => {
                let radius = f(3)?;
                if radius <= 0. {
                    return Ok(0);
                }
                PathBuilder::from_circle(f(1)?, f(2)?, radius)
            }
            ("drawArc", "(FFFFFFZLandroid/graphics/Paint;)V") => {
                arc([f(1)?, f(2)?, f(3)?, f(4)?], f(5)?, f(6)?, arg(7)? != 0)
            }
            ("drawArc", "(Landroid/graphics/RectF;FFZLandroid/graphics/Paint;)V") => {
                arc(self.edges_f(arg(1)?)?, f(2)?, f(3)?, arg(4)? != 0)
            }
            ("drawRoundRect", "(FFFFFFLandroid/graphics/Paint;)V") => {
                let rs = [f(5)?, f(6)?];
                rounded(
                    [f(1)?, f(2)?, f(3)?, f(4)?],
                    std::array::from_fn(|i| rs[i % 2]),
                    true,
                )
            }
            ("drawRoundRect", "(Landroid/graphics/RectF;FFLandroid/graphics/Paint;)V") => {
                let rs = [f(2)?, f(3)?];
                rounded(
                    self.edges_f(arg(1)?)?,
                    std::array::from_fn(|i| rs[i % 2]),
                    true,
                )
            }
            (
                "drawRect" | "drawOval",
                "(FFFFLandroid/graphics/Paint;)V"
                | "(Landroid/graphics/RectF;Landroid/graphics/Paint;)V",
            )
            | ("drawRect", "(Landroid/graphics/Rect;Landroid/graphics/Paint;)V") => {
                let [l, t, r, b] = if sig.starts_with("(FFFF") {
                    [f(1)?, f(2)?, f(3)?, f(4)?]
                } else if sig.starts_with("(Landroid/graphics/RectF;") {
                    self.edges_f(arg(1)?)?
                } else {
                    self.edges(arg(1)?)?.map(|v| v as f32)
                };
                let Some(rect) = Rect::from_ltrb(l, t, r, b) else {
                    return Ok(0);
                };
                if name == "drawRect" {
                    Some(PathBuilder::from_rect(rect))
                } else {
                    PathBuilder::from_oval(rect)
                }
            }
            ("drawLine", "(FFFFLandroid/graphics/Paint;)V") => {
                let mut p = PathBuilder::new();
                p.move_to(f(1)?, f(2)?);
                p.line_to(f(3)?, f(4)?);
                line = true;
                p.finish()
            }
            ("drawText", "(Ljava/lang/String;FFLandroid/graphics/Paint;)V") => {
                text = Some(self.obj(arg(1)?)?.text.clone());
                None
            }
            _ => bail!("尚未支援此畫布操作"),
        };
        self.graphics.draws += 1;
        ensure!(self.graphics.draws <= 4096, "單一畫格繪製操作過多");
        let clip = self.graphics.stack.last().and_then(|s| s.clip.as_deref());
        let img = self.graphics.surface.as_mut().context("缺少畫布")?;
        let mut paint = brush.paint();
        if brush.shader != 0 {
            let shader = self
                .graphics
                .shaders
                .get(&brush.shader)
                .context("找不到畫筆著色器")?;
            let alpha = (brush.color >> 24) as f32 / 255.;
            paint.shader = match &shader.source {
                ShaderSource::Bitmap(bitmap, tile) => {
                    let pix = self
                        .graphics
                        .bitmaps
                        .get(bitmap)
                        .context("找不到取樣圖像")?;
                    let quality = if brush.flags & 2 == 0 {
                        tiny_skia::FilterQuality::Nearest
                    } else {
                        tiny_skia::FilterQuality::Bilinear
                    };
                    tiny_skia::Pattern::new(pix.as_ref(), *tile, quality, alpha, shader.local)
                }
                ShaderSource::Gradient(g) => {
                    let mut gradient = g.clone();
                    gradient.transform(shader.local);
                    gradient.apply_opacity(alpha);
                    gradient
                }
            };
        }
        let draw_layer =
            |img: &mut Pixmap, path: &tiny_skia::Path, transform: Transform, paint: &Paint<'_>| {
                if !line && brush.style != "STROKE" {
                    img.fill_path(path, &paint, fill_rule, transform, clip);
                }
                if line || brush.style != "FILL" {
                    let stroke = Stroke {
                        width: brush.width,
                        line_cap: brush.cap,
                        line_join: brush.join,
                        miter_limit: brush.miter,
                        ..Default::default()
                    };
                    img.stroke_path(path, &paint, &stroke, transform, clip);
                }
            };
        let draw = |img: &mut Pixmap, path: &tiny_skia::Path, transform: Transform| {
            let (radius, dx, dy, color) = brush.shadow;
            if radius > 0. && color >> 24 != 0 {
                // 用固定九次取樣近似模糊，避免大半徑需要配置額外畫布。
                let alpha = if color >> 24 == 255 {
                    brush.color >> 24
                } else {
                    color >> 24
                };
                let taps = [(-0.65, 1u32), (0., 2), (0.65, 1)];
                for (x, a) in taps {
                    for (y, b) in taps {
                        let mut p =
                            display::paint((color & 0xffffff) | (((alpha * a * b + 8) / 16) << 24));
                        p.anti_alias = true;
                        draw_layer(
                            img,
                            path,
                            transform.pre_translate(dx + x * radius, dy + y * radius),
                            &p,
                        );
                    }
                }
            }
            draw_layer(img, path, transform, &paint);
        };
        if let Some(path) = path {
            draw(img, &path, transform)
        } else if let Some(text) = text {
            let width = brush.width_of(
                self.graphics
                    .asset_fonts
                    .get(&brush.typeface)
                    .map(AsRef::as_ref),
                &text,
            )?;
            let left = f(2)?
                - match brush.align {
                    "CENTER" => width * 0.5,
                    "RIGHT" => width,
                    _ => 0.,
                };
            brush.glyphs(
                self.graphics
                    .asset_fonts
                    .get(&brush.typeface)
                    .map(AsRef::as_ref),
                &text,
                left,
                f(3)?,
                |path| draw(img, path, transform),
            )?;
        } else if name == "drawPaint" || color.is_some() {
            img.fill_rect(
                Rect::from_xywh(0., 0., w as f32, h as f32).unwrap(),
                &paint,
                Transform::identity(),
                clip,
            );
        }
        Ok(0)
    }
}

// 畫布的 Y 軸朝下，正角度順時針。每個三次曲線段最多跨過四分之一圓。
fn arc([l, t, r, b]: [f32; 4], start: f32, sweep: f32, center: bool) -> Option<tiny_skia::Path> {
    if l >= r || t >= b || sweep == 0. {
        return None;
    }
    if sweep.abs() >= 360. {
        return PathBuilder::from_oval(Rect::from_ltrb(l, t, r, b)?);
    }
    let (x, y, rx, ry) = ((l + r) * 0.5, (t + b) * 0.5, (r - l) * 0.5, (b - t) * 0.5);
    let steps = (sweep.abs() / 90.).ceil().max(1.) as u32;
    let a = (start % 360.).to_radians();
    let delta = sweep.to_radians() / steps as f32;
    let k = (4. / 3.) * (delta * 0.25).tan();
    let mut p = PathBuilder::new();
    let (s, c) = a.sin_cos();
    if center {
        p.move_to(x, y);
        p.line_to(x + c * rx, y + s * ry);
    } else {
        p.move_to(x + c * rx, y + s * ry);
    }
    for i in 0..steps {
        let (s0, c0) = (a + i as f32 * delta).sin_cos();
        let (s1, c1) = (a + (i + 1) as f32 * delta).sin_cos();
        p.cubic_to(
            x + rx * (c0 - k * s0),
            y + ry * (s0 + k * c0),
            x + rx * (c1 + k * s1),
            y + ry * (s1 - k * c1),
            x + c1 * rx,
            y + s1 * ry,
        );
    }
    if center {
        p.close();
    }
    p.finish()
}
// 半徑依上左、上右、下右、下左排列，超過邊長時等比縮小。
pub(super) fn rounded(
    [l, t, r, b]: [f32; 4],
    mut radii: [f32; 8],
    cw: bool,
) -> Option<tiny_skia::Path> {
    if l >= r || t >= b {
        return None;
    }
    for pair in radii.chunks_exact_mut(2) {
        if pair[0] <= 0. || pair[1] <= 0. {
            pair.fill(0.);
        }
    }
    let mut factor = 1f32;
    for (i, j, limit) in [(0, 2, r - l), (4, 6, r - l), (1, 7, b - t), (3, 5, b - t)] {
        let sum = radii[i] + radii[j];
        if sum > limit {
            factor = factor.min(limit / sum);
        }
    }
    let [a, b1, c, d, e, f, g, h] = radii.map(|v| v * factor);
    let corners = [
        ((l, t + b1), (l, t), (l + a, t)),
        ((r - c, t), (r, t), (r, t + d)),
        ((r, b - f), (r, b), (r - e, b)),
        ((l + g, b), (l, b), (l, b - h)),
    ];
    let mut path = PathBuilder::new();
    let start = corners[0].2;
    path.move_to(start.0, start.1);
    let k = 0.5522848;
    for n in 0..4 {
        let (mut p, q, mut s) = corners[if cw { (n + 1) % 4 } else { (4 - n) % 4 }];
        if !cw {
            std::mem::swap(&mut p, &mut s);
        }
        path.line_to(p.0, p.1);
        if p != s {
            path.cubic_to(
                p.0 + (q.0 - p.0) * k,
                p.1 + (q.1 - p.1) * k,
                s.0 + (q.0 - s.0) * k,
                s.1 + (q.1 - s.1) * k,
                s.0,
                s.1,
            );
        }
    }
    path.close();
    path.finish()
}
pub(super) const RECT_F: &str = "Landroid/graphics/RectF;";
impl App {
    fn rect_values(&self, id: u32) -> Result<[f32; 4]> {
        let obj = self.obj(id)?;
        ensure!(obj.ty == RECT_F, "浮點矩形型別不符");
        let rect = EDGES.map(|field| {
            f32::from_bits(
                obj.fields
                    .get(&Member::new(RECT_F, field, "F"))
                    .copied()
                    .unwrap_or(0) as u32,
            )
        });
        Ok(rect)
    }
    // RectF 可使用正負無限大表示尚未累積的邊界。只在交給繪圖端時檢查座標。
    pub(super) fn draw_round_shape(
        &mut self,
        shape: u32,
        canvas: u32,
        paint: u32,
        bounds: [f32; 4],
    ) -> Result<u32> {
        let [outer, inset, inner] = self.obj(shape)?.items.as_slice() else {
            bail!("圓角矩形參數無效");
        };
        let (outer, inset, inner) = (*outer, *inset, *inner);
        let radii = |id| -> Result<[f32; 8]> {
            let mut out = [0.; 8];
            if id != 0 {
                let values = &self.obj(id)?.items;
                ensure!(values.len() >= 8, "圓角半徑數量不足");
                for (v, &raw) in out.iter_mut().zip(values) {
                    *v = number(raw)?;
                }
            }
            Ok(out)
        };
        let mut path = PathBuilder::new();
        if let Some(outer) = rounded(bounds, radii(outer)?, true) {
            path.push_path(&outer);
        }
        if inset != 0 {
            let [l, t, r, b] = bounds;
            let [dl, dt, dr, db] = self.edges_f(inset)?;
            if dl + dr > 0.
                && dt + db > 0.
                && let Some(hole) = rounded([l + dl, t + dt, r - dr, b - db], radii(inner)?, false)
            {
                path.push_path(&hole);
            }
        }
        let mut temp = self.obj(shape)?.listener;
        if temp == 0 {
            temp = self.named(PATH, "")?;
            self.charge(64 * 32)?;
            self.obj_mut(shape)?.listener = temp;
        }
        self.graphics
            .paths
            .insert(temp, (path, FillRule::Winding, Contour::default()));
        self.canvas_api(
            &Member::new(
                CANVAS,
                "drawPath",
                "(Landroid/graphics/Path;Landroid/graphics/Paint;)V",
            ),
            &[canvas, temp, paint],
        )
    }
    fn edges_f(&self, id: u32) -> Result<[f32; 4]> {
        let rect = self.rect_values(id)?;
        ensure!(
            rect.iter().all(|n| n.is_finite() && n.abs() <= 1e7),
            "浮點矩形座標超限"
        );
        Ok(rect)
    }
    pub(super) fn rect_f_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少浮點矩形")?;
        let [l, t, r, b] = self.rect_values(id)?;
        let edges = match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>" | "setEmpty", "()V", []) => [0.; 4],
            ("<init>" | "set", "(FFFF)V", [l, t, r, b]) => [
                f32::from_bits(*l),
                f32::from_bits(*t),
                f32::from_bits(*r),
                f32::from_bits(*b),
            ],
            ("<init>" | "set", "(Landroid/graphics/RectF;)V", [other]) => {
                self.rect_values(*other)?
            }
            ("<init>" | "set", "(Landroid/graphics/Rect;)V", [other]) => {
                self.edges(*other)?.map(|v| v as f32)
            }
            ("width", "()F", []) => return Ok((r - l).to_bits()),
            ("height", "()F", []) => return Ok((b - t).to_bits()),
            ("centerX", "()F", []) => return Ok(((r + l) * 0.5).to_bits()),
            ("centerY", "()F", []) => return Ok(((b + t) * 0.5).to_bits()),
            ("isEmpty", "()Z", []) => return Ok((r <= l || b <= t).into()),
            ("offset" | "inset", "(FF)V", [dx, dy]) => {
                let (x, y) = (f32::from_bits(*dx), f32::from_bits(*dy));
                let sign = if m.name == "inset" { -1. } else { 1. };
                [l + x, t + y, r + x * sign, b + y * sign]
            }
            ("round" | "roundOut", "(Landroid/graphics/Rect;)V", [dest]) => {
                let rounded = if m.name == "roundOut" {
                    [l.floor(), t.floor(), r.ceil(), b.ceil()].map(|v| v as i32 as u32)
                } else {
                    [l, t, r, b].map(|v| (f64::from(v) + 0.5).floor() as i32 as u32)
                };
                return self.rect_api(
                    &Member::new(RECT, "set", "(IIII)V"),
                    &[*dest, rounded[0], rounded[1], rounded[2], rounded[3]],
                );
            }
            ("offsetTo", "(FF)V", [x, y]) => {
                let (x, y) = (f32::from_bits(*x), f32::from_bits(*y));
                [x, y, r + (x - l), b + (y - t)]
            }
            ("sort", "()V", []) => [l.min(r), t.min(b), l.max(r), t.max(b)],
            ("union", "(FF)V", [x, y]) => {
                let (x, y) = (f32::from_bits(*x), f32::from_bits(*y));
                [l.min(x), t.min(y), r.max(x), b.max(y)]
            }
            (
                "setIntersect" | "intersects",
                "(Landroid/graphics/RectF;Landroid/graphics/RectF;)Z",
                [_, _],
            )
            | ("union", "(FFFF)V", [_, _, _, _])
            | ("union", "(Landroid/graphics/RectF;)V", [_])
            | ("intersect" | "intersects" | "contains", "(FFFF)Z", [_, _, _, _])
            | ("intersect" | "contains", "(Landroid/graphics/RectF;)Z", [_]) => {
                let [l, t, r, b] = if rest.len() == 2 {
                    self.rect_values(rest[0])?
                } else {
                    [l, t, r, b]
                };
                let [x, y, u, v] = if rest.len() <= 2 {
                    self.rect_values(rest[rest.len() - 1])?
                } else {
                    [
                        f32::from_bits(rest[0]),
                        f32::from_bits(rest[1]),
                        f32::from_bits(rest[2]),
                        f32::from_bits(rest[3]),
                    ]
                };
                if m.name == "contains" {
                    return Ok((l < r && t < b && l <= x && t <= y && r >= u && b >= v).into());
                }
                if m.name == "union" {
                    if !(x < u && y < v) {
                        return Ok(0);
                    }
                    if l < r && t < b {
                        [l.min(x), t.min(y), r.max(u), b.max(v)]
                    } else {
                        [x, y, u, v]
                    }
                } else {
                    let hit = l < u && x < r && t < v && y < b;
                    if !hit || m.name == "intersects" {
                        return Ok(hit.into());
                    }
                    [l.max(x), t.max(y), r.min(u), b.min(v)]
                }
            }
            ("contains", "(FF)Z", [x, y]) => {
                let (x, y) = (f32::from_bits(*x), f32::from_bits(*y));
                return Ok((x >= l && x < r && y >= t && y < b).into());
            }
            _ => bail!("未支援的浮點矩形操作"),
        };
        let rect = self.obj_mut(id)?;
        for (name, v) in EDGES.into_iter().zip(edges) {
            rect.fields
                .insert(Member::new(RECT_F, name, "F"), v.to_bits().into());
        }
        Ok(matches!(m.name.as_str(), "intersect" | "setIntersect").into())
    }
}
pub(super) const RECT: &str = "Landroid/graphics/Rect;";
const EDGES: [&str; 4] = ["left", "top", "right", "bottom"];
impl App {
    pub(super) fn edges(&self, id: u32) -> Result<[i32; 4]> {
        let obj = self.obj(id)?;
        Ok(EDGES.map(|n| {
            obj.fields
                .get(&Member::new(RECT, n, "I"))
                .copied()
                .unwrap_or(0) as i32
        }))
    }
    pub(super) fn rect_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少 Rect")?;
        let [l, t, r, b] = self.edges(id)?;
        let intersects = |[x, y, u, v]: [i32; 4]| l < u && x < r && t < v && y < b;
        let values = match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>" | "setEmpty", "()V", []) => [0; 4],
            ("<init>" | "set", "(IIII)V", [x, y, u, v]) => {
                [*x as i32, *y as i32, *u as i32, *v as i32]
            }
            ("<init>", "(Landroid/graphics/Rect;)V", [0]) => [0; 4],
            ("<init>" | "set", "(Landroid/graphics/Rect;)V", [other]) => self.edges(*other)?,
            ("equals", "(Ljava/lang/Object;)Z", [other]) => {
                return Ok((*other != 0
                    && self.obj(*other)?.ty == RECT
                    && self.edges(*other)? == [l, t, r, b])
                .into());
            }
            ("hashCode", "()I", []) => {
                return Ok([t, r, b]
                    .into_iter()
                    .fold(l, |n, k| n.wrapping_mul(31).wrapping_add(k))
                    as u32);
            }
            ("exactCenterX", "()F", []) => return Ok((l.wrapping_add(r) as f32 * 0.5).to_bits()),
            ("exactCenterY", "()F", []) => return Ok((t.wrapping_add(b) as f32 * 0.5).to_bits()),
            ("sort", "()V", []) => [l.min(r), t.min(b), l.max(r), t.max(b)],
            ("offset" | "offsetTo", "(II)V", [dx, dy]) => {
                let (mut x, mut y) = (*dx as i32, *dy as i32);
                if m.name == "offsetTo" {
                    x = x.wrapping_sub(l);
                    y = y.wrapping_sub(t);
                }
                [
                    l.wrapping_add(x),
                    t.wrapping_add(y),
                    r.wrapping_add(x),
                    b.wrapping_add(y),
                ]
            }
            ("inset", "(II)V", [x, y]) => [
                l.wrapping_add(*x as i32),
                t.wrapping_add(*y as i32),
                r.wrapping_sub(*x as i32),
                b.wrapping_sub(*y as i32),
            ],
            (
                "contains" | "intersect" | "union",
                "(Landroid/graphics/Rect;)Z" | "(Landroid/graphics/Rect;)V",
                [_],
            )
            | ("contains" | "intersect" | "union", "(IIII)Z" | "(IIII)V", [_, _, _, _])
            | ("setIntersect", "(Landroid/graphics/Rect;Landroid/graphics/Rect;)Z", [_, _]) => {
                let [x, y, u, v] = match rest {
                    [a, b, c, d] => [*a as i32, *b as i32, *c as i32, *d as i32],
                    [other] | [_, other] => self.edges(*other)?,
                    _ => unreachable!(),
                };
                let [l, t, r, b] = if m.name == "setIntersect" {
                    self.edges(rest[0])?
                } else {
                    [l, t, r, b]
                };
                match m.name.as_str() {
                    "contains" => {
                        return Ok((l < r && t < b && l <= x && t <= y && r >= u && b >= v).into());
                    }
                    "union" if x >= u || y >= v => return Ok(0),
                    "union" if l >= r || t >= b => [x, y, u, v],
                    "union" => [x.min(l), y.min(t), u.max(r), v.max(b)],
                    _ if l < u && x < r && t < v && y < b => {
                        [l.max(x), t.max(y), r.min(u), b.min(v)]
                    }
                    _ => return Ok(0),
                }
            }
            ("union", "(II)V", [x, y]) => [
                l.min(*x as i32),
                t.min(*y as i32),
                r.max(*x as i32),
                b.max(*y as i32),
            ],
            ("toShortString", "()Ljava/lang/String;", []) => {
                return self.string(&format!("[{l},{t}][{r},{b}]"));
            }
            ("toString", "()Ljava/lang/String;", []) => {
                return self.string(&format!("Rect({l}, {t} - {r}, {b})"));
            }
            ("isEmpty", "()Z", []) => return Ok((l >= r || t >= b) as u32),
            ("width", "()I", []) => return Ok(r.wrapping_sub(l) as u32),
            ("height", "()I", []) => return Ok(b.wrapping_sub(t) as u32),
            ("centerX", "()I", []) => return Ok((l.wrapping_add(r) >> 1) as u32),
            ("centerY", "()I", []) => return Ok((t.wrapping_add(b) >> 1) as u32),
            ("intersects", "(Landroid/graphics/Rect;Landroid/graphics/Rect;)Z", [other]) => {
                return Ok(intersects(self.edges(*other)?) as u32);
            }
            ("intersects", "(IIII)Z", [x, y, u, v]) => {
                return Ok(intersects([*x as i32, *y as i32, *u as i32, *v as i32]) as u32);
            }
            ("contains", "(II)Z", [x, y]) => {
                return Ok(((l..r).contains(&(*x as i32)) && (t..b).contains(&(*y as i32))) as u32);
            }
            _ => bail!("尚未支援此矩形操作"),
        };
        let obj = self.obj_mut(id)?;
        for (name, value) in EDGES.into_iter().zip(values) {
            obj.fields
                .insert(Member::new(RECT, name, "I"), value as u32 as u64);
        }
        Ok(matches!(m.name.as_str(), "intersect" | "setIntersect").into())
    }
}

// Android Matrix 使用列優先的 3×3 值。此畫布支援仿射變換，拒絕捨棄透視分量。
pub(super) const MATRIX: &str = "Landroid/graphics/Matrix;";
impl App {
    fn matrix_value(&self, id: u32) -> Result<Transform> {
        self.graphics
            .matrices
            .get(&id)
            .copied()
            .context("缺少繪圖矩陣")
    }
    pub(super) fn matrix_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少繪圖矩陣")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let current = self.graphics.matrices.get(&id).copied().unwrap_or_default();
        let preserves_rect =
            (current.kx == 0. && current.ky == 0. && current.sx != 0. && current.sy != 0.)
                || (current.sx == 0. && current.sy == 0. && current.kx != 0. && current.ky != 0.);
        let result = match (name, sig, tail) {
            ("<init>" | "reset", "()V", []) => Transform::identity(),
            ("<init>" | "set", "(Landroid/graphics/Matrix;)V", [other]) => {
                if *other == 0 {
                    Transform::identity()
                } else {
                    self.matrix_value(*other)?
                }
            }
            ("isIdentity", "()Z", []) => return Ok(current.is_identity() as u32),
            ("isAffine", "()Z", []) => return Ok(1),
            ("getValues", "([F)V", [array]) => {
                let values = [
                    current.sx, current.kx, current.tx, current.ky, current.sy, current.ty, 0., 0.,
                    1.,
                ];
                self.obj_mut(*array)?
                    .items
                    .get_mut(..9)
                    .context("矩陣陣列過短")?
                    .copy_from_slice(&values.map(f32::to_bits));
                return Ok(0);
            }
            ("setValues", "([F)V", [array]) => {
                let a = self.obj(*array)?.items.get(..9).context("矩陣陣列過短")?;
                ensure!(
                    number(a[6])? == 0. && number(a[7])? == 0. && number(a[8])? == 1.,
                    "尚未支援透視矩陣"
                );
                Transform::from_row(
                    number(a[0])?,
                    number(a[3])?,
                    number(a[1])?,
                    number(a[4])?,
                    number(a[2])?,
                    number(a[5])?,
                )
            }
            ("invert", "(Landroid/graphics/Matrix;)Z", [other]) => {
                let Some(inverse) = current.invert() else {
                    return Ok(0);
                };
                self.obj(*other)?;
                self.graphics.matrices.insert(*other, inverse);
                return Ok(1);
            }
            (
                "setRectToRect",
                "(Landroid/graphics/RectF;Landroid/graphics/RectF;Landroid/graphics/Matrix$ScaleToFit;)Z",
                [src, dst, mode],
            ) => {
                let [l, t, r, b] = self.edges_f(*src)?;
                let [x, y, u, v] = self.edges_f(*dst)?;
                if l >= r || t >= b {
                    self.graphics.matrices.insert(id, Transform::identity());
                    return Ok(0);
                }
                if x >= u || y >= v {
                    Transform::from_scale(0., 0.)
                } else {
                    let mut sx = (u - x) / (r - l);
                    let mut sy = (v - y) / (b - t);
                    let kind = self.obj(*mode)?.text.as_str();
                    let offset = match kind {
                        "FILL" | "START" => 0.0,
                        "CENTER" => 0.5,
                        "END" => 1.,
                        _ => bail!("矩形縮放方式不符"),
                    };
                    if kind != "FILL" {
                        sx = sx.min(sy);
                        sy = sx;
                    }
                    Transform::from_row(
                        sx,
                        0.,
                        0.,
                        sy,
                        x - l * sx + (u - x - (r - l) * sx) * offset,
                        y - t * sy + (v - y - (b - t) * sy) * offset,
                    )
                }
            }
            ("rectStaysRect", "()Z", []) => return Ok(preserves_rect.into()),
            ("mapRect", "(Landroid/graphics/RectF;)Z", [dest])
            | ("mapRect", "(Landroid/graphics/RectF;Landroid/graphics/RectF;)Z", [dest, _]) => {
                let src = tail.last().copied().unwrap();
                if src == 0 || *dest == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少矩形");
                }
                let [l, t, r, b] = self.edges_f(src)?;
                let mut corners =
                    [(l, t), (r, t), (r, b), (l, b)].map(|(x, y)| tiny_skia::Point::from_xy(x, y));
                current.map_points(&mut corners);
                let (mut x1, mut y1, mut x2, mut y2) =
                    (corners[0].x, corners[0].y, corners[0].x, corners[0].y);
                for p in corners {
                    ensure!(p.x.is_finite() && p.y.is_finite(), "矩形變換超出範圍");
                    x1 = x1.min(p.x);
                    x2 = x2.max(p.x);
                    y1 = y1.min(p.y);
                    y2 = y2.max(p.y);
                }
                self.rect_f_api(
                    &Member::new(RECT_F, "set", "(FFFF)V"),
                    &[
                        *dest,
                        x1.to_bits(),
                        y1.to_bits(),
                        x2.to_bits(),
                        y2.to_bits(),
                    ],
                )?;
                return Ok(preserves_rect.into());
            }
            ("mapPoints" | "mapVectors", "([F)V", [dst])
            | ("mapPoints" | "mapVectors", "([F[F)V", [dst, _])
            | ("mapPoints" | "mapVectors", "([FI[FII)V", [dst, _, _, _, _]) => {
                let (di, src, si, count) = match tail {
                    [_, di, src, si, n] => (*di as usize, *src, *si as usize, Some(*n as usize)),
                    _ => (0, tail.last().copied().unwrap(), 0, None),
                };
                if src == 0 || *dst == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少座標陣列");
                }
                let input = self.obj(src)?;
                let out = self.obj(*dst)?;
                ensure!(input.ty == "[F" && out.ty == "[F", "座標陣列型別錯誤");
                let len = count.unwrap_or(input.items.len() / 2).saturating_mul(2);
                if count.is_none() && input.items.len() != out.items.len()
                    || si.saturating_add(len) > input.items.len()
                    || di.saturating_add(len) > out.items.len()
                {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "座標陣列長度不符",
                    );
                }
                let mut transform = current;
                if name == "mapVectors" {
                    transform.tx = 0.;
                    transform.ty = 0.;
                }
                let items = input.items[si..si + len].to_vec();
                let output = &mut self.obj_mut(*dst)?.items[di..di + len];
                for (pair, dest) in items.chunks_exact(2).zip(output.chunks_exact_mut(2)) {
                    let mut p = tiny_skia::Point::from_xy(number(pair[0])?, number(pair[1])?);
                    transform.map_point(&mut p);
                    dest.copy_from_slice(&[p.x.to_bits(), p.y.to_bits()]);
                }
                return Ok(0);
            }
            _ => {
                ensure!(
                    types::methods(MATRIX).any(|(n, s, _)| n == name && s == sig),
                    "無效矩陣方法"
                );
                let change = match (name.strip_prefix("post").or_else(|| name.get(3..)), tail) {
                    (Some("Translate"), [x, y]) => {
                        Transform::from_translate(number(*x)?, number(*y)?)
                    }
                    (Some("Scale"), [x, y]) => Transform::from_scale(number(*x)?, number(*y)?),
                    (Some("Rotate"), [angle]) | (Some("Rotate"), [angle, _, _]) => {
                        let a = number(*angle)?;
                        let mut m = match a.rem_euclid(360.) {
                            0. => Transform::identity(),
                            90. => Transform::from_row(0., 1., -1., 0., 0., 0.),
                            180. => Transform::from_scale(-1., -1.),
                            270. => Transform::from_row(0., -1., 1., 0., 0., 0.),
                            _ => Transform::from_rotate(a),
                        };
                        if let [_, x, y] = tail {
                            let (x, y) = (number(*x)?, number(*y)?);
                            m.tx = x - x * m.sx - y * m.kx;
                            m.ty = y - x * m.ky - y * m.sy;
                        }
                        m
                    }
                    (Some("Scale"), [x, y, px, py]) => {
                        let (x, y) = (number(*x)?, number(*y)?);
                        Transform::from_row(
                            x,
                            0.,
                            0.,
                            y,
                            number(*px)? * (1. - x),
                            number(*py)? * (1. - y),
                        )
                    }
                    (Some("Skew"), [x, y]) => {
                        Transform::from_row(1., number(*y)?, number(*x)?, 1., 0., 0.)
                    }
                    (Some("Concat"), [a, b]) if name == "setConcat" => {
                        self.matrix_value(*a)?.pre_concat(self.matrix_value(*b)?)
                    }
                    (Some("Concat"), [other]) => self.matrix_value(*other)?,
                    _ => bail!("尚未支援此矩陣操作"),
                };
                if name.starts_with("pre") {
                    current.pre_concat(change)
                } else if name.starts_with("post") {
                    current.post_concat(change)
                } else {
                    change
                }
            }
        };
        ensure!(result.is_finite(), "無效的矩陣值");
        self.graphics.matrices.insert(id, result);
        Ok(sig.ends_with('Z') as u32)
    }
}

// 將二次貝茲曲線升階，兩種控制點數量都用同一個三次曲線解出時間參數。
fn interpolate([x1, y1, x2, y2]: [f32; 4], x: f32) -> f32 {
    if x <= 0. || x >= 1. {
        return x.clamp(0., 1.);
    }
    let cubic = |a: f32, b: f32, t: f32| {
        let u = 1. - t;
        3. * u * t * (u * a + t * b) + t * t * t
    };
    let (mut lo, mut hi) = (0., 1.);
    for _ in 0..24 {
        let t = (lo + hi) * 0.5;
        if cubic(x1, x2, t) < x { lo = t } else { hi = t }
    }
    cubic(y1, y2, (lo + hi) * 0.5)
}
impl App {
    pub(super) fn path_interpolator(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少插值器")?;
        let controls = match (m.name.as_str(), m.sig.as_str(), tail) {
            ("<init>", "(FF)V", [x, y]) => {
                let x = number(*x)? * 2. / 3.;
                let y = number(*y)? * 2. / 3.;
                [x, y, x + 1. / 3., y + 1. / 3.]
            }
            ("<init>", "(FFFF)V", [x, y, u, v]) => {
                [number(*x)?, number(*y)?, number(*u)?, number(*v)?]
            }
            ("getInterpolation", "(F)F", [x]) => {
                let words: [u32; 4] = self
                    .obj(id)?
                    .items
                    .as_slice()
                    .try_into()
                    .context("插值器未初始化")?;
                return Ok(interpolate(words.map(f32::from_bits), number(*x)?).to_bits());
            }
            _ => bail!("尚未支援此插值器操作"),
        };
        // x 的一階導函數需在 [0,1] 非負。
        let [a, _, b, _] = controls;
        if a < 0. || b > 1. || b - a < -(a * (1. - b)).sqrt() {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "曲線的時間軸不可倒退",
            );
        }
        self.obj_mut(id)?.items = controls.map(f32::to_bits).to_vec();
        Ok(0)
    }
}

#[cfg(test)]
#[test]
fn interpolation_time_axis() {
    let curve = [0.4, 0., 0.2, 1.];
    assert_eq!(interpolate(curve, -0.5), 0.);
    assert_eq!(interpolate(curve, 1.5), 1.);
    assert!((interpolate(curve, 0.35) - 0.5).abs() < 1e-5);
    assert!((interpolate([0., 0., 1., 1.], 0.8) - 0.8).abs() < 1e-5);
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_text_span_pixels() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let v = app.named("Landroid/widget/TextView;", "")?;
    let paint = app.view_paint(v)?;
    let ink = app.named(text_style::FG, "")?;
    app.obj_mut(ink)?.scalar = 0xffff0000;
    app.view_mut(v)?.spans.push((ink, 3, 5, 0));
    let mut img = Pixmap::new(96, 32).unwrap();
    app.paint_label(v, paint, &mut img, [0, 0, 96, 32], "W😀WW", 0xff0000ff)?;
    assert!(img.pixels().iter().any(|p| p.red() > 64 && p.blue() == 0));
    assert!(img.pixels().iter().any(|p| p.blue() > 64 && p.red() == 0));
    app.view_mut(v)?.spans.clear();
    let mut fresh = Pixmap::new(96, 32).unwrap();
    app.paint_label(v, paint, &mut fresh, [0, 0, 96, 32], "WW", 0xff0000ff)?;
    assert!(fresh.pixels().iter().all(|p| p.red() == 0));
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_path_pixels() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let path = app.named(PATH, "")?;
    let brush = app.named(PAINT, "")?;
    let canvas = app.named(CANVAS, "")?;
    app.graphics.surface = Pixmap::new(32, 32);
    app.graphics.canvas = canvas;
    app.graphics.stack.push(Transform::identity().into());
    app.api(&Member::new(PAINT, "<init>", "()V"), &[brush])?;
    app.api(
        &Member::new(PAINT, "setColor", "(I)V"),
        &[brush, 0xff00ff00],
    )?;
    app.api(&Member::new(PATH, "<init>", "()V"), &[path])?;
    let before = app.allocated;
    for (method, x, y) in [
        ("moveTo", 2f32, 2f32),
        ("lineTo", 26., 2.),
        ("lineTo", 2., 26.),
    ] {
        app.api(
            &Member::new(PATH, method, "(FF)V"),
            &[path, x.to_bits(), y.to_bits()],
        )?;
    }
    app.api(&Member::new(PATH, "close", "()V"), &[path])?;
    app.api(
        &Member::new(
            CANVAS,
            "drawPath",
            "(Landroid/graphics/Path;Landroid/graphics/Paint;)V",
        ),
        &[canvas, path, brush],
    )?;
    let pix = app.graphics.surface.as_ref().unwrap();
    assert_eq!(pix.pixel(6, 6).unwrap().green(), 255);
    assert_eq!(pix.pixel(28, 28).unwrap().alpha(), 0);
    app.api(&Member::new(PATH, "rewind", "()V"), &[path])?;
    assert_eq!(app.allocated, before);
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_clip_stack() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let c = app.named(CANVAS, "")?;
    let op = "Landroid/graphics/Region$Op;";
    let diff = app.static_field(&Member::new(op, "DIFFERENCE", op))? as u32;
    app.graphics.canvas = c;
    app.graphics.surface = Pixmap::new(8, 4);
    app.graphics.stack.push(Transform::identity().into());
    let before = app.allocated;
    let save = Member::new(CANVAS, "save", "()I");
    let restore = Member::new(CANVAS, "restore", "()V");
    let clip = Member::new(CANVAS, "clipRect", "(IIII)Z");
    let fill = Member::new(CANVAS, "drawColor", "(I)V");
    assert_eq!(app.api(&save, &[c])?, 1);
    app.api(
        &Member::new(CANVAS, "translate", "(FF)V"),
        &[c, 1f32.to_bits(), 0],
    )?;
    assert_eq!(app.api(&clip, &[c, 0, 0, 6, 4])?, 1);
    assert_eq!(app.api(&save, &[c])?, 2);
    assert_eq!(app.allocated, before + 32);
    assert_eq!(
        app.api(
            &Member::new(CANVAS, "clipRect", "(FFFFLandroid/graphics/Region$Op;)Z"),
            &[c, 2f32.to_bits(), 0, 4f32.to_bits(), 4f32.to_bits(), diff]
        )?,
        1
    );
    assert_eq!(app.allocated, before + 64);
    app.api(&fill, &[c, 0xffff0000])?;
    assert_eq!(app.api(&clip, &[c, 2, 0, 4, 4])?, 0);
    app.api(&fill, &[c, 0xffffffff])?;
    for x in 0..8 {
        let p = app.graphics.surface.as_ref().unwrap().pixel(x, 1).unwrap();
        assert_eq!(p.red(), if matches!(x, 1 | 2 | 5 | 6) { 255 } else { 0 });
        assert_eq!(p.blue(), 0);
    }
    app.api(&restore, &[c])?;
    assert_eq!(app.allocated, before + 32);
    app.api(&fill, &[c, 0xff00ff00])?;
    let image = app.graphics.surface.as_ref().unwrap();
    assert_eq!(image.pixel(3, 1).unwrap().green(), 255);
    assert_eq!(image.pixel(0, 1).unwrap().alpha(), 0);
    app.api(&restore, &[c])?;
    assert_eq!(app.allocated, before);
    app.api(&fill, &[c, 0xff0000ff])?;
    assert!(
        app.graphics
            .surface
            .as_ref()
            .unwrap()
            .pixels()
            .iter()
            .all(|p| p.blue() == 255)
    );
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_bitmap_canvas() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let main = app.named(CANVAS, "")?;
    let off = app.named(CANVAS, "")?;
    let paint = app.named(PAINT, "")?;
    let view = "Landroid/view/View;";
    let v = app.named(view, "")?;
    let config = "Landroid/graphics/Bitmap$Config;";
    let alpha = app.static_field(&Member::new(config, "ALPHA_8", config))? as u32;
    let bitmap = app.api(
        &Member::new(
            "Landroid/graphics/Bitmap;",
            "createBitmap",
            "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;",
        ),
        &[4, 4, alpha],
    )?;
    app.graphics.canvas = main;
    app.graphics.stack.push(Transform::identity().into());
    app.graphics.surface = Pixmap::new(8, 8);
    app.api(
        &Member::new(CANVAS, "<init>", "(Landroid/graphics/Bitmap;)V"),
        &[off, bitmap],
    )?;
    app.api(&Member::new(PAINT, "<init>", "()V"), &[paint])?;
    app.api(
        &Member::new(PAINT, "setColor", "(I)V"),
        &[paint, 0xff0080ff],
    )?;
    let before = app.allocated;
    app.api(
        &Member::new(CANVAS, "clipRect", "(IIII)Z"),
        &[off, 1, 1, 3, 4],
    )?;
    assert_eq!(app.allocated, before + 16);
    assert!(
        app.api(&Member::new(CANVAS, "restore", "()V"), &[off])
            .is_err()
    );
    assert_eq!(app.graphics.canvas, main);
    assert_eq!(app.graphics.stack.len(), 1);
    app.api(&Member::new(view, "setLeft", "(I)V"), &[v, 5])?;
    assert_eq!(
        app.api(&Member::new(view, "getWidth", "()I"), &[v])? as i32,
        -5
    );
    app.api(&Member::new(view, "setRight", "(I)V"), &[v, 9])?;
    app.api(&Member::new(view, "setBottom", "(I)V"), &[v, 3])?;
    assert_eq!(app.obj(v)?.layout_rect, Some([5, 0, 4, 3]));
    app.api(&Member::new(view, "setTop", "(I)V"), &[v, u32::MAX])?;
    assert_eq!(
        app.api(&Member::new(view, "getTop", "()I"), &[v])? as i32,
        -1
    );
    assert!(
        app.api(
            &Member::new(view, "setTop", "(I)V"),
            &[v, (-16385i32) as u32]
        )
        .is_err()
    );
    app.api(&Member::new(view, "setTop", "(I)V"), &[v, 0])?;
    app.view_mut(v)?.background = Some(0xffff0000);
    app.api(
        &Member::new(view, "draw", "(Landroid/graphics/Canvas;)V"),
        &[v, off],
    )?;
    assert!(
        app.graphics
            .surface
            .as_ref()
            .unwrap()
            .data()
            .iter()
            .all(|b| *b == 0)
    );
    app.api(
        &Member::new(CANVAS, "setBitmap", "(Landroid/graphics/Bitmap;)V"),
        &[off, 0],
    )?;
    // 解開畫布只歸還裁切遮罩。setLeft 首次配置的檢視狀態仍由 v 持有。
    assert_eq!(
        app.allocated,
        before + std::mem::size_of::<ViewState>() + VIEW_INDEX_BYTES
    );
    app.api(
        &Member::new(
            CANVAS,
            "drawBitmap",
            "(Landroid/graphics/Bitmap;FFLandroid/graphics/Paint;)V",
        ),
        &[main, bitmap, 2f32.to_bits(), 2f32.to_bits(), paint],
    )?;
    let image = app.graphics.surface.as_ref().unwrap();
    for y in 0..8 {
        for x in 0..8 {
            let p = image.pixel(x, y).unwrap();
            if (3..5).contains(&x) && (3..5).contains(&y) {
                assert_eq!(
                    (p.red(), p.green(), p.blue(), p.alpha()),
                    (0, 128, 255, 255)
                );
            } else {
                assert_eq!(p.alpha(), 0);
            }
        }
    }
    Ok(())
}

// sRGB 的 ColorLong 將 ARGB 放在高 32 位，低 32 位保留。
pub(super) fn srgb_argb(color: u64) -> Result<u32> {
    ensure!(color & 63 == 0, "尚未支援非 sRGB 的 ColorLong 色彩空間");
    Ok((color >> 32) as u32)
}
pub(super) fn bitmap_color(
    color: u32,
    rgb565: bool,
    alpha_only: bool,
    alpha: bool,
) -> tiny_skia::ColorU8 {
    let [a, r, g, b] = color.to_be_bytes();
    if rgb565 {
        let five = |v: u8| (v & 0xf8) | (v >> 5);
        tiny_skia::ColorU8::from_rgba(five(r), (g & 0xfc) | (g >> 6), five(b), 255)
    } else if alpha_only {
        tiny_skia::ColorU8::from_rgba(0, 0, 0, a)
    } else {
        tiny_skia::ColorU8::from_rgba(r, g, b, if alpha { a } else { 255 })
    }
}
