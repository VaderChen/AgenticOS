//! 工作階段軟體 Surface。只有 unlockCanvasAndPost 後的畫面可被讀取。
//! 畫布、待繪及已提交畫格沿用點陣圖配額。沒有 EGL 時不建立 GL 紋理。
use super::*;

pub(super) const TEXTURE: &str = "Landroid/graphics/SurfaceTexture;";
pub(super) const SURFACE: &str = "Landroid/view/Surface;";
pub(super) const COPY: &str = "Landroid/view/PixelCopy;";
const BITMAP: &str = "Landroid/graphics/Bitmap;";

#[derive(Default)]
pub(super) struct Texture {
    pub(super) video: Option<(u64, Rc<tiny_skia::Pixmap>)>,
    width: u32,
    height: u32,
    front: u32,
    back: u32,
    canvas: u32,
    producer: u32,
    single: bool,
    listener: u32,
    handler: u32,
    generation: u32,
}

impl App {
    fn drop_buffer(&mut self, id: u32) {
        if let Some(pixels) = self.graphics.bitmaps.remove(&id) {
            self.allocated -= pixels.data().len();
        }
    }
    fn bind_buffer(&mut self, canvas: u32, buffer: u32) -> Result<()> {
        self.canvas_api(
            &Member::new(
                graphics::CANVAS,
                "setBitmap",
                "(Landroid/graphics/Bitmap;)V",
            ),
            &[canvas, buffer],
        )?;
        Ok(())
    }
    pub(super) fn front_buffer(&self, id: u32) -> Option<&tiny_skia::Pixmap> {
        let state = self.graphics.textures.get(&id)?;
        if let Some((_, image)) = &state.video {
            return Some(image.as_ref());
        }
        self.graphics.bitmaps.get(&state.front)
    }
    pub(super) fn size_view_texture(&mut self, id: u32, width: u32, height: u32) {
        let t = self.graphics.textures.entry(id).or_default();
        (t.width, t.height) = (width, height);
    }
    pub(super) fn release_texture(&mut self, texture: u32) -> Result<()> {
        if let Some(state) = self.graphics.textures.remove(&texture) {
            if state.producer != 0 {
                self.bind_buffer(state.canvas, 0)?;
            }
            if let Some((_, image)) = state.video {
                self.allocated -= image.data().len();
            }
            self.drop_buffer(state.front);
            self.drop_buffer(state.back);
        }
        Ok(())
    }
    fn lock_surface(&mut self, id: u32, texture: u32) -> Result<u32> {
        let state = &self.graphics.textures[&texture];
        if state.producer != 0 || (state.single && state.front != 0) {
            return self.exception("Ljava/lang/IllegalArgumentException;", "畫格緩衝區使用中");
        }
        let (w, h, mut buffer, mut canvas) = (state.width, state.height, state.back, state.canvas);
        if buffer != 0
            && self
                .graphics
                .bitmaps
                .get(&buffer)
                .is_none_or(|p| p.width() != w || p.height() != h)
        {
            self.drop_buffer(buffer);
            buffer = 0;
        }
        if buffer == 0 {
            let config = self.static_field(&Member::new(
                "Landroid/graphics/Bitmap$Config;",
                "ARGB_8888",
                "Landroid/graphics/Bitmap$Config;",
            ))? as u32;
            buffer = self.bitmap_api(
                &Member::new(
                    BITMAP,
                    "createBitmap",
                    "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;",
                ),
                &[w, h, config],
            )?;
        }
        if canvas == 0 {
            canvas = self.named(graphics::CANVAS, "")?;
        }
        self.bind_buffer(canvas, buffer)?;
        let state = self.graphics.textures.get_mut(&texture).unwrap();
        state.back = buffer;
        state.canvas = canvas;
        state.producer = id;
        Ok(canvas)
    }
    pub(super) fn decoded_surface(
        &mut self,
        id: u32,
        w: u32,
        h: u32,
        mut bytes: Vec<u8>,
    ) -> Result<()> {
        let texture = self.obj(id)?.listener;
        if !self.graphics.textures.contains_key(&texture) {
            return self.exception("Ljava/lang/IllegalStateException;", "影片輸出畫面已失效");
        }
        let pixels = tiny_skia::Pixmap::from_vec(
            std::mem::take(&mut bytes),
            tiny_skia::IntSize::from_wh(w, h).context("影片尺寸無效")?,
        )
        .context("畫格長度不符")?;
        // 加速的 SurfaceView 保留原始解碼尺寸，讓顯示端直接縮放。PixelCopy 仍可讀取原像素。
        if self.graphics.gpu && texture == id && self.graphics.textures[&texture].producer == 0 {
            let old = self.graphics.textures[&texture]
                .video
                .as_ref()
                .map_or(0, |(_, p)| p.data().len());
            self.charge(pixels.data().len().saturating_sub(old))?;
            self.allocated -= old.saturating_sub(pixels.data().len());
            self.graphics.textures.get_mut(&texture).unwrap().video =
                Some((self.codecs.rendered + 1, Rc::new(pixels)));
            self.invalidate_frame();
            return Ok(());
        }
        let canvas = self.lock_surface(id, texture)?;
        let back = self.graphics.textures[&texture].back;
        let dest = self
            .graphics
            .bitmaps
            .get_mut(&back)
            .context("畫面緩衝遺失")?;
        let transform = tiny_skia::Transform::from_scale(
            dest.width() as f32 / w as f32,
            dest.height() as f32 / h as f32,
        );
        dest.draw_pixmap(
            0,
            0,
            pixels.as_ref(),
            &tiny_skia::PixmapPaint {
                quality: tiny_skia::FilterQuality::Bilinear,
                blend_mode: tiny_skia::BlendMode::Source,
                ..Default::default()
            },
            transform,
            None,
        );
        self.post_surface(id, texture, canvas)?;
        Ok(())
    }
    fn post_surface(&mut self, id: u32, texture: u32, canvas: u32) -> Result<u32> {
        let state = &self.graphics.textures[&texture];
        if state.producer != id || state.canvas != canvas || canvas == 0 {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "畫布不屬於此 Surface",
            );
        }
        self.bind_buffer(canvas, 0)?;
        let state = self.graphics.textures.get_mut(&texture).unwrap();
        if let Some((_, image)) = state.video.take() {
            self.allocated -= image.data().len();
        }
        std::mem::swap(&mut state.front, &mut state.back);
        state.producer = 0;
        if state.listener != 0 {
            let task = concurrent::Task::FrameAvailable(state.handler, texture, state.generation);
            self.enqueue_main(task, 0, false)?;
        }
        if texture == id {
            self.invalidate_frame();
        }
        Ok(0)
    }
    pub(super) fn frame_available(&mut self, texture: u32, generation: u32) -> Result<()> {
        if let Some(state) = self.graphics.textures.get(&texture)
            && state.generation == generation
            && state.listener != 0
        {
            self.invoke(
                &Member::new(
                    "Landroid/graphics/SurfaceTexture$OnFrameAvailableListener;",
                    "onFrameAvailable",
                    "(Landroid/graphics/SurfaceTexture;)V",
                ),
                &[state.listener, texture],
                0x72,
            )?;
        }
        Ok(())
    }
    fn copy_surface(
        &mut self,
        surface: u32,
        dest: u32,
        callback: u32,
        handler: u32,
    ) -> Result<u32> {
        let texture = self.obj(surface)?.listener;
        let Some(state) = self.graphics.textures.get(&texture) else {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "來源 Surface 已失效",
            );
        };
        if callback == 0
            || handler == 0
            || dest == 0
            || self.obj(dest)?.listener == 0
            || !self.graphics.bitmaps.contains_key(&dest)
        {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "需要可寫的點陣圖與回呼",
            );
        }
        let source = state.front;
        let result = if source == 0 && state.video.is_none() {
            3
        } else if self.obj(self.obj(dest)?.listener)?.text != "ARGB_8888" {
            5
        } else {
            let mut target = self
                .graphics
                .bitmaps
                .remove(&dest)
                .context("缺少複製目的地")?;
            let image = self.front_buffer(texture).context("畫面緩衝已失效")?;
            let transform = tiny_skia::Transform::from_scale(
                target.width() as f32 / image.width() as f32,
                target.height() as f32 / image.height() as f32,
            );
            let paint = tiny_skia::PixmapPaint {
                blend_mode: tiny_skia::BlendMode::Source,
                ..Default::default()
            };
            target.draw_pixmap(0, 0, image.as_ref(), &paint, transform, None);
            self.pixel_budget(target.width() as usize * target.height() as usize);
            self.graphics.bitmaps.insert(dest, target);
            0
        };
        self.enqueue_main(
            concurrent::Task::PixelsCopied(handler, callback, result),
            0,
            false,
        )?;
        Ok(0)
    }
    pub(super) fn surface_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少畫面物件")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        if m.owner == COPY {
            if let (
                "request",
                "(Landroid/view/Surface;Landroid/graphics/Bitmap;Landroid/view/PixelCopy$OnPixelCopyFinishedListener;Landroid/os/Handler;)V",
                [dest, cb, handler],
            ) = (name, sig, tail)
            {
                return self.copy_surface(id, *dest, *cb, *handler);
            }
            bail!("尚未支援此像素複製來源")
        }
        if m.owner == TEXTURE {
            match (name, sig, tail) {
                ("<init>", "(Z)V", [single]) => {
                    self.graphics.textures.insert(
                        id,
                        Texture {
                            width: 1,
                            height: 1,
                            single: *single != 0,
                            ..Default::default()
                        },
                    );
                }
                ("isReleased", "()Z", []) => {
                    return Ok((!self.graphics.textures.contains_key(&id)).into());
                }
                ("release", "()V", []) => self.release_texture(id)?,
                ("<init>", "(I)V" | "(IZ)V", _)
                | ("attachToGLContext" | "detachFromGLContext" | "updateTexImage", _, _) => {
                    return self.exception(
                        "Ljava/lang/IllegalStateException;",
                        "工作階段沒有 OpenGL ES 內容",
                    );
                }
                _ if !self.graphics.textures.contains_key(&id) => {
                    return self.exception("Ljava/lang/IllegalStateException;", "紋理已釋放");
                }
                ("setDefaultBufferSize", "(II)V", [w, h]) => {
                    if *w == 0 || *h == 0 || *w > 8192 || *h > 8192 || *w * *h > 4194304 {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "畫格大小超出範圍");
                    }
                    let state = self.graphics.textures.get_mut(&id).unwrap();
                    (state.width, state.height) = (*w, *h);
                }
                (
                    "setOnFrameAvailableListener",
                    "(Landroid/graphics/SurfaceTexture$OnFrameAvailableListener;)V",
                    [listener],
                )
                | (
                    "setOnFrameAvailableListener",
                    "(Landroid/graphics/SurfaceTexture$OnFrameAvailableListener;Landroid/os/Handler;)V",
                    [listener, _],
                ) => {
                    let state = self.graphics.textures.get_mut(&id).unwrap();
                    state.listener = *listener;
                    state.handler = tail.get(1).copied().unwrap_or(0);
                    state.generation = state.generation.wrapping_add(1);
                }
                _ => bail!("尚未支援此紋理操作"),
            }
            return Ok(0);
        }
        let texture = self.obj(id)?.listener;
        let valid = self.graphics.textures.contains_key(&texture);
        match (name, sig, tail) {
            ("<init>", "(Landroid/graphics/SurfaceTexture;)V", [source]) => {
                if !self.graphics.textures.contains_key(source) {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "紋理無效");
                }
                self.obj_mut(id)?.listener = *source;
            }
            ("isValid", "()Z", []) => return Ok(valid.into()),
            ("release", "()V", []) => {
                if valid && self.graphics.textures[&texture].producer == id {
                    let canvas = self.graphics.textures[&texture].canvas;
                    self.bind_buffer(canvas, 0)?;
                    self.graphics.textures.get_mut(&texture).unwrap().producer = 0;
                }
                self.obj_mut(id)?.listener = 0;
            }
            _ if !valid => {
                return self.exception("Ljava/lang/IllegalStateException;", "Surface 已失效");
            }
            ("lockCanvas", "(Landroid/graphics/Rect;)Landroid/graphics/Canvas;", [dirty]) => {
                if *dirty != 0 {
                    let state = &self.graphics.textures[&texture];
                    let (w, h) = (state.width, state.height);
                    self.rect_api(
                        &Member::new(graphics::RECT, "set", "(IIII)V"),
                        &[*dirty, 0, 0, w, h],
                    )?;
                }
                return self.lock_surface(id, texture);
            }
            ("unlockCanvasAndPost", "(Landroid/graphics/Canvas;)V", [canvas]) => {
                return self.post_surface(id, texture, *canvas);
            }
            _ => bail!("尚未支援此 Surface 操作"),
        }
        Ok(0)
    }
}
