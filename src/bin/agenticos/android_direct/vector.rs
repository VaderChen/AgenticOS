//! 直接用已解碼的 Android VectorDrawable 與 tiny-skia 繪製，無須中間 SVG 檔。
use super::*;
use svgtypes::{SimplePathSegment as Seg, SimplifyingPathParser};
use tiny_skia::{FillRule, Paint, PathBuilder, Pixmap, Stroke, Transform};

pub(super) const ANIMATED: &str = "Landroid/graphics/drawable/AnimatedVectorDrawable;";
struct PathTrack {
    target: String,
    from: tiny_skia::Path,
    to: tiny_skia::Path,
    delay: u64,
    duration: u64,
    interpolator: u32,
}
pub(super) struct Playback {
    start: Option<std::time::Instant>,
    tracks: Vec<PathTrack>,
}

impl Playback {
    fn elapsed(&self) -> u64 {
        self.start
            .map_or(u64::MAX, |t| t.elapsed().as_millis() as u64)
    }
    fn running(&self) -> bool {
        let elapsed = self.elapsed();
        self.tracks.iter().any(|p| p.delay + p.duration > elapsed)
    }
}

impl PathTrack {
    fn sample(&self, time: u64) -> Result<tiny_skia::Path> {
        use tiny_skia::PathSegment::*;
        if time >= self.delay + self.duration {
            return Ok(self.to.clone());
        }
        if time <= self.delay {
            return Ok(self.from.clone());
        }
        let t = (time - self.delay) as f32 / self.duration as f32;
        let amount = match self.interpolator {
            0x010a000b => t,
            0x010a0005 => t * t,
            0x010a0006 => t * (2. - t),
            _ => 0.5 - 0.5 * (std::f32::consts::PI * t).cos(),
        };
        let at = |a: tiny_skia::Point, b: tiny_skia::Point| {
            (a.x + (b.x - a.x) * amount, a.y + (b.y - a.y) * amount)
        };
        let mut out = PathBuilder::new();
        for (a, b) in self.from.segments().zip(self.to.segments()) {
            match (a, b) {
                (MoveTo(a), MoveTo(b)) => {
                    let (x, y) = at(a, b);
                    out.move_to(x, y);
                }
                (LineTo(a), LineTo(b)) => {
                    let (x, y) = at(a, b);
                    out.line_to(x, y);
                }
                (QuadTo(a, c), QuadTo(b, d)) => {
                    let (x, y) = at(a, b);
                    let (u, v) = at(c, d);
                    out.quad_to(x, y, u, v);
                }
                (CubicTo(a, c, e), CubicTo(b, d, f)) => {
                    let (x, y) = at(a, b);
                    let (u, v) = at(c, d);
                    let (p, q) = at(e, f);
                    out.cubic_to(x, y, u, v, p, q);
                }
                (Close, Close) => out.close(),
                _ => bail!("向量動畫路徑指令不符"),
            }
        }
        out.finish().context("向量動畫路徑無效")
    }
}

