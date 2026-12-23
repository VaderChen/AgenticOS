//! 使用獨立的離屏畫布記錄 Picture。結束後只保留不可變的像素快照，副本共用快照。
use super::*;

#[derive(Clone, Default)]
pub(super) struct Picture {
    width: u32,
    height: u32,
    canvas: u32,
    pixels: Option<Rc<Pixmap>>,
}

impl App {
    fn finish_picture(&mut self, id: u32) -> Result<()> {
        let pic = self.graphics.pictures.get(&id).context("未建立 Picture")?;
        let canvas = pic.canvas;
        if canvas == 0 {
            return Ok(());
        }
        self.with_canvas(canvas, |app| {
            app.truncate_canvas(0);
            Ok(0)
        })?;
        let (bitmap, _) = self
            .graphics
            .bitmap_canvases
            .remove(&canvas)
            .context("畫面仍在繪製中")?;
        let pixels = self
            .graphics
            .bitmaps
            .remove(&bitmap)
            .context("缺少記錄內容")?;
        let pic = self.graphics.pictures.get_mut(&id).unwrap();
        pic.canvas = 0;
        pic.pixels = Some(Rc::new(pixels));
        Ok(())
    }

    pub(in crate::android::direct) fn picture_api(
        &mut self,
        m: &Member,
        args: &[u32],
    ) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少 Picture")?;
        match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>", "()V", []) | ("<init>", "(Landroid/graphics/Picture;)V", [_]) => {
                ensure!(
                    !self.graphics.pictures.contains_key(&id),
                    "重複初始化 Picture"
                );
                let src = rest.first().copied().unwrap_or(0);
                let value = if src == 0 {
                    Picture::default()
                } else {
                    self.finish_picture(src)?;
                    self.graphics.pictures[&src].clone()
                };
                self.charge(96)?;
                self.graphics.pictures.insert(id, value);
                Ok(0)
            }
            ("beginRecording", "(II)Landroid/graphics/Canvas;", [w, h]) => {
                let (w, h) = (*w, *h);
                let pic = self.graphics.pictures.get(&id).context("未建立 Picture")?;
                if pic.canvas != 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "畫面已開始記錄");
                }
                ensure!(
                    w > 0 && h > 0 && w <= 8192 && h <= 8192 && w * h <= 4 * 1024 * 1024,
                    "記錄尺寸超限 {w} × {h}"
                );
                let canvas = self.named(CANVAS, "")?;
                let target = self.named("Landroid/graphics/Bitmap;", "")?;
                self.obj_mut(canvas)?.listener = id;
                let old = self.graphics.pictures.get_mut(&id).unwrap().pixels.take();
                if let Some(old) = old
                    && Rc::strong_count(&old) == 1
                {
                    self.allocated = self
                        .allocated
                        .checked_sub(old.data().len())
                        .context("記錄配額不符")?;
                }
                self.charge((w * h * 4) as usize)?;
                let pixels = Pixmap::new(w, h).context("無法配置記錄畫布")?;
                self.graphics.bitmaps.insert(target, pixels);
                self.graphics
                    .bitmap_canvases
                    .insert(canvas, (target, vec![CanvasState::default()]));
                self.graphics.pictures.insert(
                    id,
                    Picture {
                        width: w,
                        height: h,
                        canvas,
                        pixels: None,
                    },
                );
                Ok(canvas)
            }
            ("endRecording", "()V", []) => {
                self.finish_picture(id)?;
                Ok(0)
            }
            ("getWidth" | "getHeight", "()I", []) => {
                let pic = self.graphics.pictures.get(&id).context("未建立 Picture")?;
                Ok(if m.name == "getWidth" {
                    pic.width
                } else {
                    pic.height
                })
            }
            ("requiresHardwareAcceleration", "()Z", []) => Ok(0),
            ("draw", "(Landroid/graphics/Canvas;)V", [canvas]) => self.canvas_api(
                &Member::new(CANVAS, "drawPicture", "(Landroid/graphics/Picture;)V"),
                &[*canvas, id],
            ),
            _ => bail!("未支援的 Picture 操作"),
        }
    }

    pub(super) fn play_picture(
        &mut self,
        canvas: u32,
        id: u32,
        rect: Option<[f32; 4]>,
    ) -> Result<u32> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少 Picture");
        }
        let pic = self.graphics.pictures.get(&id).context("未建立 Picture")?;
        if pic.canvas == canvas {
            return self.exception("Ljava/lang/RuntimeException;", "不可在記錄中重播自己");
        }
        self.finish_picture(id)?;
        let Some(pixels) = &self.graphics.pictures[&id].pixels else {
            return Ok(0);
        };
        let state = self.graphics.stack.last().context("缺少畫布狀態")?;
        let mut matrix = state.matrix;
        if let Some([l, t, r, b]) = rect {
            if l == r || t == b {
                return Ok(0);
            }
            matrix = matrix.pre_translate(l, t).pre_scale(
                (r - l) / pixels.width() as f32,
                (b - t) / pixels.height() as f32,
            );
        }
        ensure!(matrix.is_finite(), "無效的記錄繪圖矩陣");
        self.graphics.draws += 1;
        ensure!(self.graphics.draws <= 4096, "單一畫格繪製操作過多");
        self.graphics
            .surface
            .as_mut()
            .context("缺少畫布")?
            .draw_pixmap(
                0,
                0,
                pixels.as_ref().as_ref(),
                &tiny_skia::PixmapPaint::default(),
                matrix,
                state.clip.as_deref(),
            );
        Ok(0)
    }
}
