//! 將 Android 9 及新版的繪圖節點保留成工作階段內的軟體圖層，繪製時套用二維矩陣。
use super::*;
use tiny_skia::{Pixmap, PixmapPaint, Transform};
pub(super) const DISPLAY: &str = "Landroid/view/DisplayListCanvas;";
pub(super) struct Recording {
    node: u32,
    canvas: u32,
    surface: Option<Pixmap>,
    stack: Vec<graphics::CanvasState>,
}
pub(super) const NODE: &str = "Landroid/view/RenderNode;";
pub(super) const PUBLIC_NODE: &str = "Landroid/graphics/RenderNode;";
pub(super) const RECORDING: &str = "Landroid/graphics/RecordingCanvas;";

pub(super) const OUTLINE: &str = "Landroid/graphics/Outline;";
#[derive(Clone, Default, PartialEq)]
pub(super) struct Outline {
    rect: Option<[i32; 4]>,
    path: Option<(Rc<tiny_skia::Path>, tiny_skia::FillRule)>,
    offset: [i32; 2],
    radius: f32,
    alpha: f32,
}
impl App {
    pub(super) fn outline_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少輪廓")?;
        let mut outline = self.graphics.outlines.get(&id).cloned().unwrap_or_default();
        match (m.name.as_str(), m.sig.as_str(), params) {
            ("<init>", "()V", []) => outline = Outline::default(),
            ("set" | "<init>", "(Landroid/graphics/Outline;)V", [other]) => {
                outline = self
                    .graphics
                    .outlines
                    .get(other)
                    .context("缺少來源輪廓")?
                    .clone()
            }
            ("setEmpty", "()V", []) => {
                outline.rect = None;
                outline.path = None;
                outline.offset = [0; 2];
            }
            ("setPath" | "setConvexPath", "(Landroid/graphics/Path;)V", [path]) => {
                if *path == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少輪廓路徑");
                }
                outline.path = self.snapshot_outline_path(*path)?;
                outline.rect = None;
                outline.offset = [0; 2];
            }
            ("isEmpty", "()Z", []) => {
                return Ok((outline.rect.is_none() && outline.path.is_none()).into());
            }
            ("canClip", "()Z", []) => return Ok(outline.path.is_none().into()),
            ("setAlpha", "(F)V", [v]) => outline.alpha = graphics::number(*v)?,
            ("getAlpha", "()F", []) => return Ok(outline.alpha.to_bits()),
            ("getRadius", "()F", []) => {
                return Ok(if outline.rect.is_some() {
                    outline.radius
                } else {
                    -1.0
                }
                .to_bits());
            }
            ("setRect", "(IIII)V", [l, t, r, b])
            | ("setRoundRect", "(IIIIF)V", [l, t, r, b, _]) => {
                outline.rect = Some([*l as i32, *t as i32, *r as i32, *b as i32]);
                outline.radius = graphics::number(params.get(4).copied().unwrap_or(0))?;
            }
            ("setRect", "(Landroid/graphics/Rect;)V", [rect])
            | ("setRoundRect", "(Landroid/graphics/Rect;F)V", [rect, _]) => {
                outline.rect = Some(self.edges(*rect)?);
                outline.radius = graphics::number(params.get(1).copied().unwrap_or(0))?;
            }
            ("offset", "(II)V", [dx, dy]) => {
                if outline.path.is_some() {
                    outline.offset[0] = outline.offset[0].wrapping_add(*dx as i32);
                    outline.offset[1] = outline.offset[1].wrapping_add(*dy as i32);
                }
                if let Some(edges) = &mut outline.rect {
                    for (i, v) in edges.iter_mut().enumerate() {
                        *v = v.wrapping_add(if i % 2 == 0 { *dx } else { *dy } as i32);
                    }
                }
            }
            ("getRect", "(Landroid/graphics/Rect;)Z", [dst]) => {
                let Some([l, t, r, b]) = outline.rect else {
                    return Ok(0);
                };
                self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[*dst, l as u32, t as u32, r as u32, b as u32],
                )?;
                return Ok(1);
            }
            _ => bail!("不支援此輪廓操作"),
        }
        if matches!(m.name.as_str(), "setRect" | "setRoundRect") {
            outline.path = None;
            outline.offset = [0; 2];
        }
        if outline.rect.is_some_and(|[l, t, r, b]| l >= r || t >= b) {
            outline.rect = None;
        }
        if outline.rect.is_none() {
            outline.radius = 0.;
        }
        self.graphics.outlines.insert(id, outline);
        Ok(0)
    }
}
#[derive(Default)]
pub(super) struct Node {
    bounds: [i32; 4],
    image: Option<Pixmap>,
    canvas: u32,
    scale: [f32; 2],
    pivot: [Option<f32>; 2],
    translation: [f32; 3],
    rotation: [f32; 3],
    elevation: f32,
    distance: f32,
    alpha: f32,
    clip: bool,
    outline_clip: bool,
    overlapping: bool,
    outline: Option<Outline>,
    layer: u32,
    paint: u32,
    shadows: [u32; 2],
}

