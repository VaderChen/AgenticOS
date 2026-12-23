//! SurfaceView 和其 SurfaceHolder 同步工作階段內的軟體畫格。
//! 只有掛接、可見且已配置的檢視才持有有效的 Surface。
use super::surface::SURFACE;
use super::*;
use tiny_skia::{Pixmap, Transform};

pub(super) const VIEW: &str = "Landroid/view/SurfaceView;";
pub(super) const HOLDER: &str = "Landroid/view/SurfaceHolder;";
const CALLBACK: &str = "Landroid/view/SurfaceHolder$Callback;";

pub(super) struct VideoPlane {
    pub(super) bounds: [u32; 4],
    pub(super) serial: u64,
    pub(super) image: Rc<Pixmap>,
}
#[derive(Default)]
pub(super) struct Holder {
    id: u32,
    surface: u32,
    rect: u32,
    callbacks: Vec<u32>,
    pub(super) on_top: bool,
    creating: bool,
    destroying: bool,
    requested: Option<[u32; 2]>,
    format: u32,
    current: Option<[u32; 3]>,
}
impl App {
    fn surface_holder(&mut self, view: u32) -> Result<u32> {
        if let Some(h) = self.graphics.holders.get(&view) {
            return Ok(h.id);
        }
        ensure!(self.graphics.holders.len() < 512, "SurfaceView 過多");
        let id = self.named(HOLDER, "")?;
        let rect = self.named(graphics::RECT, "")?;
        self.rect_api(
            &Member::new(graphics::RECT, "set", "(IIII)V"),
            &[rect, 0, 0, 0, 0],
        )?;
        let surface = self.named(SURFACE, "")?;
        self.obj_mut(id)?.listener = view;
        self.graphics.holders.insert(
            view,
            Holder {
                id,
                surface,
                rect,
                format: 4,
                ..Default::default()
            },
        );
        Ok(id)
    }

