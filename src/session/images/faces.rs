//! 本機正面臉部定位。使用 pico v3 固定深度的像素比較樹，僅在改圖時運作。
//! 偵測範圍以裁切後的畫布為準，不儲存臉部特徵或座標。
const MODEL: &[u8; 239632] = include_bytes!("../../../assets/pico-facefinder.bin");

fn score(gray: &[u8], stride: usize, y: usize, x: usize, side: usize) -> f32 {
    let mut sum = 0.0;
    let mut threshold = 0.0;
    let pixel = |row: u8, col: u8| {
        let pos = |center: usize, delta: u8| {
            ((center as i32 * 256 + delta as i8 as i32 * side as i32) / 256) as usize
        };
        gray[pos(y, row) * stride + pos(x, col)]
    };
    // 每棵樹含 63 組位移、64 個葉節點權重與一個提早淘汰門檻。
    for tree in MODEL[16..].chunks_exact(512) {
        let mut index = 1;
        for _ in 0..6 {
            let p = (index - 1) * 4;
            let bit = pixel(tree[p], tree[p + 1]) <= pixel(tree[p + 2], tree[p + 3]);
            index = index * 2 + usize::from(bit);
        }
        let weight = |p| f32::from_le_bytes(tree[p..p + 4].try_into().unwrap());
        sum += weight(252 + (index - 64) * 4);
        threshold = weight(508);
        if sum <= threshold {
            return 0.0;
        }
    }
    sum - threshold
}

#[derive(Clone, Copy)]
pub(super) struct Face {
    pub x: f32,
    pub y: f32,
    pub side: f32,
}

pub(super) fn locate(gray: &[u8], w: usize, h: usize) -> Vec<Face> {
    assert_eq!(gray.len(), w * h);
    let mut candidates = Vec::new();
    let mut side = 32;
    while side <= w.min(h) {
        let half = side.div_ceil(2);
        let step = (side / 16).max(2);
        for y in (half..=h - half).step_by(step) {
            for x in (half..=w - half).step_by(step) {
                let quality = score(gray, w, y, x, side);
                if quality > 0.0 {
                    candidates.push((
                        quality,
                        Face {
                            x: x as f32,
                            y: y as f32,
                            side: side as f32,
                        },
                    ));
                }
            }
        }
        side += side / 6;
    }
    candidates.sort_unstable_by(|a, b| a.0.total_cmp(&b.0));
    // 合併多個尺度重複命中的窗口，以累計信心排除孤立的誤判。
    let mut faces = Vec::new();
    while let Some((mut weight, center)) = candidates.pop() {
        let mut sum = center;
        let mut count = 1;
        candidates.retain(|&(q, f)| {
            let mean = (center.side + f.side) * 0.5;
            let intersection = (mean - (center.x - f.x).abs()).clamp(0.0, center.side.min(f.side))
                * (mean - (center.y - f.y).abs()).clamp(0.0, center.side.min(f.side));
            if intersection * 4.0 <= center.side.powi(2) + f.side.powi(2) {
                return true;
            }
            sum.x += f.x;
            sum.y += f.y;
            sum.side += f.side;
            count += 1;
            weight += q;
            false
        });
        if count >= 3 && weight >= 5.0 {
            let n = count as f32;
            faces.push(Face {
                x: sum.x / n,
                y: sum.y / n,
                side: sum.side / n,
            });
        }
    }
    faces
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn empty_background() {
        assert!(locate(&[128; 256 * 256], 256, 256).is_empty());
        assert!(locate(&[0; 32 * 23], 32, 23).is_empty());
    }
}
