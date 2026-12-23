//! 動態建立的圖層可共用同一 Drawable，依陣列順序從底層往上繪製。
use super::*;
pub(super) const TY: &str = "Landroid/graphics/drawable/LayerDrawable;";
const RIPPLE: &str = "Landroid/graphics/drawable/RippleDrawable;";
const MASK: u32 = 16908334; // android.R.id.mask
const DRAW: &str = "Landroid/graphics/drawable/Drawable;";
#[derive(Clone, Copy)]
pub(super) struct Layer {
    child: u32,
    key: u32,
    gravity: u32,
    size: [i32; 2],
    pad: [i32; 6],
}
impl Layer {
    fn new(child: u32) -> Self {
        Self {
            child,
            key: u32::MAX,
            gravity: 0,
            size: [-1, -1],
            pad: [0, 0, 0, 0, i32::MIN, i32::MIN],
        }
    }
}
pub(super) fn handles(m: &Member) -> bool {
    let name = m.name.as_str();
    (m.owner == TY || (m.owner == RIPPLE && name != "<init>"))
        && (matches!(
            name,
            "<init>"
                | "getNumberOfLayers"
                | "addLayer"
                | "setId"
                | "getId"
                | "getDrawable"
                | "setDrawable"
                | "findDrawableByLayerId"
                | "setDrawableByLayerId"
                | "draw"
        ) || name.starts_with("getLayer")
            || name.starts_with("setLayer"))
}
impl App {
    pub(super) fn ripple_layers(&mut self, id: u32, content: u32, ripple_mask: u32) -> Result<()> {
        let mut layers = Vec::new();
        for (child, key) in [(content, u32::MAX), (ripple_mask, MASK)] {
            if child == 0 {
                continue;
            }
            ensure!(child != id, "圖層循環");
            self.change_drawable(id, 0, child)?;
            layers.push(Layer {
                key,
                ..Layer::new(child)
            });
        }
        self.charge(layers.len() * size_of::<Layer>() + 48)?;
        self.graphics.layers.insert(id, layers);
        self.obj_mut(id)?.listener = content;
        Ok(())
    }
    pub(super) fn layer_bounds(&mut self, id: u32) -> Result<()> {
        let v = self.obj(id)?;
        if v.drawable_rect == 0 {
            return Ok(());
        }
        let rtl = v.drawable_dir == 1;
        let edges = self.edges(v.drawable_rect)?;
        let layers = self.graphics.layers[&id].clone();
        for layer in layers {
            let child = layer.child;
            if child == 0 {
                continue;
            }
            let mut pad = layer.pad;
            for k in 0..2 {
                if pad[4 + k] != i32::MIN {
                    pad[if rtl == (k == 0) { 2 } else { 0 }] = pad[4 + k];
                }
            }
            let mut out = [0; 4];
            for axis in 0..2 {
                let lo = edges[axis].saturating_add(pad[axis]);
                let hi = edges[axis + 2].saturating_sub(pad[axis + 2]);
                let mut gravity = (layer.gravity >> (4 * axis)) & 7;
                if axis == 0 && rtl && layer.gravity & 0x800000 != 0 && matches!(gravity, 3 | 5) {
                    gravity = 8 - gravity;
                }
                let n = layer.size[axis];
                let (l, r) = if n < 0 || gravity == 7 {
                    (lo, hi)
                } else {
                    let l = match gravity {
                        5 => hi.saturating_sub(n),
                        1 => lo.saturating_add(hi.saturating_sub(lo).saturating_sub(n) / 2),
                        _ => lo,
                    };
                    (l, l.saturating_add(n))
                };
                out[axis] = l as u32;
                out[axis + 2] = r as u32;
            }
            self.invoke(
                &Member::new(DRAW, "setBounds", "(IIII)V"),
                &[child, out[0], out[1], out[2], out[3]],
                0x6e,
            )?;
        }
        Ok(())
    }
    pub(super) fn draw_layers(&mut self, id: u32, canvas: u32) -> Result<u32> {
        ensure!(self.platform_depth < 32, "圖層巢狀過深");
        let layers = self
            .graphics
            .layers
            .get(&id)
            .context("圖層尚未初始化")?
            .clone();
        let ripple = self.obj(id)?.ty == RIPPLE;
        for layer in layers {
            // 遮罩不單獨上色。
            if ripple && layer.key == MASK {
                continue;
            }
            if layer.child != 0 && !self.obj(layer.child)?.hidden {
                self.invoke(
                    &Member::new(DRAW, "draw", "(Landroid/graphics/Canvas;)V"),
                    &[layer.child, canvas],
                    0x6e,
                )?;
            }
        }
        Ok(0)
    }
    pub(super) fn layer_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        ensure!(self.platform_depth < 32, "圖層巢狀過深");
        let (&id, a) = args.split_first().context("缺少圖層物件")?;
        let name = m.name.as_str();
        if let ("<init>", [array]) = (name, a) {
            if *array == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少圖層陣列");
            }
            let list = &self.obj(*array)?.items;
            ensure!(list.len() <= 256, "圖層過多");
            let v: Vec<_> = list.iter().copied().map(Layer::new).collect();
            self.charge(v.len() * size_of::<Layer>() + 48)?;
            for layer in &v {
                ensure!(id != layer.child, "圖層循環");
                self.change_drawable(id, 0, layer.child)?;
            }
            self.graphics.layers.insert(id, v);
            return Ok(0);
        }
        let len = self.graphics.layers.get(&id).map_or(0, Vec::len);
        let mut result = 0;
        match (name, a) {
            ("draw", [canvas]) => return self.draw_layers(id, *canvas),
            ("getNumberOfLayers", []) => return Ok(len as u32),
            ("addLayer", [child]) => {
                ensure!(id != *child && len < 256, "圖層循環或過多");
                self.charge(size_of::<Layer>())?;
                self.change_drawable(id, 0, *child)?;
                self.graphics
                    .layers
                    .entry(id)
                    .or_default()
                    .push(Layer::new(*child));
                result = len as u32;
            }
            (op, [k, rest @ ..]) => {
                let index = if op.ends_with("ByLayerId") {
                    let Some(i) = self
                        .graphics
                        .layers
                        .get(&id)
                        .and_then(|v| v.iter().rposition(|l| l.key == *k))
                    else {
                        return Ok(0);
                    };
                    result = 1;
                    i
                } else {
                    *k as usize
                };
                if index >= len {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "圖層索引越界");
                }
                let mut layer = self.graphics.layers[&id][index];
                match (op, rest) {
                    ("getDrawable" | "findDrawableByLayerId", []) => return Ok(layer.child),
                    ("setDrawable" | "setDrawableByLayerId", [child]) => {
                        ensure!(id != *child, "圖層循環");
                        let shared = self.graphics.layers[&id]
                            .iter()
                            .enumerate()
                            .any(|(j, l)| j != index && l.child == layer.child);
                        self.change_drawable(id, if shared { 0 } else { layer.child }, *child)?;
                        layer.child = *child;
                    }
                    ("setId", [key]) => layer.key = *key,
                    ("getId", []) => return Ok(layer.key),
                    ("setLayerGravity", [g]) => layer.gravity = *g,
                    ("getLayerGravity", []) => return Ok(layer.gravity),
                    ("setLayerSize", [w, h]) => layer.size = [*w as i32, *h as i32],
                    ("setLayerInset", [l, t, r, b]) => {
                        layer.pad = [
                            *l as i32,
                            *t as i32,
                            *r as i32,
                            *b as i32,
                            i32::MIN,
                            i32::MIN,
                        ]
                    }
                    ("setLayerInsetRelative", [s, t, e, b]) => {
                        layer.pad = [0, *t as i32, 0, *b as i32, *s as i32, *e as i32]
                    }
                    _ => {
                        let slot = match op.get(8..) {
                            Some("Width") => &mut layer.size[0],
                            Some("Height") => &mut layer.size[1],
                            Some(key) => {
                                let n = [
                                    "InsetLeft",
                                    "InsetTop",
                                    "InsetRight",
                                    "InsetBottom",
                                    "InsetStart",
                                    "InsetEnd",
                                ]
                                .iter()
                                .position(|s| *s == key)
                                .context("未支援的圖層屬性")?;
                                &mut layer.pad[n]
                            }
                            None => bail!("圖層操作有誤"),
                        };
                        if let [value] = rest {
                            *slot = *value as i32;
                        } else {
                            return Ok(*slot as u32);
                        }
                    }
                }
                self.graphics.layers.get_mut(&id).unwrap()[index] = layer;
            }
            _ => bail!("圖層參數有誤"),
        }
        if self.obj(id)?.ty == RIPPLE {
            let content = self.graphics.layers[&id]
                .iter()
                .find(|l| l.key != MASK)
                .map_or(0, |l| l.child);
            let color = if content == 0 {
                None
            } else {
                self.obj(content)?.background
            };
            self.obj_mut(id)?.listener = content;
            self.view_mut(id)?.background = color;
        }
        self.layer_bounds(id)?;
        self.invalidate_frame();
        Ok(result)
    }
}
