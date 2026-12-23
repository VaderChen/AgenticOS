//! 依 Android 捲動距離、目前位置與可視範圍計算捲軸，允許 DEX 覆寫量測。
use super::*;
const VIEW: &str = "Landroid/view/View;";
const TYPES: [&str; 2] = [
    "Landroid/widget/HorizontalScrollView;",
    "Landroid/widget/ScrollView;",
];
impl App {
    pub(super) fn scroll_measure(&mut self, id: u32, name: &str) -> Result<u32> {
        let axis = usize::from(name.contains("Vertical"));
        let v = self.obj(id)?;
        let visible = v.layout_rect.unwrap_or(v.bounds)[axis + 2];
        if name.ends_with("Offset") {
            return Ok((v.scroll[axis] as i32).max(0) as u32);
        }
        let child = v.children.first().copied();
        if name.ends_with("Range")
            && let Some(child) = child
            && self.is_type(id, TYPES[axis])?
        {
            let child = self.obj(child)?;
            return Ok(visible
                .max(child.layout_rect.unwrap_or(child.bounds)[axis + 2])
                .max(child.measured.map_or(0, |size| size[axis] & 0xffffff)));
        }
        Ok(visible)
    }
    fn scroll_values(&mut self, id: u32, axis: usize) -> Result<[i64; 3]> {
        let mut values = [0; 3];
        let direction = ["Horizontal", "Vertical"][axis];
        for (i, suffix) in ["Range", "Extent", "Offset"].iter().enumerate() {
            let key = Member::new(VIEW, &format!("compute{direction}Scroll{suffix}"), "()I");
            values[i] = i64::from(self.invoke(&key, &[id], 0x6e)? as i32);
        }
        Ok(values)
    }
    pub(super) fn can_scroll(&mut self, id: u32, axis: usize, direction: i32) -> Result<u32> {
        let [range, extent, pos] = self.scroll_values(id, axis)?;
        Ok((range > extent
            && if direction < 0 {
                pos > 0
            } else {
                pos < range - extent - 1
            }) as u32)
    }
    pub(super) fn scroll_thumbs(
        &mut self,
        id: u32,
        bounds: [u32; 4],
    ) -> Result<Vec<([u32; 4], u32)>> {
        let mut thumbs = vec![];
        let v = self.obj(id)?;
        let mut bounds = bounds;
        if v.scrollbar_style & 0x02000000 == 0 {
            let padding = self.resolved_padding(id)?;
            for a in 0..2 {
                bounds[a] = bounds[a].wrapping_add(padding[a]);
                bounds[a + 2] = bounds[a + 2]
                    .saturating_sub(padding[a])
                    .saturating_sub(padding[a + 2]);
            }
        }
        let now = std::time::Instant::now();
        let alpha = if v.fixed_scrollbars {
            1.0
        } else if let Some(start) = v.scrollbar_fade {
            let a = 1. - now.saturating_duration_since(start).as_secs_f32() / 0.25;
            if a <= 0. {
                self.view_mut(id)?.scrollbar_fade = None;
                return Ok(thumbs);
            }
            if now < start {
                self.frames.redraw = Some(self.frames.redraw.map_or(start, |old| old.min(start)));
            } else {
                self.invalidate_frame();
            }
            a
        } else {
            return Ok(thumbs);
        };
        for (axis, op) in ["isHorizontalScrollBarEnabled", "isVerticalScrollBarEnabled"]
            .iter()
            .enumerate()
        {
            if self.invoke(&Member::new(VIEW, op, "()Z"), &[id], 0x6e)? == 0 {
                continue;
            }
            let [range, extent, pos] = self.scroll_values(id, axis)?;
            if range <= extent || extent <= 0 {
                continue;
            }
            let track = i64::from(bounds[axis + 2]);
            let span = (track * extent / range).max(6).min(track);
            let offset = pos.clamp(0, range - extent) * (track - span) / (range - extent);
            let other = 1 - axis;
            let mut rect = bounds;
            rect[axis] = rect[axis].wrapping_add(offset as u32);
            rect[axis + 2] = span as u32;
            rect[other] = rect[other].wrapping_add(rect[other + 2].saturating_sub(3));
            rect[other + 2] = rect[other + 2].min(3);
            thumbs.push((rect, ((alpha * 124.) as u32) << 24 | 0x555555));
        }
        Ok(thumbs)
    }
}