impl App {
    pub(super) fn vector_xml(&mut self, res: u32) -> Result<Vec<u8>> {
        let path = self.resource(res)?.text.context("向量圖缺少資源位置")?;
        ensure!(path.ends_with(".xml"), "向量動畫需要 XML 資源");
        self.file(&path)
    }
    pub(super) fn animate_vector(&mut self, id: u32, op: &str) -> Result<u32> {
        let old = self.graphics.vector_playback.get_mut(&id);
        match op {
            "isRunning" => return Ok(old.is_some_and(|p| p.running()).into()),
            "reset" => {
                self.graphics.vector_playback.remove(&id);
            }
            "stop" => {
                if let Some(p) = old {
                    p.start = None;
                }
            }
            "start" => {
                if let Some(p) = old {
                    if !p.running() {
                        p.start = Some(std::time::Instant::now())
                    }
                } else {
                    let xml = self.vector_xml(self.obj(id)?.image)?;
                    let mut targets = vec![];
                    xml::walk(&xml, |tag| {
                        if tag.name == "target" {
                            if targets.len() >= 64 {
                                return None;
                            }
                            targets.push((tag.text("name")?.to_owned(), tag.data("animation")?));
                        }
                        Some(())
                    })
                    .context("向量動畫目標無效")?;
                    let mut tracks = vec![];
                    let mut budget = 8192;
                    for (target, res) in targets {
                        let data = self.vector_xml(res)?;
                        let mut tags = vec![];
                        xml::walk(&data, |tag| {
                            if tag.name == "objectAnimator" {
                                if tags.len() >= 64 {
                                    return None;
                                }
                                tags.push(tag);
                            }
                            Some(())
                        })
                        .context("向量動畫屬性無效")?;
                        for tag in tags {
                            ensure!(
                                tag.text("propertyName") == Some("pathData"),
                                "未支援的向量動畫屬性"
                            );
                            let from = geometry(
                                tag.text("valueFrom").context("缺少起始路徑")?,
                                &mut budget,
                            )?;
                            let to = geometry(
                                tag.text("valueTo").context("缺少結束路徑")?,
                                &mut budget,
                            )?;
                            ensure!(from.verbs() == to.verbs(), "向量動畫路徑指令不符");
                            self.charge(
                                256 + target.len() + 32 * (from.points().len() + to.points().len()),
                            )?;
                            tracks.push(PathTrack {
                                target: target.clone(),
                                from,
                                to,
                                delay: tag.data("startOffset").unwrap_or(0) as u64,
                                duration: tag.data("duration").unwrap_or(300) as u64,
                                interpolator: tag.data("interpolator").unwrap_or(0x010a0004),
                            });
                        }
                    }
                    ensure!(!tracks.is_empty(), "未支援的向量動畫");
                    self.graphics.vector_playback.insert(
                        id,
                        Playback {
                            start: Some(std::time::Instant::now()),
                            tracks,
                        },
                    );
                }
            }
            _ => bail!("無效向量動畫操作"),
        }
        self.invalidate_frame();
        Ok(0)
    }
}

