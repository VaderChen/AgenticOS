//! Android 檢視在上限與固定尺寸下的內容量測。沿用 APK 的虛擬 measure 與 onMeasure。
//! 容器只把內距、邊距及已分配空間扣一次，量測狀態不計入像素。
use super::*;
use layout_params::{BASE, LINEAR, MARGIN};
const VIEW: &str = "Landroid/view/View;";
const EXACT: u32 = 0x4000_0000;
const MAX: u32 = 0x8000_0000;
const MASK: u32 = 0x00ff_ffff;
fn resolve(spec: u32, want: u32, state: bool) -> u32 {
    let size = spec & 0x3fff_ffff;
    match spec & 0xc000_0000 {
        EXACT => size,
        MAX if size < want => size | if state { 1 << 24 } else { 0 },
        _ => want.min(MASK),
    }
}
#[derive(Clone, Copy)]
struct Child {
    id: u32,
    dims: [i32; 2],
    margin: [i64; 2],
    weight: f32,
}
pub(super) fn text_scale(unit: u32) -> f32 {
    match unit {
        0..=2 => 1.,
        3 => 160. / 72.,
        4 => 160.,
        5 => 160. / 25.4,
        _ => 0.,
    }
}
#[derive(Debug, PartialEq)]
pub(super) struct AutoSize {
    sizes: Vec<u32>,
    step: u32,
}
impl App {
    pub(super) fn auto_size_api(&mut self, id: u32, m: &Member, args: &[u32]) -> Result<u32> {
        let old = self.obj(id)?.auto_size.clone();
        let sizes = old.as_ref().map_or(&[][..], |v| &v.sizes[..]);
        let next = match (m.name.as_str(), m.sig.as_str(), args) {
            ("getAutoSizeTextType", "()I", []) => return Ok(old.is_some().into()),
            ("getAutoSizeMaxTextSize", "()I", []) => {
                return Ok(sizes.last().copied().unwrap_or(u32::MAX));
            }
            ("getAutoSizeMinTextSize", "()I", []) => {
                return Ok(sizes.first().copied().unwrap_or(u32::MAX));
            }
            ("getAutoSizeStepGranularity", "()I", []) => {
                return Ok(old.as_ref().map_or(u32::MAX, |v| v.step));
            }
            ("getAutoSizeTextAvailableSizes", "()[I", []) => {
                let array = self.array("[I", sizes.len())?;
                self.obj_mut(array)?.items.copy_from_slice(sizes);
                return Ok(array);
            }
            ("setAutoSizeTextTypeWithDefaults", "(I)V", [0]) => None,
            ("setAutoSizeTextTypeWithDefaults", "(I)V", [1]) => Some(AutoSize {
                sizes: (12..=112).collect(),
                step: 1,
            }),
            ("setAutoSizeTextTypeUniformWithConfiguration", "(IIII)V", [min, max, step, unit]) => {
                let scale = text_scale(*unit);
                if (*min as i32) <= 0
                    || (*max as i32) <= (*min as i32)
                    || (*step as i32) <= 0
                    || scale == 0.
                {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "字級範圍或間隔無效");
                }
                let count = (*max - *min) / *step + 1;
                ensure!(count <= 16384, "自動字級數量過多");
                let mut sizes = (0..count)
                    .map(|i| {
                        (((*min + i * *step) as f32 * scale).round() as u32).min(i32::MAX as u32)
                    })
                    .collect::<Vec<_>>();
                sizes.dedup();
                Some(AutoSize {
                    sizes,
                    step: (*step as f32 * scale).round() as u32,
                })
            }
            ("setAutoSizeTextTypeUniformWithPresetSizes", "([II)V", [array, unit]) => {
                if *array == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字級陣列");
                }
                let input = &self.obj(*array)?.items;
                ensure!(input.len() <= 16384, "候選字級過多");
                if input.is_empty() {
                    None
                } else {
                    let scale = text_scale(*unit);
                    let mut sizes = input
                        .iter()
                        .map(|&v| ((v as i32 as f32 * scale).round() as i32).max(0) as u32)
                        .filter(|&v| v > 0)
                        .collect::<Vec<_>>();
                    sizes.sort_unstable();
                    sizes.dedup();
                    if sizes.is_empty() {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "沒有有效的候選字級",
                        );
                    }
                    Some(AutoSize {
                        sizes,
                        step: u32::MAX,
                    })
                }
            }
            _ => {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "不支援的自動字級模式",
                );
            }
        };
        if old.as_deref() == next.as_ref() {
            return Ok(0);
        }
        if let Some(info) = &next {
            self.charge(size_of::<AutoSize>() + info.sizes.len() * 4)?;
        }
        let view = self.view_mut(id)?;
        view.auto_size = next.map(std::sync::Arc::new);
        view.layout_requested = true;
        self.layout_dirty = true;
        self.invalidate_frame();
        Ok(0)
    }
    fn child_requirements(&self, id: u32) -> Result<Child> {
        let p = self.obj(id)?.layout_params;
        let fields = if p == 0 {
            None
        } else {
            Some(&self.obj(p)?.fields)
        };
        let value = |owner, name, ty, default| {
            fields
                .and_then(|f| f.get(&Member::new(owner, name, ty)))
                .map(|&v| v as i32)
                .unwrap_or(default)
        };
        let weight = f32::from_bits(value(LINEAR, "weight", "F", 0) as u32);
        let margin =
            |a, b| i64::from(value(MARGIN, a, "I", 0)) + i64::from(value(MARGIN, b, "I", 0));
        Ok(Child {
            id,
            dims: [
                value(BASE, "width", "I", -2),
                value(BASE, "height", "I", -2),
            ],
            margin: [
                margin("leftMargin", "rightMargin"),
                margin("topMargin", "bottomMargin"),
            ],
            weight: if weight.is_finite() && weight > 0. {
                weight
            } else {
                0.
            },
        })
    }
    fn view_limit(&self, id: u32, key: &str, default: u32) -> Result<u32> {
        Ok(self
            .obj(id)?
            .fields
            .get(&Member::new(VIEW, key, "I"))
            .map(|&v| (v as i32).max(0) as u32)
            .unwrap_or(default))
    }
    pub(super) fn text_line_height(&mut self, paint: u32) -> Result<u32> {
        let line = self
            .brush_api(
                &Member::new(
                    graphics::PAINT,
                    "getFontMetricsInt",
                    "(Landroid/graphics/Paint$FontMetricsInt;)I",
                ),
                &[paint, 0],
            )?
            .max(1);
        Ok(line)
    }
    pub(super) fn line_step(&self, id: u32, line: u32) -> Result<u32> {
        let (add, mult) = self.obj(id)?.line_spacing.unwrap_or((0., 1.));
        Ok(line
            .saturating_add_signed(((line as f32) * (mult - 1.) + add).round() as i32)
            .max(1))
    }
    fn text_content_size(&mut self, id: u32, specs: [u32; 2], pad: [u32; 2]) -> Result<[u32; 2]> {
        if let Some(config) = self.obj(id)?.auto_size.clone() {
            let paint = self.view_paint(id)?;
            let key = Member::new(graphics::PAINT, "setTextSize", "(F)V");
            // 最小字級為保底值，二分搜尋能容納全部文字的最大字級。
            let (mut lo, mut hi) = (0, config.sizes.len());
            while hi - lo > 1 {
                let mid = (lo + hi) / 2;
                self.brush_api(&key, &[paint, (config.sizes[mid] as f32).to_bits()])?;
                if self.measure_text_at_size(id, specs, pad)?.1 {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            self.brush_api(&key, &[paint, (config.sizes[lo] as f32).to_bits()])?;
        }
        Ok(self.measure_text_at_size(id, specs, pad)?.0)
    }
    fn measure_text_at_size(
        &mut self,
        id: u32,
        specs: [u32; 2],
        mut pad: [u32; 2],
    ) -> Result<([u32; 2], bool)> {
        let paint = self.view_paint(id)?;
        let font = self.font_bytes(paint);
        let (width, _) = self.line_measure(paint, font.as_deref())?;
        let line = self.text_line_height(paint)?;
        let v = self.obj(id)?;
        let single = v
            .fields
            .get(&Member::new("Landroid/widget/TextView;", "singleLine", "Z"))
            .copied()
            == Some(1);
        let icons = v.icons;
        for i in 0..4 {
            if icons.drawables[i] != 0 {
                let axis = i % 2;
                pad[axis] = pad[axis]
                    .saturating_add(icons.sizes[i][axis])
                    .saturating_add_signed(icons.gap);
            }
        }
        let max_width = self.view_limit(id, "MaxWidth", i32::MAX as u32)?;
        let max_height = self.view_limit(id, "MaxHeight", i32::MAX as u32)?;
        let outer = match specs[0] >> 30 {
            0 => max_width,
            1 => specs[0] & 0x3fff_ffff,
            _ => (specs[0] & 0x3fff_ffff).min(max_width),
        };
        let avail = outer.saturating_sub(pad[0]);
        let mut widest = 0f32;
        let mut lines = 0u32;
        ensure!(v.text.len() <= 1024 * 1024, "文字檢視量測過大");
        for part in v.text.split('\n') {
            let n = width(part).max(0.);
            if single {
                widest += n;
            } else {
                widest = widest.max(n);
            }
            let count = if single || v.horizontal_text || avail == 0 {
                1
            } else {
                (n / avail as f32).ceil() as u32
            };
            lines = lines.saturating_add(count.max(1));
        }
        let text_lines = lines;
        lines = if single {
            1
        } else {
            lines
                .min(self.view_limit(id, "MaxLines", u32::MAX)?)
                .max(self.view_limit(id, "MinLines", 0)?)
        };
        let w = (widest.ceil() as u32)
            .max(icons.sizes[1][0])
            .max(icons.sizes[3][0]);
        let [top, bottom] = self.font_padding(id, paint)?;
        // 只在兩行之間套用額外間距，最後一行維持字型高度。
        let h = lines
            .saturating_sub(1)
            .saturating_mul(self.line_step(id, line)?)
            .saturating_add(if lines == 0 {
                0
            } else {
                line.saturating_add(top).saturating_add(bottom)
            })
            .max(icons.sizes[0][1])
            .max(icons.sizes[2][1]);
        let height = if specs[1] >> 30 == 0 {
            max_height
        } else {
            (specs[1] & 0x3fff_ffff).min(max_height)
        };
        let fits = h.saturating_add(pad[1]) <= height
            && if single || lines == 1 {
                (v.horizontal_text || widest <= avail as f32) && (single || text_lines <= lines)
            } else {
                avail > 0 && text_lines <= lines
            };
        Ok((
            [
                w.saturating_add(pad[0])
                    .min(max_width)
                    .max(self.view_limit(id, "MinWidth", 0)?),
                h.saturating_add(pad[1])
                    .min(max_height)
                    .max(self.view_limit(id, "MinHeight", 0)?),
            ],
            fits,
        ))
    }
    // 量測與排版使用相同的權重分配。固定大小及有號邊距優先，剩餘空間逐一分配以保留尾差。
    pub(super) fn weighted_spans(
        &self,
        ids: &[u32],
        axis: usize,
        extent: u32,
        padding: [u32; 4],
        rtl: bool,
    ) -> Result<Option<Vec<[u32; 2]>>> {
        let mut rows = Vec::with_capacity(ids.len());
        let mut total = 0f64;
        let mut free = i64::from(extent) - i64::from(padding[axis]) - i64::from(padding[axis + 2]);
        let reverse = axis == 0 && rtl;
        let mut unmeasured = Vec::new();
        let mut specified = false;
        let mut missing_wrap = false;
        for &id in ids {
            let req = self.child_requirements(id)?;
            let view = self.obj(id)?;
            // 尚未量測的彈性子項才分配剩餘空間。固定尺寸（包括 0dp 的
            // 分隔線）與已量測為零的 WRAP_CONTENT 不可被平均撐開。
            if req.dims[axis] < 0 && view.measured.is_none() {
                unmeasured.push(rows.len());
            }
            if req.dims[axis] == -2 && view.measured.is_none_or(|m| m[axis] & MASK == 0) {
                // WRAP_CONTENT 的互動元件有時尚未取得圖示尺寸，不能先將
                // 整個可點擊範圍分配給同列的權重子項。
                if view.click.is_some() || view.touch != 0 {
                    return Ok(None);
                }
                missing_wrap = true;
            }
            // 沒有指定任何固定長度或權重時，保留容器原有的空間分配，
            // 避免尚無 intrinsic size 的圖示依照暫時量到的零寬度消失。
            specified |= view.layout_params != 0 && req.dims[axis] >= 0;
            let size = if req.dims[axis] >= 0 {
                i64::from(req.dims[axis])
            } else {
                i64::from(view.measured.map_or(0, |m| m[axis] & MASK))
            };
            let near = if view.layout_params == 0 {
                0
            } else {
                let name = if axis == 1 {
                    "topMargin"
                } else if reverse {
                    "rightMargin"
                } else {
                    "leftMargin"
                };
                self.obj(view.layout_params)?
                    .fields
                    .get(&Member::new(MARGIN, name, "I"))
                    .map_or(0, |&n| n as i32 as i64)
            };
            let weight = f64::from(req.weight);
            free -= size + req.margin[axis];
            rows.push((size, weight, near, req.margin[axis]));
            total += weight;
        }
        if total == 0. {
            if !specified {
                return Ok(None);
            }
            total = unmeasured.len() as f64;
            for i in unmeasured {
                rows[i].1 = 1.;
            }
        } else if missing_wrap {
            return Ok(None);
        }
        let mut cursor = i64::from(if reverse { padding[2] } else { padding[axis] });
        let mut result = Vec::with_capacity(rows.len());
        for (base, weight, near, margin) in rows {
            let extra = if weight == 0. {
                0
            } else if total <= weight {
                free
            } else {
                (weight / total * free as f64) as i64
            };
            free -= extra;
            total -= weight;
            let size = (base + extra).max(0);
            let pos = if reverse {
                i64::from(extent) - cursor - near - size
            } else {
                cursor + near
            };
            ensure!(size <= 16384 && pos.abs() <= 16384, "線性配置超限");
            result.push([pos as u32, size as u32]);
            cursor += size + margin;
        }
        Ok(Some(result))
    }
    fn measure_group(
        &mut self,
        id: u32,
        specs: [u32; 2],
        pad: [u32; 2],
        axis: Option<usize>,
    ) -> Result<[u32; 2]> {
        let ids = self.obj(id)?.children.clone();
        ensure!(
            ids.len() <= 4096 && self.platform_depth < 48,
            "量測階層過深或檢視過多"
        );
        let measure = Member::new(VIEW, "measure", "(II)V");
        let mut rows = Vec::new();
        let mut total = [0i64; 2];
        let mut weights = 0f64;
        for child in ids {
            let v = self.obj(child)?;
            if v.hidden && !v.invisible {
                continue;
            }
            let mut row = self.child_requirements(child)?;
            if v.layout_params == 0 {
                row.dims = match axis {
                    None => [-1, -1],
                    Some(1) => [-1, -2],
                    _ => [-2, -2],
                };
            }
            weights += f64::from(row.weight);
            let mut cs = [0; 2];
            for j in 0..2 {
                let dim = if axis == Some(j)
                    && row.weight > 0.
                    && row.dims[j] == 0
                    && specs[j] >> 30 != 1
                {
                    -2
                } else {
                    row.dims[j]
                };
                let used = if axis == Some(j) && weights == 0. {
                    total[j]
                } else {
                    0
                };
                let inset =
                    (i64::from(pad[j]) + row.margin[j] + used).clamp(-0x3fff_ffff, 0x3fff_ffff);
                cs[j] = self.child_spec(specs[j], inset as u32, dim as u32);
            }
            let mut size = [0; 2];
            let deferred =
                axis.is_some_and(|a| specs[a] >> 30 == 1 && row.dims[a] == 0 && row.weight > 0.);
            if !deferred {
                self.invoke(&measure, &[child, cs[0], cs[1]], 0x6e)?;
                size = self
                    .obj(child)?
                    .measured
                    .context("缺少子檢視尺寸")?
                    .map(|v| v & MASK);
            }
            for j in 0..2 {
                let space = (i64::from(size[j]) + row.margin[j]).max(0);
                total[j] = if axis == Some(j) {
                    total[j] + space
                } else {
                    total[j].max(space)
                };
            }
            rows.push((row, cs, size));
        }
        if let Some(a) = axis
            && weights > 0.
        {
            let mut free = match specs[a] >> 30 {
                1 => i64::from((specs[a] & 0x3fff_ffff).saturating_sub(pad[a])) - total[a],
                2 => (i64::from((specs[a] & 0x3fff_ffff).saturating_sub(pad[a])) - total[a]).min(0),
                _ => 0,
            };
            total = [0; 2];
            for (row, mut cs, mut size) in rows {
                if row.weight > 0. && (free != 0 || row.dims[a] == 0 && specs[a] >> 30 == 1) {
                    let weight = f64::from(row.weight);
                    let share = if weights <= weight {
                        free
                    } else {
                        (free as f64 * weight / weights) as i64
                    };
                    free -= share;
                    weights -= weight;
                    cs[a] = EXACT | (i64::from(size[a]) + share).clamp(0, i64::from(MASK)) as u32;
                    self.invoke(&measure, &[row.id, cs[0], cs[1]], 0x6e)?;
                    size = self
                        .obj(row.id)?
                        .measured
                        .context("缺少分配後尺寸")?
                        .map(|v| v & MASK);
                }
                for j in 0..2 {
                    let space = (i64::from(size[j]) + row.margin[j]).max(0);
                    total[j] = if a == j {
                        total[j] + space
                    } else {
                        total[j].max(space)
                    };
                }
            }
        }
        Ok(std::array::from_fn(|i| {
            pad[i].saturating_add(total[i].min(i64::from(MASK)) as u32)
        }))
    }
    pub(super) fn measure_widget(&mut self, id: u32, specs: [u32; 2]) -> Result<[u32; 2]> {
        let size = specs.map(|s| s & 0x3fff_ffff);
        let frame = self.is_type(id, "Landroid/widget/FrameLayout;")?;
        let linear = self.is_type(id, "Landroid/widget/LinearLayout;")?;
        let text = self.is_type(id, "Landroid/widget/TextView;")?;
        let space = self.is_type(id, "Landroid/widget/Space;")?;
        let image = self.is_type(id, "Landroid/widget/ImageView;")?;
        let minimum = [
            self.view_limit(id, "MinimumWidth", 0)?,
            self.view_limit(id, "MinimumHeight", 0)?,
        ];
        if !(frame || linear || text || space || image) {
            return Ok(std::array::from_fn(|i| {
                if specs[i] >> 30 == 0 {
                    minimum[i]
                } else {
                    size[i]
                }
            }));
        }
        // 固定尺寸仍須讓 TextView 依新空間重選字級。
        if specs.iter().all(|s| s >> 30 == 1)
            && !(frame || linear)
            && self.obj(id)?.auto_size.is_none()
        {
            return Ok(size);
        }
        let [l, t, r, b] = self.resolved_padding(id)?;
        let pad = [l.saturating_add(r), t.saturating_add(b)];
        let want = if text {
            self.text_content_size(id, specs, pad)?
        } else if image {
            let drawable = self.obj(id)?.image_object;
            let mut out = pad;
            if drawable != 0 {
                for (i, key) in ["getIntrinsicWidth", "getIntrinsicHeight"]
                    .iter()
                    .enumerate()
                {
                    let dim = self.invoke(
                        &Member::new("Landroid/graphics/drawable/Drawable;", key, "()I"),
                        &[drawable],
                        0x6e,
                    )? as i32;
                    out[i] = out[i].saturating_add(dim.max(0) as u32);
                }
            }
            out
        } else if space {
            [0, 0]
        } else {
            let axis = linear.then_some(usize::from(!self.obj(id)?.horizontal));
            // 捲動方向先依內容量測，fillViewport 再依解析後的可視尺寸補量。
            let mut child_specs = specs;
            if frame && self.is_type(id, "Landroid/widget/HorizontalScrollView;")? {
                child_specs[0] = size[0];
            }
            if frame && self.is_type(id, "Landroid/widget/ScrollView;")? {
                child_specs[1] = size[1];
            }
            self.measure_group(id, child_specs, pad, axis)?
        };
        Ok(std::array::from_fn(|i| {
            resolve(specs[i], want[i].max(minimum[i]), frame || linear)
        }))
    }

    pub(super) fn wraps_content(&self, child: u32) -> Result<bool> {
        Ok(self.obj(child)?.layout_params != 0
            && self.child_requirements(child)?.dims.contains(&-2))
    }

    pub(super) fn measure_wrapped(
        &mut self,
        parent: u32,
        child: u32,
        w: u32,
        h: u32,
    ) -> Result<()> {
        if !self.wraps_content(child)? {
            return Ok(());
        }
        self.measure_child(parent, child, [w | EXACT, h | EXACT], Some([0; 2]))
    }
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_linear_dims() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let mut views = Vec::new();
    for height in [48i32, 0, -2] {
        let view = app.named(VIEW, "")?;
        let params = app.named(LINEAR, "")?;
        app.layout_params_init(
            &Member::new(LINEAR, "<init>", "(II)V"),
            &[params, u32::MAX, height as u32],
        )?;
        app.view_mut(view)?.layout_params = params;
        views.push(view);
    }
    assert_eq!(
        app.weighted_spans(&views, 1, 72, [0; 4], false)?.unwrap(),
        [[0, 48], [48, 0], [48, 24]]
    );
    app.view_mut(views[2])?.measured = Some([100, 0]);
    assert_eq!(
        app.weighted_spans(&views, 1, 72, [0; 4], false)?.unwrap(),
        [[0, 48], [48, 0], [48, 0]]
    );
    Ok(())
}
