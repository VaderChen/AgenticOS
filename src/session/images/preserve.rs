//! 編輯限制在挑選模型及解讀對話後才套用，兩種引擎路徑共用同一份描述。
use super::*;

pub(super) fn valid_box([x, y, right, bottom]: [u16; 4]) -> bool {
    right <= 10000
        && bottom <= 10000
        && right.saturating_sub(x) >= 100
        && bottom.saturating_sub(y) >= 100
}

impl Job {
    pub(super) fn edit_settings(&self, instruction_edit: bool) -> Result<(String, f32)> {
        ensure!(
            !(self.keep_face || self.keep_pose) || self.source.is_some(),
            "保留人臉及姿勢需要原圖"
        );
        if let Some(area) = self.face_box {
            ensure!(
                self.keep_face && valid_box(area),
                "請開啟保留人臉並選取有效範圍"
            );
        }
        let mut prompt = self.prompt.clone();
        if self.keep_face {
            prompt.push_str(" Preserve the original person's identity, facial features, expression, skin texture and gaze. Keep the face in the same position and at the same scale.");
        }
        if self.keep_pose {
            prompt.push_str(" Keep the original pose, head angle, body proportions, arm and leg positions, hand gestures, camera viewpoint and framing unchanged.");
        }
        ensure!(prompt.len() <= 8192, "加入保留條件後圖片描述過長");
        // 指令編輯用視覺編碼器。一般圖生圖降低預設重繪強度，明確指定的值優先。
        let strength = self.strength.unwrap_or(if instruction_edit {
            0.65
        } else if self.keep_face {
            0.32
        } else if self.keep_pose {
            0.42
        } else {
            0.65
        });
        Ok((prompt, strength))
    }
}

// 座標採用輸出畫布的萬分比。框內完整保留已裁切縮放的原圖，框外窄帶平滑過渡。
pub(super) fn restore(
    generated: image::DynamicImage,
    source: &Path,
    area: [u16; 4],
) -> Result<image::DynamicImage> {
    let mut output = generated.into_rgba8();
    let original = image::open(source)?.into_rgba8();
    ensure!(
        output.dimensions() == original.dimensions(),
        "保留範圍與原圖尺寸不符"
    );
    let (w, h) = output.dimensions();
    let [x, y, right, bottom] = area.map(u32::from);
    let (x, y) = (x * w / 10000, y * h / 10000);
    let (right, bottom) = ((right * w).div_ceil(10000), (bottom * h).div_ceil(10000));
    let border = ((right - x).min(bottom - y) / 12).clamp(2, 20);
    for j in y.saturating_sub(border)..(bottom + border).min(h) {
        for i in x.saturating_sub(border)..(right + border).min(w) {
            let dx = i.abs_diff(i.clamp(x, right - 1));
            let dy = j.abs_diff(j.clamp(y, bottom - 1));
            let src = original.get_pixel(i, j);
            let dst = output.get_pixel_mut(i, j);
            if dx == 0 && dy == 0 {
                *dst = *src;
            } else {
                let t = ((dx * dx + dy * dy) as f32).sqrt().min(border as f32) / border as f32;
                let alpha = t * t * (3.0 - 2.0 * t);
                for (o, s) in dst.0.iter_mut().zip(src.0) {
                    *o = (s as f32 + (*o as f32 - s as f32) * alpha).round() as u8;
                }
            }
        }
    }
    Ok(image::DynamicImage::ImageRgba8(output))
}

// 手動框保留原本的完整矩形。自動定位以橢圓包覆五官，外緣漸變至生成畫面。
pub(super) fn restore_faces(
    generated: image::DynamicImage,
    source: &Path,
) -> Result<(image::DynamicImage, usize)> {
    let original = image::open(source)?;
    ensure!(
        generated.width() == original.width() && generated.height() == original.height(),
        "原圖與輸出尺寸不同"
    );
    let gray = if original.width().max(original.height()) > 512 {
        original.thumbnail(512, 512).into_luma8()
    } else {
        original.to_luma8()
    };
    let (w, h) = gray.dimensions();
    let faces = super::faces::locate(gray.as_raw(), w as usize, h as usize);
    if faces.is_empty() {
        return Ok((generated, 0));
    }
    let mut output = generated.into_rgba8();
    let input = original.into_rgba8();
    let sx = output.width() as f32 / w as f32;
    let sy = output.height() as f32 / h as f32;
    for face in &faces {
        let (cx, cy) = (face.x * sx, face.y * sy);
        let (rx, ry) = (face.side * sx * 0.51, face.side * sy * 0.63);
        for y in (cy - ry) as u32..((cy + ry).ceil() as u32).min(output.height()) {
            for x in (cx - rx) as u32..((cx + rx).ceil() as u32).min(output.width()) {
                let d = ((x as f32 - cx) / rx).powi(2) + ((y as f32 - cy) / ry).powi(2);
                if d >= 1.0 {
                    continue;
                }
                let src = input.get_pixel(x, y);
                let dst = output.get_pixel_mut(x, y);
                if d <= 0.64 {
                    *dst = *src;
                    continue;
                }
                let t = (d.sqrt() - 0.8) * 5.0;
                let alpha = t * t * (3.0 - 2.0 * t);
                for (o, s) in dst.0.iter_mut().zip(src.0) {
                    *o = (s as f32 + (*o as f32 - s as f32) * alpha).round() as u8;
                }
            }
        }
    }
    Ok((image::DynamicImage::ImageRgba8(output), faces.len()))
}