fn number(t: &xml::Tag, key: &str, default: f32) -> Result<f32> {
    let Some(attr) = t.attrs.get(key) else {
        return Ok(default);
    };
    let n = match attr.kind {
        4 => f32::from_bits(attr.data),
        16 | 17 => attr.data as i32 as f32,
        _ => bail!("向量圖屬性 {key} 需要數值"),
    };
    ensure!(n.is_finite() && n.abs() <= 65536.0, "向量圖數值超限");
    Ok(n)
}
fn geometry(data: &str, budget: &mut usize) -> Result<tiny_skia::Path> {
    let mut path = PathBuilder::new();
    for seg in SimplifyingPathParser::from(data) {
        *budget = budget.checked_sub(1).context("向量路徑過長")?;
        match seg? {
            Seg::MoveTo { x, y } => path.move_to(x as f32, y as f32),
            Seg::LineTo { x, y } => path.line_to(x as f32, y as f32),
            Seg::CurveTo {
                x1,
                y1,
                x2,
                y2,
                x,
                y,
            } => path.cubic_to(
                x1 as f32, y1 as f32, x2 as f32, y2 as f32, x as f32, y as f32,
            ),
            Seg::Quadratic { x1, y1, x, y } => {
                path.quad_to(x1 as f32, y1 as f32, x as f32, y as f32)
            }
            Seg::ClosePath => path.close(),
        }
    }
    let path = path.finish().context("向量路徑錯誤")?;
    ensure!(
        path.points()
            .iter()
            .all(|p| p.x.abs() <= 1e6 && p.y.abs() <= 1e6),
        "向量路徑越界"
    );
    Ok(path)
}
impl App {
    fn vector_color(&mut self, t: &xml::Tag, key: &str, state: u32) -> Result<Option<u32>> {
        let Some(attr) = t.attrs.get(key) else {
            return Ok(None);
        };
        let color = self.themed_color_value(attr.clone(), self.theme)?;
        if color.kind == 0 {
            return Ok(None);
        }
        if (28..=31).contains(&color.kind) {
            return Ok(Some(color.data));
        }
        let list = self.load_color_list(color, 0, 0)?;
        let states = if state == 0 {
            vec![]
        } else if self.is_type(state, "Landroid/graphics/drawable/Drawable;")? {
            self.obj(state)?.high_words.clone()
        } else {
            self.drawable_states(state)?
        };
        if let Some(i) = self.state_match(list, &states)? {
            Ok(Some(self.obj(list)?.items[2 * i + 1]))
        } else {
            Ok(self.obj(list)?.background)
        }
    }
    pub fn vector(
        &mut self,
        img: &mut Pixmap,
        [x, y, w, h]: [u32; 4],
        tags: &[xml::Tag],
        state: u32,
    ) -> Result<()> {
        let root = &tags[0];
        let (vw, vh) = (
            number(root, "viewportWidth", 0.)?,
            number(root, "viewportHeight", 0.)?,
        );
        ensure!(
            vw > 0. && vh > 0. && w <= self.width && h <= self.height,
            "向量畫布大小錯誤"
        );
        if w == 0 || h == 0 {
            return Ok(());
        }
        let scale = (w as f32 / vw).min(h as f32 / vh);
        let alpha = number(root, "alpha", 1.)?.clamp(0., 1.);
        let tint = self.vector_color(root, "tint", state)?;
        let mut stack = vec![Transform::from_row(
            scale,
            0.,
            0.,
            scale,
            (w as f32 - vw * scale) * 0.5,
            (h as f32 - vh * scale) * 0.5,
        )];
        let mut canvas = Pixmap::new(w, h).context("向量畫布配置失敗")?;
        let mut budget = 16384usize;
        for tag in &tags[1..] {
            ensure!(
                (2..=32).contains(&tag.depth) && tag.depth <= stack.len() + 1,
                "向量群組結構錯誤"
            );
            stack.truncate(tag.depth - 1);
            let matrix = stack[tag.depth - 2];
            match tag.name.as_str() {
                "group" => {
                    let (px, py) = (number(tag, "pivotX", 0.)?, number(tag, "pivotY", 0.)?);
                    let transform = matrix
                        .pre_translate(
                            px + number(tag, "translateX", 0.)?,
                            py + number(tag, "translateY", 0.)?,
                        )
                        .pre_rotate(number(tag, "rotation", 0.)?)
                        .pre_scale(number(tag, "scaleX", 1.)?, number(tag, "scaleY", 1.)?)
                        .pre_translate(-px, -py);
                    ensure!(transform.is_finite(), "向量變換越界");
                    stack.push(transform);
                }
                "path" => {
                    let path = if let Some(playback) = self.graphics.vector_playback.get(&state)
                        && let Some(track) = playback
                            .tracks
                            .iter()
                            .find(|p| Some(p.target.as_str()) == tag.text("name"))
                    {
                        let current = track.sample(playback.elapsed())?;
                        if playback.running() {
                            self.invalidate_frame();
                        }
                        current
                    } else {
                        geometry(tag.text("pathData").context("缺少向量路徑")?, &mut budget)?
                    };
                    let rule = if tag.data("fillType") == Some(1) {
                        FillRule::EvenOdd
                    } else {
                        FillRule::Winding
                    };
                    for (key, alpha_key) in
                        [("fillColor", "fillAlpha"), ("strokeColor", "strokeAlpha")]
                    {
                        let Some(color) = self.vector_color(tag, key, state)? else {
                            continue;
                        };
                        let [a, r, g, b] = tint.unwrap_or(color).to_be_bytes();
                        let opacity = alpha
                            * number(tag, alpha_key, 1.)?.clamp(0., 1.)
                            * if tint.is_some() {
                                (color >> 24) as f32 / 255.
                            } else {
                                1.
                            };
                        let mut paint = Paint::default();
                        paint.set_color_rgba8(r, g, b, (a as f32 * opacity).round() as u8);
                        if key == "fillColor" {
                            canvas.fill_path(&path, &paint, rule, matrix, None);
                        } else {
                            let width = number(tag, "strokeWidth", 0.)?;
                            if width > 0. {
                                canvas.stroke_path(
                                    &path,
                                    &paint,
                                    &Stroke {
                                        width,
                                        ..Default::default()
                                    },
                                    matrix,
                                    None,
                                );
                            }
                        }
                    }
                }
                _ => bail!("尚未支援此向量圖層 {}", tag.name),
            }
        }
        img.draw_pixmap(
            x as i32,
            y as i32,
            canvas.as_ref(),
            &Default::default(),
            Transform::identity(),
            None,
        );
        Ok(())
    }
}

#[test]
fn vector_path_bounds() {
    let mut budget = 5;
    let path = geometry("M2,3h4v2h-4z", &mut budget).unwrap();
    assert_eq!((path.bounds().width(), path.bounds().height()), (4., 2.));
    assert!(geometry("M1,1L2,2", &mut budget).is_err());
}