    pub(super) fn holder_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少檢視畫面")?;
        if m.owner == VIEW {
            return match (m.name.as_str(), m.sig.as_str(), tail) {
                ("getHolder", "()Landroid/view/SurfaceHolder;", []) => self.surface_holder(id),
                ("setZOrderOnTop", "(Z)V", [enabled]) => {
                    self.surface_holder(id)?;
                    let state = self
                        .graphics
                        .holders
                        .get_mut(&id)
                        .context("缺少 SurfaceHolder")?;
                    if state.on_top != (*enabled != 0) {
                        state.on_top = *enabled != 0;
                        self.invalidate_frame();
                    }
                    Ok(0)
                }
                ("setSecure", "(Z)V", [0]) => Ok(0),
                ("setSecure", "(Z)V", [_]) => self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "軟體畫面不支援受保護的輸出",
                ),
                _ => bail!("尚未支援此 SurfaceView 操作"),
            };
        }
        let view = self.obj(id)?.listener;
        let state = self
            .graphics
            .holders
            .get_mut(&view)
            .filter(|h| h.id == id)
            .context("無效的 SurfaceHolder")?;
        let surface = state.surface;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("getSurface", "()Landroid/view/Surface;", []) => return Ok(surface),
            ("isCreating", "()Z", []) => return Ok(state.creating.into()),
            ("getSurfaceFrame", "()Landroid/graphics/Rect;", []) => return Ok(state.rect),
            ("addCallback", "(Landroid/view/SurfaceHolder$Callback;)V", [cb]) => {
                if *cb != 0 && !state.callbacks.contains(cb) {
                    ensure!(state.callbacks.len() < 256, "畫面監聽器過多");
                    state.callbacks.push(*cb);
                }
                return Ok(0);
            }
            ("removeCallback", "(Landroid/view/SurfaceHolder$Callback;)V", [cb]) => {
                state.callbacks.retain(|x| x != cb);
                return Ok(0);
            }
            ("setFixedSize", "(II)V", [w, h]) => {
                let (w, h) = ((*w as i32).max(0) as u32, (*h as i32).max(0) as u32);
                if w > 8192 || h > 8192 || w * h > 4194304 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "畫面大小超出範圍");
                }
                state.requested = Some([w, h]);
            }
            ("setSizeFromLayout", "()V", []) => state.requested = None,
            ("setFormat", "(I)V", [format]) => {
                state.format = if *format == u32::MAX { 4 } else { *format }
            }
            ("lockCanvas", "()Landroid/graphics/Canvas;", [])
            | ("lockCanvas", "(Landroid/graphics/Rect;)Landroid/graphics/Canvas;", [_]) => {
                if state.current.is_none() {
                    return Ok(0);
                }
                return self.surface_api(
                    &Member::new(
                        SURFACE,
                        "lockCanvas",
                        "(Landroid/graphics/Rect;)Landroid/graphics/Canvas;",
                    ),
                    &[surface, tail.first().copied().unwrap_or(0)],
                );
            }
            ("unlockCanvasAndPost", "(Landroid/graphics/Canvas;)V", [canvas]) => {
                return self
                    .surface_api(&Member::new(SURFACE, &m.name, &m.sig), &[surface, *canvas]);
            }
            _ => bail!("尚未支援此 SurfaceHolder 操作"),
        }
        self.invalidate_frame();
        Ok(0)
    }
    pub(super) fn detach_surface(&mut self, view: u32) -> Result<()> {
        let Some(state) = self.graphics.holders.get_mut(&view) else {
            return Ok(());
        };
        if state.current.is_none() || state.destroying {
            return Ok(());
        }
        state.destroying = true;
        let (id, surface) = (state.id, state.surface);
        let key = Member::new(
            CALLBACK,
            "surfaceDestroyed",
            "(Landroid/view/SurfaceHolder;)V",
        );
        for cb in state.callbacks.clone() {
            self.invoke(&key, &[cb, id], 0x72)?;
        }
        let state = self.graphics.holders.get_mut(&view).unwrap();
        state.destroying = false;
        state.current = None;
        state.creating = false;
        self.obj_mut(surface)?.listener = 0;
        self.release_texture(surface)?;
        Ok(())
    }
    pub(super) fn update_surface(&mut self, view: u32) -> Result<()> {
        let Some(state) = self.graphics.holders.get(&view) else {
            return Ok(());
        };
        if state.destroying || state.creating {
            return Ok(());
        }
        let v = self.obj(view)?;
        let [_, _, w, h] = v.bounds;
        if !v.attached || v.hidden || w == 0 || h == 0 {
            return self.detach_surface(view);
        }
        // 媒體格式尚未確定時，寬高可獨立沿用檢視的版面尺寸。
        let [rw, rh] = state.requested.unwrap_or_default();
        let (w, h) = (if rw > 0 { rw } else { w }, if rh > 0 { rh } else { h });
        let (id, surface, rect, format) = (state.id, state.surface, state.rect, state.format);
        ensure!(
            w <= 8192 && h <= 8192 && w * h <= 4194304,
            "畫面大小超出範圍"
        );
        let current = Some([w, h, format]);
        if current == state.current {
            return Ok(());
        }
        let creating = state.current.is_none();
        let callbacks = state.callbacks.clone();
        self.obj_mut(surface)?.listener = surface;
        self.size_view_texture(surface, w, h);
        self.rect_api(
            &Member::new(graphics::RECT, "set", "(IIII)V"),
            &[rect, 0, 0, w, h],
        )?;
        let state = self.graphics.holders.get_mut(&view).unwrap();
        state.current = current;
        state.creating = creating;
        if creating {
            let key = Member::new(
                CALLBACK,
                "surfaceCreated",
                "(Landroid/view/SurfaceHolder;)V",
            );
            for &cb in &callbacks {
                self.invoke(&key, &[cb, id], 0x72)?;
                if self.graphics.holders[&view].current != current {
                    return Ok(());
                }
            }
        }
        let key = Member::new(
            CALLBACK,
            "surfaceChanged",
            "(Landroid/view/SurfaceHolder;III)V",
        );
        for cb in callbacks {
            self.invoke(&key, &[cb, id, format, w, h], 0x72)?;
            if self.graphics.holders[&view].current != current {
                return Ok(());
            }
        }
        self.graphics.holders.get_mut(&view).unwrap().creating = false;
        Ok(())
    }
    pub(super) fn draw_surface(&mut self, view: u32, img: &mut Pixmap, [x, y, w, h]: [u32; 4]) {
        let Some(state) = self.graphics.holders.get(&view) else {
            return;
        };
        // 只把第一個完全在視窗內、沒有透明度動畫的影片層交給 GPU。
        // 後續元件仍依原順序在預乘透明度的前景繪製，祖先裁切會還原範圍外的像素。
        if self.graphics.allow_plane
            && self.graphics.plane.is_none()
            && x.saturating_add(w) <= img.width()
            && y.saturating_add(h) <= img.height()
            && let Some((serial, image)) = self
                .graphics
                .textures
                .get(&state.surface)
                .and_then(|s| s.video.as_ref())
        {
            self.graphics.plane = Some(VideoPlane {
                bounds: [x, y, w, h],
                serial: *serial,
                image: image.clone(),
            });
            let stride = img.width() as usize * 4;
            for row in img
                .data_mut()
                .chunks_exact_mut(stride)
                .skip(y as usize)
                .take(h as usize)
            {
                row[x as usize * 4..(x + w) as usize * 4].fill(0);
            }
            return;
        }
        let Some(image) = self.front_buffer(state.surface) else {
            return;
        };
        let scale = Transform::from_scale(
            w as f32 / image.width() as f32,
            h as f32 / image.height() as f32,
        );
        img.draw_pixmap(
            0,
            0,
            image.as_ref(),
            &Default::default(),
            scale.post_translate(x as i32 as f32, y as i32 as f32),
            None,
        );
        self.pixel_budget(w as usize * h as usize);
    }
}
