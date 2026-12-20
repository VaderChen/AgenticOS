//! 局部改色由指令編輯模型決定位置。以原圖保留明暗、紋理、輪廓與未指定區域。
//! 不從整張圖的平均色猜目標，也不在沒有改色證據時替使用者選物件。
#[derive(Copy, Clone)]
pub(super) struct Tint([u8; 3]);

pub(super) fn requested(prompt: &str) -> Option<Tint> {
    let text = prompt.trim().to_lowercase();
    let mut clauses = text.split(['。', '，', ',', ';', '；', '！', '!', '\n']);
    let first = clauses.next()?.trim().trim_end_matches('.');
    // 複合創作、整體濾鏡與多色要求交給模型，不把其他編輯覆蓋回原圖。
    if first.is_empty()
        || first.chars().count() > 64
        || clauses.any(|s| {
            !s.trim().is_empty()
                && !s.trim().ends_with("保持原樣")
                && ![
                    "保留",
                    "維持",
                    "保持",
                    "不改",
                    "不要改",
                    "其他",
                    "keep ",
                    "preserve ",
                    "leave ",
                ]
                .iter()
                .any(|prefix| s.trim().starts_with(prefix))
        })
        || [
            "不改",
            "不要",
            "別改",
            "並",
            "同時",
            " and ",
            "not ",
            "整張",
            "整幅",
            "全圖",
            "滤镜",
            "濾鏡",
            "色調",
            "背景",
            "漸層",
            "渐变",
            "entire",
            "background",
            "gradient",
            "tone",
        ]
        .iter()
        .any(|s| first.contains(s))
    {
        return None;
    }
    let markers = [
        "改成", "改為", "改为", "換成", "换成", "變成", "变成", "調成", "调成", "染成", "塗成",
        "涂成", " to ",
    ];
    let (before, tail) = markers
        .iter()
        .find_map(|marker| first.rsplit_once(marker))?;
    if markers.iter().any(|s| before.contains(s)) {
        return None;
    }
    let color = tail.trim().trim_end_matches('色');
    let rgb = match color {
        "紅" | "红" | "鮮紅" | "鲜红" | "正紅" | "大紅" | "red" | "bright red" => {
            [235, 31, 45]
        }
        "橘" | "橙" | "orange" => [245, 123, 26],
        "黃" | "黄" | "yellow" => [245, 210, 35],
        "綠" | "绿" | "green" => [35, 176, 74],
        "青" | "cyan" => [22, 197, 204],
        "藍" | "蓝" | "blue" => [39, 100, 221],
        "紫" | "purple" | "violet" => [139, 60, 208],
        "粉紅" | "粉红" | "粉" | "pink" => [240, 104, 157],
        _ => return None,
    };
    Some(Tint(rgb))
}

// 在去除灰階分量的色彩平面上計算朝向目標色的變化，排除單純的曝光差異。
fn chroma(rgb: &[u8]) -> [i32; 2] {
    let [r, g, b] = [rgb[0] as i32, rgb[1] as i32, rgb[2] as i32];
    [2 * r - g - b, (g - b) * 443 / 256]
}

