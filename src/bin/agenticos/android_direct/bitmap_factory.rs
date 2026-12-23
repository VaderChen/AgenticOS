//! BitmapFactory 僅解碼工作階段傳入的內容，不將套件提供的路徑交給主機。
use super::*;
use image::{DynamicImage, ImageDecoder, ImageFormat, ImageReader, Limits};
use std::io::Cursor;
use tiny_skia::Pixmap;
pub(super) const FACTORY: &str = "Landroid/graphics/BitmapFactory;";
pub(super) const OPTIONS: &str = "Landroid/graphics/BitmapFactory$Options;";
const CONFIG: &str = "Landroid/graphics/Bitmap$Config;";
const BITMAP: &str = "Landroid/graphics/Bitmap;";
const SPACE: &str = "Landroid/graphics/ColorSpace;";
const MAX_DATA: usize = 8 * 1024 * 1024;
const MAX_PIXELS: u32 = 4 * 1024 * 1024;

impl App {
    fn image_option(&self, id: u32, name: &str, sig: &str) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        let obj = self.obj(id)?;
        ensure!(obj.ty == OPTIONS, "點陣圖選項型別不符");
        Ok(obj
            .fields
            .get(&Member::new(OPTIONS, name, sig))
            .copied()
            .unwrap_or(0) as u32)
    }
    fn stream_image(&mut self, stream: u32, options: u32) -> Result<Vec<u8>> {
        let mut buf = self.image_option(options, "inTempStorage", "[B")?;
        if buf == 0 || self.obj(buf)?.bytes.is_empty() {
            buf = self.array("[B", 16384)?;
        }
        let len = self.obj(buf)?.bytes.len().min(65536) as u32;
        let read = Member::new("Ljava/io/InputStream;", "read", "([BII)I");
        let mut data = Vec::new();
        loop {
            self.tick()?;
            let n = self.invoke(&read, &[stream, buf, 0, len], 0x6e)? as i32;
            if n == -1 {
                break;
            }
            ensure!(
                n > 0 && n as u32 <= len && data.len() + n as usize <= MAX_DATA,
                "點陣圖串流長度不符或超限"
            );
            data.extend_from_slice(&self.obj(buf)?.bytes[..n as usize]);
        }
        Ok(data)
    }
    pub(super) fn bitmap_factory(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (raw, pad, options) = match (m.name.as_str(), m.sig.as_str(), args) {
            ("<init>", "()V", [id]) if m.owner == OPTIONS => {
                let config = self.static_field(&Member::new(CONFIG, "ARGB_8888", CONFIG))?;
                for (name, ty, value) in [
                    ("inScaled", "Z", 1),
                    ("inPremultiplied", "Z", 1),
                    ("inPreferredConfig", CONFIG, config),
                ] {
                    self.put_instance_field(*id, &Member::new(OPTIONS, name, ty), value)?;
                }
                return Ok(0);
            }
            (
                "decodeByteArray",
                "([BII)Landroid/graphics/Bitmap;"
                | "([BIILandroid/graphics/BitmapFactory$Options;)Landroid/graphics/Bitmap;",
                [id, start, len, extra @ ..],
            ) => {
                if *id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "圖片資料為空");
                }
                let data = &self.obj(*id)?.bytes;
                let Some(chunk) =
                    data.get(*start as usize..(*start as usize).saturating_add(*len as usize))
                else {
                    return self
                        .exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "圖片範圍越界");
                };
                ensure!(chunk.len() <= MAX_DATA, "圖片資料超限");
                (chunk.to_vec(), 0, extra.first().copied().unwrap_or(0))
            }
            (
                "decodeStream",
                "(Ljava/io/InputStream;)Landroid/graphics/Bitmap;"
                | "(Ljava/io/InputStream;Landroid/graphics/Rect;Landroid/graphics/BitmapFactory$Options;)Landroid/graphics/Bitmap;",
                [input, extra @ ..],
            ) => {
                if *input == 0 {
                    return Ok(0);
                }
                let options = extra.get(1).copied().unwrap_or(0);
                (
                    self.stream_image(*input, options)?,
                    extra.first().copied().unwrap_or(0),
                    options,
                )
            }
            (
                "decodeResource",
                "(Landroid/content/res/Resources;I)Landroid/graphics/Bitmap;"
                | "(Landroid/content/res/Resources;ILandroid/graphics/BitmapFactory$Options;)Landroid/graphics/Bitmap;",
                [res, item, extra @ ..],
            ) => {
                self.obj(*res)?;
                let attr = self.resource(*item)?;
                let Some(name) = attr.text.as_deref().filter(|s| s.starts_with("res/")) else {
                    return Ok(0);
                };
                (self.file(name)?, 0, extra.first().copied().unwrap_or(0))
            }
            (
                "decodeFileDescriptor",
                "(Ljava/io/FileDescriptor;Landroid/graphics/Rect;Landroid/graphics/BitmapFactory$Options;)Landroid/graphics/Bitmap;",
                [fd, pad, opt],
            ) => {
                let Some(bytes) = self.descriptor_bytes(*fd, MAX_DATA)? else {
                    return Ok(0);
                };
                (bytes, *pad, *opt)
            }
            _ => bail!("尚未支援此點陣圖來源"),
        };
        self.decode_image(&raw, pad, options)
    }
    fn decode_image(&mut self, data: &[u8], pad: u32, opt: u32) -> Result<u32> {
        ensure!(data.len() <= MAX_DATA, "圖片資料超限");
        if opt != 0 {
            for (name, sig, val) in [
                ("outWidth", "I", u32::MAX),
                ("outHeight", "I", u32::MAX),
                ("outMimeType", "Ljava/lang/String;", 0),
                ("outConfig", CONFIG, 0),
                ("outColorSpace", SPACE, 0),
            ] {
                self.put_instance_field(opt, &Member::new(OPTIONS, name, sig), val.into())?;
            }
        }
        let mut reader = ImageReader::new(Cursor::new(data)).with_guessed_format()?;
        let mime = match reader.format() {
            Some(ImageFormat::Png) => "image/png",
            Some(ImageFormat::Jpeg) => "image/jpeg",
            Some(ImageFormat::WebP) => "image/webp",
            Some(ImageFormat::Gif) => "image/gif",
            Some(ImageFormat::Bmp) => "image/bmp",
            _ => return Ok(0),
        };
        let mut limits = Limits::default();
        limits.max_image_width = Some(8192);
        limits.max_image_height = Some(8192);
        limits.max_alloc = Some(32 * 1024 * 1024);
        reader.limits(limits);
        let Ok(decoder) = reader.into_decoder() else {
            return Ok(0);
        };
        let (w, h) = decoder.dimensions();
        if w == 0
            || h == 0
            || w > 8192
            || h > 8192
            || w * h > MAX_PIXELS
            || decoder.total_bytes() > 32 * 1024 * 1024
        {
            return Ok(0);
        }
        let alpha = decoder.color_type().has_alpha();
        let flags = |key: &str| self.image_option(opt, key, "Z").map(|v| v != 0);
        let bounds = flags("inJustDecodeBounds")?;
        let mutable = flags("inMutable")?;
        let scale = flags("inScaled")?;
        let pref = self.image_option(opt, "inPreferredConfig", CONFIG)?;
        let rgb565 = pref != 0 && !alpha && self.obj(pref)?.text == "RGB_565";
        let config = self.static_field(&Member::new(
            CONFIG,
            if rgb565 { "RGB_565" } else { "ARGB_8888" },
            CONFIG,
        ))? as u32;
        let int = |key: &str| self.image_option(opt, key, "I");
        let sample = (int("inSampleSize")? as i32).max(1) as u32;
        let sample = 1u32 << sample.ilog2();
        let source = int("inDensity")?;
        let target = int("inTargetDensity")?;
        let scaled = scale && source != 0 && target != 0 && source != int("inScreenDensity")?;
        let size = |n: u32| -> Result<u32> {
            let n = u64::from((n / sample).max(1));
            Ok(if scaled {
                u32::try_from((n * target as u64 + source as u64 / 2) / source as u64)?.max(1)
            } else {
                n as u32
            })
        };
        let (width, height) = if bounds { (w, h) } else { (size(w)?, size(h)?) };
        ensure!(
            width <= 8192 && height <= 8192 && width * height <= MAX_PIXELS,
            "縮放圖片超限"
        );
        if opt != 0 {
            let ty = self.string(mime)?;
            let space = self.srgb()?;
            for (name, sig, val) in [
                ("outWidth", "I", width),
                ("outHeight", "I", height),
                ("outMimeType", "Ljava/lang/String;", ty),
                ("outConfig", CONFIG, config),
                ("outColorSpace", SPACE, space),
            ] {
                self.put_instance_field(opt, &Member::new(OPTIONS, name, sig), val.into())?;
            }
        }
        if bounds {
            return Ok(0);
        }
        let reuse = self.image_option(opt, "inBitmap", BITMAP)?;
        if reuse != 0
            && (!self.graphics.bitmaps.contains_key(&reuse) || self.obj(reuse)?.listener == 0)
        {
            return self.exception("Ljava/lang/IllegalArgumentException;", "無法重用點陣圖");
        }
        self.pixel_budget((w * h) as usize);
        if reuse == 0 {
            self.charge((width * height * 4) as usize)?;
        }
        let Ok(image) = DynamicImage::from_decoder(decoder) else {
            return Ok(0);
        };
        let image = if (width, height) == (w, h) {
            image
        } else {
            image.resize_exact(width, height, image::imageops::FilterType::Triangle)
        };
        let rgba = image.into_rgba8();
        // 解碼成功才變更原圖，以原始配置檢查容量，沿用目前的繪圖緩衝區。
        let mut pix = if reuse == 0 {
            Pixmap::new(width, height).context("點陣圖尺寸無效")?
        } else {
            self.bitmap_api(
                &Member::new(
                    BITMAP,
                    "reconfigure",
                    "(IILandroid/graphics/Bitmap$Config;)V",
                ),
                &[reuse, width, height, config],
            )?;
            self.graphics
                .bitmaps
                .remove(&reuse)
                .context("缺少原始點陣圖")?
        };
        for (dst, src) in pix.pixels_mut().iter_mut().zip(rgba.pixels()) {
            let [r, g, b, a] = src.0;
            *dst = graphics::bitmap_color(u32::from_be_bytes([a, r, g, b]), rgb565, false, alpha)
                .premultiply();
        }
        let id = if reuse != 0 {
            reuse
        } else {
            self.named(BITMAP, "")?
        };
        if mutable || reuse != 0 {
            self.obj_mut(id)?.listener = config;
            self.obj_mut(id)?.scalar = u64::from(alpha);
        }
        self.graphics.bitmap_configs.insert(id, config);
        self.graphics.densities.insert(
            id,
            if scaled {
                target
            } else if source > 0 {
                source
            } else {
                160
            },
        );
        self.graphics.bitmaps.insert(id, pix);
        if pad != 0 {
            self.rect_api(
                &Member::new("Landroid/graphics/Rect;", "set", "(IIII)V"),
                &[pad, u32::MAX, u32::MAX, u32::MAX, u32::MAX],
            )?;
        }
        Ok(id)
    }
}