fn replace<T: PartialEq>(field: &mut T, value: T) -> u32 {
    let changed = *field != value;
    *field = value;
    changed.into()
}
impl Node {
    fn pivot(&self, i: usize) -> f32 {
        self.pivot[i].unwrap_or_else(|| (self.bounds[i + 2] as f32 - self.bounds[i] as f32) * 0.5)
    }
    fn matrix(&self) -> Result<Transform> {
        ensure!(
            self.rotation[0] == 0. && self.rotation[1] == 0.,
            "未支援三維透視旋轉"
        );
        let (x, y) = (self.pivot(0), self.pivot(1));
        let (sin, cos) = self.rotation[2].to_radians().sin_cos();
        let (a, b, c, d) = (
            self.scale[0] * cos,
            self.scale[0] * sin,
            -self.scale[1] * sin,
            self.scale[1] * cos,
        );
        Ok(Transform::from_row(
            a,
            b,
            c,
            d,
            self.translation[0] + x - a * x - c * y,
            self.translation[1] + y - b * x - d * y,
        ))
    }
}
impl App {
    fn drop_layer(&mut self, id: u32) -> Result<()> {
        let node = self.graphics.nodes.get_mut(&id).context("缺少繪圖節點")?;
        if let Some(old) = node.image.take() {
            self.allocated -= old.data().len();
        }
        Ok(())
    }
    fn begin_layer(&mut self, id: u32, width: u32, height: u32) -> Result<u32> {
        ensure!(
            self.graphics.recording.len() < 32
                && self.graphics.recording.iter().all(|s| s.node != id),
            "節點錄製過深或循環"
        );
        ensure!(
            width <= 8192 && height <= 8192 && width * height <= 4 * 1024 * 1024,
            "繪圖節點尺寸超限"
        );
        self.drop_layer(id)?;
        let canvas = self.graphics.nodes[&id].canvas;
        let canvas = if canvas == 0 {
            let canvas_ty = if self.obj(id)?.ty == PUBLIC_NODE {
                RECORDING
            } else {
                DISPLAY
            };
            let c = self.named(canvas_ty, "")?;
            self.graphics.nodes.get_mut(&id).unwrap().canvas = c;
            c
        } else {
            canvas
        };
        let (w, h) = (width.max(1), height.max(1));
        self.charge((w * h * 4) as usize)?;
        let layer = Pixmap::new(w, h).context("無法配置繪圖節點")?;
        let graphics = &mut self.graphics;
        graphics.recording.push(Recording {
            node: id,
            canvas: std::mem::replace(&mut graphics.canvas, canvas),
            surface: graphics.surface.replace(layer),
            stack: std::mem::replace(&mut graphics.stack, vec![Transform::identity().into()]),
        });
        Ok(canvas)
    }
    fn end_layer(&mut self, id: u32, canvas: u32) -> Result<u32> {
        let g = &self.graphics;
        ensure!(
            g.canvas == canvas && g.recording.last().is_some_and(|s| s.node == id),
            "繪圖節點或畫布不符"
        );
        self.truncate_canvas(0);
        let g = &mut self.graphics;
        let previous = g.recording.pop().unwrap();
        let image =
            std::mem::replace(&mut g.surface, previous.surface).context("節點沒有錄製畫布")?;
        g.stack = previous.stack;
        g.canvas = previous.canvas;
        g.nodes.get_mut(&id).context("缺少繪圖節點")?.image = Some(image);
        Ok(0)
    }
    pub(super) fn draw_node(&mut self, id: u32, transform: Transform) -> Result<u32> {
        let node = self.graphics.nodes.get(&id).context("缺少繪圖節點")?;
        let [x, y, _, _] = node.bounds;
        let position = transform
            .pre_translate(x as f32, y as f32)
            .pre_concat(node.matrix()?);
        ensure!(position.is_finite(), "節點矩陣無效");
        // 在目標畫布座標合併原裁切區，畫完只歸還此次的暫存遮罩。
        let mut clip = None;
        if node.outline_clip
            && let Some(outline) = node.outline.as_ref()
        {
            let shape = if let Some(rect) = outline.rect {
                graphics::rounded(rect.map(|v| v as f32), [outline.radius; 8], true)
                    .map(|p| (Rc::new(p), tiny_skia::FillRule::Winding))
            } else {
                outline.path.clone()
            };
            if let Some((path, rule)) = shape {
                let [dx, dy] = outline.offset;
                let surface = self.graphics.surface.as_ref().context("缺少繪圖畫布")?;
                let (w, h) = (surface.width(), surface.height());
                self.charge(w as usize * h as usize)?;
                let mut mask = tiny_skia::Mask::new(w, h).context("無法配置輪廓遮罩")?;
                mask.fill_path(
                    &path,
                    rule,
                    true,
                    position.pre_translate(dx as f32, dy as f32),
                );
                if let Some(old) = self
                    .graphics
                    .stack
                    .last()
                    .and_then(|state| state.clip.as_ref())
                {
                    for (to, from) in mask.data_mut().iter_mut().zip(old.data()) {
                        *to = (*to).min(*from);
                    }
                }
                clip = Some(mask);
            }
        }
        let g = &mut self.graphics;
        let node = g.nodes.get(&id).context("缺少繪圖節點")?;
        let image = node.image.as_ref().context("繪圖節點尚未錄製")?;
        g.draws += 1;
        ensure!(g.draws <= 4096, "單一畫格繪製操作過多");
        let paint = PixmapPaint {
            opacity: node.alpha.clamp(0., 1.),
            ..Default::default()
        };
        g.surface.as_mut().context("缺少繪圖畫布")?.draw_pixmap(
            0,
            0,
            image.as_ref(),
            &paint,
            position,
            clip.as_ref()
                .or_else(|| g.stack.last().and_then(|s| s.clip.as_deref())),
        );
        if let Some(mask) = clip {
            self.allocated -= mask.data().len();
        }
        Ok(0)
    }
    fn new_node(&mut self, id: u32) -> Result<()> {
        self.charge(std::mem::size_of::<Node>())?;
        self.graphics.nodes.insert(
            id,
            Node {
                alpha: 1.,
                scale: [1., 1.],
                clip: true,
                overlapping: true,
                shadows: [0xff000000; 2],
                ..Default::default()
            },
        );
        Ok(())
    }
    pub(super) fn view_opacity(&self, id: u32) -> f32 {
        self.graphics
            .nodes
            .get(&id)
            .map_or(1., |node| node.alpha.clamp(0., 1.))
    }
    pub(super) fn view_offset(&self, id: u32) -> [i32; 2] {
        self.graphics.nodes.get(&id).map_or([0, 0], |node| {
            [
                node.translation[0].round().clamp(-1_000_000., 1_000_000.) as i32,
                node.translation[1].round().clamp(-1_000_000., 1_000_000.) as i32,
            ]
        })
    }
    pub(super) fn view_transform(&mut self, id: u32) -> Result<(Transform, f32)> {
        let v = self.obj(id)?;
        let [_, _, w, h] = v.layout_rect.unwrap_or(v.bounds);
        if let Some(node) = self.graphics.nodes.get_mut(&id) {
            node.bounds = [0, 0, w as i32, h as i32];
            return Ok((node.matrix()?, node.alpha.clamp(0., 1.)));
        }
        Ok((Transform::identity(), 1.))
    }
    pub(super) fn view_property(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少檢視")?;
        let v = self.obj(id)?;
        let [x, y, w, h] = v.layout_rect.unwrap_or(v.bounds);
        if matches!(
            m.name.as_str(),
            "setX" | "setY" | "setZ" | "getX" | "getY" | "getZ"
        ) {
            let axis = &m.name[3..];
            let position = match axis {
                "X" => x as i32 as f32,
                "Y" => y as i32 as f32,
                _ => f32::from_bits(
                    self.view_property(&Member::new(&m.owner, "getElevation", "()F"), &[id])?,
                ),
            };
            if m.name.starts_with("set") {
                let value = f32::from_bits(args[1]) - position;
                return self.view_property(
                    &Member::new(&m.owner, &format!("setTranslation{axis}"), "(F)V"),
                    &[id, value.to_bits()],
                );
            }
            let value = self.view_property(
                &Member::new(&m.owner, &format!("getTranslation{axis}"), "()F"),
                &[id],
            )?;
            return Ok((position + f32::from_bits(value)).to_bits());
        }
        if !self.graphics.nodes.contains_key(&id) {
            self.new_node(id)?;
        }
        self.graphics.nodes.get_mut(&id).unwrap().bounds = [0, 0, w as i32, h as i32];
        let sig = match m.sig.as_str() {
            "(I)V" => "(I)Z",
            "(F)V" => "(F)Z",
            "(Z)V" => "(Z)Z",
            other => other,
        };
        let operation = match m.name.as_str() {
            "getOutlineAmbientShadowColor" => "getAmbientShadowColor",
            "setOutlineAmbientShadowColor" => "setAmbientShadowColor",
            "getOutlineSpotShadowColor" => "getSpotShadowColor",
            "setOutlineSpotShadowColor" => "setSpotShadowColor",
            op => op,
        };
        let result = self.node_api(&Member::new(NODE, operation, sig), args)?;
        if m.sig.ends_with('V') {
            if result != 0 && self.obj(id)?.attached {
                self.invalidate_frame();
            }
            return Ok(0);
        }
        Ok(result)
    }
    pub(super) fn node_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少繪圖節點")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        if m.owner == PUBLIC_NODE && name == "<init>" && sig == "(Ljava/lang/String;)V" {
            let &[label] = params else {
                bail!("缺少節點名稱")
            };
            ensure!(!self.graphics.nodes.contains_key(&id), "重複初始化繪圖節點");
            self.obj_mut(id)?.listener = label;
            self.new_node(id)?;
            return Ok(0);
        }
        if (name, sig)
            == (
                "create",
                "(Ljava/lang/String;Landroid/view/View;)Landroid/view/RenderNode;",
            )
        {
            let label = if id != 0 {
                self.obj(id)?.text.clone()
            } else {
                String::new()
            };
            let owner = *params.first().context("缺少檢視")?;
            if owner != 0 {
                self.obj(owner)?;
            }
            let node = self.named(NODE, &label)?;
            self.obj_mut(node)?.listener = owner;
            self.new_node(node)?;
            return Ok(node);
        }
        let node = self
            .graphics
            .nodes
            .get_mut(&id)
            .context("繪圖節點尚未建立")?;
        let result = match (name, sig, params) {
            (
                "getLeft" | "getTop" | "getRight" | "getBottom" | "getWidth" | "getHeight",
                "()I",
                [],
            ) => {
                let [l, t, r, b] = node.bounds;
                (match name {
                    "getLeft" => l,
                    "getTop" => t,
                    "getRight" => r,
                    "getBottom" => b,
                    "getWidth" => r.wrapping_sub(l),
                    _ => b.wrapping_sub(t),
                }) as u32
            }
            ("setPosition", "(Landroid/graphics/Rect;)Z", [rect]) => {
                let bounds = if *rect == 0 {
                    [0; 4]
                } else {
                    self.edges(*rect)?
                };
                replace(
                    &mut self.graphics.nodes.get_mut(&id).unwrap().bounds,
                    bounds,
                )
            }
            ("setLeftTopRightBottom" | "setPosition", "(IIII)Z", [l, t, r, b]) => replace(
                &mut node.bounds,
                [*l as i32, *t as i32, *r as i32, *b as i32],
            ),
            ("offsetLeftAndRight" | "offsetTopAndBottom", "(I)Z", [n]) => {
                let i = usize::from(name == "offsetTopAndBottom");
                for j in [i, i + 2] {
                    node.bounds[j] = node.bounds[j].wrapping_add(*n as i32);
                }
                u32::from(*n != 0)
            }
            ("setPivotX" | "setPivotY", "(F)Z", [v]) => replace(
                &mut node.pivot[usize::from(name == "setPivotY")],
                Some(graphics::number(*v)?),
            ),
            ("getPivotX" | "getPivotY", "()F", []) => {
                node.pivot(usize::from(name == "getPivotY")).to_bits()
            }
            ("resetPivot", "()Z", []) => replace(&mut node.pivot, [None, None]),
            ("isPivotExplicitlySet", "()Z", []) => node.pivot.iter().any(Option::is_some).into(),
            ("getMatrix", "(Landroid/graphics/Matrix;)V", [matrix]) => {
                let transform = node.matrix()?;
                ensure!(self.obj(*matrix)?.ty == graphics::MATRIX, "錯誤的矩陣物件");
                self.graphics.matrices.insert(*matrix, transform);
                0
            }
            ("isIdentityMatrix", "()Z", []) => node.matrix()?.is_identity().into(),
            ("setLayerType", "(I)Z", [v]) if *v <= 2 => replace(&mut node.layer, *v),
            ("setLayerPaint", "(Landroid/graphics/Paint;)Z", [v]) => replace(&mut node.paint, *v),
            ("setOutline", "(Landroid/graphics/Outline;)Z", [v]) => {
                let outline = if *v == 0 {
                    None
                } else {
                    Some(self.graphics.outlines.get(v).context("缺少輪廓")?.clone())
                };
                replace(&mut node.outline, outline)
            }
            ("getClipToOutline", "()Z", []) => node.outline_clip.into(),
            ("hasOverlappingRendering", "()Z", []) => node.overlapping.into(),
            ("setClipToOutline", "(Z)Z", [v]) => replace(&mut node.outline_clip, *v != 0),
            ("setClipToBounds", "(Z)Z", [v]) => replace(&mut node.clip, *v != 0),
            ("setHasOverlappingRendering", "(Z)Z", [v]) => replace(&mut node.overlapping, *v != 0),
            ("getSpotShadowColor" | "getAmbientShadowColor", "()I", []) => {
                node.shadows[usize::from(name == "getAmbientShadowColor")]
            }
            ("setSpotShadowColor" | "setAmbientShadowColor", "(I)Z", [v]) => replace(
                &mut node.shadows[usize::from(name == "setAmbientShadowColor")],
                *v,
            ),
            ("getClipToBounds", "()Z", []) => node.clip.into(),
            ("setUseCompositingLayer", "(ZLandroid/graphics/Paint;)Z", [force, 0]) => {
                replace(&mut node.layer, if *force != 0 { 2 } else { 0 })
                    | replace(&mut node.paint, 0)
            }
            ("getUseCompositingLayer", "()Z", []) => (node.layer == 2).into(),
            ("isValid" | "hasDisplayList", "()Z", []) => node.image.is_some().into(),
            ("discardDisplayList", "()V", []) => {
                self.drop_layer(id)?;
                0
            }
            ("beginRecording", "()Landroid/graphics/RecordingCanvas;", [])
            | ("beginRecording", "(II)Landroid/graphics/RecordingCanvas;", [_, _]) => {
                let [l, t, r, b] = node.bounds;
                if self.graphics.recording.iter().any(|entry| entry.node == id) {
                    return self.exception("Ljava/lang/IllegalStateException;", "節點正錄製中");
                }
                let (w, h) = if params.is_empty() {
                    (r.wrapping_sub(l) as u32, b.wrapping_sub(t) as u32)
                } else {
                    (params[0], params[1])
                };
                return self.begin_layer(id, w, h);
            }
            ("endRecording", "()V", []) => {
                let canvas = node.canvas;
                if !self
                    .graphics
                    .recording
                    .last()
                    .is_some_and(|entry| entry.node == id)
                {
                    return self.exception("Ljava/lang/IllegalStateException;", "錄製順序不符");
                }
                return self.end_layer(id, canvas);
            }
            ("start", "(II)Landroid/view/DisplayListCanvas;", [w, h]) => {
                return self.begin_layer(id, *w, *h);
            }
            ("end", "(Landroid/view/DisplayListCanvas;)V", [canvas]) => {
                return self.end_layer(id, *canvas);
            }
            (_, "(F)Z", [_]) | (_, "()F", []) => {
                let field = match name {
                    "setAlpha" | "getAlpha" => &mut node.alpha,
                    "setTranslationX" | "getTranslationX" => &mut node.translation[0],
                    "setTranslationY" | "getTranslationY" => &mut node.translation[1],
                    "setTranslationZ" | "getTranslationZ" => &mut node.translation[2],
                    "setScaleX" | "getScaleX" => &mut node.scale[0],
                    "setScaleY" | "getScaleY" => &mut node.scale[1],
                    "setRotation" | "getRotation" | "setRotationZ" | "getRotationZ" => {
                        &mut node.rotation[2]
                    }
                    "setRotationX" | "getRotationX" => &mut node.rotation[0],
                    "setRotationY" | "getRotationY" => &mut node.rotation[1],
                    "setElevation" | "getElevation" => &mut node.elevation,
                    "setCameraDistance" | "getCameraDistance" => &mut node.distance,
                    _ => bail!("未支援此繪圖節點屬性"),
                };
                if name.starts_with("set") && params.len() == 1 {
                    replace(field, graphics::number(params[0])?)
                } else if name.starts_with("get") && params.is_empty() {
                    field.to_bits()
                } else {
                    bail!("繪圖節點簽章不符")
                }
            }
            _ => bail!("未支援此繪圖節點操作"),
        };
        Ok(result)
    }
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_nested_nodes() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let create = Member::new(
        NODE,
        "create",
        "(Ljava/lang/String;Landroid/view/View;)Landroid/view/RenderNode;",
    );
    let outer = app.api(&create, &[0, 0])?;
    let inner = app.api(&create, &[0, 0])?;
    let bounds = Member::new(NODE, "setLeftTopRightBottom", "(IIII)Z");
    assert_eq!(app.api(&bounds, &[inner, 2, 3, 4, 5])?, 1);
    assert_eq!(app.api(&bounds, &[inner, 2, 3, 4, 5])?, 0);
    app.api(
        &Member::new(NODE, "setScaleX", "(F)Z"),
        &[inner, 2f32.to_bits()],
    )?;
    app.api(
        &Member::new(NODE, "setAlpha", "(F)Z"),
        &[inner, 0.5f32.to_bits()],
    )?;
    let start = Member::new(NODE, "start", "(II)Landroid/view/DisplayListCanvas;");
    let end = Member::new(NODE, "end", "(Landroid/view/DisplayListCanvas;)V");
    let a = app.api(&start, &[outer, 8, 8])?;
    let b = app.api(&start, &[inner, 2, 2])?;
    assert!(app.api(&start, &[outer, 4, 4]).is_err());
    assert!(app.api(&end, &[outer, a]).is_err());
    app.api(&Member::new(DISPLAY, "drawColor", "(I)V"), &[b, 0xffff0000])?;
    app.api(&end, &[inner, b])?;
    app.api(
        &Member::new(DISPLAY, "drawRenderNode", "(Landroid/view/RenderNode;)V"),
        &[a, inner],
    )?;
    app.api(&end, &[outer, a])?;
    let image = app.graphics.nodes[&outer].image.as_ref().unwrap();
    assert_layer(image);
    let bytes = app.allocated;
    for id in [inner, outer] {
        app.api(&Member::new(NODE, "discardDisplayList", "()V"), &[id])?;
        assert_eq!(app.api(&Member::new(NODE, "isValid", "()Z"), &[id])?, 0);
    }
    assert_eq!(app.allocated + 4 * (8 * 8 + 2 * 2), bytes);
    assert!(app.graphics.recording.is_empty());
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_public_nodes() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let ty = PUBLIC_NODE;
    let outer = app.named(ty, "")?;
    let inner = app.named(ty, "")?;
    let init = Member::new(ty, "<init>", "(Ljava/lang/String;)V");
    let valid = Member::new(ty, "hasDisplayList", "()Z");
    for id in [inner, outer] {
        app.api(&init, &[id, 0])?;
        assert_eq!(app.api(&valid, &[id])?, 0);
        assert_eq!(
            app.api_wide(&Member::new(ty, "getUniqueId", "()J"), &[id])?,
            id as u64
        );
    }
    assert_eq!(
        app.api(
            &Member::new(ty, "setPosition", "(IIII)Z"),
            &[inner, 2, 3, 4, 5]
        )?,
        1
    );
    app.api(
        &Member::new(ty, "setScaleX", "(F)Z"),
        &[inner, 2f32.to_bits()],
    )?;
    app.api(
        &Member::new(ty, "setAlpha", "(F)Z"),
        &[inner, 0.5f32.to_bits()],
    )?;
    let a = app.api(
        &Member::new(
            ty,
            "beginRecording",
            "(II)Landroid/graphics/RecordingCanvas;",
        ),
        &[outer, 8, 8],
    )?;
    let b = app.api(
        &Member::new(ty, "beginRecording", "()Landroid/graphics/RecordingCanvas;"),
        &[inner],
    )?;
    assert!(app.is_type(b, graphics::CANVAS)?);
    assert_eq!(
        app.api(
            &Member::new(RECORDING, "isHardwareAccelerated", "()Z"),
            &[b]
        )?,
        0
    );
    app.api(&Member::new(RECORDING, "enableZ", "()V"), &[b])?;
    let end = Member::new(ty, "endRecording", "()V");
    app.api(
        &Member::new(RECORDING, "drawColor", "(I)V"),
        &[b, 0xffff0000],
    )?;
    app.api(&Member::new(RECORDING, "disableZ", "()V"), &[b])?;
    app.api(&end, &[inner])?;
    app.api(
        &Member::new(
            RECORDING,
            "drawRenderNode",
            "(Landroid/graphics/RenderNode;)V",
        ),
        &[a, inner],
    )?;
    app.api(&end, &[outer])?;
    assert_layer(app.graphics.nodes[&outer].image.as_ref().unwrap());
    // 只保留內層的左半邊。來源路徑及 Outline 在繪製前重設，不應改寫節點快照。
    let path = app.named(graphics::PATH, "")?;
    app.api(&Member::new(graphics::PATH, "<init>", "()V"), &[path])?;
    for (name, x, y) in [
        ("moveTo", 0f32, 0f32),
        ("lineTo", 1., 0.),
        ("lineTo", 1., 2.),
        ("lineTo", 0., 2.),
    ] {
        app.api(
            &Member::new(graphics::PATH, name, "(FF)V"),
            &[path, x.to_bits(), y.to_bits()],
        )?;
    }
    app.api(&Member::new(graphics::PATH, "close", "()V"), &[path])?;
    let outline = app.named(OUTLINE, "")?;
    app.api(
        &Member::new(OUTLINE, "setPath", "(Landroid/graphics/Path;)V"),
        &[outline, path],
    )?;
    app.api(
        &Member::new(ty, "setOutline", "(Landroid/graphics/Outline;)Z"),
        &[inner, outline],
    )?;
    app.api(&Member::new(ty, "setClipToOutline", "(Z)Z"), &[inner, 1])?;
    app.api(&Member::new(OUTLINE, "setEmpty", "()V"), &[outline])?;
    app.api(&Member::new(graphics::PATH, "reset", "()V"), &[path])?;
    let canvas = app.api(
        &Member::new(
            ty,
            "beginRecording",
            "(II)Landroid/graphics/RecordingCanvas;",
        ),
        &[outer, 8, 8],
    )?;
    let base = app.allocated;
    app.api(
        &Member::new(
            RECORDING,
            "drawRenderNode",
            "(Landroid/graphics/RenderNode;)V",
        ),
        &[canvas, inner],
    )?;
    assert_eq!(app.allocated, base);
    app.api(&end, &[outer])?;
    let image = app.graphics.nodes[&outer].image.as_ref().unwrap();
    for y in 0..8 {
        for x in 0..8 {
            let alpha = image.pixel(x, y).unwrap().alpha();
            if (1..3).contains(&x) && (3..5).contains(&y) {
                assert!((127..=128).contains(&alpha), "{x},{y} {alpha}");
            } else {
                assert_eq!(alpha, 0, "{x},{y}");
            }
        }
    }
    for id in [inner, outer] {
        assert_eq!(app.api(&valid, &[id])?, 1);
        app.api(&Member::new(ty, "discardDisplayList", "()V"), &[id])?;
        assert_eq!(app.api(&valid, &[id])?, 0);
    }
    assert!(app.graphics.recording.is_empty());
    Ok(())
}

#[cfg(test)]
fn assert_layer(image: &Pixmap) {
    // 縮放中心在 x=3，兩欄像素變成四欄，半透明紅色以預乘格式保留。
    for y in 0..8 {
        for x in 0..8 {
            let p = image.pixel(x, y).unwrap();
            if (1..5).contains(&x) && (3..5).contains(&y) {
                assert!((127..=128).contains(&p.alpha()), "{x},{y} {p:?}");
                assert_eq!((p.red(), p.green(), p.blue()), (p.alpha(), 0, 0));
            } else {
                assert_eq!(p.alpha(), 0, "{x},{y}");
            }
        }
    }
}