impl Tint {
    // 只在模型確實改到了目標色時回傳局部改色結果。失敗時保留引擎原始輸出供檢查。
    pub(super) fn apply(self, src: &[u8], output: &mut [u8], width: usize) -> bool {
        if width == 0
            || width > src.len() / 4
            || src.len() != output.len()
            || src.len() % (4 * width) != 0
        {
            return false;
        }
        let height = src.len() / (4 * width);
        let [a, b] = chroma(&self.0);
        let length = ((a * a + b * b) as f32).sqrt() as i32;
        let mut mask = Vec::with_capacity(width * height);
        let mut changed = 0;
        let mut brightness = 0u64;
        for (old, new) in src.chunks_exact(4).zip(output.chunks_exact(4)) {
            let [x, y] = chroma(new);
            let [u, v] = chroma(old);
            let projection = (a * x + b * y) / length;
            let gain = projection - (a * u + b * v) / length;
            let offset = (a * y - b * x).abs() / length;
            let mask_pixel = old[3] > 0
                && new[3] > 0
                && gain >= 72
                && projection >= 112
                && offset * 4 < projection * 3;
            mask.push(u8::from(mask_pixel));
            if mask_pixel {
                changed += 1;
                brightness += (old[0] as u64 * 77 + old[1] as u64 * 150 + old[2] as u64 * 29) / 256;
            }
        }
        if changed < (width * height / 800).max(8) || changed * 10 > width * height * 9 {
            return false;
        }
        // 以原圖顏色和空間鄰近度修正模型的位置偏差。限制在邊界附近運算。
        // 深色材質用局部平均亮度調整明暗，避免黑色物件改色後仍然全黑。
        let average = brightness as f32 / (changed as f32 * 255.0);
        let lift = (0.68 - average).max(0.0);
        let radius = (width.min(height) / 40).clamp(2, 14);
        let mut sums = vec![0u32; (width + 1) * (height + 1)];
        for y in 0..height {
            let mut row = 0;
            for x in 0..width {
                row += mask[y * width + x] as u32;
                sums[(y + 1) * (width + 1) + x + 1] = sums[y * (width + 1) + x + 1] + row;
            }
        }
        // 統計遮罩內部的亮度和冷暖分布，拒絕邊界外色彩差異大的背景。
        let mut tones = [[0usize; 64]; 32];
        let tint = |p: &[u8]| (255 + p[0] as usize - p[2] as usize) / 8;
        let mut samples = 0;
        let light =
            |p: &[u8]| (p[0] as usize * 77 + p[1] as usize * 150 + p[2] as usize * 29) / 256;
        let density = |x: usize, y: usize| {
            let (x0, x1) = (x.saturating_sub(radius), (x + radius + 1).min(width));
            let (y0, y1) = (y.saturating_sub(radius), (y + radius + 1).min(height));
            let sum = sums[y1 * (width + 1) + x1] + sums[y0 * (width + 1) + x0]
                - sums[y1 * (width + 1) + x0]
                - sums[y0 * (width + 1) + x1];
            (x0, x1, y0, y1, sum, ((x1 - x0) * (y1 - y0)) as u32)
        };
        for (i, old) in src.chunks_exact(4).enumerate() {
            let (_, _, _, _, sum, area) = density(i % width, i / width);
            if sum == area {
                tones[light(old) / 8][tint(old)] += 1;
                samples += 1;
            }
        }
        let mut painted = 0;
        let mut coverage = vec![0u8; width * height];
        for (i, old) in src.chunks_exact(4).enumerate() {
            let (x, y) = (i % width, i / width);
            let (x0, x1, y0, y1, sum, area) = density(x, y);
            if sum * 12 < area || old[3] == 0 || old == &output[i * 4..i * 4 + 4] {
                continue;
            }
            if sum == area {
                coverage[i] = 255;
                painted += 1;
                continue;
            }
            let tone = light(old) / 8;
            let hue = tint(old);
            let adjacent = tones[tone.saturating_sub(6)..=(tone + 6).min(31)]
                .iter()
                .map(|row| {
                    row[hue.saturating_sub(1)..=(hue + 1).min(63)]
                        .iter()
                        .sum::<usize>()
                })
                .sum::<usize>();
            if samples > 256 && adjacent * 68 < samples {
                continue;
            }
            let alpha = {
                let mut yes = 0;
                let mut all = 0;
                for j in y0..y1 {
                    for k in x0..x1 {
                        let at = j * width + k;
                        let pixel = &src[at * 4..][..3];
                        let distance = old[0].abs_diff(pixel[0]) as u32
                            + old[1].abs_diff(pixel[1]) as u32
                            + old[2].abs_diff(pixel[2]) as u32;
                        let weight = 72u32.saturating_sub(distance);
                        all += weight;
                        yes += weight * mask[at] as u32;
                    }
                }
                if yes < 220 {
                    0.0
                } else {
                    ((yes as f32 / all as f32 - 0.26) / 0.39).clamp(0.0, 1.0)
                }
            };
            coverage[i] = (alpha * 255.0).round() as u8;
            painted += usize::from(alpha > 0.5);
        }
        if painted < (width * height / 800).max(8) {
            return false;
        }
        // 用原圖的亮度引導邊緣平滑，再將色彩套回原圖。已還原的臉部保持原值。
        for (i, (old, new)) in src
            .chunks_exact(4)
            .zip(output.chunks_exact_mut(4))
            .enumerate()
        {
            if old == new {
                continue;
            }
            if old[3] == 0 {
                new.copy_from_slice(old);
                continue;
            }
            let (x, y) = (i % width, i / width);
            let mut alpha = coverage[i];
            let (_, _, _, _, sum, area) = density(x, y);
            if sum != 0 && sum != area {
                let mut total = 0;
                let mut weights = 0;
                let edge = (radius * 3 / 5).max(2);
                for j in y.saturating_sub(edge)..=(y + edge).min(height - 1) {
                    for k in x.saturating_sub(edge)..=(x + edge).min(width - 1) {
                        let at = j * width + k;
                        let diff = light(old).abs_diff(light(&src[at * 4..]));
                        let weight = 58usize.saturating_sub(diff);
                        total += coverage[at] as usize * weight;
                        weights += weight;
                    }
                }
                alpha = ((total as f32 / weights as f32 - 80.0) * 2.38).clamp(0.0, 255.0) as u8;
            }
            new.copy_from_slice(old);
            if alpha == 0 {
                continue;
            }
            let alpha = alpha as f32 / 255.0;
            let light =
                (old[0] as f32 * 0.299 + old[1] as f32 * 0.587 + old[2] as f32 * 0.114) / 255.0;
            for k in 0..3 {
                let pigment = self.0[k] as f32;
                let intensity = (light + lift * (1.0 - light)).min(0.84) / 0.84;
                let value = pigment * intensity * intensity
                    + (255.0 - pigment) * (light - 0.84).max(0.0) * 2.4;
                new[k] = (old[k] as f32 + (value - old[k] as f32) * alpha).round() as u8;
            }
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn single_color_only() {
        for text in [
            "改成紅色",
            "只把外套改成鮮紅色，保留臉部、姿勢和背景。",
            "Change the bag to blue, keep everything else.",
        ] {
            assert!(requested(text).is_some(), "{text}");
        }
        for text in [
            "穿紅色衣服的人",
            "不要改成紅色",
            "改成藍色，再換背景",
            "全圖改成紅色",
            "改成藍色漸層",
            "改成紅色並把鞋換成藍色",
        ] {
            assert!(requested(text).is_none(), "{text}");
        }
    }

    #[test]
    fn rejects_noise_and_global_changes_without_overwriting() {
        let tint = requested("把車改成紅色").unwrap();
        let src = [160, 160, 160, 255].repeat(1024);
        for pixel in [
            [168, 168, 168, 255],
            [30, 180, 210, 255],
            [241, 21, 20, 255],
        ] {
            let mut candidate = pixel.repeat(1024);
            candidate[..4].copy_from_slice(&[251, 15, 20, 255]);
            let copy = candidate.clone();
            assert!(!tint.apply(&src, &mut candidate, 32));
            assert_eq!(candidate, copy);
        }
    }

    #[test]
    fn dark_material_and_alpha() {
        let mut src = [8, 8, 8, 255].repeat(32 * 32);
        let mut out = src.clone();
        for y in 6..26 {
            for x in 6..26 {
                let i = (y * 32 + x) * 4;
                out[i..i + 4].copy_from_slice(&[200, 30, 25, 255]);
            }
        }
        let i = (16 * 32 + 16) * 4;
        src[i + 3] = 0;
        assert!(
            requested("只把車改成紅色")
                .unwrap()
                .apply(&src, &mut out, 32)
        );
        assert_eq!(&src[i..i + 4], &out[i..i + 4]);
        assert!(out[i + 4] > 90 && out[i + 5] < 40);
    }

    #[test]
    fn local_color_keeps_source_detail_and_protected_pixels() {
        let mut src = [35, 46, 43, 255].repeat(64 * 64);
        let mut out = [45, 36, 33, 255].repeat(64 * 64);
        let index = |x: usize, y: usize| 4 * (y * 64 + x);
        for y in 20..44 {
            for x in 20..44 {
                let i = index(x, y);
                let gray = if x < 32 { 120 } else { 204 };
                src[i..i + 4].copy_from_slice(&[gray, gray, gray, 255]);
                if x != 30 {
                    out[i..i + 4].copy_from_slice(&[32, 75, 238, 255]);
                } else {
                    out[i..i + 4].copy_from_slice(&src[i..i + 4]);
                }
            }
        }
        assert!(
            requested("把物件改為藍色")
                .unwrap()
                .apply(&src, &mut out, 64)
        );
        assert!(out[index(24, 31) + 2] > out[index(24, 31)]);
        assert!(out[index(24, 31) + 2] < out[index(37, 31) + 2]);
        for i in (0..src.len()).step_by(4) {
            if src[i] == 35 || (i / 4) % 64 == 30 {
                assert_eq!(&src[i..i + 4], &out[i..i + 4]);
            }
        }
    }
}
