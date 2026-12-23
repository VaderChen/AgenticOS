//! Android 與 Java 的主機實作。僅支援明列的操作，未支援的服務直接回報。
use super::*;
use rand::{Rng, RngCore};

const ENVIRONMENT: [(&str, &str); 2] = [("ANDROID_ROOT", "/system"), ("ANDROID_DATA", "/data")];
const PROPERTIES: &str = "Ljava/util/Properties;";
impl App {
    // 每個 APK 只建立一份屬性表。逐筆操作和 getProperties 共用內容，不讀取主機的環境變數。
    fn property_table(&mut self) -> Result<u32> {
        if self.system_properties == 0 {
            let id = self.named(PROPERTIES, "")?;
            let cache = self.data_dir("getCacheDir")?;
            let tmp = self.obj(cache)?.text.clone();
            let locale = self.locale.clone();
            let defaults = [
                ("file.separator", "/"),
                ("path.separator", ":"),
                ("line.separator", "\n"),
                ("file.encoding", "UTF-8"),
                ("os.arch", env::consts::ARCH),
                ("os.name", "AgenticOS"),
                ("java.io.tmpdir", tmp.as_str()),
                ("user.language", locale.language.as_str()),
                ("user.country", locale.country.as_str()),
            ];
            self.charge(8 * defaults.len())?;
            for (key, value) in defaults {
                let pair = [self.string(key)?, self.string(value)?];
                self.obj_mut(id)?.items.extend(pair);
            }
            self.system_properties = id;
        }
        Ok(self.system_properties)
    }
    fn read_property(&mut self, table: u32, key: u32) -> Result<u32> {
        if key == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少屬性鍵");
        }
        let Some(i) = self.key_position(table, key, 2, false)? else {
            return Ok(0);
        };
        let value = self.obj(table)?.items[i * 2 + 1];
        Ok(
            if value != 0 && self.obj(value)?.ty == "Ljava/lang/String;" {
                value
            } else {
                0
            },
        )
    }
    fn system_property(&mut self, key: u32) -> Result<u32> {
        let table = self.property_table()?;
        self.read_property(table, key)
    }
}
pub(super) fn pair(args: &[u32], at: usize) -> Result<u64> {
    let words = args.get(at..at + 2).context("缺少雙字參數")?;
    Ok(u64::from(words[0]) | u64::from(words[1]) << 32)
}
// Java 8 的比較以 UTF-16 碼元為單位。大小寫轉換只採單一碼元映射，不能展開 ß 等字元。
fn case_unit(unit: u16) -> u16 {
    if unit <= 127 {
        return (unit as u8).to_ascii_lowercase().into();
    }
    let Ok(c) = char::try_from(unit as u32) else {
        return unit;
    };
    let mut up = c.to_uppercase();
    let first = up.next().unwrap_or(c);
    let upper = if up.next().is_none() { first } else { c };
    let lower = upper.to_lowercase().next().unwrap_or(upper);
    u16::try_from(lower as u32).unwrap_or(unit)
}
// 使用 Java 的十進位及指數表示範圍，保留浮點數的小數點與負零。
pub(super) fn decimal_text<T: std::fmt::Debug + std::fmt::LowerExp + Into<f64> + Copy>(
    number: T,
) -> String {
    let value = number.into();
    if value.is_nan() {
        return "NaN".into();
    }
    if value.is_infinite() {
        return if value.is_sign_negative() {
            "-Infinity"
        } else {
            "Infinity"
        }
        .into();
    }
    if value == 0.0 || (0.001..10_000_000.0).contains(&value.abs()) {
        return format!("{number:?}");
    }
    let s = format!("{number:e}");
    if let Some((x, e)) = s.split_once('e') {
        format!("{x}{}E{e}", if x.contains('.') { "" } else { ".0" })
    } else {
        s
    }
}
fn float_text(input: &str, wide: bool) -> Option<u64> {
    let input = input.trim_matches(|c: char| c <= ' ');
    let s = match input {
        "NaN" | "+NaN" | "-NaN" => "NaN",
        "Infinity" | "+Infinity" => "inf",
        "-Infinity" => "-inf",
        _ => {
            let s = input.strip_suffix(['f', 'F', 'd', 'D']).unwrap_or(input);
            if !s
                .bytes()
                .all(|b| matches!(b, b'0'..=b'9' | b'.' | b'-' | b'+' | b'e' | b'E'))
            {
                return None;
            }
            s
        }
    };
    if wide {
        Some(s.parse::<f64>().ok()?.to_bits())
    } else {
        Some(s.parse::<f32>().ok()?.to_bits().into())
    }
}
fn integer_text(value: u64, negative: bool, base: u32) -> String {
    let radix = if (2..=36).contains(&base) {
        u64::from(base)
    } else {
        10
    };
    let mut digits = Vec::with_capacity(65);
    let mut n = value;
    loop {
        digits.push(char::from_digit((n % radix) as u32, radix as u32).unwrap());
        n /= radix;
        if n == 0 {
            break;
        }
    }
    if negative {
        digits.push('-');
    }
    digits.into_iter().rev().collect()
}
fn parse_color(s: &str) -> Result<u32> {
    if let Some(hex) = s.strip_prefix('#') {
        ensure!(matches!(hex.len(), 6 | 8), "色碼長度無效");
        return Ok(u32::from_str_radix(hex, 16)? | if hex.len() == 6 { 0xff000000 } else { 0 });
    }
    Ok(0xff000000
        | match s.to_ascii_lowercase().as_str() {
            "red" => 0xff0000,
            "green" => 0x00ff00,
            "blue" => 0xff,
            "black" => 0,
            "white" => 0xffffff,
            "yellow" => 0xffff00,
            "magenta" => 0xff00ff,
            "cyan" => 0xffff,
            "gray" | "grey" => 0x888888,
            _ => bail!("未知的顏色"),
        })
}
fn boxed_number(ty: &str) -> bool {
    matches!(
        ty,
        "Ljava/lang/Long;"
            | "Ljava/lang/Integer;"
            | "Ljava/lang/Short;"
            | "Ljava/lang/Byte;"
            | "Ljava/lang/Double;"
            | "Ljava/lang/Float;"
    )
}

impl App {
    fn convert_number(&self, m: &Member, args: &[u32]) -> Result<u64> {
        let raw = self.obj(*args.first().context("缺少數值物件")?)?.scalar;
        let mut float = None;
        let signed = match m.owner.as_str() {
            "Ljava/lang/Long;" => raw as i64,
            "Ljava/lang/Byte;" => raw as i8 as i64,
            "Ljava/lang/Short;" => raw as i16 as i64,
            "Ljava/lang/Float;" => {
                float = Some(f32::from_bits(raw as u32) as f64);
                0
            }
            "Ljava/lang/Double;" => {
                float = Some(f64::from_bits(raw));
                0
            }
            _ => raw as i32 as i64,
        };
        // 浮點轉窄整數先轉成 int，超界飽和，再取低位。long 則直接取低位。
        let int = float.map_or(signed as i32, |n| n as i32);
        Ok(match (m.name.as_str(), m.sig.as_str()) {
            ("intValue", "()I") => int as u32 as u64,
            ("byteValue", "()B") => int as i8 as u32 as u64,
            ("shortValue", "()S") => int as i16 as u32 as u64,
            ("longValue", "()J") => float.map_or(signed, |n| n as i64) as u64,
            ("floatValue", "()F") if m.owner == "Ljava/lang/Float;" => raw,
            ("floatValue", "()F") => float.map_or(signed as f32, |n| n as f32).to_bits().into(),
            ("doubleValue", "()D") => float.unwrap_or(signed as f64).to_bits(),
            _ => bail!("數值轉換簽章不符"),
        })
    }
    fn visible_rect(&mut self, id: u32, out: u32, offset: u32, local: bool) -> Result<u32> {
        use tiny_skia::Point;
        let [x, y, r, b] = self.view_edges(id)?;
        if x >= r || y >= b {
            return Ok(0);
        }
        let mut rect = [0., 0., (r - x) as f32, (b - y) as f32];
        let [sx, sy] = self.obj(id)?.scroll;
        let mut origin = Point::from_xy(-(sx as i32 as f32), -(sy as i32 as f32));
        let mut current = id;
        for level in 0..=128 {
            ensure!(level < 128, "檢視父層過深");
            let parent = self.view_parent(current);
            if parent == 0 && !self.obj(current)?.attached {
                break;
            }
            let [l, t, _, _] = self.view_edges(current)?;
            let scroll = if parent == 0 {
                [0, 0]
            } else {
                self.obj(parent)?.scroll
            };
            let transform = self.view_transform(current)?.0.post_translate(
                l as f32 - scroll[0] as i32 as f32,
                t as f32 - scroll[1] as i32 as f32,
            );
            let [left, top, right, bottom] = rect;
            let mut corners = [
                Point::from_xy(left, top),
                Point::from_xy(right, top),
                Point::from_xy(left, bottom),
                Point::from_xy(right, bottom),
                origin,
            ];
            transform.map_points(&mut corners);
            origin = corners[4];
            rect = [
                f32::INFINITY,
                f32::INFINITY,
                f32::NEG_INFINITY,
                f32::NEG_INFINITY,
            ];
            for p in &corners[..4] {
                rect[0] = rect[0].min(p.x);
                rect[1] = rect[1].min(p.y);
                rect[2] = rect[2].max(p.x);
                rect[3] = rect[3].max(p.y);
            }
            let mut crop = |[l, t, r, b]: [f32; 4]| {
                rect[0] = rect[0].max(l);
                rect[1] = rect[1].max(t);
                rect[2] = rect[2].min(r);
                rect[3] = rect[3].min(b);
            };
            if parent == 0 {
                crop([0., 0., self.width as f32, self.height as f32]);
                break;
            }
            let [x, y, r, b] = self.view_edges(parent)?;
            let v = self.obj(parent)?;
            let (w, h) = ((r - x) as f32, (b - y) as f32);
            if v.no_clip & 1 == 0 {
                crop([0., 0., w, h]);
            }
            if v.no_clip & 2 == 0 && v.padding != [0; 4] {
                let [pl, pt, pr, pb] = v.padding.map(|p| p as i32 as f32);
                crop([pl, pt, w - pr, h - pb]);
            }
            if let Some(clip) = v.clip_rect {
                crop(clip.map(|v| v as f32));
            }
            if rect[0] >= rect[2] || rect[1] >= rect[3] {
                return Ok(0);
            }
            current = parent;
        }
        if rect[0] >= rect[2] || rect[1] >= rect[3] {
            return Ok(0);
        }
        let (dx, dy) = (origin.x.round() as i32, origin.y.round() as i32);
        if offset != 0 {
            self.api(
                &Member::new("Landroid/graphics/Point;", "set", "(II)V"),
                &[offset, dx as u32, dy as u32],
            )?;
        }
        let [l, t, r, b] = rect;
        let (x, y) = if local { (dx, dy) } else { (0, 0) };
        self.rect_api(
            &Member::new("Landroid/graphics/Rect;", "set", "(IIII)V"),
            &[
                out,
                (l.floor() as i32).saturating_sub(x) as u32,
                (t.floor() as i32).saturating_sub(y) as u32,
                (r.ceil() as i32).saturating_sub(x) as u32,
                (b.ceil() as i32).saturating_sub(y) as u32,
            ],
        )?;
        Ok(1)
    }
    fn view_edges(&self, id: u32) -> Result<[i32; 4]> {
        let obj = self.obj(id)?;
        if let Some(edges) = obj.pending_edges {
            return Ok(edges);
        }
        let [x, y, w, h] = obj.layout_rect.unwrap_or_else(|| {
            let [x, y, w, h] = obj.bounds;
            let [px, py, _, _] = self.objects[self.view_parent(id) as usize].bounds;
            [x.wrapping_sub(px), y.wrapping_sub(py), w, h]
        });
        Ok([
            x as i32,
            y as i32,
            x.wrapping_add(w) as i32,
            y.wrapping_add(h) as i32,
        ])
    }

    fn position_view(&mut self, id: u32, [l, t, r, b]: [i32; 4]) -> Result<()> {
        ensure!(
            [l, t, r, b].iter().all(|n| (-16384..=16384).contains(n))
                && r - l <= 16384
                && b - t <= 16384,
            "檢視座標超出範圍 [{l},{t},{r},{b}]"
        );
        // 四個 setter 可以任意次序呼叫。尚未完成的反向範圍不能用於配置畫布。
        if l > r || t > b {
            self.view_mut(id)?.pending_edges = Some([l, t, r, b]);
            return Ok(());
        }
        ensure!((r - l) * (b - t) <= 4 * 1024 * 1024, "檢視畫布過大");
        let rect = [l as u32, t as u32, (r - l) as u32, (b - t) as u32];
        let obj = self.view_mut(id)?;
        obj.pending_edges = None;
        if obj.layout_rect != Some(rect) {
            obj.layout_rect = Some(rect);
            if self.in_layout {
                self.repositioned.insert(id);
            } else {
                self.layout_dirty = true;
            }
        }
        Ok(())
    }

    pub(super) fn class_by_name(&mut self, id: u32, initialize: bool, loader: u32) -> Result<u32> {
        let name = self.obj(id)?.text.clone();
        let ty = if name.starts_with('[') {
            name.replace('.', "/")
        } else {
            descriptor(&name)
        };
        if ty.trim_start_matches('[').starts_with("L@") {
            return self.exception("Ljava/lang/ClassNotFoundException;", &name);
        }
        if self.delegated_loaders.contains_key(&loader) && !name.starts_with('[') {
            let key = Member::new(
                "Ljava/lang/ClassLoader;",
                "loadClass",
                "(Ljava/lang/String;)Ljava/lang/Class;",
            );
            let cls = self.invoke(&key, &[loader, id], 0x6e)? as u32;
            if cls == 0
                || self.obj(cls)?.ty != "Ljava/lang/Class;"
                || dex::unqualified(&self.obj(cls)?.text) != ty
            {
                return self.exception("Ljava/lang/ClassNotFoundException;", &name);
            }
            let defined = self.obj(cls)?.text.clone();
            if initialize && !self.provided(&defined) {
                self.initialize(&defined)?;
            }
            return Ok(cls);
        }
        let ty = if loader != 0 && self.services.installed.values().any(|e| e.loader == loader) {
            dex::qualified(&ty, loader)
        } else {
            ty
        };
        let component = ty.trim_start_matches('[');
        let primitive =
            ty.starts_with('[') && component.len() == 1 && "ZBCSIJFD".contains(component);
        if !primitive
            && component != reflection::ATOMIC
            && types::lookup(component).is_none()
            && !self.optional_class(component)
        {
            if !self.visible_to_loader(loader, component)? {
                return self.exception("Ljava/lang/ClassNotFoundException;", &name);
            }
            if initialize && ty == component {
                self.initialize(&ty)?;
            }
        }
        self.class_value(&ty)
    }

    pub(super) fn resolved_padding(&self, id: u32) -> Result<[u32; 4]> {
        let o = self.obj(id)?;
        if o.relative_padding == [None; 2] && o.scrollbar_style & 0x01000000 == 0 {
            return Ok(o.padding);
        }
        self.padding_for(id, self.layout_dir(id)?)
    }
    pub(super) fn padding_for(&self, id: u32, direction: u32) -> Result<[u32; 4]> {
        let o = self.obj(id)?;
        let mut result = o.padding;
        if o.relative_padding != [None; 2] {
            let rtl = direction == 1;
            for (i, dim) in o.relative_padding.iter().enumerate() {
                if let Some(value) = dim {
                    result[if rtl { 2 - i * 2 } else { i * 2 }] = *value;
                }
            }
        }
        if o.scrollbar_style & 0x01000000 != 0 {
            if o.scrollbars[1].unwrap_or(o.viewport_axis == Some(1)) {
                let side = if direction == 1 { 0 } else { 2 };
                result[side] = result[side].saturating_add(4);
            }
            if o.scrollbars[0].unwrap_or(o.viewport_axis == Some(0)) {
                result[3] = result[3].saturating_add(4);
            }
        }
        Ok(result)
    }
    pub(super) fn text_mode(&self, mut id: u32, alignment: bool) -> Result<u32> {
        for _ in 0..128 {
            if id == 0 {
                return Ok(1);
            }
            let v = self.obj(id)?;
            let mode = if alignment {
                v.text_alignment
            } else {
                v.text_direction
            };
            if mode != 0 {
                return Ok(mode);
            }
            id = self.view_parent(id);
        }
        bail!("文字屬性繼承層級過深")
    }
    pub(super) fn layout_dir(&self, this: u32) -> Result<u32> {
        let mut at = this;
        for _ in 0..128 {
            if at == 0 {
                return Ok(0);
            }
            match self.obj(at)?.layout_direction.unwrap_or(2) {
                2 => at = self.view_parent(at),
                3 => return Ok(0),
                v => return Ok(v),
            }
        }
        bail!("版面繼承層級過深")
    }
    pub(super) fn equal(&self, a: u32, b: u32) -> bool {
        if a == b {
            return true;
        }
        let (Ok(x), Ok(y)) = (self.obj(a), self.obj(b)) else {
            return false;
        };
        x.ty == y.ty
            && match x.ty.as_str() {
                big_decimal::TYPE => x.scalar == y.scalar && x.bytes == y.bytes,
                ec_spec::FIELD
                | ec_spec::CURVE
                | ec_spec::POINT
                | installed::SIGNATURE
                | big_integer::TYPE
                | inet::V4
                | inet::V6 => x.bytes == y.bytes,
                inet::SOCKET => {
                    x.scalar == y.scalar
                        && x.bytes == y.bytes
                        && (!x.bytes.is_empty() || x.text.eq_ignore_ascii_case(&y.text))
                }
                "Ljava/lang/StackTraceElement;" => {
                    x.text == y.text
                        && x.scalar == y.scalar
                        && self.obj(x.listener).ok().map(|o| &o.text)
                            == self.obj(y.listener).ok().map(|o| &o.text)
                        && self.obj(x.id).ok().map(|o| &o.text)
                            == self.obj(y.id).ok().map(|o| &o.text)
                }
                key_spec::SECRET => self.same_key(a, b),
                settings::URI | "Ljava/io/File;" => x.text == y.text,
                services::HANDLE | "Landroid/util/Size;" => x.scalar == y.scalar,
                "Landroid/util/SizeF;" => {
                    f32::from_bits(x.scalar as u32) == f32::from_bits(y.scalar as u32)
                        && f32::from_bits((x.scalar >> 32) as u32)
                            == f32::from_bits((y.scalar >> 32) as u32)
                }
                services::ACCOUNT => {
                    x.items.len() == 2
                        && y.items.len() == 2
                        && x.items.iter().zip(&y.items).all(|(&a, &b)| {
                            self.obj(a)
                                .ok()
                                .zip(self.obj(b).ok())
                                .is_some_and(|(a, b)| a.text == b.text)
                        })
                }
                activity::COMPARISON => self.same_filter(x.listener, y.listener).unwrap_or(false),
                activity::COMPONENT => {
                    x.text == y.text
                        && self
                            .obj(x.listener)
                            .ok()
                            .zip(self.obj(y.listener).ok())
                            .is_some_and(|(l, r)| l.text == r.text)
                }
                "Ljava/lang/String;" => {
                    x.text == y.text
                        && (!x.text.contains(char::REPLACEMENT_CHARACTER)
                            || match (self.string_units.get(&a), self.string_units.get(&b)) {
                                (Some(Some(l)), Some(Some(r))) => l == r,
                                (Some(Some(l)), _) => l.iter().copied().eq(y.text.encode_utf16()),
                                (_, Some(Some(r))) => r.iter().copied().eq(x.text.encode_utf16()),
                                _ => true,
                            })
                }
                "Ljava/lang/Boolean;"
                | "Ljava/util/UUID;"
                | configuration::LOCALE
                | configuration::LIST => x.text == y.text,
                "Ljava/lang/Integer;"
                | "Ljava/lang/Long;"
                | "Ljava/lang/Byte;"
                | "Ljava/lang/Short;"
                | "Ljava/lang/Character;" => x.scalar == y.scalar,
                "Ljava/lang/Float;" => {
                    x.scalar == y.scalar
                        || f32::from_bits(x.scalar as u32).is_nan()
                            && f32::from_bits(y.scalar as u32).is_nan()
                }
                "Ljava/lang/Double;" => {
                    x.scalar == y.scalar
                        || f64::from_bits(x.scalar).is_nan() && f64::from_bits(y.scalar).is_nan()
                }
                _ => false,
            }
    }
    pub(super) fn element_equal(&mut self, x: u32, y: u32) -> Result<bool> {
        if self.equal(x, y) {
            return Ok(true);
        }
        if x == 0 || y == 0 {
            return Ok(false);
        }
        if matches!(
            self.obj(x)?.ty.as_str(),
            text_layout::SPANNED | text_layout::SPANNABLE | text_layout::EDITABLE
        ) {
            return Ok(self.invoke(
                &Member::new("Ljava/lang/Object;", "equals", "(Ljava/lang/Object;)Z"),
                &[x, y],
                0x6e,
            )? != 0);
        }
        if self.obj(x)?.ty == range::RANGE {
            return self.range_equals(x, y);
        }
        let mut key = Member::new(&self.obj(x)?.ty, "equals", "(Ljava/lang/Object;)Z");
        Ok(self.resolve(&mut key)? && self.call(key, &[x, y])? != 0)
    }
    // 相同的值物件可以是不同的 DEX 實例。先解析一次查詢鍵的 equals，
    // 避免每次比較都重新尋找父類別，並在回呼後確認陣列位置仍然有效。
    fn key_position(
        &mut self,
        container: u32,
        key: u32,
        stride: usize,
        identity: bool,
    ) -> Result<Option<usize>> {
        let count = self.obj(container)?.items.len();
        if count == 0 {
            return Ok(None);
        }
        let mut method = None;
        if key != 0 && !identity {
            let ty = &self.obj(key)?.ty;
            if !self.provided(ty) && !ty.starts_with('[') {
                let mut m = Member::new(ty, "equals", "(Ljava/lang/Object;)Z");
                if self.resolve(&mut m)? {
                    method = Some(m);
                }
            }
        }
        for index in (0..count).step_by(stride) {
            let item = self.obj(container)?.items[index];
            if key == item
                || !identity
                    && (self.equal(key, item)
                        || key != 0
                            && matches!(
                                self.obj(key)?.ty.as_str(),
                                text_layout::SPANNED
                                    | text_layout::SPANNABLE
                                    | text_layout::EDITABLE
                            )
                            && self.element_equal(key, item)?)
            {
                return Ok(Some(index / stride));
            }
            if let Some(m) = &method {
                let same = self.call(m.clone(), &[key, item])? != 0;
                let items = &self.obj(container)?.items;
                if items.len() != count || items[index] != item {
                    return self.exception(
                        "Ljava/util/ConcurrentModificationException;",
                        "比較期間集合已變更",
                    );
                }
                if same {
                    return Ok(Some(index / stride));
                }
            }
        }
        Ok(None)
    }
    fn entry_pair(&mut self, entry: u32) -> Result<[u32; 2]> {
        let mut pair = [0; 2];
        for (slot, name) in pair.iter_mut().zip(["getKey", "getValue"]) {
            *slot = self.invoke(
                &Member::new("Ljava/util/Map$Entry;", name, "()Ljava/lang/Object;"),
                &[entry],
                0x72,
            )? as u32;
        }
        Ok(pair)
    }
    pub(super) fn element_hash(&mut self, id: u32) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        ensure!(
            self.hashing.len() < 32 && !self.hashing.contains(&id),
            "集合雜湊遞迴過深"
        );
        let hash = Member::new("Ljava/lang/Object;", "hashCode", "()I");
        self.hashing.push(id);
        let result = self.invoke(&hash, &[id], 0x6e);
        self.hashing.pop();
        result.map(|v| v as u32)
    }
    fn list_hash(&mut self, id: u32) -> Result<u32> {
        // 走 List 介面，保留 DEX 子類別的 size、get 與元素 hashCode。
        let size = Member::new("Ljava/util/List;", "size", "()I");
        let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
        let n = self.invoke(&size, &[id], 0x72)? as u32;
        ensure!(n <= 65536, "清單雜湊數量過大");
        let mut hash = 1u32;
        for i in 0..n {
            let value = self.invoke(&get, &[id, i], 0x72)? as u32;
            hash = hash
                .wrapping_mul(31)
                .wrapping_add(self.element_hash(value)?);
        }
        Ok(hash)
    }
    pub(super) fn visit_map(
        &mut self,
        source: u32,
        mut visit: impl FnMut(&mut Self, u32, u32) -> Result<()>,
    ) -> Result<()> {
        if source == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少對照表");
        }
        if matches!(
            self.obj(source)?.ty.as_str(),
            "Landroid/util/ArrayMap;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/Hashtable;"
                | "Ljava/util/EnumMap;"
                | "Ljava/util/TreeMap;"
        ) {
            // 回呼可能改寫原表，先取出鍵值快照。
            for pair in self.obj(source)?.items.clone().chunks_exact(2) {
                self.tick()?;
                visit(self, pair[0], pair[1])?;
            }
            return Ok(());
        }
        // APK 的 Map 不一定把資料存在主機欄位，逐項向原實作讀取。
        let entries = self.invoke(
            &Member::new("Ljava/util/Map;", "entrySet", "()Ljava/util/Set;"),
            &[source],
            0x72,
        )? as u32;
        let it = self.invoke(
            &Member::new("Ljava/util/Set;", "iterator", "()Ljava/util/Iterator;"),
            &[entries],
            0x72,
        )? as u32;
        let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
        let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
        let key = Member::new("Ljava/util/Map$Entry;", "getKey", "()Ljava/lang/Object;");
        let value = Member::new("Ljava/util/Map$Entry;", "getValue", "()Ljava/lang/Object;");
        while self.invoke(&has, &[it], 0x72)? != 0 {
            let entry = self.invoke(&next, &[it], 0x72)? as u32;
            let k = self.invoke(&key, &[entry], 0x72)? as u32;
            let v = self.invoke(&value, &[entry], 0x72)? as u32;
            visit(self, k, v)?;
        }
        Ok(())
    }
    fn abstract_lookup(&mut self, id: u32, name: &str, key: u32) -> Result<u32> {
        // 逐一查詢，找到後立即返回，避免讀取自訂迭代器中不需要的值。
        let entries = self.invoke(
            &Member::new("Ljava/util/Map;", "entrySet", "()Ljava/util/Set;"),
            &[id],
            0x72,
        )? as u32;
        let iter = self.invoke(
            &Member::new("Ljava/util/Set;", "iterator", "()Ljava/util/Iterator;"),
            &[entries],
            0x72,
        )? as u32;
        let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
        let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
        let value = Member::new("Ljava/util/Map$Entry;", "getValue", "()Ljava/lang/Object;");
        let field = Member::new(
            "Ljava/util/Map$Entry;",
            if name == "containsValue" {
                "getValue"
            } else {
                "getKey"
            },
            "()Ljava/lang/Object;",
        );
        while self.invoke(&has, &[iter], 0x72)? != 0 {
            let entry = self.invoke(&next, &[iter], 0x72)? as u32;
            let found = self.invoke(&field, &[entry], 0x72)? as u32;
            if self.element_equal(key, found)? {
                if name.starts_with("contains") {
                    return Ok(1);
                }
                let old = self.invoke(&value, &[entry], 0x72)? as u32;
                if name == "remove" {
                    self.invoke(
                        &Member::new("Ljava/util/Iterator;", "remove", "()V"),
                        &[iter],
                        0x72,
                    )?;
                }
                return Ok(old);
            }
        }
        Ok(0)
    }
    fn map_equal(&mut self, this: u32, other: u32) -> Result<u32> {
        if this == other {
            return Ok(1);
        }
        if other == 0 || !self.is_type(other, "Ljava/util/Map;")? {
            return Ok(0);
        }
        let items = self.obj(this)?.items.clone();
        let size = Member::new("Ljava/util/Map;", "size", "()I");
        if self.invoke(&size, &[other], 0x72)? as usize != items.len() / 2 {
            return Ok(0);
        }
        if self.obj(this)?.ty == "Ljava/util/IdentityHashMap;" {
            // 身分對照表的鍵和值都以同一物件參照判斷。
            let entries = self.invoke(
                &Member::new("Ljava/util/Map;", "entrySet", "()Ljava/util/Set;"),
                &[other],
                0x72,
            )? as u32;
            let iter = self.invoke(
                &Member::new("Ljava/util/Set;", "iterator", "()Ljava/util/Iterator;"),
                &[entries],
                0x72,
            )? as u32;
            for _ in items.chunks_exact(2) {
                let entry = self.invoke(
                    &Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;"),
                    &[iter],
                    0x72,
                )? as u32;
                let pair = self.entry_pair(entry)?;
                if !items.chunks_exact(2).any(|p| p == pair) {
                    return Ok(0);
                }
            }
            return Ok(1);
        }
        let get = Member::new(
            "Ljava/util/Map;",
            "get",
            "(Ljava/lang/Object;)Ljava/lang/Object;",
        );
        let contains = Member::new("Ljava/util/Map;", "containsKey", "(Ljava/lang/Object;)Z");
        for p in items.chunks_exact(2) {
            let value = self.invoke(&get, &[other, p[0]], 0x72)? as u32;
            if !self.element_equal(p[1], value)?
                || (value == 0 && self.invoke(&contains, &[other, p[0]], 0x72)? == 0)
            {
                return Ok(0);
            }
        }
        Ok(1)
    }
    fn equal_elements(&mut self, this: u32, other: u32) -> Result<u32> {
        let a = self.obj(this)?;
        let b = self.obj(other)?;
        if a.items.len() != b.items.len() {
            return Ok(0);
        }
        for i in 0..a.items.len() {
            let (x, y) = (self.obj(this)?.items[i], self.obj(other)?.items[i]);
            if !self.element_equal(x, y)? {
                return Ok(0);
            }
        }
        Ok(1)
    }
    pub(super) fn text(&self, id: u32) -> Result<String> {
        if id == 0 {
            return Ok("null".into());
        }
        Ok(self.obj(id)?.text.clone())
    }
    fn parse_floating(&mut self, id: u32, wide: bool) -> Result<u64> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少數字字串");
        }
        match float_text(&self.obj(id)?.text, wide) {
            Some(value) => Ok(value),
            None => self.exception("Ljava/lang/NumberFormatException;", "無效的浮點數"),
        }
    }
    fn parse_integral(&mut self, args: &[u32], bits: u32) -> Result<u64> {
        self.integral_value(args, bits, false)
    }
    fn integral_value(&mut self, args: &[u32], bits: u32, decode: bool) -> Result<u64> {
        let id = *args.first().context("缺少整數文字")?;
        let radix = args.get(1).copied().unwrap_or(10);
        if id == 0 || !(2..=36).contains(&radix) {
            return self.exception("Ljava/lang/NumberFormatException;", "無效的整數或進位");
        }
        let text = &self.obj(id)?.text;
        let negative = text.starts_with('-');
        let digits = text.strip_prefix(['+', '-']).unwrap_or(text);
        let (digits, radix) = if !decode {
            (digits, radix)
        } else if let Some(d) = digits
            .strip_prefix("0x")
            .or_else(|| digits.strip_prefix("0X"))
            .or_else(|| digits.strip_prefix('#'))
        {
            (d, 16)
        } else if digits.len() > 1 && digits.starts_with('0') {
            (&digits[1..], 8)
        } else {
            (digits, 10)
        };
        let max = (1u64 << (bits - 1)) - u64::from(!negative);
        let value = digits.encode_utf16().try_fold(0u64, |n, c| {
            let d = character::digit(c.into(), radix);
            if d >= radix {
                return None;
            }
            n.checked_mul(radix.into())?
                .checked_add(d.into())
                .filter(|&x| x <= max)
        });
        if let Some(n) = value
            && !digits.is_empty()
        {
            return Ok(if negative { n.wrapping_neg() } else { n });
        }
        self.exception(
            "Ljava/lang/NumberFormatException;",
            "整數格式錯誤或超出範圍",
        )
    }
    fn init_box(&mut self, id: u32, sig: &str, bits: u32) -> Result<()> {
        let text = self.value_text(sig, bits)?;
        self.charge(text.len())?;
        let value = self.obj_mut(id)?;
        value.text = text;
        value.scalar = u64::from(bits);
        Ok(())
    }
    fn value_text(&self, sig: &str, id: u32) -> Result<String> {
        Ok(match sig.as_bytes().get(1) {
            Some(b'I' | b'S' | b'B') => (id as i32).to_string(),
            Some(b'Z') => (id != 0).to_string(),
            Some(b'C') => char::from_u32(id).unwrap_or('\u{fffd}').to_string(),
            Some(b'F') => decimal_text(f32::from_bits(id)),
            _ => self.text(id)?,
        })
    }
    fn formatted(&self, format: &str, values: u32) -> Result<String> {
        let args = &self.obj(values)?.items;
        let mut text = String::new();
        let mut next = 0;
        let mut chars = format.chars().peekable();
        while let Some(c) = chars.next() {
            if c != '%' {
                text.push(c);
                continue;
            }
            if chars.next_if_eq(&'%').is_some() {
                text.push('%');
                continue;
            }
            if chars.next_if_eq(&'n').is_some() {
                text.push('\n');
                continue;
            }
            let mut spec = String::new();
            while let Some(c) = chars.next_if(|c| c.is_ascii_digit()) {
                spec.push(c)
            }
            let i = if chars.next_if_eq(&'$').is_some() {
                let i = spec
                    .parse::<usize>()?
                    .checked_sub(1)
                    .context("格式引數索引錯誤")?;
                spec.clear();
                while let Some(c) = chars.next_if(|c| c.is_ascii_digit()) {
                    spec.push(c)
                }
                i
            } else {
                next += 1;
                next - 1
            };
            let id = *args.get(i).context("格式引數不足")?;
            let width = if spec.is_empty() {
                0
            } else {
                spec.parse::<usize>()?
            };
            ensure!(width <= 4096, "格式欄寬過大");
            let mut precision = None;
            if chars.next_if_eq(&'.').is_some() {
                let mut digits = String::new();
                while let Some(c) = chars.next_if(|c| c.is_ascii_digit()) {
                    digits.push(c)
                }
                let n = digits.parse::<usize>()?;
                ensure!(n <= 64, "格式精度過大");
                precision = Some(n);
            }
            let conversion = chars.next().context("格式缺少轉換字元")?;
            ensure!(
                precision.is_none() || matches!(conversion, 'f' | 's' | 'S' | 'b' | 'B'),
                "此轉換不支援指定精度"
            );
            let value = match conversion {
                's' | 'S' | 'b' | 'B' => {
                    let mut s = if matches!(conversion, 'b' | 'B') {
                        (id != 0
                            && (self.obj(id)?.ty != "Ljava/lang/Boolean;"
                                || self.obj(id)?.text == "true"))
                            .to_string()
                    } else {
                        self.text(id)?
                    };
                    if let Some(max) = precision {
                        s = s.chars().take(max).collect()
                    }
                    if conversion.is_uppercase() {
                        s = s.to_uppercase()
                    }
                    s
                }
                'f' if id == 0 => "null".into(),
                'f' => {
                    let v = self.obj(id)?;
                    let number = match v.ty.as_str() {
                        "Ljava/lang/Double;" => f64::from_bits(v.scalar),
                        "Ljava/lang/Float;" => f32::from_bits(v.scalar as u32) as f64,
                        _ => bail!("浮點格式型別不符"),
                    };
                    if number.is_infinite() {
                        if number.is_sign_negative() {
                            "-Infinity".into()
                        } else {
                            "Infinity".into()
                        }
                    } else {
                        format!("{number:.places$}", places = precision.unwrap_or(6))
                    }
                }
                'd' | 'x' | 'o' if id == 0 => "null".into(),
                'X' if id == 0 => "NULL".into(),
                'd' | 'x' | 'X' | 'o' if self.obj(id)?.ty == big_integer::TYPE => {
                    let base = match conversion {
                        'd' => 10,
                        'o' => 8,
                        _ => 16,
                    };
                    let mut number = self.big_value(id)?.to_str_radix(base);
                    if conversion == 'X' {
                        number.make_ascii_uppercase()
                    }
                    number
                }
                'x' | 'X' | 'o' => {
                    let v = self.obj(id)?;
                    let bits = match v.ty.as_str() {
                        "Ljava/lang/Long;" => v.scalar,
                        "Ljava/lang/Integer;" => v.scalar as u32 as u64,
                        "Ljava/lang/Short;" => v.scalar as u16 as u64,
                        "Ljava/lang/Byte;" => v.scalar as u8 as u64,
                        _ => bail!("進位格式型別不符：{}", v.ty),
                    };
                    match conversion {
                        'x' => format!("{bits:x}"),
                        'X' => format!("{bits:X}"),
                        _ => format!("{bits:o}"),
                    }
                }
                'd' => {
                    let v = self.obj(id)?;
                    match v.ty.as_str() {
                        "Ljava/lang/Long;" => (v.scalar as i64).to_string(),
                        "Ljava/lang/Integer;" | "Ljava/lang/Short;" | "Ljava/lang/Byte;" => {
                            (v.scalar as i32).to_string()
                        }
                        _ => bail!("數字格式型別不符"),
                    }
                }
                _ => bail!("尚未支援字串格式 %{conversion}"),
            };
            if spec.starts_with('0') {
                if let Some(unsigned) = value.strip_prefix('-') {
                    text.push('-');
                    text += &format!("{unsigned:0>len$}", len = width.saturating_sub(1));
                } else {
                    text += &format!("{value:0>width$}");
                }
            } else {
                text += &format!("{value:>width$}");
            }
            ensure!(text.len() <= 65536, "格式化字串過大");
        }
        Ok(text)
    }
    pub fn api_wide(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        if m.owner == "Landroid/view/autofill/AutofillValue;"
            && m.name == "getDateValue"
            && m.sig == "()J"
        {
            let v = self.obj(*args.first().context("缺少自動填寫值")?)?;
            if v.id != 4 {
                return self.exception("Ljava/lang/IllegalStateException;", "需要日期值");
            }
            return Ok(v.scalar);
        }
        if m.owner == concurrent::DELAYED
            && m.name == "getDelay"
            && m.sig == "(Ljava/util/concurrent/TimeUnit;)J"
        {
            return self.remaining_delay(args);
        }
        if matches!(
            m.owner.as_str(),
            "Ljava/util/concurrent/ThreadPoolExecutor;" | concurrent::SCHEDULER
        ) && m.name == "getKeepAliveTime"
            && m.sig == "(Ljava/util/concurrent/TimeUnit;)J"
        {
            return self.keep_alive_time(args);
        }
        if m.owner == "Landroid/content/ContentUris;"
            && m.name == "parseId"
            && m.sig == "(Landroid/net/Uri;)J"
        {
            let id = *args.first().context("缺少 URI")?;
            let last = self.invoke(
                &Member::new(settings::URI, "getLastPathSegment", "()Ljava/lang/String;"),
                &[id],
                0x6e,
            )? as u32;
            return if last == 0 {
                Ok(u64::MAX)
            } else {
                self.parse_integral(&[last], 64)
            };
        }
        if m.owner == "Ljava/lang/Long;"
            && m.name == "parseLong"
            && matches!(
                m.sig.as_str(),
                "(Ljava/lang/String;)J" | "(Ljava/lang/String;I)J"
            )
        {
            return self.parse_integral(args, 64);
        }
        if matches!(
            m.owner.as_str(),
            storage::MANAGER | storage::STAT_MANAGER | storage::STATS
        ) {
            return self.storage_api(m, args);
        }
        if matches!(
            m.owner.as_str(),
            "Lorg/json/JSONObject;" | "Lorg/json/JSONArray;"
        ) && matches!(
            m.name.as_str(),
            "getLong" | "optLong" | "getDouble" | "optDouble"
        ) {
            return self.json_wide(m, args);
        }
        if m.owner == codec::FORMAT {
            return self.media_format(m, args);
        }
        if self.optional_class(&m.owner) {
            return self.legacy_http(m, args);
        }
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str()) {
            (
                "Landroid/transition/AutoTransition;" | "Landroid/transition/TransitionSet;",
                "getDuration",
                "()J",
            ) => Ok(self.obj(*args.first().context("缺少轉場")?)?.scalar),
            (playback::META, "getLong", "(Ljava/lang/String;)J") => self.playback(m, args),
            (playback::STATE, _, "()J") => self.playback(m, args),
            (activity::INTENT, "getLongExtra", "(Ljava/lang/String;J)J")
            | (activity::INTENT, "getDoubleExtra", "(Ljava/lang/String;D)D") => {
                let [id, key, lo, hi] = args else {
                    bail!("缺少 Intent 預設值");
                };
                let extras = self.intent(*id)?.extras;
                if extras == 0 {
                    return pair(args, 2);
                }
                self.wide_bundle(
                    &Member::new(
                        bundle::BUNDLE,
                        m.name.strip_suffix("Extra").unwrap(),
                        &m.sig,
                    ),
                    &[extras, *key, *lo, *hi],
                )
            }
            ("Landroid/content/SharedPreferences;", "getLong", "(Ljava/lang/String;J)J") => {
                self.stored_value(&m.name, args)
            }
            (byte_buffer::TYPE | byte_buffer::MAPPED, "getLong" | "getDouble", _) => {
                self.byte_buffer(m, args)
            }
            (render_node::PUBLIC_NODE, "getUniqueId", "()J") => {
                let id = *args.first().context("缺少繪圖節點")?;
                ensure!(self.graphics.nodes.contains_key(&id), "繪圖節點尚未建立");
                Ok(id.into())
            }
            (_, "getUniqueDrawingId", "()J") => {
                let id = *args.first().context("缺少檢視")?;
                ensure!(self.is_type(id, "Landroid/view/View;")?, "需要檢視物件");
                // 工作階段不回收物件編號，修改資源 ID 不影響繪圖識別碼。
                Ok(u64::from(id))
            }
            (services::PACKAGE_INFO, "getLongVersionCode", "()J") => {
                let o = self.obj(*args.first().context("缺少套件資訊")?)?;
                let field = |name| {
                    o.fields
                        .get(&Member::new(services::PACKAGE_INFO, name, "I"))
                        .copied()
                        .unwrap_or(0)
                        & 0xffff_ffff
                };
                Ok(field("versionCode") | field("versionCodeMajor") << 32)
            }
            (graphics::PAINT | graphics::TEXT_PAINT, "getColorLong", "()J") => {
                let color =
                    self.brush_api(&Member::new(graphics::PAINT, "getColor", "()I"), args)?;
                Ok((color as u64) << 32)
            }
            ("Landroid/graphics/Color;", "pack", "(I)J") => Ok(u64::from(args[0]) << 32),
            ("Landroid/graphics/Color;", "pack", "(FFFF)J" | "(FFF)J") => {
                let mut color = if args.len() == 4 {
                    (f32::from_bits(args[3]) * 255.).round().clamp(0., 255.) as u32
                } else {
                    255
                };
                for &v in &args[..3] {
                    color =
                        (color << 8) | (f32::from_bits(v) * 255.).round().clamp(0., 255.) as u32;
                }
                Ok(u64::from(color) << 32)
            }
            (power::BATTERY, "getLongProperty", "(I)J") => Ok(i64::MIN as u64),
            (power::BATTERY, "computeChargeTimeRemaining", "()J") => Ok(u64::MAX),
            ("Landroid/system/Os;", "sysconf", "(I)J") => {
                let key = *args.first().context("缺少系統組態編號")? as i32;
                // 與 Runtime.availableProcessors 一致，DEX 任務共用一條執行緒。
                Ok(system_config::query(key, 1).unwrap_or(-1) as u64)
            }
            (
                "Ljava/util/UUID;",
                op @ ("getMostSignificantBits" | "getLeastSignificantBits" | "node" | "timestamp"),
                "()J",
            ) => {
                let id = *args.first().context("缺少 UUID")?;
                let (hi, lo) = uuid::Uuid::parse_str(&self.obj(id)?.text)?.as_u64_pair();
                match op {
                    "getMostSignificantBits" => Ok(hi),
                    "getLeastSignificantBits" => Ok(lo),
                    _ if hi >> 12 & 15 != 1 => self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "UUID 並非時間型別",
                    ),
                    "node" => Ok(lo & 0xffff_ffff_ffff),
                    _ => Ok(((hi & 0xfff) << 48) | ((hi & 0xffff_0000) << 16) | (hi >> 32)),
                }
            }
            (java_time::DATE, "getTime", "()J") => {
                Ok(self.obj(*args.first().context("日期物件不存在")?)?.scalar)
            }
            ("Ljava/lang/Long;", "rotateLeft" | "rotateRight", "(JI)J") => {
                let n = *args.get(2).context("缺少旋轉位數")?;
                let v = pair(args, 0)?;
                Ok(if m.name == "rotateLeft" {
                    v.rotate_left(n)
                } else {
                    v.rotate_right(n)
                })
            }
            ("Ljava/lang/Long;", "lowestOneBit", "(J)J") => {
                let v = pair(args, 0)?;
                Ok(v & v.wrapping_neg())
            }
            ("Ljava/lang/Long;", "highestOneBit", "(J)J") => {
                let v = pair(args, 0)?;
                Ok(0x8000000000000000u64
                    .checked_shr(v.leading_zeros())
                    .unwrap_or(0))
            }
            ("Ljava/lang/Long;", "reverse", "(J)J") => Ok(pair(args, 0)?.reverse_bits()),
            ("Ljava/lang/Long;", "reverseBytes", "(J)J") => Ok(pair(args, 0)?.swap_bytes()),
            ("Ljava/util/zip/ZipEntry;", "getSize", "()J") => {
                Ok(self.obj(*args.first().context("缺少壓縮檔項目")?)?.scalar)
            }
            ("Landroid/view/MotionEvent;", "getDownTime" | "getEventTime", "()J") => {
                let e = self.obj(*args.first().context("缺少觸控事件")?)?;
                let src = if m.name == "getDownTime" && e.listener != 0 {
                    self.obj(e.listener)?
                } else {
                    e
                };
                pair(
                    &src.items,
                    if m.name == "getDownTime" && src.items.len() >= 8 {
                        6
                    } else {
                        4
                    },
                )
            }
            ("Landroid/view/View;" | "Landroid/view/ViewGroup;", "getDrawingTime", "()J") => {
                Ok(self.graphics.drawing_time)
            }
            (services::NET, "getNetworkHandle", "()J") => Ok(services::NET_HANDLE),
            // 沒有系統核心的封包計數。HTTP 內容長度不代表網路流量。
            ("Landroid/net/TrafficStats;", "getTotalRxBytes" | "getTotalTxBytes", "()J")
            | ("Landroid/net/TrafficStats;", "getUidRxBytes" | "getUidTxBytes", "(I)J") => {
                Ok(u64::MAX)
            }
            ("Ljava/lang/Runtime;", "totalMemory" | "maxMemory", "()J") => {
                Ok(u64::from(MEMORY_MIB) * 1024 * 1024)
            }
            ("Ljava/lang/Runtime;", "freeMemory", "()J") => {
                Ok((u64::from(MEMORY_MIB) * 1024 * 1024).saturating_sub(self.allocated as u64))
            }
            ("Ljava/lang/Thread;" | "Landroid/os/HandlerThread;", "getId", "()J") => {
                Ok(u64::from(*args.first().context("缺少執行緒物件")?))
            }
            (reflection::ATOMIC, "objectFieldOffset", "(Ljava/lang/reflect/Field;)J") => {
                self.field_offset(*args.get(1).context("缺少反射欄位")?)
            }
            (jni::MEMORY, _, _) => self.memory_access(m, args),
            (reflection::ATOMIC, name, sig) => self.atomic_field(name, sig, args),
            ("Ljava/util/concurrent/locks/Condition;", "awaitNanos", "(J)J") => {
                self.await_nanos(args)
            }
            (concurrent::LATCH, "getCount", "()J") => {
                Ok(self.obj(*args.first().context("缺少計數器")?)?.scalar)
            }
            ("Landroid/os/Binder;", "clearCallingIdentity", "()J") => {
                let uid = self
                    .services
                    .providers
                    .caller_uid
                    .take()
                    .unwrap_or_else(|| self.process_uid());
                Ok((u64::from(uid) << 32) | u64::from(std::process::id()))
            }
            // 助手使用逐次配置，沒有保留給套件重用的空閒記憶池。
            ("Landroid/os/Debug;", "getNativeHeapSize" | "getNativeHeapAllocatedSize", "()J") => {
                self.native_heap_bytes()
            }
            ("Landroid/os/Debug;", "getNativeHeapFreeSize", "()J") => Ok(0),
            ("Landroid/os/Process;", "getStartUptimeMillis", "()J") => Ok(self.start_uptime),
            ("Landroid/os/Process;", "getStartElapsedRealtime", "()J") => Ok(self.start_elapsed),
            (
                "Landroid/os/SystemClock;",
                "elapsedRealtime"
                | "elapsedRealtimeNanos"
                | "uptimeMillis"
                | "currentThreadTimeMillis",
                "()J",
            )
            | ("Landroid/view/animation/AnimationUtils;", "currentAnimationTimeMillis", "()J")
            | ("Landroid/os/Debug;", "threadCpuTimeNanos", "()J")
            | ("Landroid/os/Process;", "getElapsedCpuTime", "()J")
            | ("Ljava/lang/System;", "nanoTime", "()J") => {
                let mut ts = libc::timespec {
                    tv_sec: 0,
                    tv_nsec: 0,
                };
                let elapsed = matches!(m.name.as_str(), "elapsedRealtime" | "elapsedRealtimeNanos");
                #[cfg(target_os = "linux")]
                let id = if elapsed {
                    libc::CLOCK_BOOTTIME
                } else {
                    libc::CLOCK_MONOTONIC
                };
                #[cfg(target_os = "macos")]
                let id = if elapsed {
                    libc::CLOCK_MONOTONIC
                } else {
                    libc::CLOCK_UPTIME_RAW
                };
                let id = if matches!(
                    m.name.as_str(),
                    "currentThreadTimeMillis" | "threadCpuTimeNanos"
                ) {
                    libc::CLOCK_THREAD_CPUTIME_ID
                } else if m.name == "getElapsedCpuTime" {
                    libc::CLOCK_PROCESS_CPUTIME_ID
                } else {
                    id
                };
                ensure!(
                    unsafe { libc::clock_gettime(id, &mut ts) } == 0,
                    "無法取得系統時鐘"
                );
                let ns = ts.tv_sec as u64 * 1_000_000_000 + ts.tv_nsec as u64;
                Ok(
                    if matches!(
                        m.name.as_str(),
                        "nanoTime" | "elapsedRealtimeNanos" | "threadCpuTimeNanos"
                    ) {
                        ns
                    } else {
                        ns / 1_000_000
                    },
                )
            }
            ("Ljava/lang/System;", "currentTimeMillis", "()J") => Ok(std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)?
                .as_millis()
                as u64),
            ("Ljava/util/concurrent/TimeUnit;", name, _) => {
                let unit = self.time_unit_ns(*args.first().context("缺少單位")?)?;
                let (from, to) = match name {
                    "convert" => (
                        self.time_unit_ns(*args.get(3).context("缺少來源單位")?)?,
                        unit,
                    ),
                    "toNanos" => (unit, 1),
                    "toMicros" => (unit, 1000),
                    "toMillis" => (unit, 1000000),
                    "toSeconds" => (unit, 1000000000),
                    "toMinutes" => (unit, 60000000000),
                    "toHours" => (unit, 3600000000000),
                    "toDays" => (unit, 86400000000000),
                    _ => bail!("尚未支援此時間操作"),
                };
                ensure!(to != 0 && from != 0, "時間單位無效");
                let scaled = i128::from(pair(args, 1)? as i64) * i128::from(from) / i128::from(to);
                Ok(scaled.clamp(i64::MIN as i128, i64::MAX as i128) as u64)
            }
            (reflection::ATOMIC_LONG, "longValue", "()J") => {
                Ok(self.obj(*args.first().context("缺少原子長整數")?)?.scalar)
            }
            (big_decimal::TYPE, _, _) => self.decimal_api(m, args),
            (big_integer::TYPE, "longValue", "()J") => {
                self.big_low(*args.first().context("缺少大整數")?)
            }
            (provider::TYPE, "getVersion", "()D") => {
                Ok(self.obj(*args.first().context("缺少提供者")?)?.scalar)
            }
            (reflection::ATOMIC_LONG, "doubleValue", "()D") => Ok((self
                .obj(*args.first().context("缺少原子長整數")?)?
                .scalar as i64
                as f64)
                .to_bits()),
            (reflection::ATOMIC_LONG, _, _) => self.atomic_long(m, args),
            (ty, "doubleValue" | "longValue", _) if boxed_number(ty) => {
                self.convert_number(m, args)
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", name @ ("min" | "max"), "(JJ)J") => {
                let (a, b) = (pair(args, 0)? as i64, pair(args, 2)? as i64);
                Ok(if name == "min" { a.min(b) } else { a.max(b) } as u64)
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "abs", "(J)J") => {
                Ok((pair(args, 0)? as i64).wrapping_abs() as u64)
            }
            ("Ljava/security/SecureRandom;", "nextLong", "()J") => Ok(rand::rngs::OsRng.next_u64()),
            ("Ljava/security/SecureRandom;", "nextDouble", "()D") => {
                Ok(rand::rngs::OsRng.r#gen::<f64>().to_bits())
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "nextDouble", "()D") => {
                Ok(rand::random::<f64>().to_bits())
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "nextLong", "()J") => Ok(rand::random()),
            ("Ljava/lang/Math;", name @ ("max" | "min"), "(DD)D") => {
                let (a, b) = (
                    f64::from_bits(pair(args, 0)?),
                    f64::from_bits(pair(args, 2)?),
                );
                if a.is_nan() || b.is_nan() {
                    return Ok(f64::NAN.to_bits());
                }
                Ok(if a.total_cmp(&b).is_lt() == (name == "min") {
                    a
                } else {
                    b
                }
                .to_bits())
            }
            (
                "Ljava/lang/Double;",
                name @ ("doubleToRawLongBits" | "doubleToLongBits" | "longBitsToDouble"),
                "(D)J" | "(J)D",
            ) => {
                let v = pair(args, 0)?;
                Ok(
                    if name == "doubleToLongBits" && f64::from_bits(v).is_nan() {
                        0x7ff8000000000000
                    } else {
                        v
                    },
                )
            }
            ("Ljava/lang/Math;", "random", "()D") => Ok(rand::random::<f64>().to_bits()),
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "signum", "(D)D") => {
                let v = f64::from_bits(pair(args, 0)?);
                Ok(if v == 0.0 || v.is_nan() {
                    v
                } else {
                    v.signum()
                }
                .to_bits())
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", name, "(D)D" | "(D)J" | "(DD)D") => {
                let v = f64::from_bits(pair(args, 0)?);
                Ok(match name {
                    "abs" => v.abs(),
                    "acos" => v.acos(),
                    "asin" => v.asin(),
                    "atan" => v.atan(),
                    "log1p" => v.ln_1p(),
                    "tanh" => v.tanh(),
                    "copySign" => {
                        let sign = f64::from_bits(pair(args, 2)?);
                        if m.owner == "Ljava/lang/StrictMath;" && sign.is_nan() {
                            v.abs()
                        } else {
                            v.copysign(sign)
                        }
                    }
                    "hypot" if args.len() == 4 => v.hypot(f64::from_bits(pair(args, 2)?)),
                    "atan2" => v.atan2(f64::from_bits(pair(args, 2)?)),
                    "toDegrees" => v.to_degrees(),
                    "toRadians" => v.to_radians(),
                    "rint" => v.round_ties_even(),
                    "cbrt" => v.cbrt(),
                    "ceil" => v.ceil(),
                    "cos" => v.cos(),
                    "exp" => v.exp(),
                    "expm1" => v.exp_m1(),
                    "floor" => v.floor(),
                    "log" => v.ln(),
                    "log10" => v.log10(),
                    "sin" => v.sin(),
                    "sqrt" => v.sqrt(),
                    "tan" => v.tan(),
                    "pow" => v.powf(f64::from_bits(pair(args, 2)?)),
                    "round" => return Ok((v + 0.5).floor() as i64 as u64),
                    _ => bail!("尚未支援此數學函數"),
                }
                .to_bits())
            }
            ("Ljava/lang/Double;", "parseDouble", "(Ljava/lang/String;)D") => {
                self.parse_floating(*args.first().context("缺少字串")?, true)
            }
            _ => bail!("尚未支援此 API"),
        }
    }
    pub(super) fn change_focus(&mut self, new: u32) -> Result<()> {
        if self.focus == new {
            return Ok(());
        }
        let old = std::mem::replace(&mut self.focus, new);
        self.invalidate_frame();
        self.refresh_state_animator(old)?;
        self.refresh_state_animator(new)?;
        if (old != 0 && self.obj(old)?.attached) || (new != 0 && self.obj(new)?.attached) {
            self.dispatch_observer("onGlobalFocusChanged", &[old, new])?;
        }
        for (id, focused) in [(old, 0), (new, 1)] {
            if id == 0 || (focused != 0 && self.focus != new) {
                continue;
            }
            let listener = self.obj(id)?.focus_listener;
            if listener != 0 {
                self.invoke(
                    &Member::new(
                        "Landroid/view/View$OnFocusChangeListener;",
                        "onFocusChange",
                        "(Landroid/view/View;Z)V",
                    ),
                    &[listener, id, focused],
                    0x72,
                )?;
            }
        }
        Ok(())
    }
    fn reset_buffer(&mut self, view: u32) -> Result<()> {
        let old = std::mem::take(&mut self.view_mut(view)?.edit_buffer);
        let selection = self.view_mut(view)?.selection.take();
        if old != 0 {
            self.view_mut(old)?.selection = selection;
        }
        if old != 0 {
            self.view_mut(old)?.edit_owner = 0;
        }
        Ok(())
    }

    fn editable_buffer(&mut self, view: u32) -> Result<u32> {
        let v = self.obj(view)?;
        if v.edit_buffer != 0 {
            return Ok(v.edit_buffer);
        }
        let factory = v.edit_factory;
        let text = v.text.clone();
        let spans = v.spans.clone();
        self.charge(spans.len() * 16)?;
        let id = if factory == 0 {
            let id = self.named("Landroid/text/SpannableStringBuilder;", &text)?;
            self.view_mut(id)?.spans = spans;
            id
        } else {
            let value = self.named("Landroid/text/SpannableString;", &text)?;
            self.view_mut(value)?.spans = spans;
            let method = Member::new(
                "Landroid/text/Editable$Factory;",
                "newEditable",
                "(Ljava/lang/CharSequence;)Landroid/text/Editable;",
            );
            self.invoke(&method, &[factory, value], 0x6e)? as u32
        };
        self.view_mut(id)?.edit_owner = view;
        self.view_mut(view)?.edit_buffer = id;
        Ok(id)
    }

    pub fn edit_text(
        &mut self,
        id: u32,
        text: String,
        start: u32,
        removed: u32,
        added: u32,
    ) -> Result<()> {
        let watchers = self.obj(id)?.watchers.clone();
        self.charge(text.len())?;
        if !watchers.is_empty() {
            let old = self.string(&self.text(id)?)?;
            for &w in &watchers {
                self.lifecycle(
                    w,
                    "beforeTextChanged",
                    "(Ljava/lang/CharSequence;III)V",
                    &[w, old, start, removed, added],
                )?;
            }
        }
        let buffer = self.obj(id)?.edit_buffer;
        if buffer != 0 && self.obj(buffer)?.text != text {
            self.charge(text.len())?;
            self.obj_mut(buffer)?.text = text.clone();
        }
        self.shift_selection(id, start, removed, added)?;
        self.obj_mut(id)?.text = text;
        self.invalidate_frame();
        if !watchers.is_empty() {
            let current = self.editable_buffer(id)?;
            for &w in &watchers {
                self.lifecycle(
                    w,
                    "onTextChanged",
                    "(Ljava/lang/CharSequence;III)V",
                    &[w, current, start, removed, added],
                )?;
            }
            for w in watchers {
                self.lifecycle(
                    w,
                    "afterTextChanged",
                    "(Landroid/text/Editable;)V",
                    &[w, current],
                )?;
            }
        }
        Ok(())
    }
    pub(super) fn hierarchy_changed(&mut self, parent: u32, child: u32, added: bool) -> Result<()> {
        if self.obj(parent)?.attached
            && (added || !self.obj(parent)?.transitioning.contains(&child))
        {
            self.sync_child_window(child, added)?;
            // 已配置的容器新增或移除子項目後，外框沒變仍須重新排列其內容。
            if !self.in_layout && self.obj(parent)?.last_size != [0, 0] {
                self.view_mut(parent)?.layout_requested = true;
                self.invalidate_frame();
            }
        }
        self.notify_transition(parent, child, added)?;
        if !Self::platform(&self.obj(parent)?.ty) {
            self.lifecycle(
                parent,
                if added {
                    "onViewAdded"
                } else {
                    "onViewRemoved"
                },
                "(Landroid/view/View;)V",
                &[parent, child],
            )?;
        }
        let listener = self.obj(parent)?.hierarchy_listener;
        if listener != 0 {
            let key = Member::new(
                "Landroid/view/ViewGroup$OnHierarchyChangeListener;",
                if added {
                    "onChildViewAdded"
                } else {
                    "onChildViewRemoved"
                },
                "(Landroid/view/View;Landroid/view/View;)V",
            );
            self.invoke(&key, &[listener, parent, child], 0x72)?;
        }
        Ok(())
    }
    pub fn api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        if m.owner == "Landroid/content/res/Resources;"
            && !matches!(
                m.name.as_str(),
                "getSystem"
                    | "getClass"
                    | "getConfiguration"
                    | "getDisplayMetrics"
                    | "toString"
                    | "hashCode"
                    | "equals"
            )
            && let Some(name) = args
                .first()
                .and_then(|key| self.services.extra_resources.get(key))
                .cloned()
        {
            return self.external_resource(&name, m, args);
        }
        self.api_local(m, args)
    }
    pub(super) fn api_local(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (owner, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        let arg = |i: usize| args.get(i).copied().context("方法參數不足");
        let this = args.first().copied().unwrap_or(0);
        if self.optional_class(owner)
            && !matches!(
                name,
                "getClass" | "hashCode" | "equals" | "toString" | "notify" | "notifyAll" | "wait"
            )
        {
            return Ok(self.legacy_http(m, args)? as u32);
        }
        // 在各類型分派前核對 SDK。沿用 Object 宣告者由共同入口處理，
        // 有覆寫或無法確認的宣告仍交由原本的實作決定。
        if owner != "Ljava/lang/Object;"
            && matches!(
                (name, sig),
                ("equals", "(Ljava/lang/Object;)Z")
                    | ("hashCode", "()I")
                    | ("toString", "()Ljava/lang/String;")
            )
            && self.provided(owner)
        {
            let inherited = if let Some(value) = self.inherits_object.get(m) {
                *value
            } else {
                let value = self
                    .lookup_method(
                        owner,
                        name,
                        sig,
                        reflection::MethodQuery::Jni { is_static: false },
                    )?
                    .is_some_and(|(k, _)| k.owner == "Ljava/lang/Object;");
                if self.inherits_object.len() < 4096 {
                    self.charge(96 + owner.len() + sig.len() + name.len())?;
                    self.inherits_object.insert(m.clone(), value);
                }
                value
            };
            if inherited {
                return self.api(&Member::new("Ljava/lang/Object;", name, sig), args);
            }
        }
        if matches!(name, "notify" | "notifyAll") && sig == "()V" {
            return self.monitor_signal(this, name == "notifyAll");
        }
        if name == "wait" && matches!(sig, "()V" | "(J)V" | "(JI)V") {
            return self.monitor_wait(args);
        }
        if name == "getClass" && sig == "()Ljava/lang/Class;" {
            return self.class_value(&self.obj(this)?.ty.clone());
        }
        if owner.starts_with("Landroid/graphics/drawable/")
            && this != 0
            && matches!(
                name,
                "<init>"
                    | "getDrawable"
                    | "setDrawable"
                    | "getPadding"
                    | "getIntrinsicWidth"
                    | "getIntrinsicHeight"
                    | "draw"
            )
            && (matches!(owner, shapes::INSET | shapes::WRAPPER)
                || owner == "Landroid/graphics/drawable/Drawable;"
                    && name != "<init>"
                    && matches!(self.obj(this)?.ty.as_str(), shapes::INSET | shapes::WRAPPER))
        {
            return self.wrapper_api(m, args);
        }
        if owner == "Landroid/graphics/drawable/Drawable;"
            && name == "draw"
            && matches!(
                self.obj(this)?.ty.as_str(),
                shapes::DRAW | shapes::PAINT_DRAW
            )
        {
            return self.shape_api(shapes::DRAW, name, sig, args);
        }
        if name == "draw"
            && sig == "(Landroid/graphics/Canvas;)V"
            && owner.starts_with("Landroid/graphics/drawable/")
            && self.obj(this)?.image != 0
            // 從 XML 取得的 Drawable 也可經由 draw(Canvas) 使用，與 ImageView 共用資源繪製流程。
            && !self.graphics.layers.contains_key(&this)
            && !self.graphics.gradients.contains_key(&this)
            && !matches!(self.obj(this)?.ty.as_str(),
                "Landroid/graphics/drawable/BitmapDrawable;"|"Landroid/graphics/drawable/ColorDrawable;")
            && (self.obj(this)?.ty!=selector::SELECTOR || self.obj(this)?.items.is_empty())
        {
            return self.draw_image_content(this, arg(1)?);
        }
        if matches!(
            owner,
            vector::ANIMATED
                | "Landroid/graphics/drawable/Animatable;"
                | "Landroid/graphics/drawable/Animatable2;"
        ) && matches!(
            (name, sig),
            ("start" | "stop" | "reset", "()V") | ("isRunning", "()Z")
        ) && self.obj(this)?.ty == vector::ANIMATED
        {
            return self.animate_vector(this, name);
        }
        if name == "draw"
            && sig == "(Landroid/graphics/Canvas;)V"
            && owner.starts_with("Landroid/graphics/drawable/")
            && self.obj(this)?.ty == selector::SELECTOR
        {
            ensure!(self.platform_depth < 32, "狀態圖示繪製層級過深");
            let child = self.selected_drawable(this)?;
            if child != 0 && child != this && !self.obj(child)?.hidden {
                self.invoke(
                    &Member::new("Landroid/graphics/drawable/Drawable;", name, sig),
                    &[child, arg(1)?],
                    0x6e,
                )?;
            }
            return Ok(0);
        }
        if layer_drawable::handles(m)
            || (owner == "Landroid/graphics/drawable/Drawable;"
                && name == "draw"
                && self.graphics.layers.contains_key(&this))
        {
            return self.layer_api(m, args);
        }
        if name == "draw"
            && sig == "(Landroid/graphics/Canvas;)V"
            && owner.starts_with("Landroid/graphics/drawable/")
            && self.obj(this)?.ty == "Landroid/graphics/drawable/ColorDrawable;"
        {
            let rect = self.obj(this)?.drawable_rect;
            if rect == 0 {
                return Ok(0);
            }
            let [l, t, r, b] = self.edges(rect)?;
            let color = self.obj(this)?.background.unwrap_or(0);
            let canvas = arg(1)?;
            if l >= r || t >= b || color >> 24 == 0 {
                return Ok(0);
            }
            let count =
                self.canvas_api(&Member::new(graphics::CANVAS, "save", "()I"), &[canvas])?;
            let result = (|| -> Result<u32> {
                self.canvas_api(
                    &Member::new(graphics::CANVAS, "clipRect", "(IIII)Z"),
                    &[canvas, l as u32, t as u32, r as u32, b as u32],
                )?;
                self.canvas_api(
                    &Member::new(graphics::CANVAS, "drawColor", "(I)V"),
                    &[canvas, color],
                )
            })();
            self.canvas_api(
                &Member::new(graphics::CANVAS, "restoreToCount", "(I)V"),
                &[canvas, count],
            )?;
            return result;
        }
        // 平台子型別共用 Drawable 的幾何及狀態操作，DEX 覆寫已先由 invoke 解析。
        let owner = if owner.starts_with("Landroid/graphics/drawable/")
            && owner.ends_with("Drawable;")
            && matches!(
                name,
                "getBounds"
                    | "getDirtyBounds"
                    | "copyBounds"
                    | "getHotspotBounds"
                    | "setHotspotBounds"
                    | "getOpticalInsets"
                    | "getPadding"
                    | "setBounds"
                    | "setState"
                    | "getState"
                    | "isStateful"
                    | "getCurrent"
                    | "jumpToCurrentState"
                    | "setVisible"
                    | "isVisible"
                    | "setHotspot"
                    | "getIntrinsicWidth"
                    | "getIntrinsicHeight"
                    | "getCallback"
                    | "setCallback"
                    | "getLayoutDirection"
                    | "setLayoutDirection"
                    | "invalidateSelf"
                    | "scheduleSelf"
                    | "unscheduleSelf"
                    | "canApplyTheme"
                    | "onStateChange"
                    | "onLayoutDirectionChanged"
            ) {
            "Landroid/graphics/drawable/Drawable;"
        } else {
            owner
        };
        if matches!(owner, "Landroid/util/ArrayMap;" | "Landroid/util/ArraySet;") {
            let map = owner == "Landroid/util/ArrayMap;";
            let stride = if map { 2 } else { 1 };
            let base = if map {
                "Ljava/util/HashMap;"
            } else {
                "Ljava/util/HashSet;"
            };
            match (name, sig) {
                ("<init>", "()V" | "(I)V") | ("ensureCapacity", "(I)V") => {
                    if args.get(1).is_some_and(|n| *n > i32::MAX as u32) {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "集合容量不可為負");
                    }
                    return Ok(0);
                }
                ("<init>" | "putAll", "(Landroid/util/ArrayMap;)V")
                | ("<init>" | "addAll", "(Landroid/util/ArraySet;)V") => {
                    let source = arg(1)?;
                    if source == 0 && name == "<init>" {
                        return Ok(0);
                    }
                    let method = if map {
                        Member::new(base, "putAll", "(Ljava/util/Map;)V")
                    } else {
                        Member::new(base, "addAll", "(Ljava/util/Collection;)Z")
                    };
                    let added = self.api(&method, args)?;
                    return Ok(if sig.ends_with('V') { 0 } else { added });
                }
                ("keyAt" | "valueAt" | "removeAt" | "setValueAt", _) => {
                    let index = arg(1)? as usize;
                    if index >= self.obj(this)?.items.len() / stride {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "集合索引超出範圍",
                        );
                    }
                    let start = index * stride;
                    let index = if name == "keyAt" {
                        start
                    } else {
                        start + stride - 1
                    };
                    let value = self.obj(this)?.items[index];
                    if name == "removeAt" {
                        self.obj_mut(this)?.items.drain(start..start + stride);
                    } else if name == "setValueAt" {
                        self.obj_mut(this)?.items[index] = arg(2)?;
                    }
                    return Ok(value);
                }
                ("indexOfKey" | "indexOf", _) => {
                    return Ok(self
                        .key_position(this, arg(1)?, stride, false)?
                        .map_or(u32::MAX, |i| i as u32));
                }
                ("indexOfValue" | "containsValue", _) => {
                    let value = arg(1)?;
                    let items = self.obj(this)?.items.clone();
                    for (i, row) in items.chunks_exact(stride).enumerate() {
                        if self.element_equal(value, row[stride - 1])? {
                            return Ok(if name == "containsValue" { 1 } else { i as u32 });
                        }
                    }
                    return Ok(if name == "containsValue" { 0 } else { u32::MAX });
                }
                _ => return self.api(&Member::new(base, name, sig), args),
            }
        }
        let activity = matches!(
            owner,
            "Landroid/app/Activity;"
                | "Landroid/support/v7/app/AppCompatActivity;"
                | "Landroid/preference/PreferenceActivity;"
                | "Landroidx/appcompat/app/AppCompatActivity;"
                | "Landroidx/activity/ComponentActivity;"
                | "Landroidx/fragment/app/FragmentActivity;"
        );
        let context = activity
            || matches!(
                owner,
                "Landroid/app/Application;"
                    | "Landroid/app/Service;"
                    | "Landroid/content/Context;"
                    | "Landroid/content/ContextWrapper;"
                    | "Landroid/view/ContextThemeWrapper;"
            );
        let view = (owner == "Landroid/graphics/drawable/Drawable$Callback;"
            && self.is_type(this, "Landroid/view/View;")?)
            || owner.starts_with("Landroid/widget/")
            || owner.starts_with("Landroid/support/design/widget/")
            || owner.starts_with("Landroidx/")
            || matches!(
                owner,
                "Landroid/view/View;"
                    | "Landroid/view/ViewGroup;"
                    | view_stub::TY
                    | "Landroid/view/SurfaceView;"
                    | "Landroid/view/TextureView;"
            );
        if owner == view_stub::TY
            && matches!(
                name,
                "<init>"
                    | "setLayoutResource"
                    | "getLayoutResource"
                    | "getInflatedId"
                    | "setInflatedId"
                    | "setLayoutInflater"
                    | "getLayoutInflater"
                    | "setOnInflateListener"
                    | "inflate"
                    | "setVisibility"
            )
        {
            return self.stub_api(m, args);
        }
        match (owner, name) {
            ("Landroid/widget/Scroller;" | "Landroid/widget/OverScroller;", _)
                if !matches!(name, "toString" | "hashCode" | "equals") =>
            {
                return self.scroller(m, args);
            }
            (_, "containsAll")
                if sig == "(Ljava/util/Collection;)Z"
                    && self.subtype(owner.to_owned(), "Ljava/util/Collection;")? =>
            {
                let other = arg(1)?;
                if other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "集合不可為空");
                }
                ensure!(self.platform_depth < 32, "集合巢狀過深");
                let cursor = self.invoke(
                    &Member::new(
                        "Ljava/util/Collection;",
                        "iterator",
                        "()Ljava/util/Iterator;",
                    ),
                    &[other],
                    0x72,
                )? as u32;
                let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                let contains = Member::new(
                    "Ljava/util/Collection;",
                    "contains",
                    "(Ljava/lang/Object;)Z",
                );
                while self.invoke(&has, &[cursor], 0x72)? != 0 {
                    let item = self.invoke(&next, &[cursor], 0x72)? as u32;
                    if self.invoke(&contains, &[this, item], 0x72)? == 0 {
                        return Ok(0);
                    }
                }
                return Ok(1);
            }
            ("Ljava/lang/String;", "copyValueOf" | "valueOf")
                if matches!(sig, "([C)Ljava/lang/String;" | "([CII)Ljava/lang/String;") =>
            {
                let id = self.named("Ljava/lang/String;", "")?;
                let mut params = vec![id];
                params.extend_from_slice(args);
                let init = if args.len() == 1 { "([C)V" } else { "([CII)V" };
                self.api(&Member::new(owner, "<init>", init), &params)?;
                return Ok(id);
            }
            ("Ljava/lang/String;", "toCharArray") if sig == "()[C" => {
                let n = self.string_unit(this, None)? as usize;
                let id = self.array("[C", n)?;
                self.obj_mut(id)?.items = if let Some(Some(words)) = self.string_units.get(&this) {
                    words.iter().copied().map(u32::from).collect()
                } else {
                    self.obj(this)?.text.encode_utf16().map(u32::from).collect()
                };
                return Ok(id);
            }
            (
                "Ljava/lang/String;" | "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;",
                "getChars",
            ) if sig == "(II[CI)V" => {
                // 起迄位置都是 UTF-16 碼元索引，可單獨複製代理對的其中一半。
                let (start, end, target, at) = (
                    arg(1)? as usize,
                    arg(2)? as usize,
                    arg(3)?,
                    arg(4)? as usize,
                );
                let n = if owner == "Ljava/lang/String;" {
                    self.string_unit(this, None)? as usize
                } else {
                    self.obj(this)?.text.encode_utf16().count()
                };
                if start > end || end > n {
                    return self.exception(
                        "Ljava/lang/StringIndexOutOfBoundsException;",
                        "字串範圍越界",
                    );
                }
                if target == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少目的字元陣列");
                }
                let dst = self.obj(target)?;
                ensure!(dst.ty == "[C", "目的不是字元陣列");
                let len = end - start;
                if at.saturating_add(len) > dst.items.len() {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "目的字元範圍越界",
                    );
                }
                let text = &self.obj(this)?.text;
                let units: Vec<u32> = if let Some(Some(units)) = self.string_units.get(&this) {
                    units[start..end].iter().copied().map(u32::from).collect()
                } else if text.is_ascii() {
                    text.as_bytes()[start..end]
                        .iter()
                        .copied()
                        .map(u32::from)
                        .collect()
                } else {
                    text.encode_utf16()
                        .skip(start)
                        .take(len)
                        .map(u32::from)
                        .collect()
                };
                self.obj_mut(target)?.items[at..at + len].copy_from_slice(&units);
                return Ok(0);
            }
            ("Ljava/lang/String;", "intern") if sig == "()Ljava/lang/String;" => {
                return self.intern(&self.text(this)?, Some(this));
            }
            ("Ljava/lang/String;", "toString") if sig == "()Ljava/lang/String;" => return Ok(this),
            ("Ljava/lang/String;", "<init>") if sig == "()V" => {
                self.obj_mut(this)?.text.clear();
            }
            ("Ljava/lang/String;", "<init>")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)V"
                        | "(Ljava/lang/StringBuffer;)V"
                        | "(Ljava/lang/StringBuilder;)V"
                ) =>
            {
                let source = arg(1)?;
                if source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少來源字串");
                }
                let text = self.obj(source)?.text.clone();
                self.charge(text.len())?;
                self.obj_mut(this)?.text = text;
            }
            ("Ljava/lang/String;", "<init>") if matches!(sig, "([BI)V" | "([BIII)V") => {
                let bytes = arg(1)?;
                if bytes == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少位元組陣列");
                }
                let high = (arg(2)? as u16) << 8;
                let obj = self.obj(bytes)?;
                ensure!(obj.ty == "[B", "需要位元組陣列");
                let (start, len) = if sig == "([BI)V" {
                    (0, obj.bytes.len())
                } else {
                    (arg(3)? as usize, arg(4)? as usize)
                };
                let Some(slice) = obj.bytes.get(start..start.saturating_add(len)) else {
                    return self.exception(
                        "Ljava/lang/StringIndexOutOfBoundsException;",
                        "位元組陣列越界",
                    );
                };
                let text = String::from_utf16(
                    &slice
                        .iter()
                        .map(|&b| high | u16::from(b))
                        .collect::<Vec<_>>(),
                )
                .context("尚未支援獨立代理碼元")?;
                self.charge(text.len())?;
                self.obj_mut(this)?.text = text;
            }
            ("Ljava/lang/String;", "<init>") if matches!(sig, "([C)V" | "([CII)V") => {
                let a = arg(1)?;
                if a == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字元陣列");
                }
                let chars = self.obj(a)?;
                ensure!(chars.ty == "[C", "需要字元陣列");
                let (start, len) = if sig == "([C)V" {
                    (0, chars.items.len())
                } else {
                    (arg(2)? as usize, arg(3)? as usize)
                };
                let Some(slice) = chars.items.get(start..start.saturating_add(len)) else {
                    return self.exception(
                        "Ljava/lang/StringIndexOutOfBoundsException;",
                        "字元陣列越界",
                    );
                };
                let text = String::from_utf16(&slice.iter().map(|&c| c as u16).collect::<Vec<_>>())
                    .context("尚未支援獨立代理碼元")?;
                self.charge(text.len())?;
                self.obj_mut(this)?.text = text;
            }
            ("Ljava/lang/String;", "<init>") if sig.starts_with("([B") => {
                return self.charset_api(m, args);
            }
            (byte_buffer::ORDER, "nativeOrder") if sig == "()Ljava/nio/ByteOrder;" => {
                return self.byte_order(cfg!(target_endian = "little"));
            }
            (byte_buffer::ORDER, "toString") if sig == "()Ljava/lang/String;" => {
                return self.string(&self.obj(this)?.text.clone());
            }
            // 只支援工作階段中的本機 Binder 及其介面查詢。
            // 外部套件的載入器在呼叫端程序內執行，不能取得另一套件的程序身分。
            ("Landroid/os/Process;", "myUserHandle") if sig == "()Landroid/os/UserHandle;" => {
                return self.user_handle(self.process_uid() / 100000);
            }
            ("Landroid/system/Os;", "getuid" | "geteuid" | "getgid" | "getegid")
            | ("Landroid/os/Process;", "myUid")
            | ("Landroid/os/Binder;", "getCallingUid")
                if sig == "()I" =>
            {
                if name == "getCallingUid"
                    && let Some(uid) = self.services.providers.caller_uid
                {
                    return Ok(uid);
                }
                return Ok(self.process_uid());
            }
            ("Landroid/system/Os;", "prctl") if sig == "(IJJJJ)I" => {
                // 禁止 APK 改變執行器的程序屬性，包括開啟原生記憶體傾印。
                return self.os_error("prctl", 1, "EPERM");
            }
            ("Landroid/system/Os;", "statvfs")
                if sig == "(Ljava/lang/String;)Landroid/system/StructStatVfs;" =>
            {
                return self.stat_vfs(arg(0)?);
            }
            ("Landroid/system/Os;", "stat" | "lstat")
                if sig == "(Ljava/lang/String;)Landroid/system/StructStat;" =>
            {
                return self.stat_private(arg(0)?);
            }
            ("Landroid/system/OsConstants;", "S_ISDIR" | "S_ISREG") if sig == "(I)Z" => {
                return Ok((arg(0)? & 0o170000
                    == if name == "S_ISDIR" {
                        0o040000
                    } else {
                        0o100000
                    })
                .into());
            }
            ("Landroid/system/Os;", "chmod") if sig == "(Ljava/lang/String;I)V" => {
                return self.chmod_private(arg(0)?, arg(1)?);
            }
            ("Landroid/system/Os;", "getpid")
            | ("Landroid/os/Process;", "myPid")
            | ("Landroid/os/Binder;", "getCallingPid")
                if sig == "()I" =>
            {
                return Ok(std::process::id());
            }
            ("Landroid/os/Process;", "getThreadPriority" | "setThreadPriority")
                if matches!(
                    (name, sig),
                    ("getThreadPriority", "(I)I") | ("setThreadPriority", "(I)V" | "(II)V")
                ) =>
            {
                let tid = if sig == "(I)V" { 0 } else { this };
                let priority = if name == "setThreadPriority" {
                    Some(arg(usize::from(sig == "(II)V"))? as i32)
                } else {
                    None
                };
                return self.android_priority(tid, priority);
            }
            ("Landroid/os/Process;", "isIsolated") if sig == "()Z" => {
                // 直接模式啟動安裝套件的主程序，與 myUid 使用同一組應用身分。
                return Ok(u32::from(
                    (99_000..=99_999).contains(&(self.process_uid() % 100_000)),
                ));
            }
            ("Landroid/os/Process;", "isApplicationUid") if sig == "(I)Z" => {
                return Ok(u32::from(
                    (10_000..=19_999).contains(&((this as i32) % 100_000)),
                ));
            }
            ("Landroid/os/Process;", "is64Bit") if sig == "()Z" => {
                return Ok(u32::from(matches!(
                    self.selected.unwrap_or_else(host_abi),
                    "arm64-v8a" | "x86_64"
                )));
            }
            ("Landroid/system/Os;", "gettid") | ("Landroid/os/Process;", "myTid")
                if sig == "()I" =>
            {
                return Ok(if self.running_thread == 0 {
                    std::process::id()
                } else {
                    std::process::id().saturating_add(self.running_thread)
                });
            }
            ("Landroid/os/Binder;", "restoreCallingIdentity") if sig == "(J)V" => {
                let local = (u64::from(self.process_uid()) << 32) | u64::from(std::process::id());
                let saved = pair(args, 0)?;
                let caller = self.services.providers.transaction_uid;
                if saved == local {
                    self.services.providers.caller_uid = None;
                } else if caller == Some((saved >> 32) as u32) && saved as u32 == std::process::id()
                {
                    self.services.providers.caller_uid = caller;
                } else {
                    return self.exception(
                        "Ljava/lang/SecurityException;",
                        "無法切換到其他 Binder 身分",
                    );
                }
                return Ok(0);
            }
            // 只有同步的本機介面，沒有待提交至核心驅動程式的 Binder 命令。
            ("Landroid/os/Binder;", "flushPendingCommands") if sig == "()V" => return Ok(0),
            ("Landroid/os/Messenger;", "<init>" | "send" | "getBinder" | "equals" | "hashCode") => {
                return self.messenger_api(m, args);
            }
            (binding::CALLBACKS, _)
                if types::methods(binding::CALLBACKS).any(|(n, s, _)| n == name && s == sig) =>
            {
                return self.remote_callbacks(m, args);
            }
            (
                "Landroid/os/IBinder;",
                "transact"
                | "pingBinder"
                | "isBinderAlive"
                | "getInterfaceDescriptor"
                | "queryLocalInterface"
                | "linkToDeath"
                | "unlinkToDeath",
            ) => return self.binder_proxy(m, args),
            ("Landroid/os/Binder;", "linkToDeath")
                if sig == "(Landroid/os/IBinder$DeathRecipient;I)V" =>
            {
                return Ok(0);
            }
            ("Landroid/os/Binder;", "unlinkToDeath")
                if sig == "(Landroid/os/IBinder$DeathRecipient;I)Z" =>
            {
                return Ok(1);
            }
            ("Landroid/os/Binder;", "<init>") if sig == "()V" => return Ok(0),
            ("Landroid/os/Binder;", "isBinderAlive" | "pingBinder") if sig == "()Z" => {
                return Ok(1);
            }
            ("Landroid/os/Binder;", "transact")
                if sig == "(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z" =>
            {
                let data = arg(2)?;
                let out = arg(3)?;
                if data == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少交易資料");
                }
                for p in [data, out] {
                    if p != 0 {
                        let val = self.obj(p)?;
                        ensure!(
                            val.ty == parcel::PARCEL && val.scalar <= val.bytes.len() as u64,
                            "交易需要有效的 Parcel"
                        )
                    }
                }
                self.obj_mut(data)?.scalar = 0;
                let method = Member::new("Landroid/os/Binder;", "onTransact", sig);
                let result = self.invoke(&method, args, 0x6e);
                if out != 0 {
                    self.obj_mut(out)?.scalar = 0
                }
                return result.map(|x| x as u32);
            }
            ("Landroid/os/Binder;", "onTransact")
                if sig == "(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z" =>
            {
                if arg(1)? == 0x5f4e5446 {
                    let out = arg(3)?;
                    if out != 0 {
                        let desc = self.obj(this)?.items.get(1).copied().unwrap_or(0);
                        self.parcel_api(
                            &Member::new(parcel::PARCEL, "writeString", "(Ljava/lang/String;)V"),
                            &[out, desc],
                        )?;
                    }
                    return Ok(1);
                }
                return Ok(0);
            }
            ("Landroid/os/Binder;", "attachInterface")
                if sig == "(Landroid/os/IInterface;Ljava/lang/String;)V" =>
            {
                let descriptor = arg(2)?;
                self.obj_mut(this)?.items = vec![arg(1)?, descriptor];
                return Ok(0);
            }
            ("Landroid/os/Binder;", "getInterfaceDescriptor") if sig == "()Ljava/lang/String;" => {
                return Ok(self.obj(this)?.items.get(1).copied().unwrap_or(0));
            }
            ("Landroid/os/Binder;", "queryLocalInterface")
                if sig == "(Ljava/lang/String;)Landroid/os/IInterface;" =>
            {
                let fields = &self.obj(this)?.items;
                if let [target, desc] = fields.as_slice()
                    && *desc != 0
                    && self.equal(*desc, arg(1)?)
                {
                    return Ok(*target);
                }
                return Ok(0);
            }
            ("Landroid/os/CancellationSignal;", "<init>") if sig == "()V" => return Ok(0),
            ("Landroid/os/CancellationSignal;", "isCanceled") if sig == "()Z" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            ("Landroid/os/CancellationSignal;", "throwIfCanceled") if sig == "()V" => {
                if self.obj(this)?.scalar != 0 {
                    return self.exception("Landroid/os/OperationCanceledException;", "操作已取消");
                }
                return Ok(0);
            }
            ("Landroid/os/CancellationSignal;", "cancel" | "setOnCancelListener")
                if matches!(
                    sig,
                    "()V" | "(Landroid/os/CancellationSignal$OnCancelListener;)V"
                ) =>
            {
                let state = self.obj_mut(this)?;
                if name == "cancel" {
                    if state.scalar != 0 {
                        return Ok(0);
                    }
                    state.scalar = 1;
                } else {
                    let listener = arg(1)?;
                    if state.listener == listener {
                        return Ok(0);
                    }
                    state.listener = listener;
                }
                if state.scalar != 0 && state.listener != 0 {
                    let listener = state.listener;
                    self.invoke(
                        &Member::new(
                            "Landroid/os/CancellationSignal$OnCancelListener;",
                            "onCancel",
                            "()V",
                        ),
                        &[listener],
                        0x72,
                    )?;
                }
                return Ok(0);
            }
            ("Ljava/util/BitSet;", _) => return self.bit_set(m, args),
            // 只呼叫 APK 內的 run()，不更改主機或工作階段的任何權限。
            ("Ljava/security/AccessController;", "doPrivileged")
                if matches!(
                    sig,
                    "(Ljava/security/PrivilegedAction;)Ljava/lang/Object;"
                        | "(Ljava/security/PrivilegedExceptionAction;)Ljava/lang/Object;"
                ) =>
            {
                let action = sig
                    .strip_prefix('(')
                    .and_then(|s| s.split_once(')'))
                    .context("缺少動作類型")?
                    .0;
                let result = self.invoke(
                    &Member::new(action, "run", "()Ljava/lang/Object;"),
                    &[this],
                    0x72,
                );
                if action == "Ljava/security/PrivilegedExceptionAction;"
                    && let Err(err) = &result
                    && let Some(cause) = exceptions::thrown_id(err)
                    && self.is_type(cause, "Ljava/lang/Exception;")?
                    && !self.is_type(cause, "Ljava/lang/RuntimeException;")?
                {
                    let wrapper = self.named("Ljava/security/PrivilegedActionException;", "")?;
                    self.capture_stack(wrapper)?;
                    self.obj_mut(wrapper)?.listener = cause;
                    return self.throw(wrapper);
                }
                return result.map(|v| v as u32);
            }
            ("Ljava/security/PrivilegedActionException;", "getException")
                if sig == "()Ljava/lang/Exception;" =>
            {
                return Ok(self.obj(this)?.listener);
            }
            (ty, _)
                if tls::manager(ty)
                    && !matches!(name, "equals" | "hashCode" | "toString" | "getClass") =>
            {
                return self.manager_api(m, args);
            }
            ("Ljavax/net/ssl/ExtendedSSLSession;", "<init>") if sig == "()V" => return Ok(0),
            (types::VM_STACK, "getStackClass2") if sig == "()Ljava/lang/Class;" => {
                // ART 由 VMStack 往外數三層。平台 API 本身沒有 DEX 框架。
                let Some(frame) = self.call_stack.iter().rev().nth(2) else {
                    return Ok(0);
                };
                return self.class_value(&frame.owner.clone());
            }
            ("Ldalvik/system/CloseGuard;", "get") if sig == "()Ldalvik/system/CloseGuard;" => {
                return self.named(&m.owner, "");
            }
            ("Ldalvik/system/CloseGuard;", "open") if sig == "(Ljava/lang/String;)V" => {
                let method = arg(1)?;
                if method == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少資源釋放方法");
                }
                self.obj_mut(this)?.listener = method;
                return Ok(0);
            }
            ("Ldalvik/system/CloseGuard;", "close") if sig == "()V" => {
                self.obj_mut(this)?.listener = 0;
                return Ok(0);
            }
            ("Ldalvik/system/CloseGuard;", "warnIfOpen") if sig == "()V" => {
                let method = self.obj(this)?.listener;
                if method != 0 && self.diagnostics.len() < 128 {
                    self.diagnostics.push(format!(
                        "CloseGuard 資源未釋放，尚未呼叫 {:.96}",
                        self.obj(method)?.text.escape_debug()
                    ));
                }
                return Ok(0);
            }
            (
                certificates::FACTORY
                | certificates::PAIR
                | certificates::GENERATOR
                | certificates::PRIVATE
                | certificates::PKCS8
                | certificates::KEY_FACTORY
                | certificates::SPEC
                | certificates::KEY,
                _,
            ) if !matches!(name, "equals" | "hashCode" | "getClass" | "toString") => {
                return self.certificate_api(m, args);
            }
            (tls_session::CERT | "Ljava/security/cert/Certificate;", "getPublicKey") => {
                return self.certificate_api(m, args);
            }
            (
                "Ljava/security/Key;" | "Ljava/security/spec/EncodedKeySpec;",
                "getEncoded" | "getFormat" | "getAlgorithm",
            ) if matches!(
                self.obj(this)?.ty.as_str(),
                certificates::KEY
                    | certificates::SPEC
                    | certificates::PRIVATE
                    | certificates::PKCS8
            ) =>
            {
                let key = Member::new(&self.obj(this)?.ty, name, sig);
                return self.certificate_api(&key, args);
            }
            (
                ec_spec::FIELD
                | ec_spec::POINT
                | ec_spec::CURVE
                | ec_spec::PARAMS
                | ec_spec::PUBLIC
                | ec_spec::NAMED
                | "Ljava/security/spec/ECField;",
                _,
            ) if !matches!(name, "getClass" | "toString") => return self.ec_spec(m, args),
            ("Ljava/lang/Object;", "hashCode" | "equals")
                if matches!(
                    self.obj(this)?.ty.as_str(),
                    ec_spec::FIELD | ec_spec::POINT | ec_spec::CURVE
                ) =>
            {
                return self.ec_spec(m, args);
            }
            ("Ljava/security/SignatureSpi;" | "Ljava/security/KeyFactorySpi;", "<init>")
                if sig == "()V" =>
            {
                return Ok(0);
            }
            (certificates::SIGNATURE, _)
                if matches!(
                    name,
                    "getInstance"
                        | "getProvider"
                        | "initVerify"
                        | "getAlgorithm"
                        | "verify"
                        | "update"
                        | "setParameter"
                ) =>
            {
                return self.signature_api(m, args);
            }
            (tls_session::SESSION | tls_session::CERT | tls_session::VERIFIER, _)
                if !matches!(name, "equals" | "hashCode" | "getClass" | "toString") =>
            {
                return self.session_api(m, args);
            }
            (provider::TYPE | provider::SECURITY | "Ljava/security/Provider$Service;", _)
                if !matches!(name, "equals" | "hashCode") =>
            {
                return self.provider_api(m, args);
            }
            (web::HTTP | web::BASE | tls::HTTPS, _)
                if !matches!(
                    name,
                    "getDefaultSSLSocketFactory"
                        | "setDefaultSSLSocketFactory"
                        | "getDefaultHostnameVerifier"
                        | "setDefaultHostnameVerifier"
                        | "equals"
                        | "hashCode"
                        | "getClass"
                        | "toString"
                ) =>
            {
                return self.connection_api(m, args);
            }
            (
                tls::SOCKET
                | "Ljava/net/Socket;"
                | tls::CONTEXT
                | tls::SPI
                | tls::FACTORY
                | tls::SERVER_FACTORY
                | "Ljavax/net/ServerSocketFactory;"
                | tls::HTTPS
                | "Ljavax/net/SocketFactory;",
                _,
            ) if !matches!(name, "equals" | "hashCode") => {
                return self.tls_api(m, args);
            }
            (big_decimal::TYPE, _) => return Ok(self.decimal_api(m, args)? as u32),
            (big_integer::TYPE, _) => return self.big_integer(m, args),
            (key_spec::SECRET | key_spec::IV | key_spec::GCM, _)
                if !matches!(name, "toString" | "wait" | "notify" | "notifyAll") =>
            {
                return self.key_spec(m, args);
            }
            (
                "Ljava/security/Key;" | "Ljavax/crypto/SecretKey;",
                "getAlgorithm" | "getFormat" | "getEncoded",
            ) if self.obj(this)?.ty == key_spec::SECRET => return self.key_spec(m, args),
            (cipher::TYPE, _) if !matches!(name, "equals" | "hashCode" | "toString") => {
                return self.cipher(m, args);
            }
            (service_loader::TYPE | service_loader::ITER, _)
                if !matches!(name, "equals" | "hashCode" | "toString") =>
            {
                return self.provider_service(m, args);
            }
            (pending_intent::TYPE, "toString") if sig == "()Ljava/lang/String;" => {
                // 只顯示工作階段的物件編號，不把附加內容或 Intent URI 帶到記錄。
                return self.string(&format!("PendingIntent{{{this:x}}}"));
            }
            (pending_intent::TYPE | pending_intent::ALARM, _)
                if !matches!(name, "toString" | "wait" | "notify" | "notifyAll") =>
            {
                return self.pending_intent(m, args);
            }
            (cipher::GENERATOR, _) if !matches!(name, "toString" | "equals" | "hashCode") => {
                return self.key_generator(m, args);
            }
            (time_zone::TYPE, _) if !matches!(name, "equals" | "hashCode" | "toString") => {
                return self.time_zone(m, args);
            }
            (digest::MAC, _)
                if !matches!(name, "hashCode" | "toString" | "equals" | "getClass") =>
            {
                return self.mac_api(m, args);
            }
            (digest::TYPE, _) => return self.digest_api(m, args),
            (byte_buffer::CHANNELS, _)
            | (byte_buffer::READER | byte_buffer::WRITER, "write" | "read" | "isOpen" | "close") => {
                return self.stream_channel(m, args);
            }
            (charset::CHAR_BUFFER, _) => return self.char_buffer(m, args),
            (byte_buffer::TYPE | byte_buffer::MAPPED, _) => {
                return self.byte_buffer(m, args).map(|v| v as u32);
            }
            ("Landroid/util/Base64;", "encode" | "encodeToString" | "decode") => {
                return self.android_base64(m, args);
            }
            (charset::CHARSET | charset::ENCODER, _) | ("Ljava/lang/String;", "getBytes") => {
                return self.charset_api(m, args);
            }
            (
                java_time::DATE
                | java_time::POSITION
                | java_time::SIMPLE
                | java_time::FORMATTER
                | java_time::ZONE
                | java_time::INSTANT
                | java_time::ZONED,
                _,
            ) if !matches!(name, "equals" | "hashCode") => {
                return self.java_time(m, args);
            }
            ("Landroid/speech/tts/UtteranceProgressListener;", "<init>") if sig == "()V" => (),
            // 工作階段沒有語音合成服務。依 Android 無可用引擎時的流程通知初始化失敗。
            ("Landroid/speech/tts/TextToSpeech;", "<init>")
                if matches!(
                    sig,
                    "(Landroid/content/Context;Landroid/speech/tts/TextToSpeech$OnInitListener;)V"
                        | "(Landroid/content/Context;Landroid/speech/tts/TextToSpeech$OnInitListener;Ljava/lang/String;)V"
                ) =>
            {
                let listener = arg(2)?;
                if listener != 0 {
                    self.invoke(
                        &Member::new(
                            "Landroid/speech/tts/TextToSpeech$OnInitListener;",
                            "onInit",
                            "(I)V",
                        ),
                        &[listener, u32::MAX],
                        0x72,
                    )?;
                }
            }
            ("Landroid/speech/tts/TextToSpeech;", "shutdown") if sig == "()V" => {
                self.obj_mut(this)?.listener = 0
            }
            ("Landroid/speech/tts/TextToSpeech;", "setOnUtteranceProgressListener")
                if sig == "(Landroid/speech/tts/UtteranceProgressListener;)I" =>
            {
                self.obj_mut(this)?.listener = arg(1)?
            }
            ("Landroid/speech/tts/TextToSpeech;", "isLanguageAvailable" | "setLanguage")
                if sig == "(Ljava/util/Locale;)I" =>
            {
                return Ok((-2i32) as u32);
            }
            ("Landroid/speech/tts/TextToSpeech;", "getVoice" | "getDefaultVoice")
                if sig == "()Landroid/speech/tts/Voice;" =>
            {
                return Ok(0);
            }
            (
                "Landroid/speech/tts/TextToSpeech;",
                "stop" | "playSilentUtterance" | "speak" | "setVoice",
            ) if sig.ends_with(")I") => return Ok(u32::MAX),
            ("Landroid/speech/tts/TextToSpeech;", "isSpeaking") if sig == "()Z" => return Ok(0),
            ("Ljava/lang/Long;", "signum") if sig == "(J)I" => {
                return Ok((pair(args, 0)? as i64).signum() as u32);
            }
            ("Ljava/lang/Integer;", "signum") if sig == "(I)I" => {
                return Ok((arg(0)? as i32).signum() as u32);
            }
            (
                audio::router::ROUTER
                | audio::router::ROUTE
                | audio::router::USER
                | audio::router::CATEGORY
                | "Landroid/media/MediaRouter$Callback;"
                | "Landroid/media/MediaRouter$SimpleCallback;"
                | "Landroid/media/MediaRouter$VolumeCallback;",
                _,
            ) if !matches!(name, "toString" | "hashCode" | "equals" | "getClass") => {
                return self.media_router(m, args);
            }
            (
                media_session::SESSION
                | media_session::CONTROL
                | media_session::TRANSPORT
                | media_session::SESSION_CB
                | media_session::CONTROL_CB,
                _,
            ) if !matches!(name, "hashCode" | "equals" | "getClass" | "toString") => {
                return self.media_api(m, args);
            }
            _ if playback::handles(m) => return Ok(self.playback(m, args)? as u32),
            (_, "setMediaController" | "getMediaController")
                if (activity || owner == "Landroid/view/Window;")
                    && matches!(
                        (name, sig),
                        (
                            "setMediaController",
                            "(Landroid/media/session/MediaController;)V"
                        ) | (
                            "getMediaController",
                            "()Landroid/media/session/MediaController;"
                        )
                    ) =>
            {
                let window = if activity {
                    self.api(
                        &Member::new(
                            "Landroid/app/Activity;",
                            "getWindow",
                            "()Landroid/view/Window;",
                        ),
                        &[this],
                    )?
                } else {
                    this
                };
                let ty = "Landroid/media/session/MediaController;";
                let key = Member::new("Landroid/view/Window;", "mediaController", ty);
                if name == "getMediaController" {
                    return Ok(self.obj(window)?.fields.get(&key).copied().unwrap_or(0) as u32);
                }
                let controller = arg(1)?;
                if controller != 0 && !self.is_type(controller, ty)? {
                    return self.exception("Ljava/lang/ClassCastException;", "無效的媒體控制器");
                }
                self.put_instance_field(window, &key, controller.into())?;
            }
            (_, "setVolumeControlStream" | "getVolumeControlStream") if activity => {
                return self.audio_call(m, args);
            }
            (
                "Landroid/media/MediaPlayer;"
                | "Landroid/media/RingtoneManager;"
                | "Landroid/media/Ringtone;"
                | "Landroid/media/AudioManager;"
                | "Landroid/media/AudioDeviceInfo;"
                | "Landroid/media/AudioDeviceCallback;"
                | "Landroid/media/PlaybackParams;"
                | "Landroid/media/AudioTrack;"
                | "Landroid/media/AudioTimestamp;"
                | "Landroid/media/AudioFormat$Builder;"
                | audio::focus::REQUEST
                | audio::focus::BUILDER
                | "Landroid/media/AudioAttributes$Builder;"
                | "Landroid/media/AudioTrack$Builder;"
                | "Landroid/media/AudioFormat;"
                | "Landroid/media/AudioAttributes;",
                _,
            ) if !matches!(name, "equals" | "hashCode") => return self.audio_call(m, args),
            (color_state::TY, _) if !matches!(name, "equals" | "hashCode" | "toString") => {
                return self.color_state_api(m, args);
            }
            (_, "mutate")
                if owner.starts_with("Landroid/graphics/drawable/")
                    && sig == "()Landroid/graphics/drawable/Drawable;" =>
            {
                // 每次讀取資源都建立獨立 Drawable，僅唯讀的像素資料共用。
                return Ok(this);
            }
            (_, "setTintList" | "setImageTintList")
                if (view && name == "setImageTintList"
                    || owner.starts_with("Landroid/graphics/drawable/"))
                    && sig == "(Landroid/content/res/ColorStateList;)V" =>
            {
                let list = arg(1)?;
                if list != 0 {
                    self.obj(list)?;
                }
                let v = self.view_mut(this)?;
                v.tint_list = list;
                if name == "setTintList" {
                    v.tint = None;
                }
                self.invalidate_frame();
            }
            (_, "setTintMode" | "setImageTintMode")
                if (view && name == "setImageTintMode"
                    || owner.starts_with("Landroid/graphics/drawable/"))
                    && sig == "(Landroid/graphics/PorterDuff$Mode;)V" =>
            {
                self.view_mut(this)?.tint_mode = arg(1)?;
                self.invalidate_frame();
            }
            (_, "getImageTintMode") if view && sig == "()Landroid/graphics/PorterDuff$Mode;" => {
                return Ok(self.obj(this)?.tint_mode);
            }
            (_, "getImageTintList") if view && sig == "()Landroid/content/res/ColorStateList;" => {
                return Ok(self.obj(this)?.tint_list);
            }
            (_, "setTint") if owner.starts_with("Landroid/graphics/drawable/") && sig == "(I)V" => {
                self.view_mut(this)?.tint = Some(arg(1)?);
                self.view_mut(this)?.tint_list = 0;
                self.invalidate_frame();
            }
            (_, "getColorFilter")
                if (view || owner.starts_with("Landroid/graphics/drawable/"))
                    && sig == "()Landroid/graphics/ColorFilter;" =>
            {
                return Ok(self.obj(this)?.color_filter);
            }
            (_, "setColorFilter" | "clearColorFilter")
                if (view || owner.starts_with("Landroid/graphics/drawable/"))
                    && matches!(
                        (name, sig),
                        (
                            "setColorFilter",
                            "(I)V"
                                | "(ILandroid/graphics/PorterDuff$Mode;)V"
                                | "(Landroid/graphics/ColorFilter;)V"
                        ) | ("clearColorFilter", "()V")
                    ) =>
            {
                let filter = match sig {
                    "()V" => 0,
                    "(Landroid/graphics/ColorFilter;)V" => arg(1)?,
                    _ => {
                        let ty = "Landroid/graphics/PorterDuff$Mode;";
                        let mode = match args.get(2) {
                            Some(id) => *id,
                            None => self.static_field(&Member::new(ty, "SRC_ATOP", ty))? as u32,
                        };
                        let f = self.named(graphics::PORTER, "")?;
                        self.filter_api(
                            &Member::new(
                                graphics::PORTER,
                                "<init>",
                                "(ILandroid/graphics/PorterDuff$Mode;)V",
                            ),
                            &[f, arg(1)?, mode],
                        )?;
                        f
                    }
                };
                if filter != 0 {
                    ensure!(
                        matches!(
                            self.obj(filter)?.ty.as_str(),
                            graphics::PORTER | graphics::BLEND_FILTER | graphics::LIGHTING
                        ),
                        "尚未支援此圖像濾鏡"
                    );
                }
                self.view_mut(this)?.color_filter = filter;
                self.invalidate_frame();
            }
            (_, "setTooltipText") if view && sig == "(Ljava/lang/CharSequence;)V" => {
                self.view_mut(this)?.tooltip = arg(1)?
            }
            (_, "getTooltipText") if view && sig == "()Ljava/lang/CharSequence;" => {
                return Ok(self.obj(this)?.tooltip);
            }
            (
                "Landroid/graphics/drawable/Drawable;"
                | "Landroid/graphics/drawable/Drawable$ConstantState;",
                "<init>",
            ) if sig == "()V" => {
                self.obj(this)?;
            }
            (_, "getConstantState")
                if owner.starts_with("Landroid/graphics/drawable/")
                    && sig == "()Landroid/graphics/drawable/Drawable$ConstantState;" =>
            {
                let source = self.drawable_copy(this, 0)?;
                if source == 0 {
                    return Ok(0);
                }
                let state = self.named("Landroid/graphics/drawable/Drawable$ConstantState;", "")?;
                self.obj_mut(state)?.listener = source;
                return Ok(state);
            }
            ("Landroid/graphics/drawable/Drawable$ConstantState;", "newDrawable")
                if sig == "()Landroid/graphics/drawable/Drawable;"
                    && self.obj(this)?.ty == owner
                    && self.obj(this)?.listener != 0 =>
            {
                return self.drawable_copy(self.obj(this)?.listener, 0);
            }
            ("Landroid/graphics/drawable/Drawable$ConstantState;", "getChangingConfigurations")
                if sig == "()I" =>
            {
                return Ok(0);
            }
            ("Landroid/graphics/drawable/Drawable$ConstantState;", "newDrawable")
                if matches!(
                    sig,
                    "(Landroid/content/res/Resources;)Landroid/graphics/drawable/Drawable;"
                        | "(Landroid/content/res/Resources;Landroid/content/res/Resources$Theme;)Landroid/graphics/drawable/Drawable;"
                ) =>
            {
                let override_sig = if args.len() == 3 {
                    "(Landroid/content/res/Resources;)Landroid/graphics/drawable/Drawable;"
                } else {
                    "()Landroid/graphics/drawable/Drawable;"
                };
                return Ok(self.invoke(
                    &Member::new(owner, name, override_sig),
                    &args[..args.len() - 1],
                    0x6e,
                )? as u32);
            }
            (
                "Landroid/graphics/drawable/Drawable;"
                | "Landroid/graphics/drawable/Drawable$ConstantState;",
                "canApplyTheme",
            ) if sig == "()Z" => return Ok(0),
            (
                selector::SELECTOR,
                "<init>"
                | "addState"
                | "getStateCount"
                | "getStateSet"
                | "getStateDrawable"
                | "getStateDrawableIndex"
                | "findStateDrawableIndex",
            ) => return self.selector_api(m, args),
            ("Landroid/graphics/drawable/Drawable;", "isStateful") if sig == "()Z" => {
                if self.obj(this)?.ty == selector::SELECTOR
                    || self.obj(this)?.tint_list != 0
                        && !self.obj(self.obj(this)?.tint_list)?.items.is_empty()
                {
                    return Ok(1);
                }
                return Ok(
                    (self.obj(this)?.ty == "Landroid/graphics/drawable/RippleDrawable;").into(),
                );
            }
            ("Landroid/graphics/drawable/Drawable;", "setCallback")
                if sig == "(Landroid/graphics/drawable/Drawable$Callback;)V" =>
            {
                let cb = arg(1)?;
                self.view_mut(this)?.drawable_callback = cb;
            }
            ("Landroid/graphics/drawable/Drawable;", "getCallback")
                if sig == "()Landroid/graphics/drawable/Drawable$Callback;" =>
            {
                return Ok(self.obj(this)?.drawable_callback);
            }
            (_, "setAutoMirrored")
                if owner.starts_with("Landroid/graphics/drawable/") && sig == "(Z)V" =>
            {
                let rtl = arg(1)? != 0;
                if self.obj(this)?.mirror_rtl != rtl {
                    self.view_mut(this)?.mirror_rtl = rtl;
                    self.invalidate_frame();
                }
            }
            (_, "isAutoMirrored")
                if owner.starts_with("Landroid/graphics/drawable/") && sig == "()Z" =>
            {
                return Ok(self.obj(this)?.mirror_rtl.into());
            }
            ("Landroid/graphics/drawable/Drawable;", "setLayoutDirection") if sig == "(I)Z" => {
                let dir = arg(1)?;
                if dir == self.obj(this)?.drawable_dir {
                    return Ok(0);
                }
                self.view_mut(this)?.drawable_dir = dir;
                return Ok(self.invoke(
                    &Member::new(owner, "onLayoutDirectionChanged", "(I)Z"),
                    &[this, dir],
                    0x6e,
                )? as u32);
            }
            ("Landroid/graphics/drawable/Drawable;", "getLayoutDirection") if sig == "()I" => {
                return Ok(self.obj(this)?.drawable_dir);
            }
            ("Landroid/graphics/drawable/Drawable;", "onLayoutDirectionChanged")
                if sig == "(I)Z" =>
            {
                return Ok(0);
            }
            ("Landroid/graphics/drawable/Drawable;", "onStateChange") if sig == "([I)Z" => {
                return Ok(0);
            }
            ("Landroid/graphics/drawable/Drawable;", "getOpticalInsets")
                if sig == "()Landroid/graphics/Insets;" =>
            {
                // 光學邊界與內容內距不同。狀態圖示使用目前的子圖，InsetDrawable 再加上外框。
                let obj = self.obj(this)?;
                let (child, mut edges) = match obj.ty.as_str() {
                    selector::SELECTOR => (self.selected_drawable(this)?, [0; 4]),
                    shapes::INSET | shapes::WRAPPER => (obj.listener, obj.padding),
                    _ => (0, [0; 4]),
                };
                if child != 0 && child != this {
                    ensure!(self.platform_depth < 32, "圖示光學邊界層級過深");
                    let inner = self.invoke(&Member::new(owner, name, sig), &[child], 0x6e)? as u32;
                    if edges == [0; 4] {
                        return Ok(inner);
                    }
                    for (value, edge) in edges.iter_mut().zip(self.obj(inner)?.padding) {
                        *value = value.wrapping_add(edge);
                    }
                }
                return self.edge_object(edges);
            }
            ("Landroid/graphics/drawable/Drawable;", "getPadding")
                if sig == "(Landroid/graphics/Rect;)Z" =>
            {
                let out = arg(1)?;
                if out == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少內距矩形");
                }
                let mut pad = self.obj(this)?.padding;
                if self.obj(this)?.ty == selector::SELECTOR {
                    let children = self.obj(this)?.items.clone();
                    ensure!(self.platform_depth < 32, "圖像內距層級過深");
                    for pair in children.chunks_exact(2) {
                        if pair[1] != 0
                            && self.invoke(&Member::new(owner, name, sig), &[pair[1], out], 0x6e)?
                                != 0
                        {
                            for (p, value) in pad.iter_mut().zip(self.edges(out)?) {
                                *p = (*p).max(value.max(0) as u32);
                            }
                        }
                    }
                }
                self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[out, pad[0], pad[1], pad[2], pad[3]],
                )?;
                return Ok((pad != [0; 4]).into());
            }
            (
                shapes::DRAW | shapes::PAINT_DRAW | "Landroid/graphics/drawable/GradientDrawable;",
                "setPadding",
            ) if sig == "(IIII)V" => {
                self.view_mut(this)?.padding = [arg(1)?, arg(2)?, arg(3)?, arg(4)?];
                self.invalidate_frame();
            }
            (shapes::DRAW | shapes::PAINT_DRAW, "setPadding")
                if sig == "(Landroid/graphics/Rect;)V" =>
            {
                let r = arg(1)?;
                self.view_mut(this)?.padding = if r == 0 {
                    [0; 4]
                } else {
                    self.edges(r)?.map(|v| v as u32)
                };
                self.invalidate_frame();
            }
            ("Landroid/graphics/drawable/Drawable;", "getState") if sig == "()[I" => {
                let values = self.obj(this)?.high_words.clone();
                let id = self.array("[I", values.len())?;
                self.obj_mut(id)?.items = values;
                return Ok(id);
            }
            ("Landroid/graphics/drawable/Drawable;", "getCurrent")
                if sig == "()Landroid/graphics/drawable/Drawable;" =>
            {
                if self.obj(this)?.ty == selector::SELECTOR {
                    return Ok(self.obj(this)?.listener);
                }
                return Ok(this);
            }
            ("Landroid/graphics/drawable/Drawable;", "isVisible") if sig == "()Z" => {
                return Ok((!self.obj(this)?.hidden).into());
            }
            (
                "Landroid/graphics/drawable/Drawable;",
                "getIntrinsicWidth" | "getIntrinsicHeight",
            ) if sig == "()I" => {
                if (self.obj(this)?.image != 0 || self.is_type(this, gradient::TY)?)
                    && let Some(size) = self.obj(this)?.measured
                {
                    return Ok(size[usize::from(name == "getIntrinsicHeight")]);
                }
                if self.obj(this)?.ty == selector::SELECTOR {
                    let child = self.selected_drawable(this)?;
                    if child == 0 || child == this {
                        return Ok(u32::MAX);
                    }
                    return self
                        .invoke(&Member::new(owner, name, sig), &[child], 0x6e)
                        .map(|v| v as u32);
                }
                if self.obj(this)?.ty == "Landroid/graphics/drawable/BitmapDrawable;" {
                    let bitmap = self.obj(this)?.listener;
                    if bitmap == 0 {
                        return Ok(u32::MAX);
                    }
                    let op = if name == "getIntrinsicWidth" {
                        "getScaledWidth"
                    } else {
                        "getScaledHeight"
                    };
                    return self.bitmap_api(
                        &Member::new("Landroid/graphics/Bitmap;", op, "(I)I"),
                        &[bitmap, 160],
                    );
                }
                return Ok(u32::MAX);
            }
            ("Landroid/graphics/drawable/Drawable;", "onBoundsChange")
                if sig == "(Landroid/graphics/Rect;)V" =>
            {
                ()
            }
            ("Landroid/graphics/drawable/Drawable;", "scheduleSelf" | "unscheduleSelf")
                if matches!(
                    (name, sig),
                    ("scheduleSelf", "(Ljava/lang/Runnable;J)V")
                        | ("unscheduleSelf", "(Ljava/lang/Runnable;)V")
                ) =>
            {
                let cb = self.obj(this)?.drawable_callback;
                if cb != 0 {
                    let (op, proto) = if name == "scheduleSelf" {
                        (
                            "scheduleDrawable",
                            "(Landroid/graphics/drawable/Drawable;Ljava/lang/Runnable;J)V",
                        )
                    } else {
                        (
                            "unscheduleDrawable",
                            "(Landroid/graphics/drawable/Drawable;Ljava/lang/Runnable;)V",
                        )
                    };
                    let mut call = vec![cb];
                    call.extend_from_slice(args);
                    self.invoke(
                        &Member::new("Landroid/graphics/drawable/Drawable$Callback;", op, proto),
                        &call,
                        0x72,
                    )?;
                }
            }
            ("Landroid/graphics/drawable/Drawable;", "invalidateSelf") if sig == "()V" => {
                let cb = self.obj(this)?.drawable_callback;
                if cb != 0 {
                    self.invoke(
                        &Member::new(
                            "Landroid/graphics/drawable/Drawable$Callback;",
                            "invalidateDrawable",
                            "(Landroid/graphics/drawable/Drawable;)V",
                        ),
                        &[cb, this],
                        0x72,
                    )?;
                } else {
                    self.invalidate_frame();
                }
            }
            (
                "Landroid/graphics/BitmapShader;"
                | "Landroid/graphics/LinearGradient;"
                | "Landroid/graphics/RadialGradient;",
                "<init>" | "setLocalMatrix",
            )
            | ("Landroid/graphics/Shader;", "setLocalMatrix") => {
                return self.shader_api(m, args);
            }
            ("Landroid/view/Gravity;", "getAbsoluteGravity") if sig == "(II)I" => {
                return Ok(absolute_gravity(this, arg(1)?));
            }
            ("Landroid/view/Gravity;", "isVertical" | "isHorizontal") if sig == "(I)Z" => {
                let mask = if name == "isVertical" { 0x70 } else { 0x800007 };
                return Ok(((this as i32) > 0 && this & mask != 0).into());
            }
            ("Landroid/view/Gravity;", "apply") if args.len() == 5 || args.len() == 6 => {
                let [l, t, r, b] = self.edges(arg(3)?)?;
                let g = absolute_gravity(this, args.get(5).copied().unwrap_or(0));
                let align = |start: i32, end: i32, len: u32, mask: u32| {
                    let len = i64::from(len as i32);
                    let (s, e) = (start as i64, end as i64);
                    let a = match mask & 6 {
                        2 | 6 => s,
                        4 => e - len,
                        _ => s + (e - s - len) / 2,
                    };
                    let b = if mask & 6 == 6 { e } else { a + len };
                    if mask & 8 != 0 {
                        (a.max(s) as u32, b.min(e) as u32)
                    } else {
                        (a as u32, b as u32)
                    }
                };
                let (x1, x2) = align(l, r, arg(1)?, g);
                let (y1, y2) = align(t, b, arg(2)?, g >> 4);
                return self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[arg(4)?, x1, y1, x2, y2],
                );
            }
            ("Landroid/widget/BaseAdapter;", "<init>") if sig == "()V" => (),
            ("Landroid/text/Editable$Factory;", "<init>") if sig == "()V" => (),
            ("Landroid/text/Editable$Factory;", "getInstance")
                if sig == "()Landroid/text/Editable$Factory;" =>
            {
                let key = Member::new(owner, "sInstance", owner);
                if let Some(id) = self.statics.get(&key) {
                    return Ok(*id as u32);
                }
                let id = self.named(owner, "")?;
                self.statics.insert(key, id.into());
                return Ok(id);
            }
            ("Landroid/text/Editable$Factory;", "newEditable")
                if sig == "(Ljava/lang/CharSequence;)Landroid/text/Editable;" =>
            {
                let value = arg(1)?;
                let text = self.obj(value)?.text.clone();
                let spans = self.obj(value)?.spans.clone();
                let buffer = self.named("Landroid/text/SpannableStringBuilder;", &text)?;
                self.charge(spans.len() * 16)?;
                self.view_mut(buffer)?.spans = spans;
                return Ok(buffer);
            }
            (_, "setEditableFactory") if view && sig == "(Landroid/text/Editable$Factory;)V" => {
                self.obj(arg(1)?)?;
                self.view_mut(this)?.edit_factory = arg(1)?;
                self.reset_buffer(this)?;
                self.editable_buffer(this)?;
            }
            ("Landroid/graphics/drawable/ColorDrawable;", "<init>" | "setColor")
                if sig == "(I)V" || (name == "<init>" && sig == "()V") =>
            {
                let color = args.get(1).copied().unwrap_or(0);
                self.obj_mut(this)?.scalar = (1u64 << 32) | u64::from(color);
                self.view_mut(this)?.background = Some(color);
                if name == "setColor" {
                    self.invalidate_frame();
                }
            }
            (_, "getColor" | "getAlpha")
                if sig == "()I"
                    && owner.starts_with("Landroid/graphics/drawable/")
                    && self.obj(this)?.ty == "Landroid/graphics/drawable/ColorDrawable;" =>
            {
                let color = self.obj(this)?.background.unwrap_or_default();
                return Ok(if name == "getColor" {
                    color
                } else {
                    color >> 24
                });
            }
            (_, "setAlpha")
                if sig == "(I)V"
                    && owner.starts_with("Landroid/graphics/drawable/")
                    && self.obj(this)?.ty == "Landroid/graphics/drawable/ColorDrawable;" =>
            {
                let value = self.obj(this)?;
                let color = if value.scalar >> 32 != 0 {
                    value.scalar as u32
                } else {
                    value.background.unwrap_or_default()
                };
                let alpha = (arg(1)? as i32).clamp(0, 255) as u32;
                let effective = ((color >> 24) * (alpha + (alpha >> 7))) >> 8;
                self.obj_mut(this)?.scalar = (1u64 << 32) | u64::from(color);
                self.view_mut(this)?.background = Some((color & 0xffffff) | (effective << 24));
                self.invalidate_frame();
            }
            (_, "setAlpha")
                if owner.starts_with("Landroid/graphics/drawable/") && sig == "(I)V" =>
            {
                self.view_mut(this)?.drawable_alpha = Some((arg(1)? as i32).clamp(0, 255) as u8);
                self.invalidate_frame();
            }
            (_, "getAlpha") if owner.starts_with("Landroid/graphics/drawable/") && sig == "()I" => {
                return Ok(self.obj(this)?.drawable_alpha.unwrap_or(255) as u32);
            }
            ("Landroid/graphics/drawable/RippleDrawable;", "<init>")
                if sig
                    == "(Landroid/content/res/ColorStateList;Landroid/graphics/drawable/Drawable;Landroid/graphics/drawable/Drawable;)V" =>
            {
                let content = arg(2)?;
                let color = self.obj(arg(1)?)?.background;
                let bg = if content == 0 {
                    None
                } else {
                    self.obj(content)?.background
                };
                let o = self.view_mut(this)?;
                o.color = color;
                o.background = bg;
                self.obj_mut(this)?.scalar = u32::MAX.into();
                self.ripple_layers(this, content, arg(3)?)?;
            }
            ("Landroid/graphics/drawable/RippleDrawable;", "setColor")
                if sig == "(Landroid/content/res/ColorStateList;)V" =>
            {
                self.view_mut(this)?.color = self.obj(arg(1)?)?.background
            }
            ("Landroid/graphics/drawable/RippleDrawable;", "setRadius") if sig == "(I)V" => {
                self.obj_mut(this)?.scalar = arg(1)?.into()
            }
            (_, "getLevel") if owner.starts_with("Landroid/graphics/drawable/") && sig == "()I" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/graphics/drawable/Drawable;",
                        "mLevel",
                        "I",
                    ))
                    .copied()
                    .unwrap_or_default() as u32);
            }
            (_, "setLevel")
                if owner.starts_with("Landroid/graphics/drawable/") && sig == "(I)Z" =>
            {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/graphics/drawable/Drawable;", "mLevel", "I"),
                    arg(1)?.into(),
                );
                // 靜態圖像沒有 onLevelChange 引發的外觀變化。
                return Ok(0);
            }
            (_, "setImageLevel") if view && sig == "(I)V" => {
                let image = self.api(
                    &Member::new(
                        "Landroid/widget/ImageView;",
                        "getDrawable",
                        "()Landroid/graphics/drawable/Drawable;",
                    ),
                    &[this],
                )?;
                if image != 0 {
                    self.api(
                        &Member::new("Landroid/graphics/drawable/Drawable;", "setLevel", "(I)Z"),
                        &[image, arg(1)?],
                    )?;
                }
            }
            ("Landroid/graphics/drawable/RippleDrawable;", "getRadius") if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            (
                "Landroid/graphics/drawable/RippleDrawable;"
                | "Landroid/graphics/drawable/Drawable;",
                "getBounds" | "getDirtyBounds" | "setBounds" | "copyBounds" | "getHotspotBounds"
                | "setHotspotBounds",
            ) => {
                let mut rect = self.obj(this)?.drawable_rect;
                if rect == 0 {
                    rect = self.named(graphics::RECT, "")?;
                    self.view_mut(this)?.drawable_rect = rect;
                }
                match (name, sig) {
                    ("setBounds", "(IIII)V" | "(Landroid/graphics/Rect;)V") => {
                        let edges = if args.len() == 2 {
                            self.edges(arg(1)?)?
                        } else {
                            [
                                arg(1)? as i32,
                                arg(2)? as i32,
                                arg(3)? as i32,
                                arg(4)? as i32,
                            ]
                        };
                        if self.edges(rect)? != edges {
                            let [l, t, r, b] = edges.map(|n| n as u32);
                            self.rect_api(
                                &Member::new(graphics::RECT, "set", "(IIII)V"),
                                &[rect, l, t, r, b],
                            )?;
                            if matches!(
                                self.obj(this)?.ty.as_str(),
                                shapes::INSET | shapes::WRAPPER
                            ) {
                                self.inset_bounds(this)?;
                            }
                            if self.graphics.layers.contains_key(&this) {
                                self.layer_bounds(this)?;
                            }
                            if self.obj(this)?.ty == selector::SELECTOR {
                                let child = self.selected_drawable(this)?;
                                if child != 0 && child != this {
                                    self.invoke(
                                        &Member::new(
                                            owner,
                                            "setBounds",
                                            "(Landroid/graphics/Rect;)V",
                                        ),
                                        &[child, rect],
                                        0x6e,
                                    )?;
                                }
                            }
                            self.lifecycle(
                                this,
                                "onBoundsChange",
                                "(Landroid/graphics/Rect;)V",
                                &[this, rect],
                            )?;
                        }
                        return Ok(0);
                    }
                    ("setHotspotBounds", "(IIII)V") => {
                        let key = Member::new(owner, "mHotspotBounds", graphics::RECT);
                        let target = if let Some(&v) = self.obj(this)?.fields.get(&key) {
                            v as u32
                        } else {
                            let value = self.named(graphics::RECT, "")?;
                            self.put_instance_field(this, &key, value.into())?;
                            value
                        };
                        return self.rect_api(
                            &Member::new(graphics::RECT, "set", sig),
                            &[target, arg(1)?, arg(2)?, arg(3)?, arg(4)?],
                        );
                    }
                    ("copyBounds" | "getHotspotBounds", "(Landroid/graphics/Rect;)V")
                    | ("copyBounds", "()Landroid/graphics/Rect;") => {
                        if name == "getHotspotBounds" {
                            if let Some(&r) = self.obj(this)?.fields.get(&Member::new(
                                owner,
                                "mHotspotBounds",
                                graphics::RECT,
                            )) {
                                rect = r as u32;
                            }
                        }
                        let dst = if args.len() == 1 {
                            self.named(graphics::RECT, "")?
                        } else {
                            arg(1)?
                        };
                        if dst == 0 {
                            return self
                                .exception("Ljava/lang/NullPointerException;", "缺少輸出矩形");
                        }
                        self.rect_api(
                            &Member::new(graphics::RECT, "set", "(Landroid/graphics/Rect;)V"),
                            &[dst, rect],
                        )?;
                        return Ok(if args.len() == 1 { dst } else { 0 });
                    }
                    ("getBounds" | "getDirtyBounds", "()Landroid/graphics/Rect;") => {
                        return Ok(rect);
                    }
                    _ => bail!("無效的圖形邊界"),
                }
            }
            (
                "Landroid/graphics/drawable/RippleDrawable;"
                | "Landroid/graphics/drawable/Drawable;",
                "setState",
            ) if sig == "([I)Z" => {
                let state = arg(1)?;
                let values = if state == 0 {
                    vec![]
                } else {
                    self.obj(state)?.items.clone()
                };
                let old = &self.obj(this)?.high_words;
                if *old == values {
                    return Ok(0);
                }
                self.charge(4 * values.len().saturating_sub(old.len()))?;
                let obj = self.view_mut(this)?;
                obj.pressed = values.contains(&0x010100a7);
                self.obj_mut(this)?.high_words = values;
                if self.obj(this)?.ty == selector::SELECTOR {
                    return self.selector_refresh(this);
                }
                if self.obj(this)?.ty == "Landroid/graphics/drawable/RippleDrawable;" {
                    self.invalidate_frame();
                    return Ok(1);
                }
                return Ok(self.invoke(
                    &Member::new(owner, "onStateChange", "([I)Z"),
                    &[this, state],
                    0x6e,
                )? as u32);
            }
            (
                "Landroid/graphics/drawable/RippleDrawable;"
                | "Landroid/graphics/drawable/Drawable;",
                "setVisible",
            ) if sig == "(ZZ)Z" => {
                let hidden = arg(1)? == 0;
                return Ok(
                    (std::mem::replace(&mut self.view_mut(this)?.hidden, hidden) != hidden).into(),
                );
            }
            (
                "Landroid/graphics/drawable/RippleDrawable;"
                | "Landroid/graphics/drawable/Drawable;",
                "setHotspot",
            ) if sig == "(FF)V" => {
                // 避免把熱點座標寫入 StateListDrawable 的狀態配對與漸層圖示的筆畫。
                let target = self.selected_drawable(this)?;
                if target != 0
                    && self.obj(target)?.ty == "Landroid/graphics/drawable/RippleDrawable;"
                {
                    self.obj_mut(target)?.items = vec![arg(1)?, arg(2)?];
                }
            }
            ("Landroid/view/Window;", "setBackgroundDrawable")
                if sig == "(Landroid/graphics/drawable/Drawable;)V" =>
            {
                let drawable = arg(1)?;
                let color = if drawable == 0 {
                    None
                } else {
                    self.obj(drawable)?.background
                };
                self.view_mut(this)?.background = color;
                if let Some(dialog) = self.builders.get(&self.obj(this)?.listener)
                    && dialog.screen != 0
                {
                    self.view_mut(dialog.screen)?.background = color;
                    self.invalidate_frame();
                }
            }
            ("Landroid/content/res/Resources;", "getXml" | "getLayout" | "getAnimation")
                if sig == "(I)Landroid/content/res/XmlResourceParser;" =>
            {
                return self.open_xml(arg(1)?);
            }
            ("Landroid/util/Xml;", "asAttributeSet")
                if sig == "(Lorg/xmlpull/v1/XmlPullParser;)Landroid/util/AttributeSet;" =>
            {
                ensure!(
                    this == 0 || self.is_type(this, "Landroid/util/AttributeSet;")?,
                    "尚未支援一般文字 XML 屬性集"
                );
                return Ok(this);
            }
            (owner, "getContentUri")
                if owner.starts_with("Landroid/provider/MediaStore$")
                    && sig == "(Ljava/lang/String;)Landroid/net/Uri;" =>
            {
                let volume = self.text(this)?;
                return self.media_store_uri(owner, &volume);
            }
            ("Landroid/util/TimeUtils;", "getTimeZoneDatabaseVersion")
            | ("Landroid/icu/util/TimeZone;", "getTZDataVersion")
                if sig == "()Ljava/lang/String;" =>
            {
                return self.string(jiff_tzdb::VERSION.unwrap_or("unknown"));
            }
            (xml_parser::TYPE | "Landroid/util/AttributeSet;", _)
                if !matches!(name, "toString" | "equals" | "hashCode") =>
            {
                return self.parser_api(m, args);
            }
            ("Landroid/content/res/Resources;", "getValue")
                if sig == "(ILandroid/util/TypedValue;Z)V" =>
            {
                let resource = arg(1)?;
                let value = self.resource_entry(resource, arg(3)? != 0)?;
                self.write_typed_value(arg(2)?, resource, value)?;
            }
            ("Landroid/util/TypedValue;", "<init>") if sig == "()V" => (),
            (
                _,
                "setDefaultFocusHighlightEnabled"
                | "setKeyboardNavigationCluster"
                | "setFocusedByDefault",
            ) if view && sig == "(Z)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/view/View;", &name[3..], "Z"),
                    arg(1)?.into(),
                );
            }
            (
                _,
                "getDefaultFocusHighlightEnabled"
                | "isKeyboardNavigationCluster"
                | "isFocusedByDefault",
            ) if view && sig == "()Z" => {
                let property = name.strip_prefix("get").unwrap_or(&name[2..]);
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new("Landroid/view/View;", property, "Z"))
                    .copied()
                    .unwrap_or((property == "DefaultFocusHighlightEnabled") as u64)
                    as u32);
            }
            (_, "setFocusable") if view && matches!(sig, "(I)V" | "(Z)V") => {
                let obj = self.view_mut(this)?;
                obj.focusable = arg(1)? & 0x11;
                if obj.focusable == 0 {
                    obj.focusable_in_touch = false;
                }
            }
            (_, "setFocusableInTouchMode") if view && sig == "(Z)V" => {
                let obj = self.view_mut(this)?;
                obj.focusable_in_touch = arg(1)? != 0;
                if obj.focusable_in_touch {
                    obj.focusable = 1;
                }
            }
            (_, "isFocusableInTouchMode") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.focusable_in_touch as u32);
            }
            (_, "getFocusable") if view && sig == "()I" => return Ok(self.obj(this)?.focusable),
            (_, "isFocusable") if view && sig == "()Z" => {
                let obj = self.obj(this)?;
                return Ok(
                    (obj.focusable == 1 || obj.focusable == 16 && obj.click.is_some()) as u32,
                );
            }
            (
                _,
                "setDescendantFocusability"
                | "getDescendantFocusability"
                | "getFocusedChild"
                | "findFocus"
                | "hasFocusable"
                | "isFocused"
                | "hasFocus"
                | "clearFocus"
                | "requestFocus",
            ) if view => return self.focus_operation(m, args),
            (_, "setFitsSystemWindows") if view && sig == "(Z)V" => {
                self.view_mut(this)?.fits_system_windows = arg(1)? != 0
            }
            (_, "getFitsSystemWindows") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.fits_system_windows.into());
            }
            (_, "animate") if view && sig == "()Landroid/view/ViewPropertyAnimator;" => {
                return self.property_controller(this);
            }
            (_, "getLayerType") if view && sig == "()I" => return Ok(self.obj(this)?.view_layer),
            (_, "setLayerType") if view && sig == "(ILandroid/graphics/Paint;)V" => {
                let kind = arg(1)?;
                if kind > 2 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的檢視圖層");
                }
                self.view_mut(this)?.view_layer = kind;
                self.invalidate_frame();
            }
            (_, "setLayoutDirection") if view && sig == "(I)V" => {
                self.view_mut(this)?.layout_direction = Some(arg(1)? & 3);
                self.invalidate_frame();
            }
            (_, "getLayoutDirection") if view && sig == "()I" => {
                return self.layout_dir(this);
            }
            // AOSP View 未啟用屬性偵錯時，立即返回，不保留已解析的 TypedArray。
            (_, "saveAttributeDataForStyleable")
                if view
                    && sig
                        == "(Landroid/content/Context;[ILandroid/util/AttributeSet;Landroid/content/res/TypedArray;II)V" =>
            {
                ensure!(args.len() == 7, "缺少樣式檢查參數");
                return Ok(0);
            }
            (_, "setOnKeyListener") if view && sig == "(Landroid/view/View$OnKeyListener;)V" => {
                self.view_mut(this)?.on_key = arg(1)?;
            }
            (
                "Landroid/view/KeyEvent;",
                "getAction" | "getKeyCode" | "getRepeatCount" | "getUnicodeChar" | "getMetaState"
                | "getSource" | "getDeviceId",
            ) if sig == "()I" => {
                let key = self.obj(this)?;
                return Ok(match name {
                    "getAction" => key.id,
                    "getKeyCode" => key.scalar as u32,
                    "getUnicodeChar" => (key.scalar >> 32) as u32,
                    "getSource" => 0x101,
                    _ => 0,
                });
            }
            (_, "setOnFocusChangeListener")
                if view && sig == "(Landroid/view/View$OnFocusChangeListener;)V" =>
            {
                self.view_mut(this)?.focus_listener = arg(1)?
            }
            (_, "getOnFocusChangeListener")
                if view && sig == "()Landroid/view/View$OnFocusChangeListener;" =>
            {
                return Ok(self.obj(this)?.focus_listener);
            }
            (input_devices::MANAGER | input_devices::DEVICE | input_devices::RANGE, _)
                if !matches!(name, "toString" | "equals" | "hashCode") =>
            {
                return self.input_devices(m, args);
            }
            ("Landroid/view/inputmethod/InputMethodManager;", "isActive")
                if matches!(sig, "()Z" | "(Landroid/view/View;)Z") =>
            {
                return Ok((self.focus != 0
                    && self.obj(self.focus)?.is_editor()
                    && (args.len() == 1 || arg(1)? == self.focus))
                    .into());
            }
            // 桌面輸入由實體鍵盤提供，沒有可顯示的 Android 軟鍵盤。
            ("Landroid/view/inputmethod/InputMethodManager;", "showSoftInput")
                if sig == "(Landroid/view/View;I)Z" =>
            {
                return Ok(0);
            }
            ("Landroid/view/inputmethod/InputMethodManager;", "hideSoftInputFromWindow")
                if sig == "(Landroid/os/IBinder;I)Z" =>
            {
                return Ok(0);
            }
            (
                "Landroid/transition/AutoTransition;" | "Landroid/transition/TransitionSet;",
                "<init>",
            ) if sig == "()V" => self.obj_mut(this)?.scalar = u64::MAX,
            (
                "Landroid/transition/AutoTransition;" | "Landroid/transition/TransitionSet;",
                "setDuration",
            ) if sig.starts_with("(J)") => {
                self.obj_mut(this)?.scalar = pair(args, 1)?;
                return Ok(this);
            }
            ("Landroid/transition/TransitionManager;", "beginDelayedTransition")
                if sig.starts_with("(Landroid/view/ViewGroup;") =>
            {
                // 目前只排入下一幀的最終版面。
                self.view_mut(this)?.layout_requested = true;
                self.invalidate_frame();
            }
            (_, "setStateListAnimator")
                if view && sig == "(Landroid/animation/StateListAnimator;)V" =>
            {
                self.set_view_animator(this, arg(1)?)?
            }
            (_, "getStateListAnimator")
                if view && sig == "()Landroid/animation/StateListAnimator;" =>
            {
                return Ok(self.obj(this)?.state_animator);
            }
            (_, "isActivated") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.activated.into());
            }
            (_, "isEnabled") if view && sig == "()Z" => {
                return Ok((!self.obj(this)?.disabled).into());
            }
            (_, "setPressed" | "setSelected" | "setEnabled" | "setActivated")
                if view && sig == "(Z)V" =>
            {
                let state = arg(1)? != 0;
                let obj = self.view_mut(this)?;
                match name {
                    "setPressed" => obj.pressed = state,
                    "setSelected" => obj.selected = state,
                    "setEnabled" => obj.disabled = !state,
                    _ => obj.activated = state,
                }
                self.refresh_state_animator(this)?;
                self.invalidate_frame();
            }
            (_, "isPressed") if view && sig == "()Z" => return Ok(self.obj(this)?.pressed as u32),
            (_, "setSoundEffectsEnabled") if view && sig == "(Z)V" => {
                self.view_mut(this)?.no_click_sound = arg(1)? == 0
            }
            (_, "isSoundEffectsEnabled") if view && sig == "()Z" => {
                return Ok((!self.obj(this)?.no_click_sound).into());
            }
            // 此工作階段在 Settings.System 關閉系統按鍵音，不影響應用程式的 MediaPlayer。
            (_, "shouldDelayChildPressedState") if view && sig == "()Z" => {
                return Ok(matches!(
                    owner,
                    "Landroid/widget/ScrollView;"
                        | "Landroid/widget/HorizontalScrollView;"
                        | "Landroid/widget/ListView;"
                        | "Landroid/widget/AbsListView;"
                        | "Landroid/view/ViewGroup;"
                ) as u32);
            }
            (_, "playSoundEffect") if view && sig == "(I)V" => {
                self.obj(this)?;
                arg(1)?;
            }
            (_, "performHapticFeedback") if view && matches!(sig, "(I)Z" | "(II)Z") => {
                return Ok(0);
            }
            (_, "isInLayout") if view && sig == "()Z" => {
                return Ok((self.in_layout && self.obj(this)?.attached).into());
            }
            (_, "forceLayout") if view && sig == "()V" => {
                self.view_mut(this)?.layout_requested = true
            }
            (_, "isLayoutRequested") if view && sig == "()Z" => {
                let obj = self.obj(this)?;
                return Ok((obj.layout_requested || obj.last_size == [0, 0]) as u32);
            }
            (_, "isLaidOut") if view && sig == "()Z" => {
                return Ok((self.obj(this)?.last_size != [0, 0]) as u32);
            }
            (_, "getChildMeasureSpec") if view && sig == "(III)I" => {
                return Ok(self.child_spec(this, arg(1)?, arg(2)?));
            }
            (_, "measureChildren") if view && sig == "(II)V" => {
                let call = Member::new(
                    "Landroid/view/ViewGroup;",
                    "measureChild",
                    "(Landroid/view/View;II)V",
                );
                for child in self.obj(this)?.children.clone() {
                    let v = self.obj(child)?;
                    if !v.hidden || v.invisible {
                        self.invoke(&call, &[this, child, arg(1)?, arg(2)?], 0x6e)?;
                    }
                }
            }
            (_, "measureChild") if view && sig == "(Landroid/view/View;II)V" => {
                self.measure_child(this, arg(1)?, [arg(2)?, arg(3)?], None)?;
            }
            (_, "measureChildWithMargins") if view && sig == "(Landroid/view/View;IIII)V" => {
                self.measure_child(this, arg(1)?, [arg(2)?, arg(4)?], Some([arg(3)?, arg(5)?]))?;
            }
            (_, "getBaseline") if view && sig == "()I" => return self.widget_baseline(this),
            (_, "setMeasuredDimension") if view && sig == "(II)V" => {
                self.view_mut(this)?.measured = Some([arg(1)?, arg(2)?])
            }
            (_, "measure") if view && sig == "(II)V" => {
                self.resolve_child_direction(this)?;
                let old = self.view_mut(this)?.measured.take();
                self.invoke(
                    &Member::new("Landroid/view/View;", "onMeasure", sig),
                    args,
                    0x6e,
                )?;
                ensure!(
                    self.obj(this)?.measured.is_some(),
                    "onMeasure 未設定檢視尺寸"
                );
                let v = self.view_mut(this)?;
                v.measured_by_parent = true;
                if v.attached && old.is_some() && v.measured != old && !v.children.is_empty() {
                    v.layout_requested = true;
                }
            }
            (_, "onMeasure") if view && sig == "(II)V" => {
                let size = self.measure_widget(this, [arg(1)?, arg(2)?])?;
                self.view_mut(this)?.measured = Some(size);
                let v = self.obj(this)?;
                if let Some(axis) = v.viewport_axis
                    && let Some(&child) = v.children.first()
                    && (arg(axis + 1)? >> 30) != 0
                {
                    let padding = self.resolved_padding(this)?;
                    let available = size[axis]
                        .saturating_sub(padding[axis])
                        .saturating_sub(padding[axis + 2]);
                    let mut child_size = self.obj(child)?.measured.unwrap_or([0, 0]);
                    if child_size[axis] & 0xffffff < available {
                        child_size[axis] = available;
                        let [w, h] = child_size.map(|n| (n & 0xffffff) | 0x40000000);
                        self.invoke(
                            &Member::new("Landroid/view/View;", "measure", "(II)V"),
                            &[child, w, h],
                            0x6e,
                        )?;
                    }
                }
            }
            (_, "getMeasuredState" | "getMeasuredWidthAndState" | "getMeasuredHeightAndState")
                if view && sig == "()I" =>
            {
                let v = self.obj(this)?;
                let [w, h] = v.measured.unwrap_or([v.bounds[2], v.bounds[3]]);
                return Ok(match name {
                    "getMeasuredState" => (w & 0xff000000) | ((h & 0xff000000) >> 16),
                    "getMeasuredWidthAndState" => w,
                    _ => h,
                });
            }
            (_, "combineMeasuredStates") if view && sig == "(II)I" => return Ok(this | arg(1)?),
            (_, "resolveSize" | "resolveSizeAndState" | "getDefaultSize")
                if view && matches!(sig, "(II)I" | "(III)I") =>
            {
                let spec = arg(1)?;
                let size = spec & 0x3fffffff;
                let resolved = match spec >> 30 {
                    1 => size,
                    2 if name == "getDefaultSize" => size,
                    2 if (size as i32) < (this as i32) => size | 0x01000000,
                    _ => this,
                };
                return Ok(match name {
                    "resolveSize" => resolved & 0xffffff,
                    "resolveSizeAndState" => resolved | (arg(2)? & 0xff000000),
                    _ => resolved,
                });
            }
            ("Landroid/view/View$MeasureSpec;", "getMode") if sig == "(I)I" => {
                return Ok(this & 0xc0000000);
            }
            ("Landroid/view/View$MeasureSpec;", "getSize") if sig == "(I)I" => {
                return Ok(this & 0x3fffffff);
            }
            ("Landroid/view/View$MeasureSpec;", "makeMeasureSpec") if sig == "(II)I" => {
                return Ok((this & 0x3fffffff) | (arg(1)? & 0xc0000000));
            }
            (_, "layout") if view && sig == "(IIII)V" => {
                let edges = [
                    arg(1)? as i32,
                    arg(2)? as i32,
                    arg(3)? as i32,
                    arg(4)? as i32,
                ];
                ensure!(
                    edges[0] <= edges[2] && edges[1] <= edges[3],
                    "檢視範圍反向 {edges:?}"
                );
                self.position_view(this, edges)?;
                self.notify_layout(this, edges.map(|n| n as u32), false)?;
            }
            (_, "onLayout") if view && sig == "(ZIIII)V" => (),
            (_, "drawChild")
                if view && sig == "(Landroid/graphics/Canvas;Landroid/view/View;J)Z" =>
            {
                return self.draw_child(this, arg(1)?, arg(2)?);
            }
            (_, "draw") if view && sig == "(Landroid/graphics/Canvas;)V" => {
                self.draw_into_canvas(this, arg(1)?)?;
            }
            (_, "dispatchDraw") if view && sig == "(Landroid/graphics/Canvas;)V" => {
                self.dispatch_child_callbacks(this, arg(1)?)?;
            }
            (_, "onSizeChanged") if view && sig == "(IIII)V" => (),
            (_, "onDraw") if view && sig == "(Landroid/graphics/Canvas;)V" => {
                // DEX 的 invoke-super 可指向未覆寫此方法的中間類別。
                // 沿 SDK 宣告回溯到 View 的空實作，子樹仍由 dispatchDraw 繪製。
                let mut ty = owner;
                for _ in 0..48 {
                    if ty == "Landroid/view/View;" {
                        return Ok(0);
                    }
                    if types::methods(ty).any(|(n, s, _)| n == name && s == sig) {
                        break;
                    }
                    let Some(parent) = types::parents(ty)
                        .find(|p| types::class_flags(p).is_some_and(|flags| flags & 0x200 == 0))
                    else {
                        break;
                    };
                    ty = parent;
                }
                if matches!(
                    ty,
                    "Landroid/widget/ImageView;" | "Landroid/widget/ProgressBar;"
                ) {
                    return self.draw_image_content(this, arg(1)?);
                }
                bail!("尚未支援此平台檢視的繪圖實作 {ty}")
            }
            (_, "setPadding" | "setPaddingRelative") if view && sig == "(IIII)V" => {
                let edges = [arg(1)?, arg(2)?, arg(3)?, arg(4)?];
                let rel = if name == "setPaddingRelative" {
                    [Some(edges[0]), Some(edges[2])]
                } else {
                    [None; 2]
                };
                let v = self.view_mut(this)?;
                if v.padding != edges || v.relative_padding != rel {
                    v.padding = edges;
                    v.relative_padding = rel;
                    self.layout_dirty = true;
                }
            }
            (_, "isPaddingRelative") if view && sig == "()Z" => {
                return Ok((self.obj(this)?.relative_padding != [None; 2]).into());
            }
            (
                _,
                "getPaddingTop" | "getPaddingBottom" | "getPaddingLeft" | "getPaddingRight"
                | "getPaddingStart" | "getPaddingEnd",
            ) if view && sig == "()I" => {
                return Ok(self.resolved_padding(this)?[match name {
                    "getPaddingTop" => 1,
                    "getPaddingRight" => 2,
                    "getPaddingBottom" => 3,
                    "getPaddingStart" | "getPaddingEnd" => {
                        if (self.layout_dir(this)? == 1) ^ (name == "getPaddingEnd") {
                            2
                        } else {
                            0
                        }
                    }
                    _ => 0,
                }]);
            }
            (_, "getMeasuredWidth" | "getMeasuredHeight") if view && sig == "()I" => {
                let obj = self.obj(this)?;
                let i = usize::from(name == "getMeasuredHeight");
                return Ok(obj
                    .measured
                    .map_or(obj.bounds[2 + i], |size| size[i] & 0xffffff));
            }
            (
                "Ljava/lang/String;" | "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;",
                "lastIndexOf" | "indexOf",
            ) if matches!(sig, "(Ljava/lang/String;I)I" | "(Ljava/lang/String;)I") => {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少搜尋字串");
                }
                let value = self.sequence_units(this)?;
                let needle = self.sequence_units(arg(1)?)?;
                let back = name == "lastIndexOf";
                let start =
                    args.get(2)
                        .copied()
                        .unwrap_or(if back { value.len() as u32 } else { 0 })
                        as i32;
                if needle.is_empty() {
                    return Ok(if back && start < 0 {
                        u32::MAX
                    } else {
                        start.clamp(0, value.len() as i32) as u32
                    });
                }
                let mut windows = value.windows(needle.len()).enumerate();
                let found = if back {
                    windows.rfind(|(i, s)| *i as i32 <= start && *s == needle)
                } else {
                    windows.find(|(i, s)| *i as i32 >= start && *s == needle)
                };
                return Ok(found.map_or(u32::MAX, |(i, _)| i as u32));
            }
            (
                "Ljava/lang/Float;"
                | "Ljava/lang/Double;"
                | "Ljava/lang/Long;"
                | "Ljava/lang/Boolean;"
                | "Ljava/lang/Character;",
                "compareTo",
            ) if sig == "(Ljava/lang/Object;)I" || sig == format!("({owner})I") => {
                let other = arg(1)?;
                if other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "比較物件不可為空");
                }
                if self.obj(other)?.ty != owner {
                    return self.exception("Ljava/lang/ClassCastException;", "比較物件型別不同");
                }
                let (a, b) = (self.obj(this)?.scalar, self.obj(other)?.scalar);
                return Ok(match owner {
                    "Ljava/lang/Float;" => {
                        return self.api(
                            &Member::new(owner, "compare", "(FF)I"),
                            &[a as u32, b as u32],
                        );
                    }
                    "Ljava/lang/Double;" => {
                        let value = |bits: u64| {
                            let d = f64::from_bits(bits);
                            if d.is_nan() { f64::NAN } else { d }
                        };
                        value(a).total_cmp(&value(b)) as i32 as u32
                    }
                    "Ljava/lang/Character;" => (a as u32).wrapping_sub(b as u32),
                    _ => (a as i64).cmp(&(b as i64)) as i32 as u32,
                });
            }
            ("Ljava/lang/Float;", "compare") if sig == "(FF)I" => {
                let cmp = |v: u32| {
                    let f = f32::from_bits(v);
                    if f.is_nan() { f32::NAN } else { f }
                };
                return Ok(cmp(this).total_cmp(&cmp(arg(1)?)) as i32 as u32);
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "min" | "max") if sig == "(FF)F" => {
                let (a, b) = (f32::from_bits(this), f32::from_bits(arg(1)?));
                if a.is_nan() || b.is_nan() {
                    return Ok(f32::NAN.to_bits());
                }
                return Ok(if (a.total_cmp(&b).is_lt()) == (name == "min") {
                    a
                } else {
                    b
                }
                .to_bits());
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/TreeSet;"
                | concurrent::LINKED
                | concurrent::BLOCKING
                | concurrent::PRIORITY_BLOCKING
                | "Ljava/util/PriorityQueue;"
                | arrays::SUB_LIST
                | "Ljava/util/ArrayDeque;"
                | "Ljava/util/Arrays$ArrayList;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/AbstractCollection;"
                | "Ljava/util/AbstractSet;",
                "toArray",
            ) if matches!(
                sig,
                "()[Ljava/lang/Object;" | "([Ljava/lang/Object;)[Ljava/lang/Object;"
            ) =>
            {
                let source = if owner == "Ljava/util/Arrays$ArrayList;" {
                    self.obj(this)?.listener
                } else {
                    this
                };
                let values = if matches!(
                    owner,
                    "Ljava/util/AbstractList;"
                        | "Ljava/util/AbstractCollection;"
                        | "Ljava/util/AbstractSet;"
                ) {
                    let it = self.invoke(
                        &Member::new(
                            "Ljava/util/Collection;",
                            "iterator",
                            "()Ljava/util/Iterator;",
                        ),
                        &[this],
                        0x72,
                    )? as u32;
                    let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                    let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                    let mut values = Vec::new();
                    while self.invoke(&has, &[it], 0x72)? != 0 {
                        ensure!(values.len() < 65536, "清單長度超限");
                        values.push(self.invoke(&next, &[it], 0x72)? as u32)
                    }
                    values
                } else {
                    let (source, range) = self.list_region(source)?;
                    self.obj(source)?.items[range].to_vec()
                };
                let n = values.len();
                let out = if sig.starts_with("()") {
                    self.array("[Ljava/lang/Object;", n)?
                } else {
                    let dst = arg(1)?;
                    if dst == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "目的陣列");
                    }
                    let ty = self.obj(dst)?.ty.clone();
                    ensure!(ty.starts_with("[L") || ty.starts_with("[["), "需要物件陣列");
                    for &id in &values {
                        if id != 0 && !self.is_type(id, &ty[1..])? {
                            return self.exception("Ljava/lang/ArrayStoreException;", &ty);
                        }
                    }
                    if self.obj(dst)?.items.len() < n {
                        self.array(&ty, n)?
                    } else {
                        dst
                    }
                };
                let dest = &mut self.obj_mut(out)?.items;
                dest[..n].copy_from_slice(&values);
                if dest.len() > n {
                    dest[n] = 0
                }
                return Ok(out);
            }
            ("Ljava/lang/Float;", "floatToRawIntBits" | "floatToIntBits" | "intBitsToFloat")
                if matches!(sig, "(F)I" | "(I)F") =>
            {
                if name == "floatToIntBits" && f32::from_bits(this).is_nan() {
                    return Ok(0x7fc00000);
                }
                return Ok(this);
            }
            ("Ljava/lang/Float;", "isNaN" | "isInfinite" | "isFinite") if sig == "(F)Z" => {
                let f = f32::from_bits(this);
                return Ok(match name {
                    "isNaN" => f.is_nan(),
                    "isInfinite" => f.is_infinite(),
                    _ => f.is_finite(),
                } as u32);
            }
            (
                "Ljava/util/ArrayList;" | "Ljava/util/concurrent/CopyOnWriteArrayList;",
                "indexOf" | "lastIndexOf" | "contains" | "remove" | "addIfAbsent",
            ) if matches!(sig, "(Ljava/lang/Object;)Z" | "(Ljava/lang/Object;)I")
                && (name != "addIfAbsent"
                    || owner == "Ljava/util/concurrent/CopyOnWriteArrayList;"
                        && sig.ends_with('Z')) =>
            {
                let object = arg(1)?;
                let items = self.obj(this)?.items.clone();
                let mut found = None;
                for k in 0..items.len() {
                    let i = if name == "lastIndexOf" {
                        items.len() - 1 - k
                    } else {
                        k
                    };
                    if self.element_equal(object, items[i])? {
                        found = Some(i);
                        break;
                    }
                }
                if matches!(name, "addIfAbsent" | "remove") && self.obj(this)?.items != items {
                    return self.exception(
                        "Ljava/util/ConcurrentModificationException;",
                        "比較期間集合已變更",
                    );
                }
                if name == "addIfAbsent" {
                    if found.is_some() {
                        return Ok(0);
                    }
                    self.charge(4)?;
                    self.obj_mut(this)?.items.push(object);
                    return Ok(1);
                }
                if name == "remove"
                    && let Some(i) = found
                {
                    self.obj_mut(this)?.items.remove(i);
                }
                return Ok(if sig.ends_with('Z') {
                    found.is_some() as u32
                } else {
                    found.map_or(u32::MAX, |i| i as u32)
                });
            }
            ("Landroid/view/WindowInsetsAnimation$Callback;", "<init>") if sig == "(I)V" => {
                self.obj_mut(this)?.scalar = u64::from(arg(1)?);
            }
            ("Landroid/view/WindowInsetsAnimation$Callback;", "getDispatchMode")
                if sig == "()I" =>
            {
                return Ok(self.obj(this)?.scalar as u32);
            }
            (_, "setWindowInsetsAnimationCallback")
                if view && sig == "(Landroid/view/WindowInsetsAnimation$Callback;)V" =>
            {
                self.view_mut(this)?.insets_animation = arg(1)?;
            }
            (_, "setViewTranslationCallback")
                if view && sig == "(Landroid/view/translation/ViewTranslationCallback;)V" =>
            {
                let callback = arg(1)?;
                if callback == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少翻譯回呼");
                }
                self.view_mut(this)?.translation_callback = callback;
            }
            (_, "clearViewTranslationCallback") if view && sig == "()V" => {
                self.view_mut(this)?.translation_callback = 0;
            }
            (_, "setOnApplyWindowInsetsListener")
                if view && sig == "(Landroid/view/View$OnApplyWindowInsetsListener;)V" =>
            {
                let v = self.view_mut(this)?;
                v.insets_listener = arg(1)?;
                v.insets_pending = v.insets_listener != 0;
            }
            (_, "requestApplyInsets") if view && sig == "()V" => {
                self.view_mut(this)?.insets_pending = true;
                self.invalidate_frame();
            }
            (_, "dispatchApplyWindowInsets")
                if view && sig == "(Landroid/view/WindowInsets;)Landroid/view/WindowInsets;" =>
            {
                let value = arg(1)?;
                if value == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少視窗邊距");
                }
                let listener = self.view_mut(this)?.insets_listener;
                let mut current = if listener == 0 {
                    self.invoke(
                        &Member::new("Landroid/view/View;", "onApplyWindowInsets", sig),
                        &[this, value],
                        0x6e,
                    )?
                } else {
                    self.invoke(&Member::new("Landroid/view/View$OnApplyWindowInsetsListener;","onApplyWindowInsets","(Landroid/view/View;Landroid/view/WindowInsets;)Landroid/view/WindowInsets;"),&[listener,this,value],0x72)?
                } as u32;
                // Android 9 依序傳遞尚未消耗的邊距，子檢視可能自行覆寫派送方式。
                let dispatch = Member::new("Landroid/view/View;", name, sig);
                for child in self.obj(this)?.children.clone() {
                    if current == 0 || self.obj(current)?.scalar != 0 {
                        break;
                    }
                    current = self.invoke(&dispatch, &[child, current], 0x6e)? as u32;
                }
                return Ok(current);
            }
            (_, "onApplyWindowInsets")
                if view && sig == "(Landroid/view/WindowInsets;)Landroid/view/WindowInsets;" =>
            {
                let insets = arg(1)?;
                self.obj(insets)?;
                // 桌面視窗的內容區已扣除視窗邊框，預設檢視不另消耗邊距。
                return Ok(insets);
            }
            (_, "getRootWindowInsets") if view && sig == "()Landroid/view/WindowInsets;" => {
                if !self.obj(this)?.attached {
                    return Ok(0);
                }
                if self.insets == 0 {
                    self.insets = self.new_insets([0; 4], false)?;
                }
                return Ok(self.insets);
            }
            (insets::TYPE | insets::BUILDER | insets::EDGES | insets::KINDS, _) => {
                return self.insets_api(m, args);
            }
            (_, "getWindowSystemUiVisibility") if view && sig == "()I" => {
                return Ok(self.obj(this)?.window_ui);
            }
            (_, "getRootView") if view && sig == "()Landroid/view/View;" => {
                return Ok(if !self.obj(this)?.attached {
                    this
                } else if self.decor != 0 {
                    self.decor
                } else {
                    self.root
                });
            }
            (_, "generateLayoutParams")
                if view
                    && (sig.starts_with("(Landroid/util/AttributeSet;)")
                        || sig.starts_with("(Landroid/view/ViewGroup$LayoutParams;)")) =>
            {
                let ty = match owner {
                    "Landroid/widget/FrameLayout;" => layout_params::FRAME,
                    "Landroid/widget/LinearLayout;" => layout_params::LINEAR,
                    "Landroid/widget/RelativeLayout;" => layout_params::RELATIVE,
                    _ => layout_params::BASE,
                };
                let params = self.named(ty, "")?;
                let src = arg(1)?;
                if sig.starts_with("(Landroid/util/AttributeSet;)") {
                    self.layout_params_init(
                        &Member::new(
                            ty,
                            "<init>",
                            "(Landroid/content/Context;Landroid/util/AttributeSet;)V",
                        ),
                        &[params, self.activity, src],
                    )?;
                } else {
                    self.layout_params_init(
                        &Member::new(ty, "<init>", "(Landroid/view/ViewGroup$LayoutParams;)V"),
                        &[params, src],
                    )?;
                }
                return Ok(params);
            }
            (_, "checkLayoutParams")
                if view && sig == "(Landroid/view/ViewGroup$LayoutParams;)Z" =>
            {
                let src = arg(1)?;
                let ty = match owner {
                    "Landroid/widget/FrameLayout;" => layout_params::FRAME,
                    "Landroid/widget/LinearLayout;" => layout_params::LINEAR,
                    "Landroid/widget/RelativeLayout;" => layout_params::RELATIVE,
                    _ => layout_params::BASE,
                };
                return Ok((src != 0 && self.is_type(src, ty)?).into());
            }
            (_, "generateDefaultLayoutParams")
                if view && sig.ends_with("LayoutParams;") && sig.starts_with("()Landroid/") =>
            {
                let (ty, w, h) = match owner {
                    "Landroid/widget/FrameLayout;" => (
                        "Landroid/widget/FrameLayout$LayoutParams;",
                        u32::MAX,
                        u32::MAX,
                    ),
                    "Landroid/widget/LinearLayout;" => (
                        "Landroid/widget/LinearLayout$LayoutParams;",
                        if self.obj(this)?.horizontal {
                            (-2i32) as u32
                        } else {
                            u32::MAX
                        },
                        (-2i32) as u32,
                    ),
                    "Landroid/widget/RelativeLayout;" => {
                        (layout_params::RELATIVE, (-2i32) as u32, (-2i32) as u32)
                    }
                    _ => (
                        "Landroid/view/ViewGroup$LayoutParams;",
                        (-2i32) as u32,
                        (-2i32) as u32,
                    ),
                };
                let id = self.named(ty, "")?;
                self.api(&Member::new(ty, "<init>", "(II)V"), &[id, w, h])?;
                return Ok(id);
            }
            (
                layout_params::BASE | layout_params::MARGIN,
                "resolveLayoutDirection" | "setLayoutDirection",
            ) if sig == "(I)V" => {
                self.obj_mut(this)?.scalar = u64::from(arg(1)? & 1);
            }
            (layout_params::BASE | layout_params::MARGIN, "getLayoutDirection") if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            (layout_params::RELATIVE, "getRules") if sig == "()[I" => {
                return self.relative_rules(this);
            }
            (layout_params::RELATIVE, "getRule" | "addRule" | "removeRule")
                if matches!(
                    (name, sig),
                    ("getRule", "(I)I") | ("addRule", "(I)V" | "(II)V") | ("removeRule", "(I)V")
                ) =>
            {
                let i = arg(1)? as usize;
                if i >= layout_params::RULE_NAMES.len() {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "超出版面規則範圍",
                    );
                }
                let id = self.relative_rules(this)?;
                self.obj_mut(id)?.items[i] = match (name, sig) {
                    ("getRule", _) => return Ok(self.obj(id)?.items[i]),
                    ("removeRule", _) => 0,
                    (_, "(I)V") => u32::MAX,
                    _ => arg(2)?,
                };
            }
            (_, "setMargins") if owner.ends_with("LayoutParams;") && sig == "(IIII)V" => {
                for (i, field) in ["leftMargin", "topMargin", "rightMargin", "bottomMargin"]
                    .iter()
                    .enumerate()
                {
                    self.obj_mut(this)?.fields.insert(
                        Member::new("Landroid/view/ViewGroup$MarginLayoutParams;", field, "I"),
                        arg(1 + i)?.into(),
                    );
                }
            }
            (_, "setMarginStart" | "setMarginEnd" | "getMarginStart" | "getMarginEnd")
                if owner.ends_with("LayoutParams;") =>
            {
                let field = if name.ends_with("Start") {
                    "leftMargin"
                } else {
                    "rightMargin"
                };
                let key = Member::new("Landroid/view/ViewGroup$MarginLayoutParams;", field, "I");
                if name.starts_with("get") {
                    return Ok(self.obj(this)?.fields.get(&key).copied().unwrap_or(0) as u32);
                }
                self.obj_mut(this)?.fields.insert(key, arg(1)?.into());
            }
            (_, "registerForContextMenu" | "unregisterForContextMenu")
                if activity && sig == "(Landroid/view/View;)V" =>
            {
                self.obj_mut(arg(1)?)?.fields.insert(
                    Member::new(
                        "Landroid/view/View;",
                        "contextMenu",
                        "Landroid/app/Activity;",
                    ),
                    if name == "registerForContextMenu" {
                        this.into()
                    } else {
                        0
                    },
                );
            }
            (_, "setLayoutParams") if view && sig == "(Landroid/view/ViewGroup$LayoutParams;)V" => {
                self.view_mut(this)?.layout_params = arg(1)?
            }
            (_, "getLayoutParams") if view && sig == "()Landroid/view/ViewGroup$LayoutParams;" => {
                return Ok(self.obj(this)?.layout_params);
            }
            (_, "dispatchTouchEvent") if view && sig == "(Landroid/view/MotionEvent;)Z" => {
                return self.default_touch(this, arg(1)?);
            }
            (_, "onTouchEvent") if view && sig == "(Landroid/view/MotionEvent;)Z" => {
                return self.dispatch_delegate(this, arg(1)?);
            }
            ("Landroid/view/animation/AnimationUtils;", "loadAnimation" | "loadInterpolator")
                if args.len() == 2 =>
            {
                return self.animation_resource(arg(1)?, name == "loadInterpolator");
            }
            (_, "getAnimation") if view && sig == "()Landroid/view/animation/Animation;" => {
                return Ok(self.view_tweens.get(&this).map_or(0, |p| p.0));
            }
            (_, "clearAnimation") if view && sig == "()V" => {
                self.set_view_tween(this, 0, false)?;
            }
            (_, "startAnimation" | "setAnimation")
                if view && sig == "(Landroid/view/animation/Animation;)V" =>
            {
                self.set_view_tween(this, arg(1)?, name == "startAnimation")?;
            }
            (_, "cancelPendingInputEvents") if view && sig == "()V" => {
                self.cancel_pending_input(this)?
            }
            (_, "onCancelPendingInputEvents" | "cancelLongPress") if view && sig == "()V" => {
                self.cancel_long_press(this)
            }
            (_, "setSystemGestureExclusionRects") if view && sig == "(Ljava/util/List;)V" => {
                // 此桌面未保留螢幕邊緣手勢，仍按檢視保存清單快照，允許自訂 List。
                let list = arg(1)?;
                if list == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "未指定系統手勢排除區域");
                }
                let n = self.invoke(
                    &Member::new("Ljava/util/List;", "size", "()I"),
                    &[list],
                    0x72,
                )? as u32;
                ensure!(n <= 4096, "手勢排除區域過多");
                let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
                let mut rects = Vec::with_capacity(n as usize);
                for i in 0..n {
                    let r = self.invoke(&get, &[list, i], 0x72)? as u32;
                    if !self.is_type(r, graphics::RECT)? {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "手勢區域必須為矩形",
                        );
                    }
                    rects.push(r);
                }
                let old = self.obj(this)?.gesture_exclusions.len();
                self.charge(rects.len().saturating_sub(old) * 4)?;
                self.allocated -= old.saturating_sub(rects.len()) * 4;
                self.view_mut(this)?.gesture_exclusions = rects;
            }
            (_, "getSystemGestureExclusionRects") if view && sig == "()Ljava/util/List;" => {
                let out = self.named("Ljava/util/ArrayList;", "")?;
                self.charge(self.obj(this)?.gesture_exclusions.len() * 4)?;
                self.obj_mut(out)?.items = self.obj(this)?.gesture_exclusions.clone();
                return Ok(out);
            }
            (_, "getTouchDelegate") if view && sig == "()Landroid/view/TouchDelegate;" => {
                return Ok(self.obj(this)?.touch_delegate);
            }
            (_, "setTouchDelegate") if view && sig == "(Landroid/view/TouchDelegate;)V" => {
                self.view_mut(this)?.touch_delegate = arg(1)?
            }
            ("Landroid/view/TouchDelegate;", "<init>")
                if sig == "(Landroid/graphics/Rect;Landroid/view/View;)V" =>
            {
                let bounds = arg(1)?;
                let target = arg(2)?;
                if bounds == 0 || target == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少觸控範圍或目標");
                }
                self.edges(bounds)?;
                self.obj_mut(this)?.id = bounds;
                self.obj_mut(this)?.listener = target;
            }
            ("Landroid/view/TouchDelegate;", "onTouchEvent")
                if sig == "(Landroid/view/MotionEvent;)Z" =>
            {
                return self.delegate_motion(this, arg(1)?);
            }
            // Theme 保留樣式編號，resolveAttribute 和 obtainStyledAttributes 每次依目前資源表查值。
            ("Landroid/content/res/Resources;", "newTheme")
                if sig == "()Landroid/content/res/Resources$Theme;" =>
            {
                let theme = self.named("Landroid/content/res/Resources$Theme;", "")?;
                self.obj_mut(theme)?.listener = this;
                return Ok(theme);
            }
            ("Landroid/content/res/Resources$Theme;", "rebase") if sig == "()V" => {
                // 沒有已解析的屬性快取。保留原有優先順序，預設主題仍隨前景 Activity 改變。
                ensure!(self.obj(this)?.items.len() <= 128, "主題樣式過多");
                return Ok(0);
            }
            ("Landroid/content/res/Resources$Theme;", "getResources")
                if sig == "()Landroid/content/res/Resources;" =>
            {
                let res = self.obj(this)?.listener;
                if res != 0 {
                    return Ok(res);
                }
                return self
                    .invoke(
                        &Member::new("Landroid/content/Context;", "getResources", sig),
                        &[self.activity],
                        0x6e,
                    )
                    .map(|v| v as u32);
            }
            ("Landroid/content/res/Resources$Theme;", "setTo")
                if sig == "(Landroid/content/res/Resources$Theme;)V" =>
            {
                let source = arg(1)?;
                let styles = self.theme_styles(source)?;
                self.charge(styles.len() * 4)?;
                self.obj_mut(this)?.items = styles;
            }
            ("Landroid/content/res/Resources$Theme;", "applyStyle") if sig == "(IZ)V" => {
                let mut styles = self.theme_styles(this)?;
                ensure!(styles.len() < 128, "主題樣式過多");
                self.charge(4)?;
                if arg(2)? != 0 {
                    styles.insert(0, arg(1)?);
                } else {
                    styles.push(arg(1)?);
                }
                self.obj_mut(this)?.items = styles;
            }
            ("Landroid/content/res/Resources$Theme;", "equals")
                if sig == "(Ljava/lang/Object;)Z" =>
            {
                return Ok((this == arg(1)?).into());
            }
            ("Landroid/content/res/Resources$Theme;", "hashCode") if sig == "()I" => {
                return Ok(this);
            }
            (_, "obtainStyledAttributes")
                if context || owner == "Landroid/content/res/Resources$Theme;" =>
            {
                return self.styled_attributes(sig, args, true);
            }
            ("Landroid/content/res/Resources;", "obtainAttributes")
                if sig == "(Landroid/util/AttributeSet;[I)Landroid/content/res/TypedArray;" =>
            {
                return self.styled_attributes(sig, args, false);
            }
            ("Landroid/content/res/TypedArray;", _)
                if !matches!(name, "hashCode" | "equals" | "toString") =>
            {
                return self.typed_array(m, args);
            }
            ("Landroid/content/res/Resources$Theme;", "resolveAttribute")
                if sig == "(ILandroid/util/TypedValue;Z)Z" =>
            {
                return self.resolve_theme(this, arg(1)?, arg(2)?, arg(3)? != 0);
            }
            (
                "Landroid/view/View$AccessibilityDelegate;"
                | "Landroid/view/accessibility/AccessibilityNodeProvider;",
                "<init>",
            ) if sig == "()V" => (),
            (_, "setAccessibilityDelegate")
                if view && sig == "(Landroid/view/View$AccessibilityDelegate;)V" =>
            {
                self.view_mut(this)?.accessibility_delegate = arg(1)?
            }
            (_, "hasWindowFocus") if (view || activity) && sig == "()Z" => {
                return Ok(self.window_focused as u32);
            }
            (_, "onWindowFocusChanged") if (activity || view) && sig == "(Z)V" => (),
            (_, "setOnHierarchyChangeListener")
                if view && sig == "(Landroid/view/ViewGroup$OnHierarchyChangeListener;)V" =>
            {
                self.view_mut(this)?.hierarchy_listener = arg(1)?
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "round") if sig == "(F)I" => {
                return Ok((f64::from(f32::from_bits(this)) + 0.5).floor() as i32 as u32);
            }
            (
                "Ljava/lang/Integer;"
                | "Ljava/lang/Short;"
                | "Ljava/lang/Byte;"
                | "Ljava/lang/Character;",
                "hashCode",
            ) if matches!(sig, "(I)I" | "(S)I" | "(B)I" | "(C)I") => return Ok(this),
            (_, "hashCode" | "equals")
                if matches!(
                    (name, sig),
                    ("hashCode", "()I") | ("equals", "(Ljava/lang/Object;)Z")
                ) && reflection::BOXES
                    .iter()
                    .any(|&(t, wrapper)| t != "V" && owner == wrapper) =>
            {
                if name == "equals" {
                    return Ok(self.equal(this, arg(1)?) as u32);
                }
                let obj = self.obj(this)?;
                let v = obj.scalar;
                return Ok(match owner {
                    "Ljava/lang/Boolean;" => {
                        if obj.text == "true" {
                            1231
                        } else {
                            1237
                        }
                    }
                    "Ljava/lang/Float;" if f32::from_bits(v as u32).is_nan() => 0x7fc00000,
                    "Ljava/lang/Double;" if f64::from_bits(v).is_nan() => 0x7ff80000,
                    "Ljava/lang/Long;" | "Ljava/lang/Double;" => (v ^ (v >> 32)) as u32,
                    _ => v as u32,
                });
            }
            ("Ljava/lang/Boolean;", "compare") if sig == "(ZZ)I" => {
                return Ok((this != 0).cmp(&(arg(1)? != 0)) as i32 as u32);
            }
            ("Ljava/lang/Boolean;", "logicalAnd" | "logicalOr" | "logicalXor")
                if sig == "(ZZ)Z" =>
            {
                let (a, b) = (this != 0, arg(1)? != 0);
                return Ok(match name {
                    "logicalAnd" => a && b,
                    "logicalOr" => a || b,
                    _ => a ^ b,
                }
                .into());
            }
            ("Ljava/lang/Boolean;", "hashCode") if sig == "(Z)I" => {
                return Ok(if this != 0 { 1231 } else { 1237 });
            }
            ("Ljava/lang/Integer;", "rotateLeft" | "rotateRight") if sig == "(II)I" => {
                return Ok(if name == "rotateLeft" {
                    this.rotate_left(arg(1)?)
                } else {
                    this.rotate_right(arg(1)?)
                });
            }
            (
                "Ljava/lang/Character;",
                "forDigit"
                | "digit"
                | "isDigit"
                | "isLetter"
                | "isLetterOrDigit"
                | "isUpperCase"
                | "isLowerCase"
                | "isISOControl"
                | "isSurrogate"
                | "isHighSurrogate"
                | "isLowSurrogate"
                | "isSurrogatePair"
                | "isSupplementaryCodePoint"
                | "isValidCodePoint"
                | "toUpperCase"
                | "toLowerCase"
                | "charCount"
                | "toCodePoint"
                | "toChars"
                | "getType"
                | "getDirectionality"
                | "compare",
            ) => return self.character(m, args),
            (
                "Ljava/lang/String;" | "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;",
                "codePointAt" | "codePointBefore",
            ) if sig == "(I)I" => return self.sequence_codepoint(name, this, arg(1)?, None),
            ("Ljava/lang/Character;", "toString") if sig == "(C)Ljava/lang/String;" => {
                return self.raw_utf16_string(vec![this as u16]);
            }
            ("Ljava/lang/Character;", "toString") if sig == "(I)Ljava/lang/String;" => {
                if this > 0x10ffff {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "無效的 Unicode 碼位",
                    );
                }
                if this <= 0xffff {
                    return self.raw_utf16_string(vec![this as u16]);
                }
                return self.string(
                    &char::from_u32(this)
                        .context("無效的 Unicode 碼位")?
                        .to_string(),
                );
            }
            ("Ljava/lang/Character;", "codePointAt" | "codePointBefore")
                if sig == "(Ljava/lang/CharSequence;I)I" =>
            {
                return self.sequence_codepoint(name, this, arg(1)?, None);
            }
            (
                "Ljava/lang/String;" | "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;",
                "codePointCount" | "offsetByCodePoints",
            ) if sig == "(II)I" => {
                return self.sequence_codepoint(name, this, arg(1)?, Some(arg(2)?));
            }
            ("Ljava/lang/Character;", "isWhitespace" | "isSpaceChar")
                if matches!(sig, "(C)Z" | "(I)Z") =>
            {
                let space = matches!(
                    this,
                    0x20 | 0xa0 | 0x1680 | 0x2000
                        ..=0x200a | 0x2028 | 0x2029 | 0x202f | 0x205f | 0x3000
                );
                return Ok(if name == "isSpaceChar" {
                    space
                } else {
                    matches!(this,9..=13|0x1c..=0x1f)
                        || (space && !matches!(this, 0xa0 | 0x2007 | 0x202f))
                } as u32);
            }
            ("Ljava/lang/Integer;", "reverse") if sig == "(I)I" => return Ok(this.reverse_bits()),
            ("Ljava/lang/Integer;", "reverseBytes") if sig == "(I)I" => {
                return Ok(this.swap_bytes());
            }
            ("Ljava/lang/Long;", "hashCode") if sig == "(J)I" => return Ok(this ^ arg(1)?),
            ("Ljava/lang/Float;", "hashCode") if sig == "(F)I" => {
                return Ok(if f32::from_bits(this).is_nan() {
                    0x7fc00000
                } else {
                    this
                });
            }
            ("Ljava/lang/Double;", "hashCode") if sig == "(D)I" => {
                return Ok(if f64::from_bits(pair(args, 0)?).is_nan() {
                    0x7ff80000
                } else {
                    this ^ arg(1)?
                });
            }
            (
                "Landroid/graphics/Point;" | "Landroid/graphics/PointF;",
                "<init>" | "set" | "offset" | "negate" | "equals" | "length" | "hashCode",
            ) => {
                let floating = owner == "Landroid/graphics/PointF;";
                let ty = if floating { "F" } else { "I" };
                if name == "length" && sig == "(FF)F" {
                    return Ok(f32::from_bits(this)
                        .hypot(f32::from_bits(arg(1)?))
                        .to_bits());
                }
                let read = |id| -> Result<[u32; 2]> {
                    let obj = self.obj(id)?;
                    let from_int = obj.ty == "Landroid/graphics/Point;" && floating;
                    Ok(["x", "y"].map(|axis| {
                        let n = obj
                            .fields
                            .get(&Member::new(&obj.ty, axis, if from_int { "I" } else { ty }))
                            .copied()
                            .unwrap_or_default() as u32;
                        if from_int {
                            (n as i32 as f32).to_bits()
                        } else {
                            n
                        }
                    }))
                };
                let point = read(this)?;
                let pair = if floating { "(FF)V" } else { "(II)V" };
                let normalize = |value: u32| {
                    if floating && f32::from_bits(value).is_nan() {
                        f32::NAN.to_bits()
                    } else {
                        value
                    }
                };
                let out = match (name, sig) {
                    ("<init>", "()V") => [0, 0],
                    (
                        "<init>" | "set",
                        "(Landroid/graphics/Point;)V" | "(Landroid/graphics/PointF;)V",
                    ) => read(arg(1)?)?,
                    ("<init>" | "set", s) if s == pair => [arg(1)?, arg(2)?],
                    ("offset", s) if s == pair => {
                        let offset = [arg(1)?, arg(2)?];
                        [0, 1].map(|i| {
                            if floating {
                                (f32::from_bits(point[i]) + f32::from_bits(offset[i])).to_bits()
                            } else {
                                point[i].wrapping_add(offset[i])
                            }
                        })
                    }
                    ("negate", "()V") => point.map(|n| {
                        if floating {
                            n ^ 0x80000000
                        } else {
                            n.wrapping_neg()
                        }
                    }),
                    ("length", "()F") if floating => {
                        return Ok(f32::from_bits(point[0])
                            .hypot(f32::from_bits(point[1]))
                            .to_bits());
                    }
                    ("equals", "(Ljava/lang/Object;)Z") => {
                        let other = arg(1)?;
                        return Ok((other != 0
                            && self.obj(other)?.ty == owner
                            && point.map(normalize) == read(other)?.map(normalize))
                        .into());
                    }
                    ("equals", "(FF)Z") if floating => {
                        return Ok((point.map(f32::from_bits)
                            == [arg(1)?, arg(2)?].map(f32::from_bits))
                        .into());
                    }
                    ("equals", "(II)Z") if !floating => {
                        return Ok((point == [arg(1)?, arg(2)?]).into());
                    }
                    ("hashCode", "()I") => {
                        let [x, y] = point.map(|n| {
                            if floating && f32::from_bits(n) == 0. {
                                0
                            } else {
                                normalize(n)
                            }
                        });
                        return Ok(x.wrapping_mul(31).wrapping_add(y));
                    }
                    _ => bail!("無效的座標操作"),
                };
                for (axis, n) in ["x", "y"].into_iter().zip(out) {
                    self.put_instance_field(this, &Member::new(owner, axis, ty), n.into())?;
                }
            }
            (codec::FORMAT, _)
                if !matches!(name, "equals" | "hashCode" | "getClass" | "toString") =>
            {
                return Ok(self.media_format(m, args)? as u32);
            }
            (codec::PATTERN | codec::BUFFER | codec::CALLBACK | codec::CRYPTO, _)
                if !matches!(name, "equals" | "hashCode" | "getClass" | "toString") =>
            {
                return self.codec_data(m, args);
            }
            (surface_view::VIEW, "getHolder" | "setSecure" | "setZOrderOnTop")
            | (surface_view::HOLDER, _)
                if !matches!(name, "hashCode" | "equals" | "getClass" | "toString") =>
            {
                return self.holder_api(m, args);
            }
            (
                sax::FACTORY | sax::PARSER | sax::SOURCE | sax::READER | sax::DEFAULT | sax::ATTR,
                _,
            ) if !matches!(name, "hashCode" | "equals" | "getClass" | "toString") => {
                return self.sax_api(m, args);
            }
            ("Landroid/util/Xml;", "parse") => return self.sax_api(m, args),
            (surface::SURFACE | surface::TEXTURE | surface::COPY, _)
                if !matches!(name, "hashCode" | "equals" | "getClass" | "toString") =>
            {
                return self.surface_api(m, args);
            }
            (graphics::RECT_F, _) => return self.rect_f_api(m, args),
            ("Landroid/util/Size;" | "Landroid/util/SizeF;", _)
                if !matches!(name, "getClass" | "wait" | "notify" | "notifyAll") =>
            {
                let floats = owner == "Landroid/util/SizeF;";
                let make = |x: u32, y: u32| u64::from(x) | (u64::from(y) << 32);
                if name == "<init>" && sig == if floats { "(FF)V" } else { "(II)V" } {
                    let (x, y) = (arg(1)?, arg(2)?);
                    if floats && (!f32::from_bits(x).is_finite() || !f32::from_bits(y).is_finite())
                    {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "尺寸必須為有限數值",
                        );
                    }
                    self.obj_mut(this)?.scalar = make(x, y);
                    return Ok(0);
                }
                if (name, sig)
                    == if floats {
                        ("parseSizeF", "(Ljava/lang/String;)Landroid/util/SizeF;")
                    } else {
                        ("parseSize", "(Ljava/lang/String;)Landroid/util/Size;")
                    }
                {
                    if this == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "尺寸不可為空");
                    }
                    let text = &self.obj(this)?.text;
                    let parsed = text
                        .split_once('*')
                        .or_else(|| text.split_once('x'))
                        .and_then(|(w, h)| {
                            if floats {
                                Some((float_text(w, false)? as u32, float_text(h, false)? as u32))
                            } else {
                                Some((w.parse::<i32>().ok()? as u32, h.parse::<i32>().ok()? as u32))
                            }
                        });
                    let Some((x, y)) = parsed else {
                        return self.exception("Ljava/lang/NumberFormatException;", "尺寸格式無效");
                    };
                    let id = self.named(owner, "")?;
                    self.api(
                        &Member::new(owner, "<init>", if floats { "(FF)V" } else { "(II)V" }),
                        &[id, x, y],
                    )?;
                    return Ok(id);
                }
                let dims = self.obj(this)?.scalar;
                let (x, y) = (dims as u32, (dims >> 32) as u32);
                return match (name, sig) {
                    ("getWidth", "()I" | "()F") => Ok(x),
                    ("getHeight", "()I" | "()F") => Ok(y),
                    ("hashCode", "()I") => Ok(if floats { x ^ y } else { x.rotate_left(16) ^ y }),
                    ("equals", "(Ljava/lang/Object;)Z") => Ok(self.equal(this, arg(1)?) as u32),
                    ("toString", "()Ljava/lang/String;") => {
                        let fmt = |n| {
                            if floats {
                                decimal_text(f32::from_bits(n))
                            } else {
                                (n as i32).to_string()
                            }
                        };
                        self.string(&format!("{}x{}", fmt(x), fmt(y)))
                    }
                    _ => bail!("尚未支援的尺寸操作 {name}{sig}"),
                };
            }
            (region::TY, _) => return self.region_api(m, args),
            (graphics::RECT, _) => return self.rect_api(m, args),
            ("Ljava/util/Collections;" | "Ljava/util/Comparator;", "reverseOrder")
                if matches!(
                    sig,
                    "()Ljava/util/Comparator;" | "(Ljava/util/Comparator;)Ljava/util/Comparator;"
                ) =>
            {
                return self.order_comparator(true, args.first().copied().unwrap_or(0));
            }
            ("Ljava/util/Comparator;", "naturalOrder") if sig == "()Ljava/util/Comparator;" => {
                return self.order_comparator(false, 0);
            }
            ("Ljava/util/Comparator;", "reversed") if sig == "()Ljava/util/Comparator;" => {
                return self.order_comparator(true, this);
            }
            ("Ljava/util/Comparator;", "compare")
                if sig == "(Ljava/lang/Object;Ljava/lang/Object;)I" =>
            {
                return self.compare_order(this, arg(1)?, arg(2)?);
            }
            ("Ljava/util/Collections;", "addAll")
                if sig == "(Ljava/util/Collection;[Ljava/lang/Object;)Z" =>
            {
                let source = arg(1)?;
                if source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少元素陣列");
                }
                let a = self.obj(source)?;
                ensure!(
                    a.ty.starts_with("[L") || a.ty.starts_with("[["),
                    "需要物件陣列"
                );
                let len = a.items.len();
                let add = Member::new("Ljava/util/Collection;", "add", "(Ljava/lang/Object;)Z");
                let mut changed = false;
                for i in 0..len {
                    let item = self.obj(source)?.items[i];
                    changed |= self.invoke(&add, &[this, item], 0x72)? != 0;
                }
                return Ok(u32::from(changed));
            }
            ("Ljava/util/Collections;", "fill")
                if sig == "(Ljava/util/List;Ljava/lang/Object;)V" =>
            {
                let size = self.invoke(
                    &Member::new("Ljava/util/List;", "size", "()I"),
                    &[this],
                    0x72,
                )? as u32;
                ensure!(size <= i32::MAX as u32, "清單長度無效");
                let set = Member::new(
                    "Ljava/util/List;",
                    "set",
                    "(ILjava/lang/Object;)Ljava/lang/Object;",
                );
                for i in 0..size {
                    self.invoke(&set, &[this, i, arg(1)?], 0x72)?;
                }
                return Ok(0);
            }
            ("Ljava/util/Collections;", "disjoint")
                if sig == "(Ljava/util/Collection;Ljava/util/Collection;)Z" =>
            {
                let collection = "Ljava/util/Collection;";
                let mut target = arg(1)?;
                let mut source = this;
                if target == 0 || source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少集合");
                }
                if self.is_type(source, "Ljava/util/Set;")? {
                    std::mem::swap(&mut source, &mut target)
                }
                let iter = self.invoke(
                    &Member::new(collection, "iterator", "()Ljava/util/Iterator;"),
                    &[source],
                    0x72,
                )? as u32;
                let has_next = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                let contains = Member::new(collection, "contains", "(Ljava/lang/Object;)Z");
                while self.invoke(&has_next, &[iter], 0x72)? != 0 {
                    let v = self.invoke(&next, &[iter], 0x72)? as u32;
                    if self.invoke(&contains, &[target, v], 0x72)? != 0 {
                        return Ok(0);
                    }
                }
                return Ok(1);
            }
            ("Ljava/util/Collections;", "min" | "max" | "binarySearch")
                if types::methods(owner).any(|(n, s, _)| n == name && s == sig) =>
            {
                return self.find_ordered(name, args);
            }
            ("Ljava/util/Collections;", "sort")
                if matches!(
                    sig,
                    "(Ljava/util/List;)V" | "(Ljava/util/List;Ljava/util/Comparator;)V"
                ) =>
            {
                return self.sort_list(this, args.get(1).copied().unwrap_or(0));
            }
            ("Ljava/util/Collections;", "reverse" | "rotate" | "swap" | "shuffle") => {
                return self.reorder_list(m, args);
            }
            ("Ljava/util/Arrays;", "sort" | "binarySearch")
                if sig.starts_with("([")
                    && sig
                        .as_bytes()
                        .get(2)
                        .is_some_and(|c| b"BSCIFJD".contains(c)) =>
            {
                return self.primitive_array(m, args);
            }
            ("Ljava/util/Arrays;", "sort" | "binarySearch")
                if sig.starts_with("([Ljava/lang/Object;")
                    && types::methods(owner).any(|(n, s, _)| n == name && s == sig) =>
            {
                return self.ordered_array(name == "binarySearch", args);
            }
            ("Ljava/lang/Long;", "compare" | "compareUnsigned") if sig == "(JJ)I" => {
                let (a, b) = (pair(args, 0)?, pair(args, 2)?);
                let order = if name == "compare" {
                    (a as i64).cmp(&(b as i64))
                } else {
                    a.cmp(&b)
                };
                return Ok(order as i32 as u32);
            }
            ("Ljava/lang/Integer;", "compareUnsigned") if sig == "(II)I" => {
                return Ok(this.cmp(&arg(1)?) as i32 as u32);
            }
            (
                "Ljava/lang/Long;" | "Ljava/lang/Integer;",
                "toString" | "toUnsignedString" | "toBinaryString" | "toHexString"
                | "toOctalString",
            ) if (owner == "Ljava/lang/Long;"
                && matches!(sig, "(J)Ljava/lang/String;" | "(JI)Ljava/lang/String;"))
                || (owner == "Ljava/lang/Integer;"
                    && matches!(sig, "(I)Ljava/lang/String;" | "(II)Ljava/lang/String;")) =>
            {
                let (n, signed, index) = if owner == "Ljava/lang/Long;" {
                    let v = pair(args, 0)?;
                    (v, v as i64, 2)
                } else {
                    (u64::from(this), i64::from(this as i32), 1)
                };
                let base = match name {
                    "toBinaryString" => 2,
                    "toHexString" => 16,
                    "toOctalString" => 8,
                    _ => args.get(index).copied().unwrap_or(10),
                };
                let negative = name == "toString" && signed < 0;
                return self.string(&integer_text(
                    if negative { signed.unsigned_abs() } else { n },
                    negative,
                    base,
                ));
            }
            ("Ljava/lang/Integer;" | "Ljava/lang/Byte;" | "Ljava/lang/Short;", "compare")
                if matches!(sig, "(II)I" | "(BB)I" | "(SS)I") =>
            {
                return Ok((this as i32).cmp(&(arg(1)? as i32)) as i32 as u32);
            }
            ("Ljava/lang/Integer;" | "Ljava/lang/Byte;" | "Ljava/lang/Short;", "compareTo")
                if sig.ends_with(")I") =>
            {
                return Ok(
                    (self.obj(this)?.scalar as i32).cmp(&(self.obj(arg(1)?)?.scalar as i32)) as i32
                        as u32,
                );
            }
            ("Ljava/lang/String;", "equalsIgnoreCase" | "compareToIgnoreCase")
                if matches!(sig, "(Ljava/lang/String;)Z" | "(Ljava/lang/String;)I") =>
            {
                let other = arg(1)?;
                if other == 0 {
                    if name == "equalsIgnoreCase" {
                        return Ok(0);
                    }
                    return self.exception("Ljava/lang/NullPointerException;", "缺少比較字串");
                }
                let a = &self.obj(this)?.text;
                let b = &self.obj(other)?.text;
                if name == "equalsIgnoreCase" && a.is_ascii() && b.is_ascii() {
                    return Ok(a.eq_ignore_ascii_case(b).into());
                }
                let order = a
                    .encode_utf16()
                    .map(case_unit)
                    .cmp(b.encode_utf16().map(case_unit));
                return Ok(if name == "equalsIgnoreCase" {
                    order.is_eq().into()
                } else {
                    order as i32 as u32
                });
            }
            ("Ljava/lang/String;", "regionMatches")
                if matches!(
                    sig,
                    "(ILjava/lang/String;II)Z" | "(ZILjava/lang/String;II)Z"
                ) =>
            {
                let extra = usize::from(sig.starts_with("(Z"));
                let other = arg(extra + 2)?;
                if other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少比較字串");
                }
                let a = &self.obj(this)?.text;
                let b = &self.obj(other)?.text;
                let i = arg(extra + 1)? as i32;
                let j = arg(extra + 3)? as i32;
                let n = arg(extra + 4)? as i32;
                if i < 0
                    || j < 0
                    || i as i64 + n as i64 > a.encode_utf16().count() as i64
                    || j as i64 + n as i64 > b.encode_utf16().count() as i64
                {
                    return Ok(0);
                }
                let left = a.encode_utf16().skip(i as usize).take(n.max(0) as usize);
                let right = b.encode_utf16().skip(j as usize).take(n.max(0) as usize);
                return Ok(if extra == 1 && arg(1)? != 0 {
                    left.map(case_unit).eq(right.map(case_unit))
                } else {
                    left.eq(right)
                }
                .into());
            }
            ("Ljava/lang/String;", "compareTo") if sig.ends_with(")I") => {
                return Ok(self
                    .obj(this)?
                    .text
                    .encode_utf16()
                    .cmp(self.obj(arg(1)?)?.text.encode_utf16()) as i32
                    as u32);
            }
            ("Landroid/view/autofill/AutofillManager$AutofillCallback;", "<init>")
                if sig == "()V" =>
            {
                ()
            }
            (
                "Landroid/view/animation/AnticipateInterpolator;"
                | "Landroid/view/animation/OvershootInterpolator;"
                | "Landroid/view/animation/AnticipateOvershootInterpolator;"
                | "Landroid/view/animation/CycleInterpolator;",
                "<init>",
            ) if matches!(sig, "()V" | "(F)V" | "(FF)V") => {
                let mut tension = args.get(1).map_or(2., |v| f32::from_bits(*v));
                if owner.ends_with("/AnticipateOvershootInterpolator;") {
                    tension *= args.get(2).map_or(1.5, |v| f32::from_bits(*v));
                }
                self.obj_mut(this)?.scalar = tension.to_bits().into();
            }
            (
                "Landroid/view/animation/AnticipateInterpolator;"
                | "Landroid/view/animation/OvershootInterpolator;"
                | "Landroid/view/animation/AnticipateOvershootInterpolator;"
                | "Landroid/view/animation/CycleInterpolator;",
                "getInterpolation",
            ) if sig == "(F)F" => {
                let t = f32::from_bits(arg(1)?);
                let s = f32::from_bits(self.obj(this)?.scalar as u32);
                let back = |x: f32| x * x * ((s + 1.) * x - s);
                let over = |x: f32| 1. - back(1. - x);
                return Ok(match owner {
                    "Landroid/view/animation/OvershootInterpolator;" => over(t),
                    "Landroid/view/animation/AnticipateInterpolator;" => back(t),
                    "Landroid/view/animation/CycleInterpolator;" => {
                        (std::f32::consts::TAU * t * s).sin()
                    }
                    _ if t < 0.5 => 0.5 * back(2. * t),
                    _ => 0.5 * (1. + over(2. * t - 1.)),
                }
                .to_bits());
            }
            (
                "Landroid/view/animation/AccelerateInterpolator;"
                | "Landroid/view/animation/DecelerateInterpolator;",
                "<init>",
            ) if matches!(sig, "()V" | "(F)V") => {
                let factor = if sig == "()V" {
                    1f32.to_bits()
                } else {
                    arg(1)?
                };
                self.obj_mut(this)?.scalar = factor.into();
            }
            (
                "Landroid/view/animation/LinearInterpolator;"
                | "Landroid/view/animation/AccelerateDecelerateInterpolator;",
                "<init>",
            ) if sig == "()V" => (),
            (
                "Landroid/view/animation/AccelerateInterpolator;"
                | "Landroid/view/animation/DecelerateInterpolator;"
                | "Landroid/view/animation/LinearInterpolator;"
                | "Landroid/view/animation/AccelerateDecelerateInterpolator;",
                "getInterpolation",
            ) if sig == "(F)F" => {
                let input = f32::from_bits(arg(1)?);
                let power = 2. * f32::from_bits(self.obj(this)?.scalar as u32);
                return Ok(match owner {
                    "Landroid/view/animation/LinearInterpolator;" => input,
                    "Landroid/view/animation/AccelerateInterpolator;" => input.powf(power),
                    "Landroid/view/animation/DecelerateInterpolator;" => {
                        1. - (1. - input).powf(power)
                    }
                    _ => 0.5 - 0.5 * (input * std::f32::consts::PI).cos(),
                }
                .to_bits());
            }
            ("Landroid/view/animation/PathInterpolator;", _) => {
                return self.path_interpolator(m, args);
            }
            (render_node::OUTLINE, _) => return self.outline_api(m, args),
            (render_node::NODE | render_node::PUBLIC_NODE, _) => return self.node_api(m, args),
            (graphics::TYPEFACE, _) => return self.typeface_api(m, args),
            (_, _)
                if graphics::font::handles(owner)
                    && !matches!(name, "equals" | "hashCode" | "toString" | "getClass") =>
            {
                return self.font_builder_api(m, args);
            }
            (
                _,
                "setX" | "setY" | "setZ" | "getX" | "getY" | "getZ" | "setPivotX" | "getPivotX"
                | "setPivotY" | "getPivotY" | "setScaleX" | "getScaleX" | "setScaleY" | "getScaleY"
                | "getRotation" | "setRotation" | "getRotationX" | "setRotationX" | "getRotationY"
                | "setRotationY" | "getTranslationX" | "setTranslationX" | "getTranslationY"
                | "setTranslationY" | "getTranslationZ" | "setTranslationZ" | "setCameraDistance"
                | "getCameraDistance" | "setAlpha" | "getAlpha" | "setElevation" | "getElevation"
                | "setClipToOutline" | "getClipToOutline",
            ) if view && matches!(sig, "(F)V" | "()F" | "(Z)V" | "()Z") => {
                return self.view_property(m, args);
            }
            (_, "getOutlineAmbientShadowColor" | "getOutlineSpotShadowColor")
                if view && sig == "()I" =>
            {
                return self.view_property(m, args);
            }
            (_, "setOutlineAmbientShadowColor" | "setOutlineSpotShadowColor")
                if view && sig == "(I)V" =>
            {
                return self.view_property(m, args);
            }
            (_, "setHasTransientState" | "hasTransientState")
                if view
                    && matches!(
                        (name, sig),
                        ("setHasTransientState", "(Z)V") | ("hasTransientState", "()Z")
                    ) =>
            {
                let key = Member::new("Landroid/view/View;", "transientStateCount", "I");
                if name == "setHasTransientState" {
                    let n = self.obj(this)?.fields.get(&key).copied().unwrap_or(0) as u32;
                    let n = if arg(1)? == 0 {
                        n.saturating_sub(1)
                    } else {
                        n.saturating_add(1)
                    };
                    self.put_instance_field(this, &key, n.into())?;
                } else {
                    let mut visit = vec![this];
                    let mut seen = std::collections::HashSet::new();
                    while let Some(id) = visit.pop() {
                        if !seen.insert(id) {
                            continue;
                        }
                        self.tick()?;
                        let v = self.obj(id)?;
                        if v.fields.get(&key).copied().unwrap_or(0) != 0 {
                            return Ok(1);
                        }
                        visit.extend_from_slice(&v.children);
                    }
                    return Ok(0);
                }
            }
            (_, "setClipBounds") if view && sig == "(Landroid/graphics/Rect;)V" => {
                let id = arg(1)?;
                let rect = if id == 0 { None } else { Some(self.edges(id)?) };
                let v = self.view_mut(this)?;
                if v.clip_rect != rect {
                    v.clip_rect = rect;
                    if v.attached {
                        self.invalidate_frame();
                    }
                }
            }
            (_, "getClipBounds")
                if view
                    && matches!(
                        sig,
                        "()Landroid/graphics/Rect;" | "(Landroid/graphics/Rect;)Z"
                    ) =>
            {
                let Some([l, t, r, b]) = self.obj(this)?.clip_rect else {
                    return Ok(0);
                };
                let new = sig.starts_with("()");
                let rect = if new {
                    self.named(graphics::RECT, "")?
                } else {
                    arg(1)?
                };
                self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[rect, l as u32, t as u32, r as u32, b as u32],
                )?;
                return Ok(if new { rect } else { 1 });
            }
            (_, "setOutlineProvider") if view && sig == "(Landroid/view/ViewOutlineProvider;)V" => {
                let provider = arg(1)?;
                if provider != 0 {
                    self.obj(provider)?;
                }
                let v = self.view_mut(this)?;
                if v.outline_provider != Some(provider) {
                    v.outline_provider = Some(provider);
                    if v.attached {
                        self.invalidate_frame();
                    }
                }
            }
            (_, "getOutlineProvider") if view && sig == "()Landroid/view/ViewOutlineProvider;" => {
                if let Some(value) = self.obj(this)?.outline_provider {
                    return Ok(value);
                }
                let ty = "Landroid/view/ViewOutlineProvider;";
                return Ok(self.static_field(&Member::new(ty, "BACKGROUND", ty))? as u32);
            }
            ("Landroid/view/ViewOutlineProvider;", "getOutline")
                if sig == "(Landroid/view/View;Landroid/graphics/Outline;)V" =>
            {
                let view = arg(1)?;
                let outline = arg(2)?;
                let [l, t, r, b] = self.view_edges(view)?;
                let target = self.obj(view)?;
                let (padding, alpha) = match self.obj(this)?.text.as_str() {
                    "PADDED_BOUNDS" => (self.resolved_padding(view)?, None),
                    "BOUNDS" => ([0; 4], None),
                    "BACKGROUND" => (
                        [0; 4],
                        Some(
                            target
                                .background
                                .map(|c| (c >> 24) as f32 / 255.)
                                .unwrap_or(if target.background_res != 0 { 1. } else { 0. }),
                        ),
                    ),
                    _ => bail!("缺少自訂輪廓實作"),
                };
                let [x, y, right, bottom] = padding;
                self.outline_api(
                    &Member::new(render_node::OUTLINE, "setRect", "(IIII)V"),
                    &[
                        outline,
                        x,
                        y,
                        (r.wrapping_sub(l) as u32).wrapping_sub(right),
                        (b.wrapping_sub(t) as u32).wrapping_sub(bottom),
                    ],
                )?;
                if let Some(alpha) = alpha {
                    self.outline_api(
                        &Member::new(render_node::OUTLINE, "setAlpha", "(F)V"),
                        &[outline, alpha.to_bits()],
                    )?;
                }
            }
            (_, "invalidateOutline") if view && sig == "()V" => {
                if self.obj(this)?.attached {
                    self.invalidate_frame();
                }
            }
            (_, "transformMatrixToGlobal" | "transformMatrixToLocal")
                if view && sig == "(Landroid/graphics/Matrix;)V" =>
            {
                return self.transform_view_matrix(this, arg(1)?, name == "transformMatrixToLocal");
            }
            (_, "getMatrix") if view && sig == "()Landroid/graphics/Matrix;" => {
                return self.view_matrix(this);
            }
            (_, "offsetLeftAndRight" | "offsetTopAndBottom") if view && sig == "(I)V" => {
                let amount = arg(1)? as i32;
                if amount != 0 {
                    let axis = usize::from(name == "offsetTopAndBottom");
                    let mut edges = self.view_edges(this)?;
                    for i in [axis, axis + 2] {
                        edges[i] = edges[i].wrapping_add(amount);
                    }
                    self.position_view(this, edges)?;
                    if self.obj(this)?.attached {
                        self.invalidate_frame();
                    }
                }
            }
            (_, "getLeft" | "getTop" | "getRight" | "getBottom") if view && sig == "()I" => {
                let [l, t, r, b] = self.view_edges(this)?;
                return Ok(match name {
                    "getLeft" => l,
                    "getTop" => t,
                    "getRight" => r,
                    _ => b,
                } as u32);
            }
            (_, "setLeft" | "setTop" | "setRight" | "setBottom") if view && sig == "(I)V" => {
                let mut edges = self.view_edges(this)?;
                let index = match name {
                    "setLeft" => 0,
                    "setTop" => 1,
                    "setRight" => 2,
                    _ => 3,
                };
                edges[index] = arg(1)? as i32;
                self.position_view(this, edges)?;
            }
            (graphics::MATRIX, _) => return self.matrix_api(m, args),
            ("Landroid/view/inputmethod/CursorAnchorInfo$Builder;", "<init>" | "reset")
                if sig == "()V" =>
            {
                let obj = self.obj_mut(this)?;
                obj.items = vec![u32::MAX, u32::MAX];
                obj.fields.clear();
            }
            ("Landroid/view/inputmethod/CursorAnchorInfo$Builder;", "setSelectionRange")
                if sig == "(II)Landroid/view/inputmethod/CursorAnchorInfo$Builder;" =>
            {
                self.obj_mut(this)?.items = vec![arg(1)?, arg(2)?];
                return Ok(this);
            }
            (
                graphics::XFER | graphics::PORTER | graphics::BLEND_FILTER | graphics::LIGHTING,
                _,
            ) => {
                return self.filter_api(m, args);
            }
            ("Landroid/graphics/PathMeasure;", _) => return self.path_measure(m, args),
            (graphics::PATH, _) => return self.path_api(m, args),
            (
                graphics::PICTURE,
                "<init>"
                | "beginRecording"
                | "endRecording"
                | "draw"
                | "getWidth"
                | "getHeight"
                | "requiresHardwareAcceleration",
            ) => return self.picture_api(m, args),
            (graphics::CANVAS | render_node::DISPLAY | render_node::RECORDING, _) => {
                return self.canvas_api(m, args);
            }
            ("Landroid/text/Layout;", "getDesiredWidth")
                if sig == "(Ljava/lang/CharSequence;IILandroid/text/TextPaint;)F" =>
            {
                return self.desired_width(this, Some((arg(1)?, arg(2)?)), arg(3)?);
            }
            ("Landroid/text/Layout;", "getDesiredWidth")
                if sig == "(Ljava/lang/CharSequence;Landroid/text/TextPaint;)F" =>
            {
                return self.desired_width(this, None, arg(1)?);
            }
            ("Ljava/util/concurrent/CopyOnWriteArrayList;", "<init>")
                if sig == "([Ljava/lang/Object;)V" =>
            {
                let source = arg(1)?;
                if source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少來源陣列");
                }
                let array = self.obj(source)?;
                ensure!(
                    array.ty.starts_with("[L") || array.ty.starts_with("[["),
                    "必須提供物件陣列"
                );
                self.charge(array.items.len() * 4)?;
                self.obj_mut(this)?.items = self.obj(source)?.items.clone();
            }
            (graphics::LINE_METRICS | graphics::INT_METRICS | graphics::METRICS, "<init>")
                if sig == "()V" =>
            {
                return Ok(0);
            }
            ("Landroid/text/BoringLayout;", "isBoring")
                if matches!(
                    sig,
                    "(Ljava/lang/CharSequence;Landroid/text/TextPaint;)Landroid/text/BoringLayout$Metrics;"
                        | "(Ljava/lang/CharSequence;Landroid/text/TextPaint;Landroid/text/BoringLayout$Metrics;)Landroid/text/BoringLayout$Metrics;"
                ) =>
            {
                return self.single_line_metrics(
                    this,
                    arg(1)?,
                    args.get(2).copied().unwrap_or_default(),
                );
            }
            (selector::SET, _) => return self.state_set(m, args),
            ("Ljava/text/BreakIterator;", _) => return self.break_iterator(m, args),
            (text_layout::BUILDER, _) => return self.builder_api(m, args),
            ("Landroid/text/Layout;" | "Landroid/text/BoringLayout;" | text_layout::STATIC, _) => {
                return self.layout_api(m, args);
            }
            (
                "Landroid/text/Spanned;"
                | "Landroid/text/Spannable;"
                | "Landroid/text/SpannableString;"
                | "Landroid/text/SpannableStringBuilder;"
                | "Landroid/text/SpannedString;",
                "getSpans" | "getSpanStart" | "getSpanEnd" | "getSpanFlags" | "removeSpan"
                | "nextSpanTransition",
            ) => return self.span_api(m, args),
            ("Landroid/graphics/BlurMaskFilter;", "<init>")
                if sig == "(FLandroid/graphics/BlurMaskFilter$Blur;)V" =>
            {
                let radius = f32::from_bits(arg(1)?);
                if !radius.is_finite() || radius <= 0.0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的模糊半徑");
                }
                let kind = arg(2)?;
                self.obj(kind)?;
                let filter = self.obj_mut(this)?;
                filter.listener = kind;
                filter.scalar = radius.to_bits().into();
            }
            (graphics::PAINT | graphics::TEXT_PAINT, _) => return self.brush_api(m, args),
            (view_config::CONFIG, _) => return self.view_config(m, args),
            (
                "Landroid/view/Choreographer;",
                "getInstance"
                | "postFrameCallback"
                | "postFrameCallbackDelayed"
                | "removeFrameCallback",
            ) => return self.frame_api(m, args),
            // 執行環境未開啟系統追蹤，起訖標記不輸出到主機。
            ("Landroid/database/DefaultDatabaseErrorHandler;", "<init>") if sig == "()V" => (),
            // 此工作階段沒有啟用應用程式追蹤，與 isEnabled() 所回報的一致。
            ("Landroid/os/Trace;", "isEnabled") if sig == "()Z" => return Ok(0),
            ("Landroid/os/Trace;", "setCounter") if sig == "(Ljava/lang/String;J)V" => (),
            ("Landroid/os/Trace;", "beginAsyncSection" | "endAsyncSection")
                if sig == "(Ljava/lang/String;I)V" =>
            {
                ()
            }
            ("Landroid/os/Trace;", "beginSection") if sig == "(Ljava/lang/String;)V" => (),
            ("Landroid/os/Trace;", "endSection") if sig == "()V" => (),
            ("Ljava/lang/Runtime;", "getRuntime") if sig == "()Ljava/lang/Runtime;" => {
                if self.runtime == 0 {
                    self.runtime = self.named(owner, "")?;
                }
                return Ok(self.runtime);
            }
            // 直接執行的應用程式可排程一條執行緒。
            // 這個工作階段沒有 Android 外部程式。所有多載都只能回報啟動失敗。
            ("Ljava/lang/Runtime;", "exec") if sig.ends_with(")Ljava/lang/Process;") => {
                let cmd = arg(1)?;
                if cmd == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少命令");
                }
                let command = self.obj(cmd)?;
                if command.ty == "[Ljava/lang/String;" {
                    if command.items.is_empty() {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "命令陣列為空",
                        );
                    }
                    if command.items.contains(&0) {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "命令參數不可為空");
                    }
                } else if command.text.is_empty() {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "命令為空");
                }
                return self.exception("Ljava/io/IOException;", "沒有可啟動的外部程式");
            }
            ("Ljava/lang/Runtime;", "availableProcessors") if sig == "()I" => return Ok(1),
            (bundle::BUNDLE | "Landroid/os/BaseBundle;" | "Landroid/os/PersistableBundle;", _) => {
                return self.bundle(m, args);
            }
            // APK 看不到桌面帳號或啟動 AgenticOS 時的環境變數。
            ("Ljava/lang/System;", "getenv") if sig == "(Ljava/lang/String;)Ljava/lang/String;" => {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "環境變數名稱為空");
                }
                let key = &self.obj(this)?.text;
                return match ENVIRONMENT.iter().find(|(k, _)| k == key) {
                    Some((_, value)) => self.string(value),
                    None => Ok(0),
                };
            }
            ("Ljava/lang/System;", "getenv") if sig == "()Ljava/util/Map;" => {
                let map = self.named("Ljava/util/HashMap;", "")?;
                self.charge(ENVIRONMENT.len() * 8)?;
                for (key, value) in ENVIRONMENT {
                    let pair = [self.string(key)?, self.string(value)?];
                    self.obj_mut(map)?.items.extend(pair);
                }
                let id = self.named("Ljava/util/Collections$UnmodifiableMap;", "")?;
                self.obj_mut(id)?.listener = map;
                return Ok(id);
            }
            ("Ljava/lang/Boolean;", "getBoolean") if sig == "(Ljava/lang/String;)Z" => {
                if this == 0 {
                    return Ok(0);
                }
                let id = self.system_property(this)?;
                return Ok((id != 0 && self.obj(id)?.text.eq_ignore_ascii_case("true")).into());
            }
            // Android 沒有 Java SecurityManager。目錄、網路與原生助手的限制由平台獨立執行。
            ("Ljava/lang/System;", "getSecurityManager")
                if sig == "()Ljava/lang/SecurityManager;" =>
            {
                return Ok(0);
            }
            ("Landroid/os/SystemProperties;", "get")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)Ljava/lang/String;"
                        | "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"
                ) =>
            {
                let key = &self.obj(this)?.text;
                let value = match key.as_str() {
                    "ro.build.version.sdk" => PLATFORM_SDK.to_string(),
                    "ro.product.model" => "AgenticOS".to_owned(),
                    "ro.product.cpu.abi" => self.selected.unwrap_or(host_abi()).to_owned(),
                    _ => {
                        if args.get(1).copied().unwrap_or(0) != 0 {
                            return Ok(arg(1)?);
                        } else {
                            String::new()
                        }
                    }
                };
                return self.string(&value);
            }
            ("Ljava/lang/System;", "getProperties") if sig == "()Ljava/util/Properties;" => {
                return self.property_table();
            }
            (PROPERTIES, "<init>") if sig == "()V" => return Ok(0),
            (PROPERTIES, "store") if sig == "(Ljava/io/OutputStream;Ljava/lang/String;)V" => {
                return self.store_properties(this, arg(1)?, arg(2)?);
            }
            (PROPERTIES, "load") if sig == "(Ljava/io/InputStream;)V" => {
                return self.load_properties(this, arg(1)?);
            }
            (PROPERTIES, "getProperty")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)Ljava/lang/String;"
                        | "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"
                ) =>
            {
                let value = self.read_property(this, arg(1)?)?;
                return Ok(if value == 0 {
                    args.get(2).copied().unwrap_or(0)
                } else {
                    value
                });
            }
            (PROPERTIES, "setProperty")
                if sig == "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;" =>
            {
                if arg(1)? == 0 || arg(2)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "屬性鍵值不可為空");
                }
                return self.api(
                    &Member::new(
                        "Ljava/util/Hashtable;",
                        "put",
                        "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                    ),
                    args,
                );
            }
            (
                PROPERTIES,
                "put" | "get" | "remove" | "clear" | "containsKey" | "containsValue" | "size"
                | "isEmpty" | "entrySet" | "keySet" | "keys" | "values" | "putAll",
            ) => {
                return self.api(&Member::new("Ljava/util/Hashtable;", name, sig), args);
            }
            ("Ljava/lang/System;", "getProperty" | "setProperty" | "clearProperty")
                if matches!(
                    (name, sig),
                    (
                        "getProperty" | "clearProperty",
                        "(Ljava/lang/String;)Ljava/lang/String;"
                    ) | (
                        "getProperty" | "setProperty",
                        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"
                    )
                ) =>
            {
                if this == 0 || (name == "setProperty" && arg(1)? == 0) {
                    return self.exception("Ljava/lang/NullPointerException;", "屬性鍵值不可為空");
                }
                let key = self.obj(this)?.text.clone();
                if key.is_empty() {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "屬性鍵不可為空字串");
                }
                let table = self.property_table()?;
                if name == "getProperty" {
                    let old = self.read_property(table, this)?;
                    return Ok(if old == 0 {
                        args.get(1).copied().unwrap_or_default()
                    } else {
                        old
                    });
                }
                if name == "setProperty" {
                    return self.api(
                        &Member::new(
                            PROPERTIES,
                            "setProperty",
                            "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;",
                        ),
                        &[table, this, arg(1)?],
                    );
                }
                return self.api(
                    &Member::new(
                        "Ljava/util/Hashtable;",
                        "remove",
                        "(Ljava/lang/Object;)Ljava/lang/Object;",
                    ),
                    &[table, this],
                );
            }
            ("Ljava/lang/Long;", "getLong") | ("Ljava/lang/Integer;", "getInteger")
                if matches!(
                    (owner, sig),
                    (
                        "Ljava/lang/Long;",
                        "(Ljava/lang/String;J)Ljava/lang/Long;"
                            | "(Ljava/lang/String;)Ljava/lang/Long;"
                            | "(Ljava/lang/String;Ljava/lang/Long;)Ljava/lang/Long;"
                    ) | (
                        "Ljava/lang/Integer;",
                        "(Ljava/lang/String;I)Ljava/lang/Integer;"
                            | "(Ljava/lang/String;)Ljava/lang/Integer;"
                            | "(Ljava/lang/String;Ljava/lang/Integer;)Ljava/lang/Integer;"
                    )
                ) =>
            {
                let wide = owner == "Ljava/lang/Long;";
                let value = if this == 0 {
                    None
                } else {
                    let id = self.system_property(this)?;
                    (id != 0)
                        .then(|| self.obj(id))
                        .transpose()?
                        .and_then(|obj| obj.text.parse::<i64>().ok())
                        .filter(|n| wide || i32::try_from(*n).is_ok())
                };
                let bits = match value {
                    Some(n) => n as u64,
                    None if sig.starts_with("(Ljava/lang/String;J") => pair(args, 1)?,
                    None if sig.starts_with("(Ljava/lang/String;I") => arg(1)?.into(),
                    None => return Ok(args.get(1).copied().unwrap_or_default()),
                };
                return self.box_result(if wide { "J" } else { "I" }, bits);
            }
            (_, "getContentResolver")
                if context && sig == "()Landroid/content/ContentResolver;" =>
            {
                return self.content_resolver();
            }
            ("Landroid/database/DataSetObserver;", "<init>" | "onChanged" | "onInvalidated")
                if sig == "()V" =>
            {
                self.obj(this)?;
            }
            (
                "Landroid/database/Observable;"
                | "Landroid/database/DataSetObservable;"
                | "Landroid/database/ContentObservable;",
                "<init>" | "registerObserver" | "unregisterObserver" | "unregisterAll"
                | "notifyChanged" | "notifyInvalidated",
            ) => {
                let key = Member::new(
                    "Landroid/database/Observable;",
                    "mObservers",
                    "Ljava/util/ArrayList;",
                );
                if name == "<init>" {
                    let observers = self.named("Ljava/util/ArrayList;", "")?;
                    self.put_instance_field(this, &key, observers.into())?;
                    return Ok(0);
                }
                let list = *self
                    .obj(this)?
                    .fields
                    .get(&key)
                    .context("資料觀察者清單未建立")? as u32;
                match name {
                    "registerObserver" | "unregisterObserver" => {
                        let observer = arg(1)?;
                        if observer == 0 {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "觀察者不能為空",
                            );
                        }
                        let present = self.api(
                            &Member::new(
                                "Ljava/util/ArrayList;",
                                "contains",
                                "(Ljava/lang/Object;)Z",
                            ),
                            &[list, observer],
                        )? != 0;
                        if present == (name == "registerObserver") {
                            return self.exception(
                                "Ljava/lang/IllegalStateException;",
                                if present {
                                    "重複登記觀察者"
                                } else {
                                    "觀察者尚未登記"
                                },
                            );
                        }
                        let op = if present { "remove" } else { "add" };
                        self.api(
                            &Member::new("Ljava/util/ArrayList;", op, "(Ljava/lang/Object;)Z"),
                            &[list, observer],
                        )?;
                    }
                    "unregisterAll" => self.obj_mut(list)?.items.clear(),
                    _ => {
                        let op = if name == "notifyChanged" {
                            "onChanged"
                        } else {
                            "onInvalidated"
                        };
                        let cb = Member::new("Landroid/database/DataSetObserver;", op, "()V");
                        let entries = self.obj(list)?.items.clone();
                        for observer in entries.into_iter().rev() {
                            self.invoke(&cb, &[observer], 0x6e)?;
                        }
                    }
                }
            }
            ("Ljava/util/Observable;", "<init>" | "deleteObservers") if sig == "()V" => {
                self.obj_mut(this)?.items.clear();
                if name == "<init>" {
                    self.obj_mut(this)?.scalar = 0;
                }
                return Ok(0);
            }
            ("Ljava/util/Observable;", "setChanged" | "clearChanged") if sig == "()V" => {
                self.obj_mut(this)?.scalar = u64::from(name == "setChanged");
                return Ok(0);
            }
            ("Ljava/util/Observable;", "hasChanged") if sig == "()Z" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            ("Ljava/util/Observable;", "countObservers") if sig == "()I" => {
                return Ok(self.obj(this)?.items.len() as u32);
            }
            ("Ljava/util/Observable;", "addObserver" | "deleteObserver")
                if sig == "(Ljava/util/Observer;)V" =>
            {
                let item = arg(1)?;
                if item == 0 && name == "addObserver" {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少觀察者");
                }
                for existing in self.obj(this)?.items.clone() {
                    if self.element_equal(item, existing)? {
                        if name == "deleteObserver" {
                            self.obj_mut(this)?.items.retain(|v| *v != existing);
                        }
                        return Ok(0);
                    }
                }
                if name == "addObserver" {
                    self.charge(4)?;
                    self.obj_mut(this)?.items.push(item);
                }
                return Ok(0);
            }
            ("Ljava/util/Observable;", "notifyObservers")
                if matches!(sig, "()V" | "(Ljava/lang/Object;)V") =>
            {
                let state = self.obj_mut(this)?;
                if std::mem::take(&mut state.scalar) != 0 {
                    let value = args.get(1).copied().unwrap_or(0);
                    let update = Member::new(
                        "Ljava/util/Observer;",
                        "update",
                        "(Ljava/util/Observable;Ljava/lang/Object;)V",
                    );
                    for observer in state.items.clone() {
                        self.invoke(&update, &[observer, this, value], 0x72)?;
                    }
                }
                return Ok(0);
            }
            ("Landroid/database/ContentObserver;", "<init>")
                if sig == "(Landroid/os/Handler;)V" =>
            {
                let handler = arg(1)?;
                ensure!(
                    handler == 0 || self.is_type(handler, "Landroid/os/Handler;")?,
                    "ContentObserver 的 Handler 型別不符"
                );
                self.obj_mut(this)?.listener = handler;
            }
            (
                "Landroid/content/ContentResolver;",
                "acquireUnstableContentProviderClient" | "acquireContentProviderClient",
            ) if matches!(
                sig,
                "(Landroid/net/Uri;)Landroid/content/ContentProviderClient;"
                    | "(Ljava/lang/String;)Landroid/content/ContentProviderClient;"
            ) =>
            {
                ensure!(this == self.resolver, "需要工作階段的解析器");
                if arg(1)? == 0 {
                    return self.exception(
                        "Ljava/lang/NullPointerException;",
                        "未提供內容提供者名稱或 URI",
                    );
                }
                return self.acquire_provider(arg(1)?, sig.starts_with("(Landroid/net/Uri;"));
            }
            (
                suggestions::TYPE,
                "<init>" | "saveRecentQuery" | "clearHistory" | "truncateHistory",
            ) => return self.recent_suggestions(m, args),
            ("Landroid/content/ContentResolver;", "openFileDescriptor")
                if matches!(
                    sig,
                    "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;"
                        | "(Landroid/net/Uri;Ljava/lang/String;Landroid/os/CancellationSignal;)Landroid/os/ParcelFileDescriptor;"
                ) =>
            {
                ensure!(this == self.resolver, "需要工作階段的解析器");
                return self.resolver_open(arg(1)?, arg(2)?, args.get(3).copied().unwrap_or(0));
            }
            ("Landroid/content/ContentResolver;", "call")
                if matches!(
                    sig,
                    "(Landroid/net/Uri;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;"
                        | "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;"
                ) =>
            {
                ensure!(this == self.resolver, "需要工作階段的解析器");
                return self.resolver_call(
                    sig.starts_with("(Landroid/net/Uri;"),
                    arg(1)?,
                    arg(2)?,
                    arg(3)?,
                    arg(4)?,
                );
            }
            (content_provider::PROVIDER | content_provider::CLIENT, _)
                if !matches!(name, "getClass" | "hashCode" | "equals" | "toString") =>
            {
                return self.content_provider_api(m, args);
            }
            ("Landroid/content/ContentResolver;", "registerContentObserver")
                if sig == "(Landroid/net/Uri;ZLandroid/database/ContentObserver;)V" =>
            {
                let uri = arg(1)?;
                let observer = arg(3)?;
                if uri == 0 || observer == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少 URI 或內容觀察者");
                }
                ensure!(
                    this == self.resolver && self.obj(uri)?.ty == settings::URI,
                    "內容觀察者需要工作階段的解析器與 URI"
                );
                let Some(path) = uri::content_path(&self.obj(uri)?.text) else {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的內容 URI");
                };
                self.charge(path.iter().map(|s| s.len() + 24).sum())?;
                ensure!(
                    self.is_type(observer, "Landroid/database/ContentObserver;")?
                        && self.content_observers.len() < 512,
                    "內容觀察者型別錯誤或數量超限"
                );
                self.content_observers.push((path, arg(2)? != 0, observer));
            }
            ("Landroid/content/ContentResolver;", "notifyChange")
                if matches!(
                    sig,
                    "(Landroid/net/Uri;Landroid/database/ContentObserver;)V"
                        | "(Landroid/net/Uri;Landroid/database/ContentObserver;I)V"
                        | "(Landroid/net/Uri;Landroid/database/ContentObserver;Z)V"
                ) =>
            {
                ensure!(this == self.resolver, "需要工作階段的解析器");
                self.notify_content(arg(1)?, arg(2)?, args.get(3).copied().unwrap_or(0))?;
            }
            (settings::OBSERVER, "deliverSelfNotifications") if sig == "()Z" => return Ok(0),
            (settings::OBSERVER, "dispatchChange")
                if matches!(sig, "(Z)V" | "(ZLandroid/net/Uri;)V") =>
            {
                let handler = self.obj(this)?.listener;
                let task = concurrent::Task::Content {
                    handler,
                    observer: this,
                    own: arg(1)?,
                    uri: args.get(2).copied().unwrap_or(0),
                };
                if handler == 0 {
                    self.run_task(task)?
                } else {
                    self.enqueue_main(task, 0, false)?;
                }
            }
            (settings::OBSERVER, "onChange") if sig == "(ZLandroid/net/Uri;)V" => {
                self.invoke(
                    &Member::new(settings::OBSERVER, "onChange", "(Z)V"),
                    &[this, arg(1)?],
                    0x6e,
                )?;
            }
            (settings::OBSERVER, "onChange") if sig == "(Z)V" => (),
            ("Landroid/content/ContentResolver;", "unregisterContentObserver")
                if sig == "(Landroid/database/ContentObserver;)V" =>
            {
                let observer = arg(1)?;
                ensure!(
                    this == self.resolver
                        && self.is_type(observer, "Landroid/database/ContentObserver;")?,
                    "內容觀察者型別錯誤"
                );
                self.content_observers.retain(|&(_, _, id)| id != observer);
            }
            (settings::SYSTEM | settings::SECURE | settings::GLOBAL, _) => {
                return self.settings_api(m, args);
            }
            (settings::URI, "parse") if sig == "(Ljava/lang/String;)Landroid/net/Uri;" => {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 URI");
                }
                return self.named(owner, &self.obj(this)?.text.clone());
            }
            (settings::URI, "toString") if sig == "()Ljava/lang/String;" => {
                return self.string(&self.text(this)?);
            }
            (settings::URI, "equals") if sig == "(Ljava/lang/Object;)Z" => {
                let rhs = arg(1)?;
                return Ok((rhs != 0
                    && self.obj(rhs)?.ty == owner
                    && self.obj(this)?.text == self.obj(rhs)?.text)
                    .into());
            }
            ("Landroid/content/UriMatcher;", "<init>" | "match" | "addURI") => {
                return self.uri_matcher(m, args);
            }
            ("Landroid/content/ContentUris;", "withAppendedId" | "appendId")
                if matches!(
                    (name, sig),
                    ("withAppendedId", "(Landroid/net/Uri;J)Landroid/net/Uri;")
                        | (
                            "appendId",
                            "(Landroid/net/Uri$Builder;J)Landroid/net/Uri$Builder;"
                        )
                ) =>
            {
                let builder = if name == "appendId" {
                    arg(0)?
                } else {
                    self.invoke(
                        &Member::new(settings::URI, "buildUpon", "()Landroid/net/Uri$Builder;"),
                        &[arg(0)?],
                        0x6e,
                    )? as u32
                };
                let segment = self.string(&(pair(args, 1)? as i64).to_string())?;
                self.invoke(
                    &Member::new(
                        uri::BUILDER,
                        "appendEncodedPath",
                        "(Ljava/lang/String;)Landroid/net/Uri$Builder;",
                    ),
                    &[builder, segment],
                    0x6e,
                )?;
                if name == "appendId" {
                    return Ok(builder);
                }
                return self.uri_builder(
                    &Member::new(uri::BUILDER, "build", "()Landroid/net/Uri;"),
                    &[builder],
                );
            }
            (settings::URI, _) => return self.uri_api(m, args),
            (uri::BUILDER, _) if !matches!(name, "equals" | "hashCode") => {
                return self.uri_builder(m, args);
            }
            // 目前工作階段只有一般配額，沒有 largeHeap 或多程序服務。
            ("Landroid/app/ActivityManager;", "getDeviceConfigurationInfo")
                if sig == "()Landroid/content/pm/ConfigurationInfo;" =>
            {
                return self.device_info();
            }
            (
                "Landroid/content/pm/ConfigurationInfo;"
                | "Landroid/app/ActivityManager$MemoryInfo;",
                "<init>",
            ) if sig == "()V" => {
                self.obj(this)?;
            }
            ("Landroid/content/pm/ConfigurationInfo;", "<init>")
                if sig == "(Landroid/content/pm/ConfigurationInfo;)V" =>
            {
                let data = self.obj(arg(1)?)?.fields.clone();
                self.charge(data.len() * 160)?;
                self.obj_mut(this)?.fields = data;
            }
            ("Landroid/content/pm/ConfigurationInfo;", "getGlEsVersion")
                if sig == "()Ljava/lang/String;" =>
            {
                let version = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, "reqGlEsVersion", "I"))
                    .copied()
                    .unwrap_or_default() as u32;
                return self.string(&format!("{}.{}", version >> 16, version & 65535));
            }
            ("Landroid/app/ActivityManager;", "getMemoryInfo")
                if sig == "(Landroid/app/ActivityManager$MemoryInfo;)V" =>
            {
                return self.memory_info(arg(1)?);
            }
            (
                activity::TASK_DESCRIPTION,
                "<init>" | "getLabel" | "getIcon" | "getPrimaryColor" | "describeContents",
            ) => return self.task_description(m, args),
            ("Landroid/app/ActivityManager;", "getCurrentUser") if sig == "()I" => return Ok(0),
            ("Landroid/app/ActivityManager;", "isUserRunning") if sig == "(I)Z" => {
                return Ok((arg(1)? == 0).into());
            }
            ("Landroid/app/ActivityManager;", "getAppTasks") if sig == "()Ljava/util/List;" => {
                return self.app_tasks();
            }
            ("Landroid/app/ActivityManager$AppTask;", "getTaskInfo")
                if sig == "()Landroid/app/ActivityManager$RecentTaskInfo;" =>
            {
                return self.recent_task();
            }
            ("Landroid/app/ActivityManager;", "getRunningServices")
                if sig == "(I)Ljava/util/List;" =>
            {
                return self.named("Ljava/util/ArrayList;", "");
            }
            ("Landroid/app/ActivityManager;", "isBackgroundRestricted") if sig == "()Z" => {
                return Ok(0);
            }
            (
                "Landroid/app/ActivityManager;",
                "addOnUidImportanceListener" | "removeOnUidImportanceListener",
            ) => {
                let cb = arg(1)?;
                self.obj(cb)?;
                let listeners = &mut self.services.importance_listeners;
                if name.starts_with("add") {
                    if listeners.contains_key(&cb) {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "已登記此監聽器");
                    }
                    ensure!(listeners.len() < 256, "程序狀態監聽器過多");
                    listeners.insert(cb, arg(2)?);
                } else if listeners.remove(&cb).is_none() {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "未登記此監聽器");
                }
            }
            ("Landroid/app/ActivityManager;", "getUidImportance") if sig == "(I)I" => {
                return Ok(self.uid_importance(arg(1)?));
            }
            ("Landroid/app/ActivityManager;", "getPackageImportance")
                if sig == "(Ljava/lang/String;)I" =>
            {
                let pkg = &self.obj(arg(1)?)?.text;
                return Ok(self
                    .services
                    .installed
                    .get(pkg)
                    .map_or(1000, |e| self.uid_importance(e.uid)));
            }
            ("Landroid/app/ActivityManager;", "getRunningAppProcesses")
                if sig == "()Ljava/util/List;" =>
            {
                let ty = "Landroid/app/ActivityManager$RunningAppProcessInfo;";
                let process = self.named(ty, "")?;
                self.process_info(process)?;
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.charge(4)?;
                self.obj_mut(list)?.items.push(process);
                return Ok(list);
            }
            ("Landroid/app/ActivityManager$RunningAppProcessInfo;", "<init>") if sig == "()V" => {
                self.obj(this)?;
            }
            ("Landroid/app/ActivityManager;", "getMyMemoryState")
                if sig == "(Landroid/app/ActivityManager$RunningAppProcessInfo;)V" =>
            {
                self.process_info(this)?
            }
            // 工作階段沒有 Android 鎖定畫面或憑證。不得使用主機的解鎖狀態。
            (
                "Landroid/app/KeyguardManager;",
                "isKeyguardLocked"
                | "isKeyguardSecure"
                | "inKeyguardRestrictedInputMode"
                | "isDeviceLocked"
                | "isDeviceSecure",
            ) if sig == "()Z" => return Ok(0),
            ("Landroid/app/ActivityManager;", "isLowRamDevice") if sig == "()Z" => return Ok(1),
            ("Landroid/app/ActivityManager;", "getMemoryClass" | "getLargeMemoryClass")
                if sig == "()I" =>
            {
                return Ok(MEMORY_MIB);
            }
            // 主機的事件來自桌面或測試輸入，沒有 Android Monkey 測試服務。
            ("Landroid/os/Debug;", "isDebuggerConnected") if sig == "()Z" => return Ok(0),
            ("Landroid/app/ActivityManager;", "isUserAMonkey" | "isRunningInTestHarness")
                if sig == "()Z" =>
            {
                return Ok(0);
            }
            ("Ljava/lang/Boolean;", "toString") if sig == "(Z)Ljava/lang/String;" => {
                return self.string(if this == 0 { "false" } else { "true" });
            }
            // 這個工作階段沒有數據機、SIM 或電信訂閱，亦不查詢主機的識別資料。
            ("Landroid/telephony/PhoneStateListener;", "<init>") if sig == "()V" => {
                self.obj(this)?;
            }
            // 目前沒有數據機，沒有可回報的無線電韌體資訊。
            ("Landroid/os/Build;", "getRadioVersion") if sig == "()Ljava/lang/String;" => {
                return Ok(0);
            }
            ("Landroid/telephony/TelephonyManager;", "listen")
                if sig == "(Landroid/telephony/PhoneStateListener;I)V" =>
            {
                let (listener, events) = (arg(1)?, arg(2)?);
                if listener == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少電話狀態監聽器");
                }
                ensure!(
                    self.is_type(listener, "Landroid/telephony/PhoneStateListener;")?,
                    "無效的電話狀態監聽器"
                );
                // LISTEN_NONE 會解除監聽。沒有有效訂閱就不產生訊號或通話事件。
                if events == 0 {
                    self.services.phone_listeners.remove(&listener);
                } else {
                    self.services
                        .phone_listeners
                        .insert(listener, (this, events));
                }
            }
            ("Landroid/telephony/TelephonyManager;", "createForSubscriptionId")
                if sig == "(I)Landroid/telephony/TelephonyManager;" =>
            {
                let manager = self.named(owner, "")?;
                self.obj_mut(manager)?.id = arg(1)?;
                return Ok(manager);
            }
            ("Landroid/telephony/TelephonyManager;", "getSimCarrierId") if sig == "()I" => {
                return Ok(u32::MAX);
            }
            ("Landroid/telephony/TelephonyManager;", "getSimCarrierIdName")
                if sig == "()Ljava/lang/CharSequence;" =>
            {
                return Ok(0);
            }
            (
                "Landroid/telephony/TelephonyManager;",
                "getDataState" | "getDataActivity" | "getCallState",
            ) if sig == "()I" => return Ok(0),
            (
                "Landroid/telephony/TelephonyManager;",
                "isVoiceCapable" | "isSmsCapable" | "isNetworkRoaming" | "hasIccCard",
            ) if sig == "()Z" => return Ok(0),
            (
                "Landroid/telephony/TelephonyManager;",
                "getPhoneCount" | "getPhoneType" | "getNetworkType" | "getSimState",
            ) if sig == "()I" => return Ok(0),
            (
                "Landroid/telephony/TelephonyManager;",
                "getNetworkCountryIso"
                | "getSimCountryIso"
                | "getNetworkOperator"
                | "getNetworkOperatorName"
                | "getSimOperator"
                | "getSimOperatorName",
            ) if sig == "()Ljava/lang/String;" => return self.intern("", None),
            (range::RANGE, _) if name != "getClass" => return self.range_api(m, args),
            ("Landroid/util/Pair;", "create" | "<init>")
                if matches!(
                    (name, sig),
                    (
                        "create",
                        "(Ljava/lang/Object;Ljava/lang/Object;)Landroid/util/Pair;"
                    ) | ("<init>", "(Ljava/lang/Object;Ljava/lang/Object;)V")
                ) =>
            {
                let new = name == "create";
                let id = if new { self.named(owner, "")? } else { this };
                let offset = usize::from(!new);
                for (key, v) in [("first", arg(offset)?), ("second", arg(offset + 1)?)] {
                    self.put_instance_field(
                        id,
                        &Member::new(owner, key, "Ljava/lang/Object;"),
                        v.into(),
                    )?;
                }
                return Ok(if new { id } else { 0 });
            }
            ("Landroid/util/Pair;", "hashCode" | "equals")
                if matches!(
                    (name, sig),
                    ("hashCode", "()I") | ("equals", "(Ljava/lang/Object;)Z")
                ) =>
            {
                let compare = name == "equals";
                if compare && (arg(1)? == 0 || !self.is_type(arg(1)?, owner)?) {
                    return Ok(0);
                }
                let mut hash = 0;
                for field in ["first", "second"] {
                    let key = Member::new(owner, field, "Ljava/lang/Object;");
                    let v = self.obj(this)?.fields.get(&key).copied().unwrap_or(0) as u32;
                    if compare {
                        let other =
                            self.obj(arg(1)?)?.fields.get(&key).copied().unwrap_or(0) as u32;
                        if !self.element_equal(v, other)? {
                            return Ok(0);
                        }
                    } else {
                        hash ^= self.element_hash(v)?;
                    }
                }
                return Ok(if compare { 1 } else { hash });
            }
            ("Landroid/app/backup/BackupManager;", "<init>" | "dataChanged" | "requestRestore") => {
                return self.backup(m, args);
            }
            // 工作階段內沒有註冊管理員，也沒有設定裝置或工作設定檔擁有者。
            (services::RESTRICTIONS, "getApplicationRestrictions")
                if sig == "()Landroid/os/Bundle;" =>
            {
                return self.named(bundle::BUNDLE, "");
            }
            (services::RESTRICTIONS, "hasRestrictionsProvider") if sig == "()Z" => return Ok(0),
            (services::POLICY, "isDeviceOwnerApp" | "isProfileOwnerApp")
                if sig == "(Ljava/lang/String;)Z" =>
            {
                return Ok(0);
            }
            ("Landroid/service/quicksettings/TileService;", "requestListeningState")
                if sig == "(Landroid/content/Context;Landroid/content/ComponentName;)V" =>
            {
                let component = self.obj(arg(1)?)?;
                if self.package.metadata["package"].as_str()
                    != Some(&self.obj(component.listener)?.text)
                {
                    return self.exception(
                        "Ljava/lang/SecurityException;",
                        "只能要求本套件的快速設定磁貼更新",
                    );
                }
                // 工作階段沒有已釘選的磁貼，不會觸發服務回呼。
                return Ok(0);
            }
            (services::POLICY, "isAdminActive") if sig == "(Landroid/content/ComponentName;)Z" => {
                return Ok(0);
            }
            // 未受管理的工作階段沒有安全鎖定畫面或信任代理政策。
            (services::POLICY, "getKeyguardDisabledFeatures")
                if sig == "(Landroid/content/ComponentName;)I" =>
            {
                return Ok(0);
            }
            (services::POLICY, "getTrustAgentConfiguration")
                if sig
                    == "(Landroid/content/ComponentName;Landroid/content/ComponentName;)Ljava/util/List;" =>
            {
                if arg(2)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少信任代理元件");
                }
                return Ok(0);
            }
            (services::POLICY, "getActiveAdmins") if sig == "()Ljava/util/List;" => return Ok(0),
            (services::POLICY, "getProfileOwner") if sig == "()Landroid/content/ComponentName;" => {
                return Ok(0);
            }
            // Android 9 僅查詢呼叫者所屬使用者。沒有啟用裝置管理時沒有擁有者。
            (services::POLICY, "getDeviceOwner") if sig == "()Ljava/lang/String;" => return Ok(0),
            (services::ACCOUNT | services::ACCOUNTS | services::ACCOUNT_FUTURE, _)
                if name != "getClass" =>
            {
                return self.account(m, args);
            }
            (services::CONNECTIVITY, _) if !matches!(name, "getClass" | "equals" | "hashCode") => {
                return self.connectivity(m, args);
            }
            (storage::MANAGER | storage::STAT_MANAGER | storage::STATS | storage::VOLUME, _)
                if !matches!(name, "getClass" | "equals" | "hashCode" | "toString") =>
            {
                return self.storage_api(m, args).map(|v| v as u32);
            }
            ("Landroid/app/AppOpsManager;", "permissionToOp")
                if sig == "(Ljava/lang/String;)Ljava/lang/String;" =>
            {
                if arg(0)? == 0 {
                    return Ok(0);
                }
                // API 28 的 RUNTIME_AND_APPOP_PERMISSIONS_OPS。查詢名稱不代表已授權。
                let operation = match self.obj(arg(0)?)?.text.as_str() {
                    "android.permission.ACCEPT_HANDOVER" => "android:accept_handover",
                    "android.permission.ACCESS_COARSE_LOCATION" => "android:coarse_location",
                    "android.permission.ACCESS_FINE_LOCATION" => "android:fine_location",
                    "android.permission.ACCESS_NOTIFICATIONS" => "android:access_notifications",
                    "com.android.voicemail.permission.ADD_VOICEMAIL" => "android:add_voicemail",
                    "android.permission.ANSWER_PHONE_CALLS" => "android:answer_phone_calls",
                    "android.permission.BODY_SENSORS" => "android:body_sensors",
                    "android.permission.CALL_PHONE" => "android:call_phone",
                    "android.permission.CAMERA" => "android:camera",
                    "android.permission.FOREGROUND_SERVICE" => "android:start_foreground",
                    "android.permission.GET_ACCOUNTS" => "android:get_accounts",
                    "android.permission.PROCESS_OUTGOING_CALLS" => "android:process_outgoing_calls",
                    "android.permission.READ_CALENDAR" => "android:read_calendar",
                    "android.permission.READ_CALL_LOG" => "android:read_call_log",
                    "android.permission.READ_CELL_BROADCASTS" => "android:read_cell_broadcasts",
                    "android.permission.READ_CONTACTS" => "android:read_contacts",
                    "android.permission.READ_EXTERNAL_STORAGE" => "android:read_external_storage",
                    "android.permission.READ_PHONE_NUMBERS" => "android:read_phone_numbers",
                    "android.permission.READ_PHONE_STATE" => "android:read_phone_state",
                    "android.permission.READ_SMS" => "android:read_sms",
                    "android.permission.RECEIVE_MMS" => "android:receive_mms",
                    "android.permission.RECEIVE_SMS" => "android:receive_sms",
                    "android.permission.RECEIVE_WAP_PUSH" => "android:receive_wap_push",
                    "android.permission.RECORD_AUDIO" => "android:record_audio",
                    "android.permission.REQUEST_INSTALL_PACKAGES" => {
                        "android:request_install_packages"
                    }
                    "android.permission.SEND_SMS" => "android:send_sms",
                    "android.permission.SYSTEM_ALERT_WINDOW" => "android:system_alert_window",
                    "android.permission.USE_SIP" => "android:use_sip",
                    "android.permission.WRITE_CALENDAR" => "android:write_calendar",
                    "android.permission.WRITE_CALL_LOG" => "android:write_call_log",
                    "android.permission.WRITE_CONTACTS" => "android:write_contacts",
                    "android.permission.WRITE_EXTERNAL_STORAGE" => "android:write_external_storage",
                    "android.permission.WRITE_SETTINGS" => "android:write_settings",
                    _ => return Ok(0),
                };
                return self.string(operation);
            }
            (
                "Landroid/app/AppOpsManager;",
                "checkPackage" | "checkOpNoThrow" | "noteOpNoThrow" | "startOpNoThrow" | "finishOp",
            ) if matches!(
                (name, sig),
                ("checkPackage", "(ILjava/lang/String;)V")
                    | ("finishOp", "(Ljava/lang/String;ILjava/lang/String;)V")
                    | (
                        "checkOpNoThrow" | "noteOpNoThrow" | "startOpNoThrow",
                        "(Ljava/lang/String;ILjava/lang/String;)I"
                    )
            ) =>
            {
                let index = if name == "checkPackage" { 1 } else { 2 };
                let uid = arg(index)?;
                let package = arg(index + 1)?;
                let own = package != 0
                    && self.package.metadata["package"].as_str() == Some(&self.obj(package)?.text);
                let valid = if own {
                    uid == self.process_uid()
                } else {
                    package != 0
                        && self
                            .services
                            .installed
                            .get(&self.obj(package)?.text)
                            .is_some_and(|e| e.uid == uid)
                };
                if name == "checkPackage" || name == "finishOp" {
                    if !valid {
                        return self.exception("Ljava/lang/SecurityException;", "套件與 UID 不符");
                    }
                    return Ok(0);
                }
                // 尚未授予任何受 AppOps 管理的作業。身分不符回 MODE_ERRORED，
                // 其餘回 MODE_IGNORED，不會開啟主機位置或其他感測器。
                return Ok(if valid { 1 } else { 2 });
            }
            (
                "Landroid/location/GnssMeasurementsEvent$Callback;"
                | "Landroid/location/GnssNavigationMessage$Callback;"
                | "Landroid/location/GnssStatus$Callback;",
                "<init>",
            ) if sig == "()V" => return Ok(0),
            (
                services::LOCATION,
                "getGnssYearOfHardware"
                | "getGnssHardwareModelName"
                | "getBestProvider"
                | "getProvider",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => return Ok(0),
            (
                services::LOCATION,
                "registerGnssMeasurementsCallback"
                | "registerGnssNavigationMessageCallback"
                | "registerGnssStatusCallback"
                | "addGpsStatusListener"
                | "addNmeaListener"
                | "requestLocationUpdates"
                | "requestSingleUpdate",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => {
                return self.exception("Ljava/lang/SecurityException;", "未授權接收位置更新");
            }
            (
                services::LOCATION,
                "unregisterGnssMeasurementsCallback"
                | "unregisterGnssNavigationMessageCallback"
                | "unregisterGnssStatusCallback"
                | "removeGpsStatusListener"
                | "removeNmeaListener"
                | "removeUpdates",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => return Ok(0),
            (services::LOCATION, "isLocationEnabled") if sig == "()Z" => return Ok(0),
            (services::LOCATION, "getAllProviders" | "getProviders")
                if matches!(
                    (name, sig),
                    ("getAllProviders", "()Ljava/util/List;")
                        | (
                            "getProviders",
                            "(Z)Ljava/util/List;"
                                | "(Landroid/location/Criteria;Z)Ljava/util/List;"
                        )
                ) =>
            {
                return self.named("Ljava/util/ArrayList;", "");
            }
            (services::LOCATION, "isProviderEnabled" | "getLastKnownLocation")
                if matches!(
                    (name, sig),
                    ("isProviderEnabled", "(Ljava/lang/String;)Z")
                        | (
                            "getLastKnownLocation",
                            "(Ljava/lang/String;)Landroid/location/Location;"
                        )
                ) =>
            {
                if arg(1)? == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "定位來源不可為空");
                }
                // 工作階段沒有定位硬體或使用者定位授權。
                if name == "getLastKnownLocation" {
                    return self.exception("Ljava/lang/SecurityException;", "未授權讀取位置");
                }
                return Ok(0);
            }
            ("Landroid/os/Vibrator;", "hasVibrator" | "hasAmplitudeControl") if sig == "()Z" => {
                return Ok(0);
            }
            ("Landroid/os/Vibrator;", "cancel" | "vibrate")
                if types::methods(owner).any(|(n, s, _)| n == name && s == sig) =>
            {
                // 工作階段沒有實體馬達。保留參數檢查，不向主機傳遞震動。
                self.obj(this)?;
                if sig.starts_with("(Landroid/os/VibrationEffect;") {
                    if arg(1)? == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "震動效果不可為空");
                    }
                    ensure!(
                        self.obj(arg(1)?)?.ty == "Landroid/os/VibrationEffect;",
                        "無效的震動效果"
                    );
                } else if sig.starts_with("([J") {
                    let n = self.obj(arg(1)?)?.items.len();
                    if arg(2)? as i32 >= n as i32 {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "重複位置超出波形",
                        );
                    }
                }
            }
            ("Landroid/os/VibrationEffect;", "createPredefined")
                if sig == "(I)Landroid/os/VibrationEffect;" =>
            {
                // API 29 的公開預設效果。只保存效果識別碼，桌面沒有震動輸出。
                if !matches!(this, 0 | 1 | 2 | 5) {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的預設震動效果");
                }
                let effect = self.named(owner, "")?;
                self.obj_mut(effect)?.id = this;
                return Ok(effect);
            }
            ("Landroid/os/VibrationEffect;", "createOneShot")
                if sig == "(JI)Landroid/os/VibrationEffect;" =>
            {
                let ms = pair(args, 0)?;
                let amp = arg(2)? as i32;
                if ms as i64 <= 0 || !(amp == -1 || (1..=255).contains(&amp)) {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "震動時間或強度無效");
                }
                let effect = self.named(owner, "")?;
                self.obj_mut(effect)?.scalar = ms;
                self.obj_mut(effect)?.items = vec![amp as u32];
                return Ok(effect);
            }
            ("Landroid/os/VibrationEffect;", "createWaveform")
                if matches!(
                    sig,
                    "([JI)Landroid/os/VibrationEffect;" | "([J[II)Landroid/os/VibrationEffect;"
                ) =>
            {
                let times = self.obj(this)?;
                let n = times.items.len();
                ensure!(
                    times.ty == "[J" && n == times.high_words.len(),
                    "無效的時間陣列"
                );
                let repeat = arg(args.len() - 1)? as i32;
                if repeat < -1
                    || repeat >= n as i32
                    || times.high_words.iter().any(|v| *v >> 31 != 0)
                    || times.items.iter().chain(&times.high_words).all(|v| *v == 0)
                {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "震動時間或重複位置無效",
                    );
                }
                let low = times.items.clone();
                let high = times.high_words.clone();
                let amps = if args.len() == 3 {
                    let values = &self.obj(arg(1)?)?.items;
                    if values.len() != n
                        || values.iter().any(|v| !(-1..=255).contains(&(*v as i32)))
                    {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "震動強度陣列無效");
                    }
                    values.clone()
                } else {
                    (0..n)
                        .map(|i| if i % 2 == 0 { 0 } else { u32::MAX })
                        .collect()
                };
                self.charge(n * 12)?;
                let id = self.named(owner, "")?;
                let effect = self.obj_mut(id)?;
                effect.items = low;
                effect.items.extend(amps);
                effect.high_words = high;
                effect.scalar = repeat as u64;
                return Ok(id);
            }
            ("Landroid/os/VibrationEffect;", "describeContents") if sig == "()I" => return Ok(0),
            (services::REQUEST | services::NET_BUILDER, _)
                if !matches!(name, "getClass" | "toString") =>
            {
                return self.network_request(m, args);
            }
            (services::NET, "equals") if sig == "(Ljava/lang/Object;)Z" => {
                return Ok((this == arg(1)?).into());
            }
            (services::NET, "hashCode") if sig == "()I" => return Ok(11),
            (services::NETWORK_CALLBACK, "<init>") if sig == "()V" => (),
            (
                services::NETWORK_CALLBACK,
                "onAvailable"
                | "onCapabilitiesChanged"
                | "onLinkPropertiesChanged"
                | "onLost"
                | "onUnavailable",
            ) if sig.ends_with(")V") => (),
            (
                services::NET | services::LINK_PROPERTIES | services::CAPS | services::NET_INFO,
                _,
            ) if !matches!(name, "getClass" | "equals" | "hashCode") => {
                return self.proxy_api(m, args);
            }
            ("Landroid/content/pm/PackageManager;", "getSystemSharedLibraryNames")
                if sig == "()[Ljava/lang/String;" =>
            {
                return self.array("[Ljava/lang/String;", 0);
            }
            ("Landroid/content/pm/PackageManager;", "getSystemAvailableFeatures")
                if sig == "()[Landroid/content/pm/FeatureInfo;" =>
            {
                return self.array("[Landroid/content/pm/FeatureInfo;", 0);
            }
            (
                "Landroid/content/pm/PackageManager;",
                "addOnPermissionsChangeListener" | "removeOnPermissionsChangeListener",
            ) if sig == "(Landroid/content/pm/PackageManager$OnPermissionsChangedListener;)V" => {
                // 工作階段的授權是固定快照，沒有可觀察其他套件權限變更的特權。
                const OBSERVE: &str = "android.permission.OBSERVE_GRANT_REVOKE_PERMISSIONS";
                if name == "addOnPermissionsChangeListener" && !self.platform_permission(OBSERVE) {
                    return self.exception("Ljava/lang/SecurityException;", OBSERVE);
                }
                return Ok(0);
            }
            ("Landroid/content/pm/PackageManager;", "checkSignatures")
                if matches!(sig, "(II)I" | "(Ljava/lang/String;Ljava/lang/String;)I") =>
            {
                return self.check_signatures(sig == "(II)I", arg(1)?, arg(2)?);
            }
            ("Landroid/content/pm/PackageManager;", "getPermissionInfo")
                if sig == "(Ljava/lang/String;I)Landroid/content/pm/PermissionInfo;" =>
            {
                return self.permission_info(arg(1)?);
            }
            ("Landroid/content/pm/PermissionInfo;", "getProtection" | "getProtectionFlags")
                if sig == "()I" =>
            {
                let level = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, "protectionLevel", "I"))
                    .copied()
                    .unwrap_or(0) as u32;
                return Ok(if name == "getProtection" {
                    level & 15
                } else {
                    level & !15
                });
            }
            ("Landroid/content/pm/PackageManager;", "hasSystemFeature")
                if matches!(sig, "(Ljava/lang/String;)Z" | "(Ljava/lang/String;I)Z") =>
            {
                // 目前沒有對外提供 Android 硬體與系統服務。
                self.obj(arg(1)?)?;
                return Ok(0);
            }
            (gl_matrix::MATRIX, _) => return self.gl_operation(m, args),
            // 合成器不把宿主的 Metal 裝置當作 APK 可存取的 EGL 顯示器。
            ("Ljavax/microedition/khronos/egl/EGLContext;", "getEGL")
                if sig == "()Ljavax/microedition/khronos/egl/EGL;" =>
            {
                let key = Member::new(owner, name, sig);
                if let Some(&id) = self.statics.get(&key) {
                    return Ok(id as u32);
                }
                let api = self.named("Ljavax/microedition/khronos/egl/EGL10;", "")?;
                self.statics.insert(key, api.into());
                return Ok(api);
            }
            ("Ljavax/microedition/khronos/egl/EGL10;", _)
                if matches!(
                    (name, sig),
                    (
                        "eglGetCurrentContext",
                        "()Ljavax/microedition/khronos/egl/EGLContext;"
                    ) | (
                        "eglGetCurrentSurface",
                        "(I)Ljavax/microedition/khronos/egl/EGLSurface;"
                    ) | (
                        "eglGetCurrentDisplay",
                        "()Ljavax/microedition/khronos/egl/EGLDisplay;"
                    ) | (
                        "eglGetDisplay",
                        "(Ljava/lang/Object;)Ljavax/microedition/khronos/egl/EGLDisplay;"
                    )
                ) =>
            {
                let field = match name {
                    "eglGetCurrentContext" => "EGL_NO_CONTEXT",
                    "eglGetCurrentSurface" => "EGL_NO_SURFACE",
                    _ => "EGL_NO_DISPLAY",
                };
                let (_, ty) = sig.split_once(')').context("EGL 缺少回傳型別")?;
                return self
                    .static_field(&Member::new(owner, field, ty))
                    .map(|n| n as u32);
            }
            ("Landroid/opengl/EGL14;", "eglGetDisplay")
                if matches!(
                    sig,
                    "(I)Landroid/opengl/EGLDisplay;" | "(J)Landroid/opengl/EGLDisplay;"
                ) =>
            {
                return self
                    .static_field(&Member::new(
                        owner,
                        "EGL_NO_DISPLAY",
                        "Landroid/opengl/EGLDisplay;",
                    ))
                    .map(|n| n as u32);
            }
            ("Ljavax/microedition/khronos/egl/EGL10;" | "Landroid/opengl/EGL14;", _)
                if matches!(
                    (owner, name, sig),
                    (
                        "Ljavax/microedition/khronos/egl/EGL10;",
                        "eglInitialize",
                        "(Ljavax/microedition/khronos/egl/EGLDisplay;[I)Z"
                    ) | (
                        "Ljavax/microedition/khronos/egl/EGL10;",
                        "eglTerminate",
                        "(Ljavax/microedition/khronos/egl/EGLDisplay;)Z"
                    ) | (
                        "Ljavax/microedition/khronos/egl/EGL10;",
                        "eglQueryString",
                        "(Ljavax/microedition/khronos/egl/EGLDisplay;I)Ljava/lang/String;"
                    ) | (
                        "Ljavax/microedition/khronos/egl/EGL10;",
                        "eglGetConfigs",
                        "(Ljavax/microedition/khronos/egl/EGLDisplay;[Ljavax/microedition/khronos/egl/EGLConfig;I[I)Z"
                    ) | (
                        "Ljavax/microedition/khronos/egl/EGL10;",
                        "eglChooseConfig",
                        "(Ljavax/microedition/khronos/egl/EGLDisplay;[I[Ljavax/microedition/khronos/egl/EGLConfig;I[I)Z"
                    ) | (
                        "Ljavax/microedition/khronos/egl/EGL10;",
                        "eglGetConfigAttrib",
                        "(Ljavax/microedition/khronos/egl/EGLDisplay;Ljavax/microedition/khronos/egl/EGLConfig;I[I)Z"
                    ) | (
                        "Landroid/opengl/EGL14;",
                        "eglInitialize",
                        "(Landroid/opengl/EGLDisplay;[II[II)Z"
                    ) | (
                        "Landroid/opengl/EGL14;",
                        "eglTerminate",
                        "(Landroid/opengl/EGLDisplay;)Z"
                    ) | (
                        "Landroid/opengl/EGL14;",
                        "eglQueryString",
                        "(Landroid/opengl/EGLDisplay;I)Ljava/lang/String;"
                    ) | (
                        "Landroid/opengl/EGL14;",
                        "eglGetConfigs",
                        "(Landroid/opengl/EGLDisplay;[Landroid/opengl/EGLConfig;II[II)Z"
                    ) | (
                        "Landroid/opengl/EGL14;",
                        "eglChooseConfig",
                        "(Landroid/opengl/EGLDisplay;[II[Landroid/opengl/EGLConfig;II[II)Z"
                    ) | (
                        "Landroid/opengl/EGL14;",
                        "eglGetConfigAttrib",
                        "(Landroid/opengl/EGLDisplay;Landroid/opengl/EGLConfig;I[II)Z"
                    )
                ) =>
            {
                // 顯示器無效時保留輸出陣列的內容，讓呼叫者能正常判斷沒有 EGL 組態。
                let thread = self.current_thread()?;
                self.threads
                    .get_mut(&thread)
                    .context("缺少 EGL 呼叫執行緒")?
                    .egl_error = Some(0x3008);
                return Ok(0);
            }
            (
                "Landroid/opengl/EGL14;" | "Ljavax/microedition/khronos/egl/EGL10;",
                "eglGetError",
            ) if sig == "()I" => {
                let thread = self.current_thread()?;
                return Ok(self
                    .threads
                    .get_mut(&thread)
                    .context("缺少 EGL 呼叫執行緒")?
                    .egl_error
                    .take()
                    .unwrap_or(0x3000));
            }
            ("Landroid/graphics/Color;", "colorToHSV" | "RGBToHSV" | "HSVToColor")
                if matches!(
                    (name, sig),
                    ("colorToHSV", "(I[F)V")
                        | ("RGBToHSV", "(III[F)V")
                        | ("HSVToColor", "(I[F)I" | "([F)I")
                ) =>
            {
                return self.hsv_color(name, args);
            }
            ("Landroid/graphics/Color;", "toArgb") if sig == "(J)I" => {
                return graphics::srgb_argb(pair(args, 0)?);
            }
            ("Landroid/graphics/Color;", "alpha" | "red" | "green" | "blue") if sig == "(J)F" => {
                let component = self.api(
                    &Member::new(owner, name, "(I)I"),
                    &[graphics::srgb_argb(pair(args, 0)?)?],
                )?;
                return Ok((component as f32 / 255.).to_bits());
            }
            ("Landroid/graphics/Color;", "alpha" | "red" | "green" | "blue") if sig == "(I)I" => {
                let shift = match name {
                    "alpha" => 24,
                    "red" => 16,
                    "green" => 8,
                    _ => 0,
                };
                return Ok((this >> shift) & 255);
            }
            ("Landroid/graphics/Color;", "argb" | "rgb") if matches!(sig, "(FFFF)I" | "(FFF)I") => {
                let mut result = if name == "argb" { 0 } else { 255 };
                for &c in args {
                    result = (result << 8) | ((f32::from_bits(c) * 255. + 0.5) as i32 as u32);
                }
                return Ok(result);
            }
            ("Landroid/graphics/Color;", "argb" | "rgb") if matches!(sig, "(IIII)I" | "(III)I") => {
                let offset = usize::from(name == "argb");
                let a = if offset == 0 { 255 } else { this };
                return Ok((a << 24)
                    | (arg(offset)? << 16)
                    | (arg(offset + 1)? << 8)
                    | arg(offset + 2)?);
            }
            (
                layout_params::BASE
                | layout_params::MARGIN
                | layout_params::LINEAR
                | layout_params::FRAME
                | layout_params::RELATIVE
                | layout_params::LIST,
                "<init>",
            ) => return self.layout_params_init(m, args),
            (
                "Ljava/util/HashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/EnumMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/Hashtable;"
                | "Ljava/util/concurrent/ConcurrentHashMap;",
                "putAll" | "<init>",
            ) if sig == "(Ljava/util/Map;)V" => {
                let source = arg(1)?;
                let put = Member::new(
                    owner,
                    "put",
                    "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                );
                self.visit_map(source, |app, k, v| app.api(&put, &[this, k, v]).map(|_| ()))?;
                return Ok(0);
            }
            (
                "Ljava/util/HashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/Hashtable;"
                | "Ljava/util/EnumMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/AbstractMap;"
                | "Ljava/util/Collections$UnmodifiableMap;",
                "toString",
            ) if sig == "()Ljava/lang/String;" => {
                ensure!(self.platform_depth < 32, "對照表巢狀過深");
                let mut text = String::from("{");
                let stringify =
                    Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;");
                self.visit_map(this, |app, k, v| {
                    if text.len() > 1 {
                        text.push_str(", ");
                    }
                    for (index, element) in [k, v].into_iter().enumerate() {
                        if index == 1 {
                            text.push('=');
                        }
                        if element == this {
                            text.push_str("(this Map)");
                        } else if element == 0 {
                            text.push_str("null");
                        } else {
                            let id = app.invoke(&stringify, &[element], 0x6e)? as u32;
                            text.push_str(&app.text(id)?);
                        }
                        ensure!(text.len() < STREAM_TEXT_LIMIT, "對照表文字過長");
                    }
                    Ok(())
                })?;
                text.push('}');
                return self.string(&text);
            }
            (
                "Landroid/text/style/ClickableSpan;"
                | "Landroid/text/style/CharacterStyle;"
                | "Landroid/text/style/ReplacementSpan;"
                | "Landroid/text/style/MetricAffectingSpan;",
                "<init>",
            ) if sig == "()V" => return Ok(0),
            _ if text_style::handles(m) => return self.style_span(m, args),
            (_, "getUnderlying")
                if sig == "()Landroid/text/style/CharacterStyle;"
                    && self.is_type(this, "Landroid/text/style/CharacterStyle;")? =>
            {
                return Ok(this);
            }
            ("Landroid/text/method/LinkMovementMethod;", "getInstance") => {
                let key = Member::new(owner, "sInstance", owner);
                if let Some(&v) = self.statics.get(&key) {
                    return Ok(v as u32);
                }
                let id = self.named(owner, "")?;
                self.statics.insert(key, id.into());
                return Ok(id);
            }
            (_, "setMovementMethod")
                if view && sig == "(Landroid/text/method/MovementMethod;)V" =>
            {
                self.view_mut(this)?.movement = arg(1)?;
                return Ok(0);
            }
            ("Landroid/view/ViewOutlineProvider;", "<init>") if sig == "()V" => return Ok(0),
            ("Landroid/text/TextDirectionHeuristic;", "isRtl")
                if matches!(sig, "(Ljava/lang/CharSequence;II)Z" | "([CII)Z") =>
            {
                return self.text_direction(this, arg(1)?, arg(2)?, arg(3)?, sig == "([CII)Z");
            }
            (text_layout::SPANNED | text_layout::SPANNABLE | text_layout::EDITABLE, "equals")
                if sig == "(Ljava/lang/Object;)Z" =>
            {
                return Ok(self.span_same(this, arg(1)?)? as u32);
            }
            (text_layout::SPANNED | text_layout::SPANNABLE | text_layout::EDITABLE, "hashCode")
                if sig == "()I" =>
            {
                return self.span_hash(this);
            }
            (text_layout::SPANNED | text_layout::SPANNABLE | text_layout::EDITABLE, "<init>")
                if matches!(
                    sig,
                    "(Ljava/lang/CharSequence;)V" | "(Ljava/lang/CharSequence;II)V"
                ) =>
            {
                self.copy_styled(
                    this,
                    arg(1)?,
                    args.get(2).copied().unwrap_or(0),
                    args.get(3).copied(),
                )?;
            }
            (text_layout::SPANNED | text_layout::SPANNABLE | text_layout::EDITABLE, "valueOf")
                if sig.starts_with("(Ljava/lang/CharSequence;)") =>
            {
                if this != 0 && self.obj(this)?.ty == owner {
                    return Ok(this);
                }
                let id = self.named(owner, "")?;
                self.copy_styled(id, this, 0, None)?;
                return Ok(id);
            }
            (
                text_layout::SPANNED
                | text_layout::SPANNABLE
                | text_layout::EDITABLE
                | "Landroid/text/Spanned;"
                | "Landroid/text/Spannable;"
                | "Ljava/lang/CharSequence;"
                | "Landroid/text/Editable;",
                "subSequence",
            ) if sig == "(II)Ljava/lang/CharSequence;"
                && matches!(
                    self.obj(this)?.ty.as_str(),
                    text_layout::SPANNED | text_layout::SPANNABLE | text_layout::EDITABLE
                ) =>
            {
                let ty = self.obj(this)?.ty.clone();
                let id = self.named(&ty, "")?;
                self.copy_styled(id, this, arg(1)?, Some(arg(2)?))?;
                return Ok(id);
            }
            (
                text_layout::SPANNED
                | text_layout::SPANNABLE
                | "Landroid/text/Spanned;"
                | "Landroid/text/Spannable;",
                "length" | "charAt",
            ) if self.obj(this)?.ty != text_layout::EDITABLE => {
                return self.string_unit(this, args.get(1).map(|v| *v as usize));
            }
            (
                "Landroid/text/SpannableStringBuilder;"
                | "Landroid/text/SpannableString;"
                | "Landroid/text/Spannable;",
                "setSpan",
            ) if sig == "(Ljava/lang/Object;III)V" => {
                let range = (arg(1)?, arg(2)?, arg(3)?, arg(4)?);
                self.obj(range.0)?;
                ensure!(
                    range.1 <= range.2
                        && range.2 as usize <= self.obj(this)?.text.encode_utf16().count(),
                    "標記範圍無效"
                );
                if let Some(existing) = self
                    .view_mut(this)?
                    .spans
                    .iter_mut()
                    .find(|s| s.0 == range.0)
                {
                    *existing = range;
                } else {
                    self.charge(16)?;
                    self.view_mut(this)?.spans.push(range);
                }
                return Ok(0);
            }
            (
                "Landroid/text/SpannableStringBuilder;",
                "replace" | "delete" | "insert" | "clear" | "append",
            ) => {
                let len = self.obj(this)?.text.encode_utf16().count() as u32;
                let (start, end, new) = match (name, args) {
                    ("replace", [_, start, end, src]) => (*start, *end, self.text(*src)?),
                    ("insert", [_, pos, src]) => (*pos, *pos, self.text(*src)?),
                    ("delete", [_, start, end]) => (*start, *end, String::new()),
                    ("clear", [_]) => (0, len, String::new()),
                    ("append", [_, v]) => (len, len, self.value_text(sig, *v)?),
                    _ => bail!("未支援的文本編輯方法"),
                };
                if start > end || end > len {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "取代範圍錯誤");
                }
                let n = new.encode_utf16().count() as u32;
                let mut units = self.obj(this)?.text.encode_utf16().collect::<Vec<_>>();
                units.splice(start as usize..end as usize, new.encode_utf16());
                let text = String::from_utf16(&units)?;
                ensure!(text.len() <= 65536, "字串過長");
                self.charge(text.len())?;
                self.obj_mut(this)?.text = text;
                let obj = self.view_mut(this)?;
                let shift = |x: u32| {
                    if x <= start {
                        x
                    } else if x >= end {
                        x - end + start + n
                    } else {
                        start
                    }
                };
                for span in &mut obj.spans {
                    span.1 = shift(span.1);
                    span.2 = shift(span.2);
                }
                if obj.edit_owner != 0 {
                    let target = obj.edit_owner;
                    let updated = self.obj(this)?.text.clone();
                    self.edit_text(target, updated, start, end - start, n)?;
                } else {
                    self.shift_selection(this, start, end - start, n)?;
                }
                return Ok(if sig.ends_with('V') { 0 } else { this });
            }
            (_, "getFragmentManager") if activity && sig == "()Landroid/app/FragmentManager;" => {
                return self.fragment_manager(this);
            }
            (
                "Landroid/app/Fragment;"
                | "Landroid/app/FragmentTransaction;"
                | "Landroid/app/FragmentManager;",
                _,
            ) => return self.fragment_call(m, args),
            (
                "Ljava/lang/Long;" | "Ljava/lang/Integer;",
                "numberOfTrailingZeros" | "numberOfLeadingZeros" | "bitCount",
            ) => {
                let v = match sig {
                    "(I)I" => this as u64,
                    "(J)I" => pair(args, 0)?,
                    _ => bail!("位元運算參數不符"),
                };
                let bits = if sig == "(I)I" { 32 } else { 64 };
                return Ok(match name {
                    "bitCount" => v.count_ones(),
                    "numberOfTrailingZeros" => v.trailing_zeros().min(bits),
                    _ => v.leading_zeros() - (64 - bits),
                });
            }
            ("Ljava/util/LinkedList;", _) if name != "toString" => {
                // LinkedList 允許空值，先處理兩端插入，其餘操作共用清單與雙端佇列。
                if matches!(
                    name,
                    "addFirst" | "addLast" | "push" | "offer" | "offerFirst" | "offerLast"
                ) {
                    let value = arg(1)?;
                    self.charge(4)?;
                    let items = &mut self.obj_mut(this)?.items;
                    if matches!(name, "addFirst" | "push" | "offerFirst") {
                        items.insert(0, value);
                    } else {
                        items.push(value);
                    }
                    return Ok(sig.ends_with('Z').into());
                }
                let ty = if sig.starts_with("()")
                    && matches!(
                        name,
                        "remove"
                            | "removeFirst"
                            | "removeLast"
                            | "getFirst"
                            | "getLast"
                            | "element"
                            | "pop"
                            | "poll"
                            | "pollFirst"
                            | "pollLast"
                            | "peek"
                            | "peekFirst"
                            | "peekLast"
                    ) {
                    "Ljava/util/ArrayDeque;"
                } else {
                    "Ljava/util/ArrayList;"
                };
                return self.api(&Member::new(ty, name, sig), args);
            }
            ("Ljava/util/ArrayList;" | "Ljava/util/concurrent/CopyOnWriteArrayList;", "add")
                if sig == "(ILjava/lang/Object;)V" =>
            {
                let i = arg(1)? as usize;
                if i > self.obj(this)?.items.len() {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "索引超出範圍");
                }
                self.charge(4)?;
                self.obj_mut(this)?.items.insert(i, arg(2)?);
                return Ok(0);
            }
            ("Ljava/util/Arrays;", "toString")
                if sig == "([Ljava/lang/Object;)Ljava/lang/String;" =>
            {
                if this == 0 {
                    return self.string("null");
                }
                let a = self.obj(this)?;
                ensure!(
                    a.ty.starts_with("[L") || a.ty.starts_with("[["),
                    "需要物件陣列"
                );
                let count = a.items.len();
                let method = Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;");
                let mut result = String::from("[");
                for i in 0..count {
                    let elem = self.obj(this)?.items[i];
                    if i != 0 {
                        result.push_str(", ");
                    }
                    let text = if elem == 0 {
                        0
                    } else {
                        self.invoke(&method, &[elem], 0x6e)? as u32
                    };
                    result.push_str(if text == 0 {
                        "null"
                    } else {
                        &self.obj(text)?.text
                    });
                    ensure!(result.len() < STREAM_TEXT_LIMIT, "陣列文字過長");
                }
                result.push(']');
                return self.string(&result);
            }
            ("Ljava/util/Arrays;", "deepHashCode") if sig == "([Ljava/lang/Object;)I" => {
                return self.deep_hash(this, 0);
            }
            ("Ljava/util/Arrays;", "deepEquals")
                if sig == "([Ljava/lang/Object;[Ljava/lang/Object;)Z" =>
            {
                return Ok(self.deep_equal(this, arg(1)?, 0)?.into());
            }
            ("Ljava/util/Objects;", "deepEquals")
                if sig == "(Ljava/lang/Object;Ljava/lang/Object;)Z" =>
            {
                return Ok(self.deep_equal(this, arg(1)?, 0)?.into());
            }
            ("Ljava/util/Arrays;", "hashCode") if sig.len() == 5 => {
                return self.primitive_hash(this, sig);
            }
            ("Ljava/util/Arrays;", "hashCode") if sig == "([Ljava/lang/Object;)I" => {
                if this == 0 {
                    return Ok(0);
                }
                let ty = &self.obj(this)?.ty;
                ensure!(ty.starts_with("[L") || ty.starts_with("[["), "需要物件陣列");
                let mut hash = 1u32;
                for i in 0..self.obj(this)?.items.len() {
                    let item = self.obj(this)?.items[i];
                    hash = hash.wrapping_mul(31).wrapping_add(self.element_hash(item)?);
                }
                return Ok(hash);
            }
            ("Ljava/util/Arrays;", "equals")
                if matches!(
                    sig,
                    "([Ljava/lang/Object;[Ljava/lang/Object;)Z"
                        | "([B[B)Z"
                        | "([I[I)Z"
                        | "([C[C)Z"
                        | "([S[S)Z"
                        | "([Z[Z)Z"
                        | "([J[J)Z"
                        | "([F[F)Z"
                        | "([D[D)Z"
                ) =>
            {
                let other = arg(1)?;
                if this == other {
                    return Ok(1);
                }
                if this == 0 || other == 0 {
                    return Ok(0);
                }
                let a = self.obj(this)?;
                let b = self.obj(other)?;
                // 浮點陣列採用 Float.equals / Double.equals 的語意，區分正負零並合併 NaN。
                if matches!(sig, "([F[F)Z" | "([D[D)Z") {
                    let wide = sig == "([D[D)Z";
                    let word = |o: &Object, i: usize| -> u64 {
                        let lo = o.items[i];
                        if wide {
                            let n = (u64::from(o.high_words[i]) << 32) | u64::from(lo);
                            if f64::from_bits(n).is_nan() {
                                f64::NAN.to_bits()
                            } else {
                                n
                            }
                        } else {
                            u64::from(if f32::from_bits(lo).is_nan() {
                                f32::NAN.to_bits()
                            } else {
                                lo
                            })
                        }
                    };
                    return Ok((a.items.len() == b.items.len()
                        && (0..a.items.len()).all(|i| word(a, i) == word(b, i)))
                    .into());
                }
                if !sig.starts_with("([L") {
                    return Ok((a.bytes == b.bytes
                        && a.items == b.items
                        && a.high_words == b.high_words)
                        .into());
                }
                return self.equal_elements(this, other);
            }
            ("Ljava/util/ArrayList;" | "Ljava/util/Arrays$ArrayList;", "subList")
                if sig == "(II)Ljava/util/List;" =>
            {
                return self.sub_list(m, args);
            }
            (arrays::SUB_LIST, _)
                if !matches!(
                    name,
                    "equals" | "hashCode" | "getClass" | "listIterator" | "toString"
                ) =>
            {
                return self.sub_list(m, args);
            }
            (
                arrays::SUB_LIST
                | "Ljava/util/Arrays$ArrayList;"
                | "Ljava/util/ArrayList;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;",
                "hashCode",
            ) if sig == "()I" => return self.list_hash(this),
            (
                arrays::SUB_LIST
                | "Ljava/util/Arrays$ArrayList;"
                | "Ljava/util/ArrayList;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/Collections$UnmodifiableList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;",
                "equals",
            ) if sig == "(Ljava/lang/Object;)Z" => {
                let other = arg(1)?;
                if other == this {
                    return Ok(1);
                }
                if other == 0 {
                    return Ok(0);
                }
                let contents = |id: u32| -> Result<Option<u32>> {
                    Ok(match self.obj(id)?.ty.as_str() {
                        "Ljava/util/Arrays$ArrayList;" => Some(self.obj(id)?.listener),
                        "Ljava/util/ArrayList;" | "Ljava/util/concurrent/CopyOnWriteArrayList;" => {
                            Some(id)
                        }
                        _ => None,
                    })
                };
                if let (Some(a), Some(b)) = (contents(this)?, contents(other)?) {
                    return self.equal_elements(a, b);
                }
                if !self.is_type(other, "Ljava/util/List;")? {
                    return Ok(0);
                }
                let size = Member::new("Ljava/util/List;", "size", "()I");
                let count = self.invoke(&size, &[this], 0x72)? as u32;
                if self.invoke(&size, &[other], 0x72)? != count as u64 {
                    return Ok(0);
                }
                let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
                for index in 0..count {
                    let a = self.invoke(&get, &[this, index], 0x72)? as u32;
                    let b = self.invoke(&get, &[other, index], 0x72)? as u32;
                    if !self.element_equal(a, b)? {
                        return Ok(0);
                    }
                }
                return Ok(1);
            }
            ("Ljava/util/Arrays;", "asList") if sig == "([Ljava/lang/Object;)Ljava/util/List;" => {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少陣列");
                }
                ensure!(
                    self.obj(this)?.ty.starts_with("[L") || self.obj(this)?.ty.starts_with("[["),
                    "需要物件陣列"
                );
                let list = self.named("Ljava/util/Arrays$ArrayList;", "")?;
                self.obj_mut(list)?.listener = this;
                return Ok(list);
            }
            (
                arrays::SUB_LIST
                | "Ljava/util/ArrayList;"
                | "Ljava/util/Arrays$ArrayList;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/Collections$UnmodifiableList;",
                "listIterator",
            ) if matches!(
                sig,
                "()Ljava/util/ListIterator;" | "(I)Ljava/util/ListIterator;"
            ) =>
            {
                let start = args.get(1).copied().unwrap_or(0);
                return self.new_list_iterator(this, start);
            }
            ("Ljava/util/ListIterator;", _) => return self.list_iterator(m, args),
            ("Ljava/util/Arrays$ArrayList;", _)
                if !matches!(name, "getClass" | "hashCode" | "equals") =>
            {
                let array = self.obj(this)?.listener;
                let items = &self.obj(array)?.items;
                match name {
                    "get" | "set" => {
                        let i = arg(1)? as usize;
                        let Some(&v) = items.get(i) else {
                            return self.exception(
                                "Ljava/lang/IndexOutOfBoundsException;",
                                "索引超出範圍",
                            );
                        };
                        if name == "set" {
                            let value = arg(2)?;
                            let ty = self.obj(array)?.ty[1..].to_owned();
                            if value != 0 && !self.is_type(value, &ty)? {
                                return self.exception("Ljava/lang/ArrayStoreException;", &ty);
                            }
                            self.obj_mut(array)?.items[i] = value;
                        }
                        return Ok(v);
                    }
                    "size" => return Ok(items.len() as u32),
                    "isEmpty" => return Ok(items.is_empty() as u32),
                    "contains" => {
                        return Ok(items
                            .iter()
                            .any(|&x| self.equal(x, args.get(1).copied().unwrap_or_default()))
                            as u32);
                    }
                    "iterator" => {
                        self.charge(items.len() * 4)?;
                        let it = self.named("Ljava/util/Iterator;", "")?;
                        self.obj_mut(it)?.items =
                            self.obj(array)?.items.iter().rev().copied().collect();
                        return Ok(it);
                    }
                    "add" | "remove" => {
                        return self.exception(
                            "Ljava/lang/UnsupportedOperationException;",
                            "固定長度清單",
                        );
                    }
                    _ => bail!("尚未支援此固定長度清單操作"),
                }
            }
            (_, "toString")
                if view
                    && sig == "()Ljava/lang/String;"
                    && self.is_type(this, "Landroid/view/View;")? =>
            {
                // 診斷使用工作階段識別碼及可觀察的檢視狀態，不含輸入文字或宿主位址。
                let v = self.obj(this)?;
                let class =
                    v.ty.strip_prefix('L')
                        .unwrap_or(&v.ty)
                        .trim_end_matches(';')
                        .replace('/', ".");
                let [x, y, w, h] = v.bounds;
                let (x, y) = (x as i32, y as i32);
                let flag = |b: bool, c| if b { c } else { '.' };
                let vis = if !v.hidden {
                    'V'
                } else if v.invisible {
                    'I'
                } else {
                    'G'
                };
                let id = if v.id == 0 || v.id == u32::MAX {
                    String::new()
                } else {
                    format!(" #{:x}", v.id)
                };
                let desc = format!(
                    "{class}{{{this:x} {vis}{}{}...{}{}. .{}...... {x},{y}-{},{}{id}}}",
                    flag(v.focusable == 1, 'F'),
                    flag(!v.disabled, 'E'),
                    flag(v.click.is_some(), 'C'),
                    flag(v.long_click != 0, 'L'),
                    flag(self.focus == this, 'F'),
                    x.wrapping_add(w as i32),
                    y.wrapping_add(h as i32)
                );
                return self.string(&desc);
            }
            ("Ljava/lang/Object;", "toString") if sig == "()Ljava/lang/String;" => {
                let raw = self.obj(this)?.ty.clone();
                let class = if raw.starts_with('L') {
                    raw[1..].trim_end_matches(';')
                } else {
                    &raw
                };
                let hash = self.element_hash(this)?;
                return self.string(&format!("{}@{hash:x}", class.replace('/', ".")));
            }
            ("Ljava/lang/Object;", "hashCode") if sig == "()I" => return Ok(this),
            ("Ljava/lang/System;", "identityHashCode") if sig == "(Ljava/lang/Object;)I" => {
                return Ok(this);
            }
            ("Ljava/lang/Object;", "equals") if sig == "(Ljava/lang/Object;)Z" => {
                return Ok(u32::from(this == arg(1)?));
            }
            ("Ljava/security/SecureRandom;", "nextFloat") if sig == "()F" => {
                return Ok(rand::rngs::OsRng.r#gen::<f32>().to_bits());
            }
            ("Ljava/security/SecureRandom;", "nextBoolean") if sig == "()Z" => {
                return Ok(rand::rngs::OsRng.r#gen::<bool>().into());
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "nextFloat") if sig == "()F" => {
                return Ok(rand::random::<f32>().to_bits());
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "nextBoolean") if sig == "()Z" => {
                return Ok(rand::random::<bool>().into());
            }
            ("Ljava/security/SecureRandom;", "nextInt") if sig == "()I" => {
                return Ok(rand::rngs::OsRng.next_u32());
            }
            ("Ljava/security/SecureRandom;", "nextInt") if sig == "(I)I" => {
                let bound = arg(1)? as i32;
                if bound <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "隨機數上限無效");
                }
                return Ok(rand::rngs::OsRng.gen_range(0..bound as u32));
            }
            ("Ljava/security/SecureRandom;", "nextBytes" | "generateSeed" | "getSeed")
                if matches!(
                    (name, sig),
                    ("nextBytes", "([B)V") | ("generateSeed" | "getSeed", "(I)[B")
                ) =>
            {
                let id = if name != "nextBytes" {
                    let n = if name == "getSeed" { arg(0)? } else { arg(1)? } as i32;
                    if n < 0 {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "長度不能為負");
                    }
                    self.array("[B", n as usize)?
                } else {
                    arg(1)?
                };
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少位元組陣列");
                }
                let obj = self.obj_mut(id)?;
                ensure!(obj.ty == "[B", "需要位元組陣列");
                rand::rngs::OsRng
                    .try_fill_bytes(&mut obj.bytes)
                    .context("無法取得系統亂數")?;
                return Ok(if name == "nextBytes" { 0 } else { id });
            }
            (
                "Landroid/net/TrafficStats;",
                "getThreadStatsTag"
                | "setThreadStatsTag"
                | "clearThreadStatsTag"
                | "getThreadStatsUid"
                | "setThreadStatsUid"
                | "clearThreadStatsUid"
                | "getAndSetThreadStatsTag",
            ) => {
                let id = self.current_thread()?;
                let thread = self.threads.get_mut(&id).context("目前執行緒不存在")?;
                let tag = &mut thread.traffic_tag;
                let old = tag.unwrap_or(u32::MAX);
                match (name, sig) {
                    ("getThreadStatsTag", "()I") => return Ok(old),
                    ("getThreadStatsUid", "()I") => {
                        return Ok(thread.traffic_uid.unwrap_or(u32::MAX));
                    }
                    ("setThreadStatsUid", "(I)V") => thread.traffic_uid = Some(arg(0)?),
                    ("clearThreadStatsUid", "()V") => thread.traffic_uid = None,
                    ("setThreadStatsTag", "(I)V") => *tag = Some(arg(0)?),
                    ("getAndSetThreadStatsTag", "(I)I") => {
                        *tag = Some(arg(0)?);
                        return Ok(old);
                    }
                    ("clearThreadStatsTag", "()V") => *tag = None,
                    _ => bail!("流量標籤參數不符"),
                }
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "current")
                if sig == "()Ljava/util/concurrent/ThreadLocalRandom;" =>
            {
                let thread = self.current_thread()?;
                if self.obj(thread)?.scalar == 0 {
                    let random = self.named(owner, "")?;
                    self.obj_mut(thread)?.scalar = random.into();
                }
                return Ok(self.obj(thread)?.scalar as u32);
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "nextInt") if sig == "()I" => {
                return Ok(rand::random());
            }
            ("Ljava/util/concurrent/ThreadLocalRandom;", "nextInt") if sig == "(I)I" => {
                let bound = arg(1)? as i32;
                if bound <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "隨機數上限無效");
                }
                return Ok(rand::thread_rng().gen_range(0..bound) as u32);
            }
            // 桌面工作階段保留 Android 的虛擬路徑。沒有掛載外部磁碟，也不轉送主機目錄。
            ("Landroid/os/Environment;", "getDataDirectory" | "getRootDirectory")
                if sig == "()Ljava/io/File;" =>
            {
                return self.named(
                    "Ljava/io/File;",
                    if name == "getDataDirectory" {
                        "/data"
                    } else {
                        "/system"
                    },
                );
            }
            ("Landroid/os/Environment;", "getExternalStorageState")
                if sig == "()Ljava/lang/String;" =>
            {
                return self.string("unmounted");
            }
            ("Landroid/os/Environment;", "getStorageState" | "getExternalStorageState")
                if sig == "(Ljava/io/File;)Ljava/lang/String;" =>
            {
                let path = self.text(arg(0)?)?;
                return self.string(
                    if path == "/storage/emulated/0" || path.starts_with("/storage/emulated/0/") {
                        "unmounted"
                    } else {
                        "unknown"
                    },
                );
            }
            (
                "Landroid/os/Environment;",
                "isExternalStorageEmulated" | "isExternalStorageRemovable",
            ) if sig == "()Z" => return Ok((name == "isExternalStorageEmulated").into()),
            ("Landroid/os/Environment;", "getExternalStoragePublicDirectory")
                if sig == "(Ljava/lang/String;)Ljava/io/File;" =>
            {
                let leaf = self.text(arg(0)?)?;
                let root = self.named("Ljava/io/File;", "/storage/emulated/0")?;
                let result = self.named("Ljava/io/File;", "")?;
                let child = self.string(&leaf)?;
                self.file_api("<init>", &[result, root, child])?;
                return Ok(result);
            }
            (_, "getExternalCacheDir" | "getExternalFilesDir")
                if context
                    && matches!(
                        sig,
                        "()Ljava/io/File;" | "(Ljava/lang/String;)Ljava/io/File;"
                    ) =>
            {
                return Ok(0);
            }
            (_, "getExternalCacheDirs" | "getExternalFilesDirs" | "getExternalMediaDirs")
                if context
                    && matches!(
                        sig,
                        "()[Ljava/io/File;" | "(Ljava/lang/String;)[Ljava/io/File;"
                    ) =>
            {
                return self.array("[Ljava/io/File;", 1);
            }
            ("Landroid/os/Environment;", "getExternalStorageDirectory")
                if sig == "()Ljava/io/File;" =>
            {
                return self.named("Ljava/io/File;", "/storage/emulated/0");
            }
            ("Ljava/lang/System;", "arraycopy")
                if sig == "(Ljava/lang/Object;ILjava/lang/Object;II)V" =>
            {
                let (src, from, dst, to, n) = (
                    arg(0)?,
                    arg(1)? as usize,
                    arg(2)?,
                    arg(3)? as usize,
                    arg(4)? as usize,
                );
                if src == 0 || dst == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "陣列不可為空");
                }
                let (a, b) = (self.obj(src)?, self.obj(dst)?);
                if !a.ty.starts_with('[')
                    || !b.ty.starts_with('[')
                    || (a.ty != b.ty
                        && !(a.ty[1..].starts_with(['L', '['])
                            && b.ty[1..].starts_with(['L', '['])))
                {
                    return self.exception("Ljava/lang/ArrayStoreException;", "陣列型別不符");
                }
                if from + n > a.array_len() || to + n > b.array_len() {
                    return self
                        .exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "複製範圍越界");
                }
                let wide = matches!(a.ty.as_str(), "[J" | "[D");
                if a.ty != b.ty && b.ty != "[Ljava/lang/Object;" {
                    // 縮窄參照陣列時以每個值的實際型別判定。若中途失敗，已複製的前綴必須保留。
                    let target = b.ty[1..].to_owned();
                    for i in 0..n {
                        let v = self.obj(src)?.items[from + i];
                        if v != 0 && !self.is_type(v, &target)? {
                            return self.exception("Ljava/lang/ArrayStoreException;", &target);
                        }
                        self.obj_mut(dst)?.items[to + i] = v;
                    }
                    return Ok(0);
                }
                if src == dst {
                    let a = self.obj_mut(src)?;
                    if a.ty == "[B" {
                        a.bytes.copy_within(from..from + n, to);
                    } else {
                        a.items.copy_within(from..from + n, to);
                    }
                    if wide {
                        a.high_words.copy_within(from..from + n, to);
                    }
                } else {
                    let [a, b] = self
                        .objects
                        .get_disjoint_mut([src as usize, dst as usize])
                        .map_err(|_| anyhow::anyhow!("陣列位置不符"))?;
                    if a.ty == "[B" {
                        b.bytes[to..to + n].copy_from_slice(&a.bytes[from..from + n]);
                    } else {
                        b.items[to..to + n].copy_from_slice(&a.items[from..from + n]);
                    }
                    if wide {
                        b.high_words[to..to + n].copy_from_slice(&a.high_words[from..from + n]);
                    }
                }
            }
            // SynchronousQueue 沒有可儲存工作的容量。沒有人等待時 offer 失敗，
            // 執行緒池依可用名額直接派送新工作。阻塞式 put/take 尚未開放。
            (concurrent::SYNC_QUEUE, "<init>") if matches!(sig, "()V" | "(Z)V") => {
                self.obj_mut(this)?.scalar = 0;
            }
            (concurrent::ARRAY_QUEUE, "<init>") if matches!(sig, "(I)V" | "(IZ)V") => {
                return self.api(
                    &Member::new(concurrent::BLOCKING, name, "(I)V"),
                    &[this, arg(1)?],
                );
            }
            (
                concurrent::SYNC_QUEUE | concurrent::ARRAY_QUEUE,
                "offer" | "add" | "remainingCapacity" | "size" | "isEmpty" | "poll" | "peek"
                | "remove" | "element" | "clear" | "contains",
            ) => {
                return self.api(&Member::new(concurrent::BLOCKING, name, sig), args);
            }
            (concurrent::BLOCKING_DEQUE, "<init>") if sig == "(Ljava/util/Collection;)V" => {
                self.obj_mut(this)?.scalar = i32::MAX as u64;
                return self.api(&Member::new("Ljava/util/ArrayDeque;", name, sig), args);
            }
            (
                concurrent::BLOCKING_DEQUE,
                "addFirst" | "addLast" | "offerFirst" | "offerLast" | "push",
            ) if args.len() == 2 => {
                let q = self.obj(this)?;
                if arg(1)? != 0 && q.items.len() >= q.scalar as usize {
                    if name.starts_with("offer") {
                        return Ok(0);
                    }
                    return self.exception("Ljava/lang/IllegalStateException;", "佇列已滿");
                }
                return self.api(&Member::new("Ljava/util/ArrayDeque;", name, sig), args);
            }
            (
                concurrent::BLOCKING_DEQUE,
                "<init>" | "remainingCapacity" | "put" | "take" | "offer" | "poll" | "add",
            ) => {
                return self.api(&Member::new(concurrent::BLOCKING, name, sig), args);
            }
            (concurrent::DEQUE | concurrent::BLOCKING_DEQUE, _) => {
                return self.api(&Member::new("Ljava/util/ArrayDeque;", name, sig), args);
            }
            (concurrent::BLOCKING, "<init>") if matches!(sig, "()V" | "(I)V") => {
                let capacity = if sig == "()V" {
                    i32::MAX
                } else {
                    arg(1)? as i32
                };
                if capacity <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "佇列容量必須為正");
                }
                self.obj_mut(this)?.scalar = capacity as u64;
            }
            (
                concurrent::BLOCKING | concurrent::ARRAY_QUEUE | concurrent::PRIORITY_BLOCKING,
                "poll" | "take" | "put" | "offer",
            ) if matches!(
                (name, sig),
                (
                    "poll",
                    "(JLjava/util/concurrent/TimeUnit;)Ljava/lang/Object;"
                ) | ("take", "()Ljava/lang/Object;")
                    | ("put", "(Ljava/lang/Object;)V")
                    | (
                        "offer",
                        "(Ljava/lang/Object;JLjava/util/concurrent/TimeUnit;)Z"
                    )
            ) =>
            {
                if owner != concurrent::PRIORITY_BLOCKING || matches!(name, "poll" | "take") {
                    return self.queue_wait(this, name, &args[1..]);
                }
                let accepted = self.priority_queue(
                    &Member::new(owner, "offer", "(Ljava/lang/Object;)Z"),
                    &[this, arg(1)?],
                )?;
                return Ok(if name == "put" { 0 } else { accepted });
            }
            (concurrent::BLOCKING, "remainingCapacity") if sig == "()I" => {
                let q = self.obj(this)?;
                return Ok((q.scalar as u32).saturating_sub(q.items.len() as u32));
            }
            (concurrent::BLOCKING, "offer" | "add") if sig == "(Ljava/lang/Object;)Z" => {
                let q = self.obj(this)?;
                if arg(1)? != 0 && q.items.len() >= q.scalar as usize {
                    if name == "offer" {
                        return Ok(0);
                    }
                    return self.exception("Ljava/lang/IllegalStateException;", "佇列已滿");
                }
                return self.api(&Member::new("Ljava/util/ArrayDeque;", name, sig), args);
            }
            // 所有 DEX 工作由同一排程器派送。佇列單次存取可沿用 ArrayDeque 的首尾操作。
            ("Ljava/util/ArrayDeque;" | concurrent::LINKED | concurrent::BLOCKING, "clear")
                if sig == "()V" =>
            {
                self.obj_mut(this)?.items.clear();
            }
            ("Ljava/util/ArrayDeque;", "removeFirstOccurrence" | "removeLastOccurrence")
            | (
                "Ljava/util/ArrayDeque;" | concurrent::LINKED | concurrent::BLOCKING,
                "contains" | "remove",
            ) if sig == "(Ljava/lang/Object;)Z" => {
                let value = arg(1)?;
                if value == 0 {
                    return Ok(0);
                }
                let len = self.obj(this)?.items.len();
                for index in 0..len {
                    let i = if name == "removeLastOccurrence" {
                        len - 1 - index
                    } else {
                        index
                    };
                    let item = self.obj(this)?.items[i];
                    let equal = self.element_equal(value, item)?;
                    let q = &mut self.obj_mut(this)?.items;
                    ensure!(q.len() == len && q[i] == item, "比較期間佇列已變更");
                    if equal {
                        if name != "contains" {
                            q.remove(i);
                        }
                        return Ok(1);
                    }
                }
                return Ok(0);
            }
            (concurrent::LINKED | concurrent::BLOCKING, _)
                if matches!(
                    (name, sig),
                    ("<init>", "()V")
                        | ("size", "()I")
                        | ("isEmpty", "()Z")
                        | ("add" | "offer", "(Ljava/lang/Object;)Z")
                        | (
                            "peek" | "poll" | "element" | "remove",
                            "()Ljava/lang/Object;"
                        )
                ) =>
            {
                return self.api(&Member::new("Ljava/util/ArrayDeque;", name, sig), args);
            }
            ("Ljava/util/ArrayDeque;", "<init>") if matches!(sig, "()V" | "(I)V") => (),
            ("Ljava/util/ArrayDeque;", "descendingIterator") if sig == "()Ljava/util/Iterator;" => {
                let it = self.api(&Member::new(owner, "iterator", sig), args)?;
                let cursor = self.obj_mut(it)?;
                cursor.items.reverse();
                cursor.base_context = 1;
                return Ok(it);
            }
            ("Ljava/util/ArrayDeque;", "size") => return Ok(self.obj(this)?.items.len() as u32),
            ("Ljava/util/ArrayDeque;", "isEmpty") => {
                return Ok(self.obj(this)?.items.is_empty() as u32);
            }
            (
                "Ljava/util/ArrayDeque;",
                "add" | "addFirst" | "addLast" | "offer" | "offerFirst" | "offerLast" | "push",
            ) => {
                let id = arg(1)?;
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "不可放入空物件");
                }
                self.charge(4)?;
                let q = &mut self.obj_mut(this)?.items;
                if matches!(name, "addFirst" | "offerFirst" | "push") {
                    q.insert(0, id)
                } else {
                    q.push(id)
                }
                return Ok(u32::from(sig.ends_with('Z')));
            }
            (
                "Ljava/util/ArrayDeque;",
                "peek" | "peekFirst" | "peekLast" | "poll" | "pollFirst" | "pollLast" | "pop"
                | "element" | "getFirst" | "getLast" | "remove" | "removeFirst" | "removeLast",
            ) if sig.starts_with("()") => {
                let q = &mut self.obj_mut(this)?.items;
                if q.is_empty() {
                    if name.starts_with("peek") || name.starts_with("poll") {
                        return Ok(0);
                    }
                    return self.exception("Ljava/util/NoSuchElementException;", "佇列為空");
                }
                let i = if name.ends_with("Last") {
                    q.len() - 1
                } else {
                    0
                };
                return Ok(
                    if name.starts_with("peek") || name.starts_with("get") || name == "element" {
                        q[i]
                    } else {
                        q.remove(i)
                    },
                );
            }
            (_, "getChildAt") if view && sig == "(I)Landroid/view/View;" => {
                return Ok(self
                    .obj(this)?
                    .children
                    .get(arg(1)? as usize)
                    .copied()
                    .unwrap_or(0));
            }
            (_, "getChildCount") if view && sig == "()I" => {
                return Ok(self.obj(this)?.children.len() as u32);
            }
            ("Landroid/os/SystemClock;", "sleep")
            | (concurrent::ABSTRACT_EXEC, "submit" | "newTaskFor") => {
                return self.concurrent(m, args);
            }
            (
                concurrent::CONDITION
                | concurrent::LATCH
                | concurrent::SEMAPHORE
                | "Ljava/lang/Thread;"
                | "Ljava/lang/ThreadGroup;"
                | "Ljava/util/concurrent/Executors;"
                | concurrent::ADAPTER
                | concurrent::ABORT
                | concurrent::DISCARD
                | concurrent::CALLER
                | concurrent::OLDEST
                | concurrent::SERVICE
                | concurrent::TIMED_SERVICE
                | "Ljava/util/concurrent/Executors$DefaultThreadFactory;"
                | concurrent::SCHEDULER
                | concurrent::DELAYED
                | "Ljava/util/concurrent/ThreadPoolExecutor;"
                | "Ljava/util/concurrent/atomic/AtomicReferenceArray;"
                | "Ljava/util/concurrent/FutureTask;",
                _,
            ) if !matches!(name, "equals" | "hashCode") => return self.concurrent(m, args),
            _ if owner.starts_with("Ljava/util/concurrent/locks/")
                && !matches!(name, "equals" | "hashCode") =>
            {
                return self.concurrent(m, args);
            }
            (
                "Ljava/lang/ClassLoader;"
                | "Ldalvik/system/BaseDexClassLoader;"
                | dex_loader::LOADER,
                "findLibrary",
            ) if sig == "(Ljava/lang/String;)Ljava/lang/String;" => {
                let name = self.text(arg(1)?)?;
                return self.find_native_library(this, &name);
            }
            ("Ljava/lang/System;", "loadLibrary") if sig == "(Ljava/lang/String;)V" => {
                self.load_library(&self.text(this)?)?
            }
            (
                reflection::ATOMIC_LONG,
                "compareAndSet" | "weakCompareAndSet" | "lazySet" | "set",
            ) => {
                return Ok(self.atomic_long(m, args)? as u32);
            }
            (reflection::ATOMIC_LONG, "intValue") if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            (reflection::ATOMIC_LONG, "floatValue") if sig == "()F" => {
                return Ok((self.obj(this)?.scalar as i64 as f32).to_bits());
            }
            (reflection::ATOMIC_LONG, "toString") if sig == "()Ljava/lang/String;" => {
                return self.string(&(self.obj(this)?.scalar as i64).to_string());
            }
            (reflection::ATOMIC_LONG, "<init>") => {
                self.obj_mut(this)?.scalar = if sig == "()V" {
                    0
                } else {
                    u64::from(arg(1)?) | u64::from(arg(2)?) << 32
                };
            }
            (activity::COMPARISON, "<init>" | "equals" | "hashCode" | "getIntent") => {
                return self.intent_api(m, args);
            }
            (activity::COMPONENT, _) | (activity::INTENT, _)
                if owner == activity::COMPONENT || !matches!(name, "equals" | "hashCode") =>
            {
                return self.intent_api(m, args);
            }
            (
                _,
                "getFilesDir"
                | "getCacheDir"
                | "getCodeCacheDir"
                | "getNoBackupFilesDir"
                | "getDataDir",
            ) if context => return self.context_dir(this, name),
            (_, "getPackageCodePath" | "getPackageResourcePath")
                if context && sig == "()Ljava/lang/String;" =>
            {
                if let Some((pkg, _)) = self.services.package_contexts.get(&this) {
                    return self.string(&format!("/data/app/{pkg}/base.apk"));
                }
                return self.string(&self.apk_path(0)?);
            }
            (
                "Ljava/lang/Class;" | "Ljava/lang/ClassLoader;",
                "getResource" | "getResourceAsStream",
            ) if matches!(
                (name, sig),
                ("getResource", "(Ljava/lang/String;)Ljava/net/URL;")
                    | (
                        "getResourceAsStream",
                        "(Ljava/lang/String;)Ljava/io/InputStream;"
                    )
            ) =>
            {
                let class = if owner == "Ljava/lang/Class;" {
                    Some(self.text(this)?)
                } else {
                    None
                };
                return self.class_resource(
                    class.as_deref(),
                    &self.text(arg(1)?)?,
                    name == "getResourceAsStream",
                );
            }
            (inet::PACKET, _) if !matches!(name, "toString" | "equals" | "hashCode") => {
                return self.packet(m, args);
            }
            (inet::IFACE, _) => return self.network_interface(m, args),
            (inet::ADDRESS | inet::V4 | inet::V6 | inet::SOCKET, _) => return self.inet(m, args),
            ("Ljava/net/SocketAddress;", "<init>") if sig == "()V" => (),
            (uri::URL | uri::JAVA, _) => return self.java_uri(m, args),
            ("Ljava/util/zip/ZipFile;", _) => return self.zip_api(name, sig, args),
            ("Ljava/util/zip/ZipEntry;", "isDirectory") if sig == "()Z" => {
                return Ok(self.obj(this)?.text.ends_with('/').into());
            }
            ("Ljava/util/zip/ZipEntry;", "getName" | "toString")
                if sig == "()Ljava/lang/String;" =>
            {
                return self.string(&self.text(this)?);
            }
            (_, "getAssets")
                if (context || owner == "Landroid/content/res/Resources;")
                    && sig == "()Landroid/content/res/AssetManager;" =>
            {
                if self.asset_manager == 0 {
                    self.asset_manager = self.named(archive::ASSET_MANAGER, "")?;
                }
                return Ok(self.asset_manager);
            }
            (archive::ASSET_MANAGER, "getLocales")
                if sig == "()[Ljava/lang/String;" && this == self.asset_manager =>
            {
                return self.asset_locales();
            }
            (
                archive::ASSET_MANAGER,
                "<init>"
                | "addAssetPath"
                | "openXmlResourceParser"
                | "open"
                | "openFd"
                | "list"
                | "close",
            ) => {
                return self.asset_api(name, sig, args);
            }
            ("Ljava/io/InputStream;" | "Ljava/io/OutputStream;", "<init>" | "close")
                if sig == "()V" =>
            {
                return Ok(0);
            }
            (
                "Ljava/io/BufferedInputStream;",
                "markSupported" | "mark" | "reset" | "read" | "available",
            ) => {
                return self.buffered_input(name, sig, args);
            }
            ("Ljava/io/BufferedInputStream;", "<init>") if sig == "(Ljava/io/InputStream;I)V" => {
                if arg(2)? as i32 <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "緩衝區必須為正");
                }
                self.obj_mut(this)?.listener = arg(1)?;
                return Ok(0);
            }
            ("Ljava/io/InputStream;", "available") if sig == "()I" => return Ok(0),
            ("Ljava/io/InputStream;", "markSupported") if sig == "()Z" => return Ok(0),
            ("Ljava/io/InputStream;", "mark") if sig == "(I)V" => return Ok(0),
            ("Ljava/io/InputStream;", "reset") if sig == "()V" => {
                return self.exception("Ljava/io/IOException;", "串流不支援復位");
            }
            ("Ljava/io/ByteArrayInputStream;", "markSupported") if sig == "()Z" => return Ok(1),
            ("Ljava/io/ByteArrayInputStream;", "mark") if sig == "(I)V" => {
                let input = self.obj_mut(this)?;
                input.id = input.scalar as u32;
            }
            ("Ljava/io/ByteArrayInputStream;", "reset") if sig == "()V" => {
                let input = self.obj_mut(this)?;
                input.scalar = u64::from(input.id);
            }
            ("Ljava/io/OutputStream;", "flush") if sig == "()V" => return Ok(0),
            ("Ljava/io/InputStreamReader;", "<init>")
                if matches!(
                    sig,
                    "(Ljava/io/InputStream;Ljava/nio/charset/Charset;)V"
                        | "(Ljava/io/InputStream;Ljava/lang/String;)V"
                ) =>
            {
                if arg(1)? == 0 || arg(2)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少串流或字集");
                }
                let charset = self.obj(arg(2)?)?.text.clone();
                self.charge(charset.len())?;
                self.obj_mut(this)?.listener = arg(1)?;
                self.obj_mut(this)?.text = charset;
                return Ok(0);
            }
            ("Ljava/io/BufferedReader;", "<init>") if sig == "(Ljava/io/Reader;I)V" => {
                if arg(2)? as i32 <= 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "讀取緩衝區大小必須為正",
                    );
                }
                self.obj_mut(this)?.listener = arg(1)?;
                return Ok(0);
            }
            ("Ljava/io/InputStreamReader;" | "Ljava/io/BufferedReader;", "read")
                if matches!(sig, "()I" | "([C)I" | "([CII)I") =>
            {
                let reader = if owner == "Ljava/io/BufferedReader;" {
                    self.obj(this)?.listener
                } else {
                    this
                };
                return self.read_characters(reader, name, &args[1..]);
            }
            ("Ljava/io/ByteArrayInputStream;", "read" | "available") => {
                return self.read_entry(name, sig, args);
            }
            (_, "openFileInput" | "openFileOutput" | "deleteFile" | "fileList" | "getDir")
                if context =>
            {
                return self.context_file(name, sig, args);
            }
            (_, "deleteDatabase") if context && sig == "(Ljava/lang/String;)Z" => {
                return self.delete_db(this, arg(1)?);
            }
            (_, "getDatabasePath" | "getFileStreamPath")
                if context && sig == "(Ljava/lang/String;)Ljava/io/File;" =>
            {
                return self.private_path(this, name, arg(1)?);
            }
            ("Ljava/io/File;", "list" | "listFiles") if args.len() == 2 => {
                return self.filtered_files(m, args);
            }
            ("Landroid/util/AtomicFile;", _) if !matches!(name, "equals" | "hashCode") => {
                return self.atomic_file(m, args);
            }
            ("Ljava/io/File;", _) => return self.file_api(name, args),
            ("Landroid/content/res/Resources;", "getFont")
                if sig == "(I)Landroid/graphics/Typeface;" =>
            {
                let id = arg(1)?;
                if let Ok(attr) = self.resource(id)
                    && let Some(path) = attr.text
                {
                    let face = self.resource_font(&path)?;
                    if face != 0 {
                        return Ok(face);
                    }
                }
                return self.exception(
                    "Landroid/content/res/Resources$NotFoundException;",
                    "找不到字型資源",
                );
            }
            ("Landroid/content/res/Resources;", "openRawResource")
                if sig == "(I)Ljava/io/InputStream;" =>
            {
                let path = self.res_text(arg(1)?)?;
                let bytes = self.file(&path)?;
                self.charge(bytes.len())?;
                let id = self.named("Ljava/io/ByteArrayInputStream;", "")?;
                self.obj_mut(id)?.bytes = bytes;
                return Ok(id);
            }
            (
                "Ljava/io/InputStreamReader;"
                | "Ljava/io/BufferedReader;"
                | "Ljava/io/BufferedInputStream;",
                "<init>",
            ) if matches!(sig, "(Ljava/io/InputStream;)V" | "(Ljava/io/Reader;)V") => {
                let src = arg(1)?;
                self.obj(src)?;
                self.obj_mut(this)?.listener = src;
            }
            (
                "Ljava/io/InputStreamReader;"
                | "Ljava/io/BufferedReader;"
                | "Ljava/io/BufferedInputStream;",
                "close",
            ) => {
                let src = std::mem::take(&mut self.obj_mut(this)?.listener);
                if owner == "Ljava/io/BufferedInputStream;" {
                    self.clear_mark(this)?;
                }
                if owner == "Ljava/io/InputStreamReader;" && self.obj(this)?.id == 1 {
                    let released = std::mem::take(&mut self.obj_mut(this)?.items).len() * 4;
                    self.allocated = self
                        .allocated
                        .checked_sub(released)
                        .context("文字串流配額不符")?;
                    self.obj_mut(this)?.id = 0;
                }
                if src != 0 {
                    let key = Member::new("Ljava/io/Closeable;", "close", "()V");
                    self.invoke(&key, &[src], 0x72)?;
                }
            }
            ("Ljava/io/ByteArrayInputStream;", "close") => (),
            ("Ljava/io/BufferedReader;", "readLine") if sig == "()Ljava/lang/String;" => {
                let reader = self.obj(this)?.listener;
                if reader == 0 {
                    return self.exception("Ljava/io/IOException;", "讀取器已關閉");
                }
                return self.read_characters(reader, name, &[]);
            }
            (
                "Ljava/io/Writer;"
                | "Ljava/io/FileWriter;"
                | "Ljava/io/BufferedWriter;"
                | "Ljava/io/OutputStreamWriter;"
                | "Ljava/io/StringWriter;"
                | "Ljava/io/CharArrayWriter;"
                | "Ljava/io/PrintWriter;",
                "append",
            ) => return self.append_writer(m, args),
            (
                "Ljava/io/FileWriter;"
                | "Ljava/io/BufferedWriter;"
                | "Ljava/io/OutputStreamWriter;",
                "<init>" | "write" | "newLine" | "close" | "flush" | "getEncoding",
            ) => return self.file_writer(m, args),
            ("Ljava/io/FileReader;", "<init>")
                if matches!(sig, "(Ljava/io/File;)V" | "(Ljava/lang/String;)V") =>
            {
                let src = self.named("Ljava/io/FileInputStream;", "")?;
                self.open_stream(src, arg(1)?, false, false)?;
                self.obj_mut(this)?.listener = src;
            }
            ("Ljava/io/FileReader;", "read" | "close") => {
                return self.api(&Member::new("Ljava/io/InputStreamReader;", name, sig), args);
            }
            ("Ljava/lang/StackTraceElement;", "<init>")
                if sig == "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)V" =>
            {
                if arg(1)? == 0 || arg(2)? == 0 {
                    return self.exception(
                        "Ljava/lang/NullPointerException;",
                        "堆疊元素缺少類別或方法名稱",
                    );
                }
                let class = self.text(arg(1)?)?;
                self.charge(class.len())?;
                let el = self.obj_mut(this)?;
                el.text = class;
                el.listener = arg(2)?;
                el.id = arg(3)?;
                el.scalar = u64::from(arg(4)?);
                return Ok(0);
            }
            ("Ljava/lang/StackTraceElement;", "equals") if sig == "(Ljava/lang/Object;)Z" => {
                return Ok(self.equal(this, arg(1)?).into());
            }
            ("Ljava/lang/StackTraceElement;", "hashCode") if sig == "()I" => {
                let el = self.obj(this)?;
                let file = if el.id == 0 {
                    0
                } else {
                    services::string_hash(&self.obj(el.id)?.text)
                };
                return Ok([
                    services::string_hash(&self.obj(el.listener)?.text),
                    file,
                    el.scalar as u32,
                ]
                .into_iter()
                .fold(services::string_hash(&el.text), |h, v| {
                    h.wrapping_mul(31).wrapping_add(v)
                }));
            }
            ("Ljava/lang/StackTraceElement;", "getClassName") if sig == "()Ljava/lang/String;" => {
                return self.string(&self.text(this)?);
            }
            ("Ljava/lang/StackTraceElement;", "getMethodName") if sig == "()Ljava/lang/String;" => {
                return Ok(self.obj(this)?.listener);
            }
            ("Ljava/lang/StackTraceElement;", "getFileName") if sig == "()Ljava/lang/String;" => {
                return Ok(self.obj(this)?.id);
            }
            ("Ljava/lang/StackTraceElement;", "getLineNumber") if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            ("Ljava/lang/StackTraceElement;", "isNativeMethod") if sig == "()Z" => {
                return Ok((self.obj(this)?.scalar as i32 == -2).into());
            }
            ("Ljava/lang/StackTraceElement;", "toString") if sig == "()Ljava/lang/String;" => {
                let el = self.obj(this)?;
                let line = el.scalar as i32;
                let source = if line == -2 {
                    "Native Method".to_owned()
                } else if el.id == 0 {
                    "Unknown Source".to_owned()
                } else if line < 0 {
                    self.text(el.id)?
                } else {
                    format!("{}:{line}", self.text(el.id)?)
                };
                return self.string(&format!(
                    "{}.{}({source})",
                    el.text,
                    self.text(el.listener)?
                ));
            }
            (_, "setStackTrace")
                if sig == "([Ljava/lang/StackTraceElement;)V"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                return self.set_trace(this, arg(1)?);
            }
            (_, "getStackTrace")
                if sig == "()[Ljava/lang/StackTraceElement;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                return self.stack_trace(this);
            }
            (_, "fillInStackTrace")
                if sig == "()Ljava/lang/Throwable;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                self.capture_stack(this)?;
                return Ok(this);
            }
            (_, "initCause")
                if sig == "(Ljava/lang/Throwable;)Ljava/lang/Throwable;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                let cause = arg(1)?;
                let error = self.obj(this)?;
                if error.listener != 0 || error.id != 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "已指定例外原因");
                }
                if cause == this {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "例外不能以自身為原因",
                    );
                }
                let error = self.obj_mut(this)?;
                error.listener = cause;
                error.id = 1;
                return Ok(this);
            }
            (_, "getCause")
                if sig == "()Ljava/lang/Throwable;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                return Ok(self.obj(this)?.listener);
            }
            (_, "toString")
                if sig == "()Ljava/lang/String;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                return self.string(&self.throwable_text(this)?);
            }
            (_, "getMessage" | "getLocalizedMessage")
                if sig == "()Ljava/lang/String;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                let s = self.obj(this)?.text.clone();
                return if s.is_empty() { Ok(0) } else { self.string(&s) };
            }
            (_, "addSuppressed")
                if sig == "(Ljava/lang/Throwable;)V"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                let error = arg(1)?;
                if error == this {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "不可抑制自己");
                }
                if error == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未提供例外");
                }
                ensure!(
                    self.is_type(error, "Ljava/lang/Throwable;")?,
                    "例外型別不符"
                );
                ensure!(self.obj(this)?.watchers.len() < 1024, "抑制例外過多");
                self.charge(4)?;
                self.view_mut(this)?.watchers.push(error);
            }
            (_, "getSuppressed")
                if sig == "()[Ljava/lang/Throwable;"
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                let suppressed = self.obj(this)?.watchers.clone();
                let array = self.array("[Ljava/lang/Throwable;", suppressed.len())?;
                self.obj_mut(array)?.items = suppressed;
                return Ok(array);
            }
            (_, "printStackTrace")
                if matches!(sig, "(Ljava/io/PrintWriter;)V" | "(Ljava/io/PrintStream;)V")
                    && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                let sink = arg(1)?;
                let method =
                    Member::new(&sig[1..sig.len() - 2], "println", "(Ljava/lang/String;)V");
                let mut entries = vec![(this, String::new(), String::new())];
                let mut seen = std::collections::HashSet::new();
                while let Some((id, indent, label)) = entries.pop() {
                    self.tick()?;
                    let repeated = !seen.insert(id);
                    let info = self.throwable_text(id)?;
                    let line = if repeated {
                        format!("{indent}{label}[CIRCULAR REFERENCE: {info}]")
                    } else {
                        format!("{indent}{label}{info}")
                    };
                    let text = self.string(&line)?;
                    self.invoke(&method, &[sink, text], 0x6e)?;
                    if repeated {
                        continue;
                    }
                    ensure!(seen.len() <= 256, "例外鏈過深");
                    let trace = self.stack_trace(id)?;
                    for frame in self.obj(trace)?.items.clone() {
                        let s = self.invoke(
                            &Member::new(
                                "Ljava/lang/StackTraceElement;",
                                "toString",
                                "()Ljava/lang/String;",
                            ),
                            &[frame],
                            0x6e,
                        )? as u32;
                        let line = self.string(&format!("{indent}\tat {}", self.text(s)?))?;
                        self.invoke(&method, &[sink, line], 0x6e)?;
                    }
                    let error = self.obj(id)?;
                    if error.listener != 0 {
                        entries.push((error.listener, indent.clone(), "Caused by: ".to_owned()))
                    }
                    ensure!(entries.len() + error.watchers.len() <= 1024, "例外清單過長");
                    for &suppressed in error.watchers.iter().rev() {
                        entries.push((
                            suppressed,
                            format!("{indent}\t"),
                            "Suppressed: ".to_owned(),
                        ));
                    }
                }
            }
            (_, "printStackTrace")
                if sig == "()V" && self.is_type(this, "Ljava/lang/Throwable;")? =>
            {
                let error = self.obj(this)?;
                let line = format!(
                    "{} {}",
                    error.ty,
                    error.text.chars().take(128).collect::<String>()
                );
                self.last_reported_exception = Some(error.ty.clone());
                // printStackTrace 是應用程式已捕捉後主動記錄的例外。限制紀錄，
                // 未捕捉的例外仍由原本的 DEX 呼叫路徑傳遞。
                if !self.diagnostics.contains(&line) {
                    if self.diagnostics.len() >= 128 {
                        self.diagnostics.remove(0);
                    }
                    self.diagnostics.push(line);
                }
            }
            (_, "getPreferences")
                if activity && sig == "(I)Landroid/content/SharedPreferences;" =>
            {
                let ty = self.obj(this)?.ty.clone();
                let package = self.package.metadata["package"]
                    .as_str()
                    .unwrap_or_default()
                    .replace('.', "/");
                let name = ty.trim_start_matches('L').trim_end_matches(';');
                return self.preference_group(
                    &name
                        .strip_prefix(&package)
                        .unwrap_or(name)
                        .trim_start_matches('/')
                        .replace('/', "."),
                );
            }
            (_, "setLinksClickable") if view && sig == "(Z)V" => {
                self.view_mut(this)?.no_links = arg(1)? == 0
            }
            (_, "getLinksClickable") if view && sig == "()Z" => {
                return Ok((!self.obj(this)?.no_links) as u32);
            }
            // pointer 在 ACTION_DOWN 選定接收者，直到 UP 都直接傳給同一個子視圖。
            // 目前上層容器本身不攔截觸控，解除禁止也維持預設派送。
            (_, "requestDisallowInterceptTouchEvent") if view && sig == "(Z)V" => {
                let _disallow = arg(1)?;
            }
            (_, "getParent") if view && sig == "()Landroid/view/ViewParent;" => {
                return Ok(self.view_parent(this));
            }
            (_, "getDrawingRect" | "getFocusedRect" | "getHitRect")
                if view && sig == "(Landroid/graphics/Rect;)V" =>
            {
                let out = arg(1)?;
                let [l, t, r, b] = self.view_edges(this)?;
                let (w, h) = (r.wrapping_sub(l), b.wrapping_sub(t));
                let [left, top, right, bottom] = if name != "getHitRect" {
                    let [x, y] = self.obj(this)?.scroll.map(|n| n as i32);
                    [x, y, x.wrapping_add(w), y.wrapping_add(h)]
                } else if !self.obj(this)?.attached {
                    [l, t, r, b]
                } else {
                    let (matrix, _) = self.view_transform(this)?;
                    let mut corners = [(0, 0), (w, 0), (0, h), (w, h)]
                        .map(|(x, y)| tiny_skia::Point::from_xy(x as f32, y as f32));
                    matrix.map_points(&mut corners);
                    let xs = corners.map(|p| p.x as i32);
                    let ys = corners.map(|p| p.y as i32);
                    [
                        l.wrapping_add(*xs.iter().min().unwrap()),
                        t.wrapping_add(*ys.iter().min().unwrap()),
                        l.wrapping_add(*xs.iter().max().unwrap()),
                        t.wrapping_add(*ys.iter().max().unwrap()),
                    ]
                };
                return self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[out, left as u32, top as u32, right as u32, bottom as u32],
                );
            }
            (_, "offsetDescendantRectToMyCoords" | "offsetRectIntoDescendantCoords")
                if view && sig == "(Landroid/view/View;Landroid/graphics/Rect;)V" =>
            {
                let mut child = arg(1)?;
                let out = arg(2)?;
                if child == 0 || out == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少子檢視或矩形");
                }
                let (mut dx, mut dy) = (0u32, 0u32);
                for _ in 0..128 {
                    if child == this || child == 0 {
                        break;
                    }
                    let [left, top, _, _] = self.view_edges(child)?;
                    let [sx, sy] = self.obj(child)?.scroll;
                    dx = dx.wrapping_add(left as u32).wrapping_sub(sx);
                    dy = dy.wrapping_add(top as u32).wrapping_sub(sy);
                    child = self.view_parent(child);
                }
                if child != this {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "檢視不在此容器的子樹內",
                    );
                }
                if name == "offsetRectIntoDescendantCoords" {
                    dx = dx.wrapping_neg();
                    dy = dy.wrapping_neg();
                }
                return self.rect_api(
                    &Member::new(graphics::RECT, "offset", "(II)V"),
                    &[out, dx, dy],
                );
            }
            (_, "getLocalVisibleRect" | "getGlobalVisibleRect")
                if view
                    && (sig == "(Landroid/graphics/Rect;)Z"
                        || name == "getGlobalVisibleRect"
                            && sig == "(Landroid/graphics/Rect;Landroid/graphics/Point;)Z") =>
            {
                return self.visible_rect(
                    this,
                    arg(1)?,
                    args.get(2).copied().unwrap_or(0),
                    name == "getLocalVisibleRect",
                );
            }
            (_, "getWindowVisibleDisplayFrame" | "getWindowDisplayFrame")
                if view && sig == "(Landroid/graphics/Rect;)V" =>
            {
                let out = arg(1)?;
                if out == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少視窗矩形");
                }
                // 直接桌面沒有額外系統列、瀏海或浮動鍵盤，與 WindowInsets 的來源一致。
                return self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[out, 0, 0, self.width, self.height],
                );
            }
            (_, "getLocationOnScreen" | "getLocationInWindow") if view && sig == "([I)V" => {
                let pos = arg(1)?;
                if pos == 0 || self.obj(pos)?.items.len() < 2 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "位置陣列過短");
                }
                ensure!(self.obj(pos)?.ty == "[I", "位置陣列型別不符");
                let [x, y, _, _] = self.obj(this)?.bounds;
                self.obj_mut(pos)?.items[..2].copy_from_slice(&[x, y]);
            }
            (_, "getWidth" | "getHeight") if view && sig == "()I" => {
                let obj = self.obj(this)?;
                if let Some([l, t, r, b]) = obj.pending_edges {
                    return Ok(if name == "getWidth" { r - l } else { b - t } as u32);
                }
                return Ok(
                    obj.layout_rect.unwrap_or(obj.bounds)[if name == "getWidth" { 2 } else { 3 }]
                );
            }
            (_, "append") if view && sig == "(Ljava/lang/CharSequence;)V" => {
                let text = self.text(arg(1)?)?;
                self.charge(text.len())?;
                let v = self.obj_mut(this)?;
                ensure!(v.text.len() + text.len() <= 65536, "字串過長");
                v.text.push_str(&text)
            }
            ("Ljava/lang/String;", "lastIndexOf" | "indexOf")
                if matches!(sig, "(I)I" | "(II)I") =>
            {
                let Some(c) = char::from_u32(arg(1)?) else {
                    return Ok(u32::MAX);
                };
                let words = self.obj(this)?.text.encode_utf16().collect::<Vec<_>>();
                let mut buf = [0; 2];
                let pattern = c.encode_utf16(&mut buf);
                let reverse = name == "lastIndexOf";
                let pos =
                    args.get(2)
                        .copied()
                        .unwrap_or(if reverse { words.len() as u32 } else { 0 })
                        as i32;
                let mut iter = words.windows(pattern.len()).enumerate();
                let i = if reverse {
                    iter.rfind(|(i, s)| *i as i32 <= pos && *s == pattern)
                } else {
                    iter.find(|(i, s)| *i as i32 >= pos && *s == pattern)
                };
                return Ok(i.map_or(u32::MAX, |(n, _)| n as u32));
            }
            (
                "Ljava/util/AbstractSet;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/AbstractCollection;"
                | "Ljava/util/AbstractQueue;",
                "isEmpty",
            ) if sig == "()Z" => {
                return Ok((self.invoke(
                    &Member::new("Ljava/util/Collection;", "size", "()I"),
                    &[this],
                    0x72,
                )? == 0) as u32);
            }
            (
                "Ljava/util/AbstractCollection;"
                | "Ljava/util/AbstractSet;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/AbstractQueue;",
                "addAll",
            ) if sig == "(Ljava/util/Collection;)Z" => {
                if owner == "Ljava/util/AbstractQueue;" && arg(1)? == this {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "不能加入佇列自身");
                }
                let iterator = self.invoke(
                    &Member::new(
                        "Ljava/util/Collection;",
                        "iterator",
                        "()Ljava/util/Iterator;",
                    ),
                    &[arg(1)?],
                    0x72,
                )? as u32;
                let has_next = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                let add = Member::new("Ljava/util/Collection;", "add", "(Ljava/lang/Object;)Z");
                let mut changed = false;
                while self.invoke(&has_next, &[iterator], 0x72)? != 0 {
                    let value = self.invoke(&next, &[iterator], 0x72)? as u32;
                    changed |= self.invoke(&add, &[this, value], 0x72)? != 0;
                }
                return Ok(changed.into());
            }
            ("Ljava/util/AbstractQueue;", "add") if sig == "(Ljava/lang/Object;)Z" => {
                let inserted =
                    self.invoke(&Member::new("Ljava/util/Queue;", "offer", sig), args, 0x72)?;
                if inserted == 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "佇列沒有空間");
                }
                return Ok(1);
            }
            ("Ljava/util/AbstractQueue;", "remove" | "element")
                if sig == "()Ljava/lang/Object;" =>
            {
                let op = if name == "remove" { "poll" } else { "peek" };
                let value =
                    self.invoke(&Member::new("Ljava/util/Queue;", op, sig), args, 0x72)? as u32;
                if value == 0 {
                    return self.exception("Ljava/util/NoSuchElementException;", "佇列已空");
                }
                return Ok(value);
            }
            ("Ljava/util/AbstractQueue;", "clear") if sig == "()V" => {
                let poll = Member::new("Ljava/util/Queue;", "poll", "()Ljava/lang/Object;");
                while self.invoke(&poll, &[this], 0x72)? != 0 {}
                return Ok(0);
            }
            ("Ljava/util/AbstractList;", "add") if sig == "(Ljava/lang/Object;)Z" => {
                let n = self.invoke(&Member::new(owner, "size", "()I"), &[this], 0x6e)? as u32;
                self.invoke(
                    &Member::new(owner, "add", "(ILjava/lang/Object;)V"),
                    &[this, n, arg(1)?],
                    0x6e,
                )?;
                return Ok(1);
            }
            ("Ljava/util/AbstractList;", "add") if sig == "(ILjava/lang/Object;)V" => {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "清單未實作插入操作",
                );
            }
            ("Ljava/util/AbstractCollection;" | "Ljava/util/AbstractSet;", "add")
                if sig == "(Ljava/lang/Object;)Z" =>
            {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "集合未實作加入操作",
                );
            }
            ("Ljava/util/AbstractMap;", "putAll") if sig == "(Ljava/util/Map;)V" => {
                let put = Member::new(
                    owner,
                    "put",
                    "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                );
                // AbstractMap 沒有儲存區，由接收物件決定插入、取代或拒絕。
                self.visit_map(arg(1)?, |app, k, v| {
                    app.invoke(&put, &[this, k, v], 0x6e).map(|_| ())
                })?;
                return Ok(0);
            }
            ("Ljava/util/AbstractMap;", "put")
                if sig == "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;" =>
            {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "對照表沒有提供寫入方法",
                );
            }
            ("Ljava/util/AbstractMap;", "get" | "remove")
                if sig == "(Ljava/lang/Object;)Ljava/lang/Object;" =>
            {
                return self.abstract_lookup(this, name, arg(1)?);
            }
            (
                "Ljava/util/Hashtable;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/EnumMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/concurrent/ConcurrentHashMap;",
                "containsValue",
            )
            | ("Ljava/util/Hashtable;" | "Ljava/util/concurrent/ConcurrentHashMap;", "contains")
                if sig == "(Ljava/lang/Object;)Z" =>
            {
                let needle = arg(1)?;
                if needle == 0
                    && matches!(
                        owner,
                        "Ljava/util/Hashtable;" | "Ljava/util/concurrent/ConcurrentHashMap;"
                    )
                {
                    return self.exception("Ljava/lang/NullPointerException;", "對照表不接受空值");
                }
                // equals 可執行使用者程式，所以只保留本次要檢查的值。
                let n = self.obj(this)?.items.len() / 2;
                for i in 0..n {
                    let Some(&value) = self.obj(this)?.items.get(2 * i + 1) else {
                        break;
                    };
                    if owner == "Ljava/util/IdentityHashMap;" {
                        if value == needle {
                            return Ok(1);
                        }
                    } else if self.element_equal(needle, value)? {
                        return Ok(1);
                    }
                }
                return Ok(0);
            }
            ("Ljava/util/AbstractMap;", "containsKey" | "containsValue")
                if sig == "(Ljava/lang/Object;)Z" =>
            {
                return self.abstract_lookup(this, name, arg(1)?);
            }
            ("Ljava/util/AbstractMap;", "hashCode") if sig == "()I" => {
                let mut hash = 0u32;
                self.visit_map(this, |app, k, v| {
                    hash = hash.wrapping_add(app.element_hash(k)? ^ app.element_hash(v)?);
                    Ok(())
                })?;
                return Ok(hash);
            }
            ("Ljava/util/AbstractMap;", "equals") if sig == "(Ljava/lang/Object;)Z" => {
                let other = arg(1)?;
                if other == this {
                    return Ok(1);
                }
                if other == 0 || !self.is_type(other, "Ljava/util/Map;")? {
                    return Ok(0);
                }
                let size = Member::new("Ljava/util/Map;", "size", "()I");
                if self.invoke(&size, &[this], 0x72)? != self.invoke(&size, &[other], 0x72)? {
                    return Ok(0);
                }
                let get = Member::new(
                    "Ljava/util/Map;",
                    "get",
                    "(Ljava/lang/Object;)Ljava/lang/Object;",
                );
                let contains =
                    Member::new("Ljava/util/Map;", "containsKey", "(Ljava/lang/Object;)Z");
                let mut equal = true;
                self.visit_map(this, |app, k, v| {
                    if equal {
                        let actual = app.invoke(&get, &[other, k], 0x72)? as u32;
                        equal = app.element_equal(v, actual)?
                            && (actual != 0 || app.invoke(&contains, &[other, k], 0x72)? != 0);
                    }
                    Ok(())
                })?;
                return Ok(equal.into());
            }
            ("Ljava/util/AbstractMap;", "isEmpty" | "size" | "clear")
                if matches!(sig, "()Z" | "()I" | "()V") =>
            {
                let entries = self.invoke(
                    &Member::new("Ljava/util/Map;", "entrySet", "()Ljava/util/Set;"),
                    &[this],
                    0x72,
                )? as u32;
                return Ok(self.invoke(
                    &Member::new("Ljava/util/Set;", name, sig),
                    &[entries],
                    0x72,
                )? as u32);
            }
            ("Ljava/util/AbstractMap;", "keySet" | "values")
                if matches!(sig, "()Ljava/util/Set;" | "()Ljava/util/Collection;") =>
            {
                // 對 APK 自訂的 Map 走實際的 entrySet 及迭代器，不能假設有平台 Map 的儲存布局。
                let entries = self.invoke(
                    &Member::new("Ljava/util/Map;", "entrySet", "()Ljava/util/Set;"),
                    &[this],
                    0x72,
                )? as u32;
                let it = self.invoke(
                    &Member::new("Ljava/util/Set;", "iterator", "()Ljava/util/Iterator;"),
                    &[entries],
                    0x72,
                )? as u32;
                let keys = name == "keySet";
                let result = self.named(
                    if keys {
                        "Ljava/util/LinkedHashSet;"
                    } else {
                        "Ljava/util/ArrayList;"
                    },
                    "",
                )?;
                let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                let get = Member::new(
                    "Ljava/util/Map$Entry;",
                    if keys { "getKey" } else { "getValue" },
                    "()Ljava/lang/Object;",
                );
                while self.invoke(&has, &[it], 0x72)? != 0 {
                    let entry = self.invoke(&next, &[it], 0x72)? as u32;
                    let value = self.invoke(&get, &[entry], 0x72)? as u32;
                    self.charge(4)?;
                    self.obj_mut(result)?.items.push(value);
                }
                return Ok(result);
            }
            // 每個 DEX 工作只在排程點切換。單次有序查找與寫入沿用既有比較器。
            ("Ljava/util/concurrent/ConcurrentSkipListMap;", _)
                if !matches!(name, "getClass" | "notify" | "notifyAll") =>
            {
                if !matches!(name, "<init>" | "comparator") && args[1..].contains(&0) {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "並行對照表不可存放空值");
                }
                return self.api(&Member::new("Ljava/util/TreeMap;", name, sig), args);
            }
            ("Ljava/util/concurrent/ConcurrentSkipListSet;", _)
                if !matches!(name, "getClass" | "notify" | "notifyAll") =>
            {
                if args.get(1) == Some(&0) && sig != "(Ljava/util/Comparator;)V" && name != "equals"
                {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "並行集合不接受空物件");
                }
                if name == "descendingIterator" && sig == "()Ljava/util/Iterator;" {
                    let it =
                        self.api(&Member::new("Ljava/util/TreeSet;", "iterator", sig), args)?;
                    self.obj_mut(it)?.items.reverse();
                    return Ok(it);
                }
                return self.api(&Member::new("Ljava/util/TreeSet;", name, sig), args);
            }
            ("Ljava/util/LinkedHashSet;", "remove" | "contains" | "clear" | "add" | "addAll")
                if self.obj(this)?.ty == "Ljava/util/LinkedHashSet;"
                    && self.obj(this)?.listener != 0 =>
            {
                let tree = self.obj(this)?.listener;
                if name == "clear" {
                    return self
                        .tree_map(&Member::new("Ljava/util/TreeMap;", "clear", "()V"), &[tree]);
                }
                if matches!(name, "add" | "addAll") {
                    return self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "鍵集合不能單獨增加鍵",
                    );
                }
                let key = arg(1)?;
                if name == "contains" {
                    return self.tree_map(
                        &Member::new("Ljava/util/TreeMap;", "containsKey", sig),
                        &[tree, key],
                    );
                }
                let before = self.obj(this)?.items.len();
                self.tree_map(
                    &Member::new(
                        "Ljava/util/TreeMap;",
                        "remove",
                        "(Ljava/lang/Object;)Ljava/lang/Object;",
                    ),
                    &[tree, key],
                )?;
                return Ok((self.obj(this)?.items.len() != before).into());
            }
            (arrays::TREE_RANGE, _)
                if !matches!(name, "getClass" | "equals" | "toString" | "hashCode") =>
            {
                return self.tree_range(m, args);
            }
            ("Ljava/util/TreeMap;", _)
                if !matches!(
                    name,
                    "equals" | "size" | "entrySet" | "values" | "hashCode" | "containsValue"
                ) =>
            {
                return self.tree_map(m, args);
            }
            ("Ljava/util/concurrent/ConcurrentHashMap;", _)
                if !matches!(name, "hashCode" | "toString") =>
            {
                return self.concurrent_map(m, args);
            }
            (
                "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/TreeSet;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;",
                "hashCode",
            ) if sig == "()I" => {
                let mut hash = 0u32;
                let (root, range) = self.set_slice(this)?;
                for value in self.obj(root)?.items[range].to_vec() {
                    hash = hash.wrapping_add(self.element_hash(value)?);
                }
                return Ok(hash);
            }
            (
                "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/EnumSet;"
                | "Ljava/util/TreeSet;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;",
                "equals",
            ) if sig == "(Ljava/lang/Object;)Z" => {
                let other = arg(1)?;
                if this == other {
                    return Ok(1);
                }
                if other == 0 || !self.is_type(other, "Ljava/util/Set;")? {
                    return Ok(0);
                }
                let ty = "Ljava/util/Set;";
                let size = self.invoke(&Member::new(ty, "size", "()I"), &[other], 0x72)?;
                let (root, range) = self.set_slice(this)?;
                if size != range.len() as u64 {
                    return Ok(0);
                }
                let contains = Member::new(ty, "contains", "(Ljava/lang/Object;)Z");
                for v in self.obj(root)?.items[range].to_vec() {
                    if self.invoke(&contains, &[other, v], 0x72)? == 0 {
                        return Ok(0);
                    }
                }
                return Ok(1);
            }
            (concurrent::PRIORITY_BLOCKING, "remainingCapacity") if sig == "()I" => {
                return Ok(i32::MAX as u32);
            }
            ("Ljava/util/PriorityQueue;" | concurrent::PRIORITY_BLOCKING, _)
                if !matches!(name, "iterator" | "hashCode" | "equals" | "addAll")
                    && sig != "(Ljava/util/Collection;)V" =>
            {
                return self.priority_queue(m, args);
            }
            ("Ljava/util/TreeSet;", _) if !sig.starts_with("(Ljava/util/Collection;") => {
                if args.get(1) == Some(&0)
                    && sig == "(Ljava/lang/Object;)Z"
                    && self.obj(this)?.ty == "Ljava/util/concurrent/ConcurrentSkipListSet;"
                {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "並行集合不接受空物件");
                }
                return self.tree_set(m, args);
            }
            ("Lorg/json/JSONObject;", _) => return self.json_object(name, sig, args),
            ("Lorg/json/JSONArray;", _) => return self.json_array(name, sig, args),
            (_, "getSharedPreferences") if context => {
                let group = self.preference_key(this, arg(1)?)?;
                return self.preference_group(&group);
            }
            (_, "moveSharedPreferencesFrom")
                if context && sig == "(Landroid/content/Context;Ljava/lang/String;)Z" =>
            {
                return self.relocate_preferences(this, Some(arg(1)?), arg(2)?);
            }
            (_, "deleteSharedPreferences") if context && sig == "(Ljava/lang/String;)Z" => {
                return self.relocate_preferences(this, None, arg(1)?);
            }
            (
                preference::ACTIVITY | preference::PREF | preference::SCREEN,
                "getKey"
                | "addPreferencesFromResource"
                | "getPreferenceScreen"
                | "findPreference"
                | "setOnPreferenceClickListener",
            ) => return self.preferences_api(m, args),
            ("Landroid/preference/PreferenceManager;", "getDefaultSharedPreferences") => {
                return self.preference_group(if self.device_storage(arg(0)?)? {
                    "\0de/"
                } else {
                    ""
                });
            }
            (
                "Landroid/content/SharedPreferences;",
                "getString" | "getInt" | "getBoolean" | "getFloat" | "getStringSet" | "contains",
            ) => {
                return self.stored_value(name, args).map(|v| v as u32);
            }
            ("Landroid/content/SharedPreferences;", "getAll") if sig == "()Ljava/util/Map;" => {
                return self.stored_map(this);
            }
            (
                "Landroid/content/SharedPreferences;",
                "registerOnSharedPreferenceChangeListener"
                | "unregisterOnSharedPreferenceChangeListener",
            ) if sig
                == "(Landroid/content/SharedPreferences$OnSharedPreferenceChangeListener;)V" =>
            {
                let listener = arg(1)?;
                if name.starts_with("unregister") {
                    self.obj_mut(this)?.items.retain(|&id| id != listener)
                } else if listener != 0 && !self.obj(this)?.items.contains(&listener) {
                    ensure!(self.obj(this)?.items.len() < 1024, "設定監聽器過多");
                    self.charge(4)?;
                    self.obj_mut(this)?.items.push(listener);
                }
            }
            ("Landroid/content/SharedPreferences;", "edit") => {
                return self.named(
                    "Landroid/content/SharedPreferences$Editor;",
                    &self.text(this)?,
                );
            }
            ("Landroid/content/SharedPreferences$Editor;", _) => return self.editor(name, args),
            (
                "Landroid/widget/EditText;" | "Landroid/widget/TextView;",
                "addTextChangedListener",
            ) => {
                let listener = arg(1)?;
                self.obj(listener)?;
                let watchers = &mut self.view_mut(this)?.watchers;
                ensure!(watchers.len() < 64, "文字監聽器過多");
                watchers.push(listener)
            }
            (
                "Landroid/widget/EditText;" | "Landroid/widget/TextView;",
                "removeTextChangedListener",
            ) => {
                let listener = arg(1)?;
                self.view_mut(this)?.watchers.retain(|&i| i != listener)
            }
            _ if progress::handles(m) => return self.progress_api(m, args),
            (shapes::PAINT_DRAW, "setCornerRadius")
            | (
                shapes::DRAW | shapes::PAINT_DRAW,
                "<init>" | "getShape" | "setShape" | "draw" | "getPaint",
            ) => {
                return self.shape_api(owner, name, sig, args);
            }
            (_, "<init>") if owner.starts_with("Landroid/graphics/drawable/shapes/") => {
                return self.shape_api(owner, name, sig, args);
            }
            (_, "draw")
                if owner.starts_with("Landroid/graphics/drawable/")
                    && sig == "(Landroid/graphics/Canvas;)V"
                    && self.obj(this)?.ty == gradient::TY =>
            {
                return self.draw_gradient(
                    this,
                    arg(1)?,
                    self.obj(this)?.drawable_alpha.unwrap_or(255),
                );
            }
            (gradient::TY, "<init>") if sig == "()V" => (),
            (gradient::TY, "setSize") if sig == "(II)V" => {
                // 固有大小供容器量測，實際繪製區域仍由 setBounds 決定。
                self.view_mut(this)?.measured = Some([arg(1)?, arg(2)?]);
                self.invalidate_frame();
            }
            (
                gradient::TY,
                "<init>" | "getColors" | "setColors" | "setGradientRadius" | "getGradientRadius"
                | "setGradientCenter" | "setGradientType" | "getGradientType" | "setOrientation"
                | "getOrientation" | "getCornerRadius" | "getCornerRadii" | "setCornerRadii",
            ) => return self.gradient_api(m, args),
            ("Landroid/graphics/drawable/GradientDrawable;", "setStroke") if sig == "(II)V" => {
                self.obj_mut(this)?.items = vec![arg(1)?, arg(2)?];
                self.invalidate_frame();
            }
            ("Landroid/graphics/drawable/GradientDrawable;", "setShape") if sig == "(I)V" => {
                self.obj_mut(this)?.id = arg(1)?
            }
            ("Landroid/graphics/drawable/GradientDrawable;", "getShape") if sig == "()I" => {
                return Ok(self.obj(this)?.id);
            }
            ("Landroid/graphics/drawable/GradientDrawable;", "setCornerRadius") => {
                if let Some(g) = self.graphics.gradients.get_mut(&this) {
                    g.corners = None;
                }
                self.obj_mut(this)?.scalar = arg(1)?.into();
                self.invalidate_frame();
            }
            (gradient::TY, "setColor")
                if sig == "(I)V" || sig == "(Landroid/content/res/ColorStateList;)V" =>
            {
                if let Some(g) = self.graphics.gradients.get_mut(&this) {
                    g.colors.clear();
                    g.positions.clear();
                }
                self.view_mut(this)?.background = if sig == "(I)V" {
                    Some(arg(1)?)
                } else if arg(1)? == 0 {
                    None
                } else {
                    self.obj(arg(1)?)?.background
                };
                self.invalidate_frame();
            }
            (_, _)
                if view
                    && (name.starts_with("getCompound")
                        || name.starts_with("setCompoundDrawable")) =>
            {
                return self.compound_icons(m, args);
            }
            (_, "addStatesFromChildren") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.child_states.into());
            }
            (_, "setAddStatesFromChildren") if view && sig == "(Z)V" => {
                let next = arg(1)? != 0;
                if self.obj(this)?.child_states != next {
                    if next
                        && self
                            .obj(this)?
                            .children
                            .iter()
                            .any(|&c| self.objects[c as usize].duplicate_parent)
                    {
                        return self.exception(
                            "Ljava/lang/IllegalStateException;",
                            "子檢視已經繼承父狀態",
                        );
                    }
                    self.view_mut(this)?.child_states = next;
                    self.refresh_state_animator(this)?;
                    self.invalidate_frame();
                }
            }
            (_, "isDuplicateParentStateEnabled") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.duplicate_parent.into());
            }
            (_, "setDuplicateParentStateEnabled") if view && sig == "(Z)V" => {
                let next = arg(1)? != 0;
                if self.obj(this)?.duplicate_parent != next {
                    let parent = self.view_parent(this);
                    if next && parent != 0 && self.obj(parent)?.child_states {
                        return self.exception(
                            "Ljava/lang/IllegalStateException;",
                            "父檢視已經合併子狀態",
                        );
                    }
                    self.view_mut(this)?.duplicate_parent = next;
                    self.refresh_state_animator(this)?;
                    if self.obj(this)?.attached {
                        self.invalidate_frame();
                    }
                }
            }
            (_, "getDrawableState") if view && sig == "()[I" => {
                return Ok(self.invoke(
                    &Member::new("Landroid/view/View;", "onCreateDrawableState", "(I)[I"),
                    &[this, 0],
                    0x6e,
                )? as u32);
            }
            (_, "onCreateDrawableState") if view && sig == "(I)[I" => {
                let extra = arg(1)?;
                if (extra as i32) < 0 {
                    return self
                        .exception("Ljava/lang/NegativeArraySizeException;", "狀態長度無效");
                }
                if self.obj(this)?.duplicate_parent {
                    let parent = self.view_parent(this);
                    if parent != 0 {
                        if self.obj(parent)?.child_states {
                            return self.exception(
                                "Ljava/lang/IllegalStateException;",
                                "不能同時繼承父狀態及合併子狀態",
                            );
                        }
                        return Ok(self.invoke(
                            &Member::new("Landroid/view/View;", name, sig),
                            &[parent, extra],
                            0x6e,
                        )? as u32);
                    }
                }
                let states = self.drawable_states(this)?;
                let id = self.array("[I", states.len() + extra as usize)?;
                self.obj_mut(id)?.items[..states.len()].copy_from_slice(&states);
                return Ok(id);
            }
            (_, "mergeDrawableStates") if view && sig == "([I[I)[I" => {
                let add = self.obj(arg(1)?)?.items.clone();
                let base = &mut self.obj_mut(this)?.items;
                let at = base.iter().rposition(|&v| v != 0).map_or(0, |n| n + 1);
                if at + add.len() > base.len() {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "可繪狀態空間不足",
                    );
                }
                base[at..at + add.len()].copy_from_slice(&add);
                return Ok(this);
            }
            (_, "refreshDrawableState") if view && sig == "()V" => {
                self.invoke(
                    &Member::new("Landroid/view/View;", "drawableStateChanged", "()V"),
                    &[this],
                    0x6e,
                )?;
            }
            (_, "drawableStateChanged" | "jumpDrawablesToCurrentState") if view && sig == "()V" => {
                let v = self.obj(this)?;
                let ids = [v.backdrop, v.foreground, v.image_object];
                let ty = "Landroid/graphics/drawable/Drawable;";
                for drawable in ids.into_iter().filter(|v| *v != 0) {
                    if name == "jumpDrawablesToCurrentState" {
                        self.invoke(
                            &Member::new(ty, "jumpToCurrentState", "()V"),
                            &[drawable],
                            0x6e,
                        )?;
                    } else if self.invoke(
                        &Member::new(ty, "isStateful", "()Z"),
                        &[drawable],
                        0x6e,
                    )? != 0
                    {
                        let state = self.api(
                            &Member::new("Landroid/view/View;", "getDrawableState", "()[I"),
                            &[this],
                        )?;
                        self.invoke(
                            &Member::new(ty, "setState", "([I)Z"),
                            &[drawable, state],
                            0x6e,
                        )?;
                    }
                }
                if name == "jumpDrawablesToCurrentState" {
                    let animator = self.obj(this)?.state_animator;
                    if animator != 0 {
                        self.animator_api(
                            &Member::new(animator::SELECTOR, "jumpToCurrentState", "()V"),
                            &[animator],
                        )?;
                    }
                } else {
                    self.refresh_state_animator(this)?;
                }
            }
            (
                "Landroid/graphics/drawable/Drawable;"
                | shapes::WRAPPER
                | "Landroid/graphics/drawable/DrawableContainer;",
                "jumpToCurrentState",
            ) if sig == "()V" => {
                ensure!(self.platform_depth < 32, "圖示巢狀過深");
                let obj = self.obj(this)?;
                if matches!(
                    obj.ty.as_str(),
                    selector::SELECTOR | shapes::INSET | shapes::WRAPPER
                ) && obj.listener != 0
                {
                    let child = obj.listener;
                    self.invoke(
                        &Member::new("Landroid/graphics/drawable/Drawable;", name, sig),
                        &[child],
                        0x6e,
                    )?;
                }
                return Ok(0);
            }
            (_, "getBackground") if view && sig == "()Landroid/graphics/drawable/Drawable;" => {
                // XML 與 setBackgroundResource 先保留資源編號，首次查詢才建立
                // Drawable 並維持身分，後續 mutate / setColor 作用在同一份背景。
                let v = self.obj(this)?;
                if v.backdrop != 0 {
                    return Ok(v.backdrop);
                }
                let drawable = if v.background_res != 0 {
                    self.image_drawable(v.background_res)?
                } else if let Some(color) = v.background {
                    let drawable = self.named("Landroid/graphics/drawable/ColorDrawable;", "")?;
                    self.view_mut(drawable)?.background = Some(color);
                    drawable
                } else {
                    return Ok(0);
                };
                self.change_drawable(this, 0, drawable)?;
                self.view_mut(this)?.backdrop = drawable;
                return Ok(drawable);
            }
            (_, "setBackground" | "setBackgroundDrawable") if view => {
                let drawable = arg(1)?;
                self.change_drawable(this, self.obj(this)?.backdrop, drawable)?;
                self.view_mut(this)?.background_res = 0;
                self.view_mut(this)?.backdrop = drawable;
                self.view_mut(this)?.background = if drawable == 0 {
                    None
                } else {
                    self.obj(drawable)?.background
                };
            }
            (_, "setChecked") if view && sig == "(Z)V" => self.check_button(this, arg(1)? != 0)?,
            (_, "isChecked") if view && sig == "()Z" => return Ok(self.obj(this)?.checked as u32),
            (_, "toggle") if view && sig == "()V" => {
                self.check_button(this, !self.obj(this)?.checked)?
            }
            (_, "setOnCheckedChangeListener")
                if view && sig == "(Landroid/widget/CompoundButton$OnCheckedChangeListener;)V" =>
            {
                self.view_mut(this)?.checked_listener = arg(1)?
            }
            (
                _,
                "setMinLines" | "setMaxLines" | "setInputType" | "setMinWidth" | "setMinHeight"
                | "setMaxWidth" | "setMaxHeight" | "setMinimumHeight" | "setMinimumWidth",
            ) if view && sig == "(I)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/view/View;", &name[3..], "I"),
                    arg(1)?.into(),
                );
            }
            (
                _,
                "getMinLines"
                | "getMaxLines"
                | "getMinWidth"
                | "getMaxWidth"
                | "getMaxHeight"
                | "getMinHeight"
                | "getMinimumHeight"
                | "getMinimumWidth"
                | "getSuggestedMinimumWidth"
                | "getSuggestedMinimumHeight",
            ) if view && sig == "()I" => {
                let name = match name {
                    "getSuggestedMinimumWidth" => "getMinimumWidth",
                    "getSuggestedMinimumHeight" => "getMinimumHeight",
                    s => s,
                };
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new("Landroid/view/View;", &name[3..], "I"))
                    .copied()
                    .unwrap_or(
                        if matches!(name, "getMaxLines" | "getMaxWidth" | "getMaxHeight") {
                            i32::MAX as u64
                        } else {
                            0
                        },
                    ) as u32);
            }
            (_, "setIncludeFontPadding") if view && sig == "(Z)V" => {
                let omit = arg(1)? == 0;
                if self.obj(this)?.omit_font_padding != omit {
                    self.view_mut(this)?.omit_font_padding = omit;
                    self.layout_dirty = true;
                    self.invalidate_frame();
                }
            }
            (_, "getIncludeFontPadding") if view && sig == "()Z" => {
                return Ok((!self.obj(this)?.omit_font_padding).into());
            }
            (_, "setLineSpacing") if view && sig == "(FF)V" => {
                let values = (graphics::number(arg(1)?)?, graphics::number(arg(2)?)?);
                if self.obj(this)?.line_spacing != Some(values) {
                    self.view_mut(this)?.line_spacing = Some(values);
                    self.layout_dirty = true;
                    self.invalidate_frame();
                }
            }
            (_, "getLineSpacingExtra" | "getLineSpacingMultiplier") if view && sig == "()F" => {
                let (add, mult) = self.obj(this)?.line_spacing.unwrap_or((0., 1.));
                return Ok(if name == "getLineSpacingExtra" {
                    add
                } else {
                    mult
                }
                .to_bits());
            }
            (_, "getLineHeight") if view && sig == "()I" => {
                let paint = self.view_paint(this)?;
                let base = self.text_line_height(paint)?;
                return self.line_step(this, base);
            }
            (_, "setHorizontallyScrolling") if view && sig == "(Z)V" => {
                self.view_mut(this)?.horizontal_text = arg(1)? != 0;
                self.invalidate_frame();
            }
            (_, "isHorizontallyScrollable" | "getHorizontallyScrolling")
                if view && sig == "()Z" =>
            {
                return Ok(self.obj(this)?.horizontal_text.into());
            }
            (_, "setSingleLine" | "setLines") if view && matches!(sig, "()V" | "(Z)V" | "(I)V") => {
                let single = sig != "(Z)V" || arg(1)? != 0;
                let count = if name == "setLines" {
                    arg(1)?
                } else if single {
                    1
                } else {
                    i32::MAX as u32
                };
                if single {
                    self.put_instance_field(
                        this,
                        &Member::new("Landroid/view/View;", "MinLines", "I"),
                        count.into(),
                    )?;
                }
                self.put_instance_field(
                    this,
                    &Member::new("Landroid/view/View;", "MaxLines", "I"),
                    count.into(),
                )?;
                if name == "setSingleLine" {
                    self.view_mut(this)?.horizontal_text = single;
                    self.put_instance_field(
                        this,
                        &Member::new("Landroid/widget/TextView;", "singleLine", "Z"),
                        single.into(),
                    )?
                }
                self.invalidate_frame();
            }
            (_, "isSingleLine") if view && sig == "()Z" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new("Landroid/widget/TextView;", "singleLine", "Z"))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (
                _,
                "getBreakStrategy"
                | "setBreakStrategy"
                | "getHyphenationFrequency"
                | "setHyphenationFrequency",
            ) if view && matches!(sig, "()I" | "(I)V") => {
                let key = Member::new("Landroid/widget/TextView;", &name[3..], "I");
                if sig == "()I" {
                    return Ok(self.obj(this)?.fields.get(&key).copied().unwrap_or(0) as u32);
                }
                self.put_instance_field(this, &key, arg(1)?.into())?;
                self.view_mut(this)?.layout_requested = true;
                self.invalidate_frame();
            }
            (_, "getEllipsize") if view && sig == "()Landroid/text/TextUtils$TruncateAt;" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/widget/TextView;",
                        "ellipsize",
                        "Landroid/text/TextUtils$TruncateAt;",
                    ))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (_, "setEllipsize") if view && sig == "(Landroid/text/TextUtils$TruncateAt;)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new(
                        "Landroid/widget/TextView;",
                        "ellipsize",
                        "Landroid/text/TextUtils$TruncateAt;",
                    ),
                    arg(1)?.into(),
                );
            }
            (
                _,
                "setCustomSelectionActionModeCallback" | "setCustomInsertionActionModeCallback",
            ) if view && sig == "(Landroid/view/ActionMode$Callback;)V" => {
                self.put_instance_field(
                    this,
                    &Member::new(
                        "Landroid/widget/TextView;",
                        &name[3..],
                        "Landroid/view/ActionMode$Callback;",
                    ),
                    arg(1)?.into(),
                )?;
            }
            (
                _,
                "getCustomSelectionActionModeCallback" | "getCustomInsertionActionModeCallback",
            ) if view && sig == "()Landroid/view/ActionMode$Callback;" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/widget/TextView;",
                        &name[3..],
                        "Landroid/view/ActionMode$Callback;",
                    ))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (
                "Landroid/text/Selection;",
                "getSelectionStart" | "getSelectionEnd" | "setSelection" | "extendSelection"
                | "selectAll" | "removeSelection",
            ) => return self.selection_api(m, args),
            (
                _,
                "getSelectionStart" | "getSelectionEnd" | "hasSelection" | "setSelection"
                | "selectAll" | "extendSelection",
            ) if view && self.is_type(this, "Landroid/widget/TextView;")? => {
                return self.selection_api(m, args);
            }
            (_, "getHint") if view => return self.string(&self.obj(this)?.hint.clone()),
            (_, "setImeOptions") if view && sig == "(I)V" => self.view_mut(this)?.ime = arg(1)?,
            (_, "getImeOptions") if view && sig == "()I" => return Ok(self.obj(this)?.ime),
            (_, "setPrivateImeOptions") if view && sig == "(Ljava/lang/String;)V" => {
                self.put_instance_field(
                    this,
                    &Member::new(
                        "Landroid/widget/TextView;",
                        "privateImeOptions",
                        "Ljava/lang/String;",
                    ),
                    arg(1)?.into(),
                )?;
            }
            (_, "getPrivateImeOptions") if view && sig == "()Ljava/lang/String;" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/widget/TextView;",
                        "privateImeOptions",
                        "Ljava/lang/String;",
                    ))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (_, "setOnEditorActionListener")
                if view && sig == "(Landroid/widget/TextView$OnEditorActionListener;)V" =>
            {
                self.obj_mut(this)?.listener = arg(1)?
            }
            ("Landroid/widget/ArrayAdapter;", "<init>") if sig.ends_with("ILjava/util/List;)V") => {
                self.obj_mut(this)?.listener = arg(3)?;
                self.obj_mut(this)?.scalar = arg(1)?.into();
            }
            ("Landroid/widget/ArrayAdapter;", "getContext") => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            ("Landroid/widget/ListView;", "getAdapter") => return Ok(self.obj(this)?.adapter),
            (
                "Landroid/widget/BaseAdapter;" | "Landroid/widget/ArrayAdapter;",
                "notifyDataSetChanged",
            ) if sig == "()V" => {
                self.notify_adapter(this);
            }
            ("Landroid/widget/ListView;", "setAdapter") => self.set_adapter(this, arg(1)?)?,
            (
                "Landroid/widget/ListView;",
                "setOnItemClickListener" | "setOnItemLongClickListener",
            ) => self.set_item_listener(this, arg(1)?, name == "setOnItemLongClickListener"),
            ("Landroid/widget/BaseAdapter;", "isEnabled") if sig == "(I)Z" => return Ok(1),
            (_, "onCheckIsTextEditor" | "getInputType")
                if view
                    && ((name == "onCheckIsTextEditor" && sig == "()Z")
                        || (name == "getInputType" && sig == "()I")) =>
            {
                let obj = self.obj(this)?;
                let kind = obj
                    .fields
                    .get(&Member::new("Landroid/view/View;", "InputType", "I"))
                    .copied()
                    .map_or_else(|| u32::from(obj.is_editor()), |x| x as u32);
                return Ok(if name == "getInputType" {
                    kind
                } else {
                    u32::from(kind != 0)
                });
            }
            (_, "getKeyListener") if view && sig == "()Landroid/text/method/KeyListener;" => {
                if let Some(l) = self.obj(this)?.key_listener {
                    return Ok(l);
                }
                if owner != "Landroid/widget/EditText;" {
                    return Ok(0);
                }
                let l = self.named("Landroid/text/method/TextKeyListener;", "")?;
                self.obj_mut(l)?.scalar = self
                    .obj(this)?
                    .fields
                    .get(&Member::new("Landroid/view/View;", "InputType", "I"))
                    .copied()
                    .unwrap_or(1);
                self.view_mut(this)?.key_listener = Some(l);
                return Ok(l);
            }
            ("Landroid/text/method/TextKeyListener;", "getInputType") if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            (_, "setKeyListener") if view && sig == "(Landroid/text/method/KeyListener;)V" => {
                let l = arg(1)?;
                let kind = if l == 0 {
                    0
                } else {
                    self.invoke(
                        &Member::new("Landroid/text/method/KeyListener;", "getInputType", "()I"),
                        &[l],
                        0x72,
                    )?
                };
                self.view_mut(this)?.key_listener = Some(l);
                self.obj_mut(this)?
                    .fields
                    .insert(Member::new("Landroid/view/View;", "InputType", "I"), kind);
            }
            (_, "setRawInputType") if view && sig == "(I)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/view/View;", "InputType", "I"),
                    arg(1)?.into(),
                );
            }
            (
                "Landroid/widget/ListView;",
                "setStackFromBottom" | "setTranscriptMode" | "setSelection",
            ) => (),
            ("Ljava/lang/String;", "trim") => return self.string(self.text(this)?.trim()),
            (
                "Ljava/util/Hashtable;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/Timer;",
                "<init>",
            ) if sig == "()V" => (),
            (strict_mode::MODE | strict_mode::THREAD_BUILDER | strict_mode::VM_BUILDER, _)
                if !matches!(name, "equals" | "hashCode") =>
            {
                return self.strict_mode(m, args);
            }
            (_, "getMainExecutor") if context && sig == "()Ljava/util/concurrent/Executor;" => {
                let key = Member::new("Landroid/content/Context;", name, sig);
                if let Some(&id) = self.statics.get(&key) {
                    return Ok(id as u32);
                }
                let id = self.named("Ljava/util/concurrent/Executor;", "main")?;
                self.statics.insert(key, id.into());
                return Ok(id);
            }
            ("Ljava/util/concurrent/Executor;", "execute")
                if sig == "(Ljava/lang/Runnable;)V"
                    && self.obj(this)?.ty == owner
                    && self.obj(this)?.text == "main" =>
            {
                let task = arg(1)?;
                if task == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少主執行緒工作");
                }
                self.enqueue_main(concurrent::Task::Post(0, task), 0, false)?;
                return Ok(0);
            }
            ("Landroid/os/ResultReceiver;", "<init>") if sig == "(Landroid/os/Handler;)V" => {
                self.obj_mut(this)?.listener = arg(1)?;
                return Ok(0);
            }
            ("Landroid/os/ResultReceiver;", "describeContents") if sig == "()I" => return Ok(0),
            ("Landroid/os/ResultReceiver;", "onReceiveResult")
                if sig == "(ILandroid/os/Bundle;)V" =>
            {
                return Ok(0);
            }
            ("Landroid/os/ResultReceiver;", "send") if sig == "(ILandroid/os/Bundle;)V" => {
                let handler = self.obj(this)?.listener;
                let task = concurrent::Task::ResultReceived(handler, this, arg(1)?, arg(2)?);
                if handler == 0 {
                    self.run_task(task)?;
                } else {
                    self.enqueue_main(task, 0, false)?;
                }
                return Ok(0);
            }
            (_, "getMainLooper") if context && sig == "()Landroid/os/Looper;" => {
                return self.api(
                    &Member::new("Landroid/os/Looper;", "getMainLooper", sig),
                    &[],
                );
            }
            (files::OBSERVER, "<init>" | "startWatching" | "stopWatching") => {
                return self.watch_api(m, args);
            }
            ("Landroid/os/HandlerThread;", _)
                if !matches!(name, "equals" | "hashCode" | "getClass") =>
            {
                return self.handler_thread(m, args);
            }
            (lru_cache::TYPE, _) if !matches!(name, "equals" | "getClass" | "hashCode") => {
                return self.lru_cache(m, args);
            }
            (looper::LOOPER, _) if !matches!(name, "hashCode" | "equals") => {
                return self.looper_api(m, args);
            }
            (looper::HANDLER, "<init>" | "getLooper" | "createAsync") => {
                return self.handler_api(m, args);
            }
            (_, "postOnAnimation" | "postOnAnimationDelayed")
                if view
                    && matches!(
                        (name, sig),
                        ("postOnAnimation", "(Ljava/lang/Runnable;)V")
                            | ("postOnAnimationDelayed", "(Ljava/lang/Runnable;J)V")
                    ) =>
            {
                let delay = if name == "postOnAnimation" {
                    0
                } else {
                    pair(args, 2)? as i64
                };
                self.post_animation(this, arg(1)?, delay)?;
            }
            (_, "postDelayed")
                if (view || owner == "Landroid/os/Handler;")
                    && sig == "(Ljava/lang/Runnable;J)Z" =>
            {
                let task = arg(1)?;
                self.obj(task)?;
                return self.enqueue_main(
                    concurrent::Task::Post(this, task),
                    pair(args, 2)? as i64,
                    false,
                );
            }
            (
                looper::HANDLER,
                "obtainMessage"
                | "postAtTime"
                | "postDelayed"
                | "sendEmptyMessage"
                | "sendEmptyMessageDelayed"
                | "sendEmptyMessageAtTime"
                | "sendMessage"
                | "sendMessageDelayed"
                | "sendMessageAtFrontOfQueue"
                | "sendMessageAtTime",
            )
            | (
                looper::MESSAGE,
                "<init>" | "obtain" | "sendToTarget" | "getCallback" | "getData" | "peekData"
                | "setData" | "setTarget" | "isAsynchronous" | "setAsynchronous",
            ) => return self.message_api(m, args),
            (
                looper::HANDLER,
                "hasMessages"
                | "removeMessages"
                | "removeCallbacksAndMessages"
                | "removeCallbacks"
                | "hasCallbacks",
            ) if matches!(
                (name, sig),
                ("hasMessages", "(I)Z" | "(ILjava/lang/Object;)Z")
                    | ("removeMessages", "(I)V" | "(ILjava/lang/Object;)V")
                    | ("removeCallbacksAndMessages", "(Ljava/lang/Object;)V")
                    | (
                        "removeCallbacks",
                        "(Ljava/lang/Runnable;)V" | "(Ljava/lang/Runnable;Ljava/lang/Object;)V"
                    )
                    | ("hasCallbacks", "(Ljava/lang/Runnable;)Z")
            ) =>
            {
                let first = arg(1)?;
                let second = args.get(2).copied().unwrap_or(0);
                let (what, token, cb) = match name {
                    "removeCallbacksAndMessages" => (None, first, None),
                    "removeCallbacks" | "hasCallbacks" => (None, second, Some(first)),
                    _ => (Some(first), second, None),
                };
                let matches = |t: &concurrent::Task| t.matches_message(this, what, token, cb);
                if let Some(queue) = self.handler_queue(this)? {
                    if name.starts_with("has") {
                        return Ok(queue.tasks.iter().any(|(_, task)| matches(task)).into());
                    }
                    queue.tasks.retain(|(_, task)| !matches(task));
                    return Ok(0);
                }
                if name.starts_with("has") {
                    return Ok(self
                        .pending
                        .iter()
                        .chain(self.delayed.iter().map(|(_, t)| t))
                        .any(matches)
                        .into());
                }
                self.pending.retain(|task| !matches(task));
                self.delayed.retain(|(_, task)| !matches(task));
            }
            ("Landroid/os/Message;", "getTarget") if sig == "()Landroid/os/Handler;" => {
                return Ok(self.obj(this)?.listener);
            }
            ("Landroid/os/Handler;", "dispatchMessage") if sig == "(Landroid/os/Message;)V" => {
                let callback = self.obj(arg(1)?)?.scalar as u32;
                if callback != 0 {
                    self.run_task(concurrent::Task::Post(this, callback))?;
                    return Ok(0);
                }
                let cb = self.obj(this)?.scalar as u32;
                if cb != 0
                    && self.invoke(
                        &Member::new(
                            "Landroid/os/Handler$Callback;",
                            "handleMessage",
                            "(Landroid/os/Message;)Z",
                        ),
                        &[cb, arg(1)?],
                        0x72,
                    )? != 0
                {
                    return Ok(0);
                }
                self.invoke(&Member::new(owner, "handleMessage", sig), args, 0x6e)?;
            }
            ("Landroid/os/Handler;", "handleMessage") if sig == "(Landroid/os/Message;)V" => (),
            (_, "post" | "removeCallbacks" | "postAtFrontOfQueue")
                if (owner == "Landroid/os/Handler;" || view && name != "postAtFrontOfQueue")
                    && matches!(sig, "(Ljava/lang/Runnable;)Z" | "(Ljava/lang/Runnable;)V") =>
            {
                let task = arg(1)?;
                self.obj(task)?;
                if name != "removeCallbacks" {
                    return self.enqueue_main(
                        concurrent::Task::Post(this, task),
                        0,
                        name == "postAtFrontOfQueue",
                    );
                }
                let keep = |t: &concurrent::Task| !matches!(t,concurrent::Task::Post(target,id) if *id==task && *target==this);

                self.pending.retain(keep);
                self.delayed.retain(|(_, t)| keep(t));
                if view {
                    self.cancel_animation(this, task);
                    return Ok(1);
                }
            }
            ("Landroid/os/MessageQueue;", "isIdle") if sig == "()Z" => {
                let now = std::time::Instant::now();
                return Ok(
                    (self.pending.is_empty() && self.delayed.iter().all(|(t, _)| *t > now)).into(),
                );
            }
            ("Landroid/os/MessageQueue;", "addIdleHandler" | "removeIdleHandler") => {
                let h = arg(1)?;
                self.obj(h)?;
                if name == "addIdleHandler" {
                    self.charge(4)?;
                    self.view_mut(this)?.watchers.push(h);
                } else {
                    self.view_mut(this)?.watchers.retain(|&i| i != h);
                }
            }
            (_, "getContentDescription") if view => return Ok(self.obj(this)?.description),
            (_, "setContentDescription") if view => self.view_mut(this)?.description = arg(1)?,
            (_, "setTransitionName" | "getTransitionName")
                if view
                    && matches!(
                        (name, sig),
                        ("setTransitionName", "(Ljava/lang/String;)V")
                            | ("getTransitionName", "()Ljava/lang/String;")
                    ) =>
            {
                let field = Member::new(
                    "Landroid/view/View;",
                    "transitionName",
                    "Ljava/lang/String;",
                );
                if name == "getTransitionName" {
                    return Ok(self.obj(this)?.fields.get(&field).copied().unwrap_or(0) as u32);
                }
                self.put_instance_field(this, &field, arg(1)?.into())?;
            }
            (_, "setOnContextClickListener" | "setOnHoverListener")
                if view
                    && matches!(
                        (name, sig),
                        (
                            "setOnContextClickListener",
                            "(Landroid/view/View$OnContextClickListener;)V"
                        ) | (
                            "setOnHoverListener",
                            "(Landroid/view/View$OnHoverListener;)V"
                        )
                    ) =>
            {
                let listener = arg(1)?;
                let context = name == "setOnContextClickListener";
                let field = Member::new(
                    "Landroid/view/View;",
                    if context {
                        "contextClickListener"
                    } else {
                        "hoverListener"
                    },
                    &sig[1..sig.len() - 2],
                );
                self.put_instance_field(this, &field, listener.into())?;
                if context && listener != 0 {
                    self.put_instance_field(
                        this,
                        &Member::new("Landroid/view/View;", "ContextClickable", "Z"),
                        1,
                    )?;
                }
            }
            (_, "performContextClick") if view && matches!(sig, "()Z" | "(FF)Z") => {
                let ty = "Landroid/view/View$OnContextClickListener;";
                let listener = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/view/View;",
                        "contextClickListener",
                        ty,
                    ))
                    .copied()
                    .unwrap_or(0) as u32;
                if listener == 0 {
                    return Ok(0);
                }
                return Ok(self.invoke(
                    &Member::new(ty, "onContextClick", "(Landroid/view/View;)Z"),
                    &[listener, this],
                    0x72,
                )? as u32);
            }
            (_, "dispatchHoverEvent" | "onHoverEvent")
                if view && sig == "(Landroid/view/MotionEvent;)Z" =>
            {
                let event = arg(1)?;
                let action = self.obj(event)?.scalar as u32 & 255;
                if name == "dispatchHoverEvent" {
                    let ty = "Landroid/view/View$OnHoverListener;";
                    let v = self.obj(this)?;
                    let listener = v
                        .fields
                        .get(&Member::new("Landroid/view/View;", "hoverListener", ty))
                        .copied()
                        .unwrap_or(0) as u32;
                    if !v.disabled
                        && listener != 0
                        && self.invoke(
                            &Member::new(
                                ty,
                                "onHover",
                                "(Landroid/view/View;Landroid/view/MotionEvent;)Z",
                            ),
                            &[listener, this, event],
                            0x72,
                        )? != 0
                    {
                        return Ok(1);
                    }
                    return Ok(self.invoke(
                        &Member::new("Landroid/view/View;", "onHoverEvent", sig),
                        args,
                        0x6e,
                    )? as u32);
                }
                let mut hoverable = false;
                for prop in ["isClickable", "isLongClickable", "isContextClickable"] {
                    hoverable |= self.api(&Member::new(owner, prop, "()Z"), &[this])? != 0;
                }
                if hoverable && !self.obj(this)?.disabled && matches!(action, 9 | 10) {
                    self.api(
                        &Member::new(owner, "setHovered", "(Z)V"),
                        &[this, u32::from(action == 9)],
                    )?;
                }
                return Ok((hoverable && !self.obj(this)?.disabled).into());
            }
            (_, "setOnLongClickListener") if view => self.view_mut(this)?.long_click = arg(1)?,
            (_, "performLongClick") if view && sig == "()Z" => {
                if self.item_event(this, true)? {
                    return Ok(1);
                }
                let listener = self.obj(this)?.long_click;
                if listener == 0 {
                    return Ok(0);
                }
                return Ok(self.invoke(
                    &Member::new(
                        "Landroid/view/View$OnLongClickListener;",
                        "onLongClick",
                        "(Landroid/view/View;)Z",
                    ),
                    &[listener, this],
                    0x72,
                )? as u32);
            }
            (_, "isInTouchMode") if view && sig == "()Z" => return Ok(self.touch_mode as u32),
            (_, "isHardwareAccelerated") if view && sig == "()Z" => return Ok(0),
            (_, "isInEditMode") if view => return Ok(0),
            (_, "isSelected") if view => return Ok(self.obj(this)?.selected as u32),
            (_, "setForceDarkAllowed") if view && sig == "(Z)V" => {
                self.view_mut(this)?.no_force_dark = arg(1)? == 0;
            }
            (_, "isForceDarkAllowed") if view && sig == "()Z" => {
                return Ok((!self.obj(this)?.no_force_dark).into());
            }
            (
                _,
                "saveHierarchyState"
                | "restoreHierarchyState"
                | "dispatchSaveInstanceState"
                | "dispatchRestoreInstanceState"
                | "dispatchFreezeSelfOnly"
                | "dispatchThawSelfOnly",
            ) if view && sig == view_state::SIG => return self.view_hierarchy(this, name, arg(1)?),
            (_, "onSaveInstanceState") if view && sig == "()Landroid/os/Parcelable;" => {
                return self.save_view_state(this);
            }
            (_, "onRestoreInstanceState") if view && sig == "(Landroid/os/Parcelable;)V" => {
                return self.restore_view_state(this, arg(1)?);
            }
            (view_state::ABS | view_state::BASE, "<init>")
                if sig == "(Landroid/os/Parcelable;)V" =>
            {
                let parent = arg(1)?;
                if parent == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少父檢視狀態");
                }
                let value = if parent == self.empty_view_state()? {
                    0
                } else {
                    parent
                };
                self.obj_mut(this)?.listener = value;
            }
            (view_state::ABS | view_state::BASE, "getSuperState")
                if sig == "()Landroid/os/Parcelable;" =>
            {
                return Ok(self.obj(this)?.listener);
            }
            (view_state::ABS | view_state::BASE, "describeContents") if sig == "()I" => {
                return Ok(0);
            }
            (_, "getFreezesText") if view && sig == "()Z" => {
                return Ok(if self.is_type(this, "Landroid/widget/EditText;")? {
                    1
                } else {
                    self.obj(this)?
                        .fields
                        .get(&Member::new("Landroid/view/View;", "FreezesText", "Z"))
                        .copied()
                        .unwrap_or(0) as u32
                });
            }
            (_, "setSaveFromParentEnabled" | "setSaveEnabled" | "setFreezesText")
                if view && sig == "(Z)V" =>
            {
                self.put_instance_field(
                    this,
                    &Member::new("Landroid/view/View;", &name[3..], "Z"),
                    arg(1)?.into(),
                )?;
            }
            (_, "isSaveFromParentEnabled" | "isSaveEnabled") if view && sig == "()Z" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new("Landroid/view/View;", &name[2..], "Z"))
                    .copied()
                    .unwrap_or(1) as u32);
            }
            (_, "setWillNotDraw") if view => self.view_mut(this)?.no_draw = arg(1)? != 0,
            (_, "isShowingLayoutBounds") if view && sig == "()Z" => {
                // 桌面目前沒有啟用 Android 開發者的版面邊界疊圖。
                return Ok(0);
            }
            (_, "willNotDraw") if view => return Ok(self.obj(this)?.no_draw as u32),
            (accessibility::ACTION, _) => return self.accessibility_action(m, args),
            (_, "setAccessibilityLiveRegion") if view && sig == "(I)V" => {
                self.view_mut(this)?.live_region = arg(1)? & 3
            }
            (_, "getAccessibilityLiveRegion") if view && sig == "()I" => {
                return Ok(self.obj(this)?.live_region);
            }
            (_, "setAccessibilityPaneTitle") if view && sig == "(Ljava/lang/CharSequence;)V" => {
                self.view_mut(this)?.pane_title = arg(1)?
            }
            (_, "getAccessibilityPaneTitle") if view && sig == "()Ljava/lang/CharSequence;" => {
                return Ok(self.obj(this)?.pane_title);
            }
            (_, "setAccessibilityHeading") if view && sig == "(Z)V" => {
                self.view_mut(this)?.heading = arg(1)? != 0
            }
            (_, "isAccessibilityHeading") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.heading.into());
            }
            (_, "setScreenReaderFocusable") if view && sig == "(Z)V" => {
                self.view_mut(this)?.screen_reader_focusable = arg(1)? != 0
            }
            (_, "isScreenReaderFocusable") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.screen_reader_focusable.into());
            }
            (_, "setAccessibilityTraversalBefore") if view && sig == "(I)V" => {
                self.view_mut(this)?.traversal_before = Some(arg(1)?)
            }
            (_, "getAccessibilityTraversalBefore") if view && sig == "()I" => {
                return Ok(self.obj(this)?.traversal_before.unwrap_or(u32::MAX));
            }
            (_, "setAccessibilityTraversalAfter") if view && sig == "(I)V" => {
                self.view_mut(this)?.traversal_after = Some(arg(1)?)
            }
            (_, "getAccessibilityTraversalAfter") if view && sig == "()I" => {
                return Ok(self.obj(this)?.traversal_after.unwrap_or(u32::MAX));
            }
            (_, "setLabelFor") if view && sig == "(I)V" => {
                self.view_mut(this)?.label_for = Some(arg(1)?)
            }
            (_, "getLabelFor") if view && sig == "()I" => {
                return Ok(self.obj(this)?.label_for.unwrap_or(u32::MAX));
            }
            (_, "isAccessibilityFocused") if view && sig == "()Z" => return Ok(0),
            // 此工作階段沒有啟用無障礙服務，不送出系統事件。
            (_, "announceForAccessibility") if view && sig == "(Ljava/lang/CharSequence;)V" => {
                return Ok(0);
            }
            (_, "sendAccessibilityEvent") if view && sig == "(I)V" => return Ok(0),
            (_, "sendAccessibilityEventUnchecked")
                if view && sig == "(Landroid/view/accessibility/AccessibilityEvent;)V" =>
            {
                return Ok(0);
            }
            (_, "setImportantForAccessibility") if view => {
                self.view_mut(this)?.accessibility = arg(1)?
            }
            (_, "getImportantForAccessibility") if view => {
                return Ok(self.obj(this)?.accessibility);
            }
            (_, "getWindowToken" | "getApplicationWindowToken")
                if view && sig == "()Landroid/os/IBinder;" =>
            {
                if !self.obj(this)?.attached {
                    return Ok(0);
                }
                // 同一視窗內的控制項共用本機身分，沒有跨程序 Binder 服務。
                if self.window_token == 0 {
                    self.window_token = self.named("Landroid/os/Binder;", "")?;
                }
                return Ok(self.window_token);
            }
            (_, "getHandler") if view && sig == "()Landroid/os/Handler;" => {
                if !self.obj(this)?.attached {
                    return Ok(0);
                }
                if self.window_handler == 0 {
                    self.window_handler = self.named("Landroid/os/Handler;", "")?;
                }
                return Ok(self.window_handler);
            }
            (_, "isShown") if view && sig == "()Z" => {
                let mut current = this;
                for _ in 0..128 {
                    let node = self.obj(current)?;
                    if !node.attached || node.hidden {
                        return Ok(0);
                    }
                    let parent = self.view_parent(current);
                    if parent == 0 {
                        return Ok(1);
                    }
                    current = parent;
                }
                bail!("檢查可見性時檢視階層過深")
            }
            (_, "getWindowVisibility") if view && sig == "()I" => {
                return Ok(if self.obj(this)?.attached { 0 } else { 8 });
            }
            (_, "isAttachedToWindow") if view => return Ok(self.obj(this)?.attached as u32),
            (_, "addOnLayoutChangeListener" | "removeOnLayoutChangeListener")
                if view && sig == "(Landroid/view/View$OnLayoutChangeListener;)V" =>
            {
                let listener = arg(1)?;
                self.obj(listener)?;
                let present = self
                    .obj(this)?
                    .layout_listeners
                    .iter()
                    .position(|&v| v == listener);
                if name.starts_with("add") && present.is_none() {
                    self.charge(4)?;
                    self.view_mut(this)?.layout_listeners.push(listener);
                } else if name.starts_with("remove")
                    && let Some(index) = present
                {
                    self.view_mut(this)?.layout_listeners.remove(index);
                }
            }
            (_, "verifyDrawable") if view && sig == "(Landroid/graphics/drawable/Drawable;)Z" => {
                let d = arg(1)?;
                let v = self.obj(this)?;
                return Ok(
                    (d != 0 && [v.backdrop, v.foreground, v.image_object].contains(&d)).into(),
                );
            }
            (
                shapes::INSET
                | shapes::WRAPPER
                | layer_drawable::TY
                | "Landroid/graphics/drawable/RippleDrawable;"
                | "Landroid/graphics/drawable/StateListDrawable;",
                "invalidateDrawable" | "scheduleDrawable" | "unscheduleDrawable",
            ) => {
                let (target, proto) = match name {
                    "scheduleDrawable" => ("scheduleSelf", "(Ljava/lang/Runnable;J)V"),
                    "unscheduleDrawable" => ("unscheduleSelf", "(Ljava/lang/Runnable;)V"),
                    _ => ("invalidateSelf", "()V"),
                };
                self.obj(arg(1)?)?;
                let mut forwarded = vec![this];
                forwarded.extend_from_slice(&args[2..]);
                return Ok(self.invoke(
                    &Member::new("Landroid/graphics/drawable/Drawable;", target, proto),
                    &forwarded,
                    0x6e,
                )? as u32);
            }
            (_, "unscheduleDrawable")
                if view
                    && matches!(
                        sig,
                        "(Landroid/graphics/drawable/Drawable;)V"
                            | "(Landroid/graphics/drawable/Drawable;Ljava/lang/Runnable;)V"
                    ) =>
            {
                self.cancel_drawable(this, arg(1)?, args.get(2).copied());
            }
            (_, "scheduleDrawable")
                if view
                    && sig == "(Landroid/graphics/drawable/Drawable;Ljava/lang/Runnable;J)V" =>
            {
                let d = arg(1)?;
                if d != 0
                    && self.invoke(
                        &Member::new(
                            "Landroid/view/View;",
                            "verifyDrawable",
                            "(Landroid/graphics/drawable/Drawable;)Z",
                        ),
                        &[this, d],
                        0x6e,
                    )? != 0
                {
                    let now = self.api_wide(
                        &Member::new("Landroid/os/SystemClock;", "uptimeMillis", "()J"),
                        &[],
                    )? as i64;
                    let delay = (pair(args, 3)? as i64).saturating_sub(now);
                    self.schedule_view_task(this, arg(2)?, delay, d)?;
                }
            }
            (_, "invalidateDrawable")
                if view && sig == "(Landroid/graphics/drawable/Drawable;)V" =>
            {
                self.obj(arg(1)?)?;
                self.invalidate_frame();
            }
            (_, "addOnAttachStateChangeListener" | "removeOnAttachStateChangeListener") if view => {
                let id = arg(1)?;
                self.obj(id)?;
                if name.starts_with("add") {
                    self.charge(4)?;
                    self.view_mut(this)?.attach_listeners.push(id);
                } else if let Some(i) = self
                    .obj(this)?
                    .attach_listeners
                    .iter()
                    .position(|&v| v == id)
                {
                    self.view_mut(this)?.attach_listeners.remove(i);
                }
            }
            // 基底 View 的回呼不覆寫 visibility。通知可能來自任一祖先，
            // 此時子檢視仍應保有本身的可見性設定。
            (_, "onVisibilityChanged") if view && sig == "(Landroid/view/View;I)V" => (),
            (_, "onWindowVisibilityChanged") if view && sig == "(I)V" => (),
            (_, "onVisibilityAggregated") if view && sig == "(Z)V" => (),
            (_, "onFinishInflate" | "onAttachedToWindow" | "onDetachedFromWindow")
                if view && sig == "()V" =>
            {
                ()
            }
            (_, "getContext") if view => return Ok(self.activity),
            (_, "getViewTreeObserver") if view && sig == "()Landroid/view/ViewTreeObserver;" => {
                return self.tree_observer(this);
            }
            ("Landroid/view/ViewTreeObserver;", _) => return self.observer_call(m, args),
            (configuration::LOCALE | configuration::LIST, _)
            | ("Landroid/text/TextUtils;", "getLayoutDirectionFromLocale")
            | (configuration::TY, "getLocales" | "setLocale" | "setLayoutDirection") => {
                return self.locale_call(m, args);
            }
            (configuration::TY, "hashCode") if sig == "()I" => {
                return self.configuration_hash(this);
            }
            (configuration::TY, "equals")
                if matches!(
                    sig,
                    "(Ljava/lang/Object;)Z" | "(Landroid/content/res/Configuration;)Z"
                ) =>
            {
                let other = arg(1)?;
                if this == other {
                    return Ok(1);
                }
                if other == 0 || !self.is_type(other, configuration::TY)? {
                    return Ok(0);
                }
                let (a, b) = (&self.obj(this)?.fields, &self.obj(other)?.fields);
                return Ok(a
                    .keys()
                    .chain(b.keys())
                    .filter(|k| k.owner == configuration::TY)
                    .all(|k| {
                        let x = a.get(k).copied().unwrap_or_default();
                        let y = b.get(k).copied().unwrap_or_default();
                        x == y || k.sig == configuration::LOCALE && self.equal(x as u32, y as u32)
                    })
                    .into());
            }
            // Camera、Camera2 與錄影設定共用空的裝置清單。不存取主機鏡頭。
            ("Landroid/hardware/Camera;", "getNumberOfCameras") if sig == "()I" => return Ok(0),
            ("Landroid/hardware/Camera;", "open") if sig == "()Landroid/hardware/Camera;" => {
                return Ok(0);
            }
            ("Landroid/hardware/Camera;", "open") if sig == "(I)Landroid/hardware/Camera;" => {
                return self.exception("Ljava/lang/RuntimeException;", "沒有指定的相機");
            }
            ("Landroid/hardware/Camera;", "getCameraInfo")
                if sig == "(ILandroid/hardware/Camera$CameraInfo;)V" =>
            {
                return self.exception("Ljava/lang/RuntimeException;", "沒有指定的相機");
            }
            ("Landroid/media/CamcorderProfile;", "hasProfile")
                if matches!(sig, "(I)Z" | "(II)Z") =>
            {
                return Ok(0);
            }
            (
                "Landroid/hardware/Camera$CameraInfo;"
                | "Landroid/hardware/camera2/CameraDevice$StateCallback;"
                | "Landroid/hardware/camera2/CameraManager$AvailabilityCallback;",
                "<init>",
            ) if sig == "()V" => {
                self.obj(this)?;
            }
            (services::CAMERAS, "getCameraIdList") if sig == "()[Ljava/lang/String;" => {
                return self.array("[Ljava/lang/String;", 0);
            }
            (services::CAMERAS, "getCameraCharacteristics" | "openCamera")
                if sig.starts_with("(Ljava/lang/String;") =>
            {
                return self.exception("Ljava/lang/IllegalArgumentException;", "沒有指定的相機");
            }
            (services::CAMERAS, "registerAvailabilityCallback") => {
                let (listener, target) = match sig {
                    "(Landroid/hardware/camera2/CameraManager$AvailabilityCallback;Landroid/os/Handler;)V" => {
                        (arg(1)?, arg(2)?)
                    }
                    "(Ljava/util/concurrent/Executor;Landroid/hardware/camera2/CameraManager$AvailabilityCallback;)V"
                        if arg(1)? != 0 =>
                    {
                        (arg(2)?, arg(1)?)
                    }
                    _ => {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "需要相機回呼的執行器",
                        );
                    }
                };
                if listener == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少相機回呼");
                }
                self.services.camera_callbacks.insert(listener, target);
            }
            (services::CAMERAS, "unregisterAvailabilityCallback")
                if sig == "(Landroid/hardware/camera2/CameraManager$AvailabilityCallback;)V" =>
            {
                self.services.camera_callbacks.remove(&arg(1)?);
            }
            (
                media_codec::CODEC
                | media_codec::LIST
                | media_codec::INFO
                | media_codec::CAPS
                | media_codec::VIDEO
                | media_codec::AUDIO,
                _,
            ) => return self.media_codec(m, args),
            // 桌面尚未向工作階段提供實體感應器。
            ("Landroid/view/OrientationEventListener;", "<init>")
                if matches!(
                    sig,
                    "(Landroid/content/Context;)V" | "(Landroid/content/Context;I)V"
                ) =>
            {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少感應器上下文");
                }
                self.obj(arg(1)?)?;
                self.obj_mut(this)?.scalar = u64::from(args.get(2).copied().unwrap_or(3));
            }
            ("Landroid/view/OrientationEventListener;", "canDetectOrientation") if sig == "()Z" => {
                return Ok(0);
            }
            ("Landroid/view/OrientationEventListener;", "enable" | "disable") if sig == "()V" => {
                return Ok(0);
            }
            (
                "Landroid/hardware/SensorManager;",
                "requestTriggerSensor" | "cancelTriggerSensor",
            ) if sig == "(Landroid/hardware/TriggerEventListener;Landroid/hardware/Sensor;)Z" => {
                if (arg(1)? == 0 || arg(2)? == 0) && name == "requestTriggerSensor" {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少觸發監聽器");
                }
                return Ok(0);
            }
            ("Landroid/hardware/SensorManager;", "getAltitude") if sig == "(FF)F" => {
                // Android CTS 的氣壓高度公式。只取呼叫端傳入的氣壓，不存取主機定位。
                let ratio = f32::from_bits(arg(1)?) / f32::from_bits(this);
                let power = f64::from(ratio).powf(f64::from(1.0_f32 / 5.255)) as f32;
                return Ok((44330.0_f32 * (1.0 - power)).to_bits());
            }
            ("Landroid/hardware/SensorManager;", "getDefaultSensor")
                if matches!(
                    sig,
                    "(I)Landroid/hardware/Sensor;" | "(IZ)Landroid/hardware/Sensor;"
                ) =>
            {
                return Ok(0);
            }
            ("Landroid/hardware/SensorManager;", "getSensorList")
                if sig == "(I)Ljava/util/List;" =>
            {
                return Ok(self.static_field(&Member::new(
                    "Ljava/util/Collections;",
                    "EMPTY_LIST",
                    "Ljava/util/List;",
                ))? as u32);
            }
            ("Landroid/hardware/SensorManager;", "registerListener")
                if sig.starts_with(
                    "(Landroid/hardware/SensorEventListener;Landroid/hardware/Sensor;",
                ) && sig.ends_with(")Z")
                    && arg(2)? == 0 =>
            {
                return Ok(0);
            }
            ("Landroid/hardware/SensorManager;", "unregisterListener")
                if matches!(
                    sig,
                    "(Landroid/hardware/SensorEventListener;)V"
                        | "(Landroid/hardware/SensorEventListener;Landroid/hardware/Sensor;)V"
                ) =>
            {
                return Ok(0);
            }
            (configuration::TY, "updateFrom" | "diff")
                if sig == "(Landroid/content/res/Configuration;)I" =>
            {
                return self.configuration_changes(this, arg(1)?, name == "updateFrom");
            }
            (
                configuration::TY,
                "isScreenWideColorGamut" | "isScreenHdr" | "isScreenRound" | "isNightModeActive",
            ) if sig == "()Z" => {
                let (field, mask, want) = match name {
                    "isScreenWideColorGamut" => ("colorMode", 3, 2),
                    "isScreenHdr" => ("colorMode", 12, 8),
                    "isScreenRound" => ("screenLayout", 0x300, 0x200),
                    _ => ("uiMode", 0x30, 0x20),
                };
                let value = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, field, "I"))
                    .copied()
                    .unwrap_or(0);
                return Ok((value & mask == want).into());
            }
            (configuration::TY, "isLayoutSizeAtLeast") if sig == "(I)Z" => {
                let size = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, "screenLayout", "I"))
                    .copied()
                    .unwrap_or(0) as u32
                    & 15;
                return Ok((size != 0 && size as i32 >= arg(1)? as i32).into());
            }
            ("Landroid/content/res/Configuration;", "getLayoutDirection") if sig == "()I" => {
                let flags = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, "screenLayout", "I"))
                    .copied()
                    .unwrap_or(0);
                return Ok((flags & 0xc0 == 0x80) as u32);
            }
            ("Landroid/content/res/Configuration;", "<init>" | "setToDefaults") if sig == "()V" => {
                let dst = &mut self.obj_mut(this)?.fields;
                dst.retain(|k, _| k.owner != owner);
                dst.insert(
                    Member::new(owner, "fontScale", "F"),
                    u64::from(1f32.to_bits()),
                );
                dst.insert(Member::new(owner, "mnc", "I"), 0);
                dst.insert(
                    Member::new(owner, "fontWeightAdjustment", "I"),
                    i32::MAX as u64,
                );
            }
            ("Landroid/content/res/Configuration;", "<init>" | "setTo")
                if sig == "(Landroid/content/res/Configuration;)V" =>
            {
                let other = arg(1)?;
                if other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "Configuration");
                }
                ensure!(self.is_type(other, owner)?, "Configuration 來源型別錯誤");
                let fields = self
                    .obj(other)?
                    .fields
                    .iter()
                    .filter(|(k, _)| k.owner == owner)
                    .map(|(k, &v)| (k.clone(), v))
                    .collect::<HashMap<_, _>>();
                self.charge(fields.len() * 144)?;
                let dst = &mut self.obj_mut(this)?.fields;
                dst.retain(|k, _| k.owner != owner);
                dst.extend(fields);
            }
            (
                "Landroid/content/res/Resources;",
                "getResourceEntryName"
                | "getResourceName"
                | "getResourcePackageName"
                | "getResourceTypeName",
            ) if sig == "(I)Ljava/lang/String;" => return self.resource_name(name, arg(1)?),
            ("Landroid/content/res/Resources;", "getIdentifier")
                if sig == "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I" =>
            {
                return self.resource_id(arg(1)?, arg(2)?, arg(3)?);
            }
            ("Landroid/content/res/Resources;", "getConfiguration")
                if sig == "()Landroid/content/res/Configuration;" =>
            {
                let existing = self.obj(this)?.listener;
                if existing != 0 {
                    return Ok(existing);
                }
                let ty = "Landroid/content/res/Configuration;";
                let id = self.named(ty, "")?;
                self.obj_mut(this)?.listener = id;
                self.charge(14 * 144)?;
                let locale = self.default_locale()?;
                for (field, kind, value) in [
                    ("fontScale", "F", 1f32.to_bits()),
                    ("locale", "Ljava/util/Locale;", locale),
                    ("fontWeightAdjustment", "I", i32::MAX as u32),
                    ("densityDpi", "I", 160),
                    ("screenWidthDp", "I", self.width),
                    ("screenHeightDp", "I", self.height),
                    ("smallestScreenWidthDp", "I", self.width.min(self.height)),
                    (
                        "orientation",
                        "I",
                        if self.width > self.height { 2 } else { 1 },
                    ),
                    ("uiMode", "I", services::UI_MODE),
                    (
                        "screenLayout",
                        "I",
                        0x100
                            | (0x40 << configuration::locale_direction(&self.locale.java))
                            | 0x20
                            | 2,
                    ),
                    ("colorMode", "I", 0x04 | 0x01),
                    ("touchscreen", "I", 3),
                    ("keyboard", "I", 2),
                    ("keyboardHidden", "I", 1),
                    ("navigation", "I", 1),
                ] {
                    self.obj_mut(id)?
                        .fields
                        .insert(Member::new(ty, field, kind), value.into());
                }
                return Ok(id);
            }
            (_, "getWindowManager")
                if (activity || owner == "Landroid/view/Window;")
                    && sig == "()Landroid/view/WindowManager;" =>
            {
                let key = self.intern("window", None)?;
                return self.service(this, key, false);
            }
            (services::WINDOW, "getDefaultDisplay") if sig == "()Landroid/view/Display;" => {
                return self.default_screen();
            }
            (services::WINDOW, "isCrossWindowBlurEnabled") if sig == "()Z" => return Ok(0),
            (services::DISPLAYS, "getStableDisplaySize") if sig == "()Landroid/graphics/Point;" => {
                let point = self.named("Landroid/graphics/Point;", "")?;
                self.api(
                    &Member::new("Landroid/graphics/Point;", "set", "(II)V"),
                    &[point, self.width, self.height],
                )?;
                return Ok(point);
            }
            (services::DISPLAYS, "getDisplay") if sig == "(I)Landroid/view/Display;" => {
                return if arg(1)? == 0 {
                    self.default_screen()
                } else {
                    Ok(0)
                };
            }
            (services::DISPLAYS, "getDisplays")
                if matches!(
                    sig,
                    "()[Landroid/view/Display;" | "(Ljava/lang/String;)[Landroid/view/Display;"
                ) =>
            {
                let default = args.get(1).is_none_or(|&category| category == 0);
                let list = self.array("[Landroid/view/Display;", usize::from(default))?;
                if default {
                    self.obj_mut(list)?.items[0] = self.default_screen()?
                }
                return Ok(list);
            }
            (services::DISPLAYS, "registerDisplayListener" | "unregisterDisplayListener")
                if types::methods(owner).any(|(n, s, _)| n == name && s == sig) =>
            {
                let listener = arg(1)?;
                if listener == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少顯示器監聽器");
                }
                if name.starts_with("unregister") {
                    self.obj_mut(this)?.items.retain(|&v| v != listener)
                } else if !self.obj(this)?.items.contains(&listener) {
                    self.charge(4)?;
                    self.obj_mut(this)?.items.push(listener)
                }
                return Ok(0);
            }
            ("Landroid/view/Display;", "getMode" | "getSupportedModes") if args.len() == 1 => {
                let mode = self.screen_mode()?;
                if name == "getMode" {
                    return Ok(mode);
                }
                let list = self.array("[Landroid/view/Display$Mode;", 1)?;
                self.obj_mut(list)?.items[0] = mode;
                return Ok(list);
            }
            ("Landroid/view/Display$Mode;", "getPhysicalWidth") => return Ok(self.width),
            ("Landroid/view/Display$Mode;", "getPhysicalHeight") => return Ok(self.height),
            ("Landroid/view/Display$Mode;", "getModeId") => return Ok(1),
            ("Landroid/view/Display$Mode;", "getRefreshRate") => return Ok(60f32.to_bits()),
            ("Landroid/view/Display$Mode;", "getAlternativeRefreshRates") => {
                return self.array("[F", 0);
            }
            ("Landroid/view/Display;", "getHdrCapabilities") => {
                return self.named("Landroid/view/Display$HdrCapabilities;", "");
            }
            ("Landroid/view/Display$HdrCapabilities;", "getSupportedHdrTypes") => {
                return self.array("[I", 0);
            }
            (
                "Landroid/view/Display$HdrCapabilities;",
                "getDesiredMaxLuminance"
                | "getDesiredMinLuminance"
                | "getDesiredMaxAverageLuminance",
            ) => return Ok((-1f32).to_bits()),
            ("Landroid/view/Display;", "getRectSize") if sig == "(Landroid/graphics/Rect;)V" => {
                return self.rect_api(
                    &Member::new(graphics::RECT, "set", "(IIII)V"),
                    &[arg(1)?, 0, 0, self.width, self.height],
                );
            }
            ("Landroid/view/Display;", "getCurrentSizeRange")
                if sig == "(Landroid/graphics/Point;Landroid/graphics/Point;)V" =>
            {
                for &point in &args[1..] {
                    self.api(
                        &Member::new("Landroid/graphics/Point;", "set", "(II)V"),
                        &[point, self.width, self.height],
                    )?;
                }
                return Ok(0);
            }
            (_, "getDisplay") if (view || context) && sig == "()Landroid/view/Display;" => {
                if view && !self.obj(this)?.attached {
                    return Ok(0);
                }
                return self.default_screen();
            }
            (
                "Landroid/view/Display;",
                "getRotation" | "getOrientation" | "getDisplayId" | "getFlags",
            ) if sig == "()I" => return Ok(0),
            ("Landroid/view/Display;", "getWidth") if sig == "()I" => return Ok(self.width),
            ("Landroid/view/Display;", "getHeight") if sig == "()I" => return Ok(self.height),
            ("Landroid/view/Display;", "getRefreshRate") if sig == "()F" => {
                return Ok(60f32.to_bits());
            }
            ("Landroid/view/Display;", "isValid") if sig == "()Z" => return Ok(1),
            ("Landroid/view/Display;", "isHdr" | "isWideColorGamut") if sig == "()Z" => {
                return Ok(0);
            }
            ("Landroid/view/Display;", "getName") if sig == "()Ljava/lang/String;" => {
                return self.string("AgenticOS");
            }
            ("Landroid/view/Display;", "getState") if sig == "()I" => return Ok(2),
            // 桌面輸出是完整矩形，不另裁切圓角。
            ("Landroid/view/Display;", "getRoundedCorner")
                if sig == "(I)Landroid/view/RoundedCorner;" =>
            {
                return Ok(0);
            }
            ("Landroid/view/Display;", "getCutout") if sig == "()Landroid/view/DisplayCutout;" => {
                return Ok(0);
            }
            ("Landroid/view/Display;", "getRealSize" | "getSize")
                if sig == "(Landroid/graphics/Point;)V" =>
            {
                return self.api(
                    &Member::new("Landroid/graphics/Point;", "set", "(II)V"),
                    &[arg(1)?, self.width, self.height],
                );
            }
            ("Landroid/content/res/Resources;", "getDisplayMetrics")
                if sig == "()Landroid/util/DisplayMetrics;" =>
            {
                return self.resource_metrics(this, None);
            }
            ("Landroid/content/res/Resources;", "updateConfiguration")
                if sig == "(Landroid/content/res/Configuration;Landroid/util/DisplayMetrics;)V" =>
            {
                self.resource_metrics(this, Some((arg(1)?, arg(2)?)))?;
                return Ok(0);
            }
            ("Landroid/view/Display;", "getMetrics" | "getRealMetrics") => {
                self.display_metrics(arg(1)?, None)?
            }
            ("Landroid/util/DisplayMetrics;", "<init>" | "setToDefaults") if sig == "()V" => {
                self.display_metrics(this, None)?
            }
            ("Landroid/util/DisplayMetrics;", "setTo")
                if sig == "(Landroid/util/DisplayMetrics;)V" =>
            {
                self.display_metrics(this, Some(arg(1)?))?
            }
            (
                "Landroid/content/res/Resources;",
                "getDimensionPixelSize" | "getDimensionPixelOffset" | "getDimension",
            ) if matches!(sig, "(I)I" | "(I)F") => {
                let metrics = self.resource_metrics(this, None)?;
                return Self::scaled_dimension(
                    &self.resource(arg(1)?)?,
                    name,
                    self.metric_scales(metrics)?,
                );
            }
            ("Landroid/content/res/Resources;", "getFraction") if sig == "(III)F" => {
                let value = self.resource(arg(1)?)?;
                if value.kind != 6 {
                    return self.exception(
                        "Landroid/content/res/Resources$NotFoundException;",
                        "資源不是比例值",
                    );
                }
                return Ok(Self::fraction_value(
                    value.data,
                    arg(2)? as i32 as f32,
                    arg(3)? as i32 as f32,
                ));
            }
            ("Landroid/util/TypedValue;", "getFloat" | "getComplexUnit")
                if matches!(sig, "()F" | "()I") =>
            {
                let raw = self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, "data", "I"))
                    .copied()
                    .unwrap_or(0) as u32;
                return Ok(if name == "getFloat" { raw } else { raw & 15 });
            }
            ("Landroid/util/TypedValue;", "setTo") if sig == "(Landroid/util/TypedValue;)V" => {
                let src = arg(1)?;
                if src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少型別值");
                }
                for (n, s, _) in types::fields(owner).filter(|(_, _, flags)| flags & 8 == 0) {
                    let key = Member::new(owner, n, s);
                    let value = self.obj(src)?.fields.get(&key).copied().unwrap_or_default();
                    self.put_instance_field(this, &key, value)?;
                }
            }
            (
                "Landroid/util/TypedValue;",
                "getDimension"
                | "complexToDimension"
                | "complexToDimensionPixelSize"
                | "complexToDimensionPixelOffset",
            ) if matches!(
                sig,
                "(Landroid/util/DisplayMetrics;)F"
                    | "(ILandroid/util/DisplayMetrics;)F"
                    | "(ILandroid/util/DisplayMetrics;)I"
            ) =>
            {
                let data = if name == "getDimension" {
                    self.obj(this)?
                        .fields
                        .get(&Member::new(owner, "data", "I"))
                        .copied()
                        .unwrap_or(0) as u32
                } else {
                    this
                };
                let op = match name {
                    "complexToDimensionPixelSize" => "getDimensionPixelSize",
                    "complexToDimensionPixelOffset" => "getDimensionPixelOffset",
                    _ => "getDimension",
                };
                return Self::scaled_dimension(
                    &xml::Attr {
                        kind: 5,
                        data,
                        text: None,
                    },
                    op,
                    self.metric_scales(arg(1)?)?,
                );
            }
            ("Landroid/util/TypedValue;", "coerceToString")
                if matches!(sig, "()Ljava/lang/CharSequence;" | "(II)Ljava/lang/String;") =>
            {
                let (kind, data) = if sig.starts_with("(II") {
                    (this, arg(1)?)
                } else {
                    let obj = self.obj(this)?;
                    let get = |n: &str, s: &str| {
                        obj.fields
                            .get(&Member::new(owner, n, s))
                            .copied()
                            .unwrap_or(0) as u32
                    };
                    let kind = get("type", "I");
                    if kind == 3 {
                        return Ok(get("string", "Ljava/lang/CharSequence;"));
                    }
                    (kind, get("data", "I"))
                };
                let text = match kind {
                    1 => format!("@{}", data as i32),
                    2 => format!("?{}", data as i32),
                    4 => decimal_text(f32::from_bits(data)),
                    5 => format!(
                        "{}{}",
                        decimal_text(Self::complex_scalar(data)),
                        ["px", "dip", "sp", "pt", "in", "mm"]
                            .get((data & 15) as usize)
                            .context("無效尺寸")?
                    ),
                    6 => format!(
                        "{}{}",
                        decimal_text(100. * Self::complex_scalar(data)),
                        if data & 15 == 1 { "%p" } else { "%" }
                    ),
                    17 => format!("0x{data:x}"),
                    18 => (data != 0).to_string(),
                    28..=31 => format!("#{data:x}"),
                    16..=27 => (data as i32).to_string(),
                    _ => return Ok(0),
                };
                return self.string(&text);
            }
            ("Landroid/util/TypedValue;", "complexToFloat") if sig == "(I)F" => {
                return Ok(Self::complex_scalar(this).to_bits());
            }
            ("Landroid/util/TypedValue;", "complexToFraction" | "getFraction")
                if matches!(sig, "(IFF)F" | "(FF)F") =>
            {
                let data = if name == "complexToFraction" {
                    this
                } else {
                    self.obj(this)?
                        .fields
                        .get(&Member::new(owner, "data", "I"))
                        .copied()
                        .unwrap_or_default() as u32
                };
                return Ok(Self::fraction_value(
                    data,
                    f32::from_bits(arg(1)?),
                    f32::from_bits(arg(2)?),
                ));
            }
            ("Landroid/util/TypedValue;", "applyDimension")
                if sig == "(IFLandroid/util/DisplayMetrics;)F" =>
            {
                let [density, scaled, xdpi] = self.metric_scales(arg(2)?)?;
                let factor = match this {
                    0 => 1.,
                    1 => density,
                    2 => scaled,
                    3 => xdpi / 72.,
                    4 => xdpi,
                    5 => xdpi / 25.4,
                    _ => return Ok(0),
                };
                return Ok((factor * f32::from_bits(arg(1)?)).to_bits());
            }
            ("Ljava/lang/Float;", "parseFloat") if sig == "(Ljava/lang/String;)F" => {
                return self.parse_floating(this, false).map(|v| v as u32);
            }
            ("Ljava/lang/Float;" | "Ljava/lang/Double;", "valueOf" | "<init>")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)V"
                        | "(Ljava/lang/String;)Ljava/lang/Float;"
                        | "(Ljava/lang/String;)Ljava/lang/Double;"
                ) =>
            {
                let init = name == "<init>";
                let wide = owner == "Ljava/lang/Double;";
                let v = self.parse_floating(arg(usize::from(init))?, wide)?;
                let text = if wide {
                    decimal_text(f64::from_bits(v))
                } else {
                    decimal_text(f32::from_bits(v as u32))
                };
                let id = if init {
                    self.charge(text.len())?;
                    self.obj_mut(this)?.text = text;
                    this
                } else {
                    self.named(owner, &text)?
                };
                self.obj_mut(id)?.scalar = v;
                return Ok(if init { 0 } else { id });
            }
            ("Ljava/lang/Double;" | "Ljava/lang/Long;", "valueOf" | "<init>")
                if matches!(
                    (owner, sig),
                    ("Ljava/lang/Long;", "(J)V" | "(J)Ljava/lang/Long;")
                        | ("Ljava/lang/Double;", "(D)V" | "(D)Ljava/lang/Double;")
                ) =>
            {
                let init = name == "<init>";
                let value = pair(args, usize::from(init))?;
                let cached =
                    !init && owner == "Ljava/lang/Long;" && i8::try_from(value as i64).is_ok();
                if cached && let Some(&id) = self.boxed_integers.get(&(b'J', value as u32)) {
                    return Ok(id);
                }
                let text = if owner == "Ljava/lang/Long;" {
                    (value as i64).to_string()
                } else {
                    decimal_text(f64::from_bits(value))
                };
                if cached {
                    let id = self.named(owner, &text)?;
                    self.obj_mut(id)?.scalar = value;
                    self.charge(24)?;
                    self.boxed_integers.insert((b'J', value as u32), id);
                    return Ok(id);
                }
                let id = if init {
                    self.charge(text.len())?;
                    self.obj_mut(this)?.text = text;
                    this
                } else {
                    self.named(owner, &text)?
                };
                self.obj_mut(id)?.scalar = value;
                return Ok(if init { 0 } else { id });
            }
            (ty, "toString")
                if sig == "()Ljava/lang/String;"
                    && (boxed_number(ty)
                        || matches!(ty, "Ljava/lang/Boolean;" | "Ljava/lang/Character;")) =>
            {
                let obj = self.obj(this)?;
                let value = match ty {
                    "Ljava/lang/Float;" => decimal_text(f32::from_bits(obj.scalar as u32)),
                    "Ljava/lang/Double;" => decimal_text(f64::from_bits(obj.scalar)),
                    _ => obj.text.clone(),
                };
                return self.string(&value);
            }
            ("Ljava/lang/String;", "toLowerCase" | "toUpperCase")
                if matches!(
                    sig,
                    "()Ljava/lang/String;" | "(Ljava/util/Locale;)Ljava/lang/String;"
                ) =>
            {
                if sig.starts_with("(L") {
                    let locale = arg(1)?;
                    if locale == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少語系");
                    }
                    let language = self
                        .obj(locale)?
                        .text
                        .split(['-', '_'])
                        .next()
                        .unwrap_or("");
                    ensure!(
                        !matches!(language, "tr" | "az" | "lt"),
                        "此語系需要特殊大小寫轉換"
                    );
                }
                let text = &self.obj(this)?.text;
                let result = if name == "toLowerCase" {
                    text.to_lowercase()
                } else {
                    text.to_uppercase()
                };
                return if text == &result {
                    Ok(this)
                } else {
                    self.string(&result)
                };
            }
            (
                "Ljava/lang/String;"
                | "Landroid/text/SpannableString;"
                | "Landroid/text/SpannableStringBuilder;",
                "charAt",
            ) => {
                return self
                    .obj(this)?
                    .text
                    .encode_utf16()
                    .nth(arg(1)? as usize)
                    .map(u32::from)
                    .context("字串索引越界");
            }
            ("Ljava/lang/String;", "contains") if sig == "(Ljava/lang/CharSequence;)Z" => {
                let sequence = arg(1)?;
                if sequence == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少搜尋文字");
                }
                let needle = if self.obj(sequence)?.ty == "Ljava/lang/String;" {
                    sequence
                } else {
                    self.invoke(
                        &Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;"),
                        &[sequence],
                        0x6e,
                    )? as u32
                };
                return Ok(self
                    .obj(this)?
                    .text
                    .contains(&self.obj(needle)?.text)
                    .into());
            }
            ("Ljava/lang/String;", "startsWith" | "endsWith")
                if sig == "(Ljava/lang/String;)Z"
                    || name == "startsWith" && sig == "(Ljava/lang/String;I)Z" =>
            {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字串");
                }
                let s = &self.obj(this)?.text;
                let needle = &self.obj(arg(1)?)?.text;
                if name == "endsWith" {
                    return Ok(s.ends_with(needle).into());
                }
                let offset = args.get(2).copied().unwrap_or(0) as usize;
                if offset == 0 {
                    return Ok(s.starts_with(needle).into());
                }
                let mut units = s.encode_utf16();
                if units.nth(offset - 1).is_none() {
                    return Ok(0);
                }
                return Ok(needle
                    .encode_utf16()
                    .all(|c| units.next() == Some(c))
                    .into());
            }
            ("Ljava/util/UUID;", "<init>") if sig == "(JJ)V" => {
                let value = uuid::Uuid::from_u64_pair(pair(args, 1)?, pair(args, 3)?).to_string();
                self.charge(value.len())?;
                self.obj_mut(this)?.text = value;
            }
            ("Ljava/util/UUID;", "version" | "variant" | "clockSequence") if sig == "()I" => {
                let (hi, lo) = uuid::Uuid::parse_str(&self.obj(this)?.text)?.as_u64_pair();
                return match name {
                    "version" => Ok(((hi >> 12) & 15) as u32),
                    "variant" => Ok(match lo >> 61 {
                        0..=3 => 0,
                        4 | 5 => 2,
                        n => n as u32,
                    }),
                    _ if hi >> 12 & 15 == 1 => Ok(((lo >> 48) & 0x3fff) as u32),
                    _ => self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "UUID 並非時間型別",
                    ),
                };
            }
            ("Ljava/util/UUID;", "compareTo")
                if matches!(sig, "(Ljava/util/UUID;)I" | "(Ljava/lang/Object;)I") =>
            {
                let halves = |value: &str| -> Result<(i64, i64)> {
                    let (hi, lo) = uuid::Uuid::parse_str(value)?.as_u64_pair();
                    Ok((hi as i64, lo as i64))
                };
                return Ok(
                    halves(&self.obj(this)?.text)?.cmp(&halves(&self.obj(arg(1)?)?.text)?) as i32
                        as u32,
                );
            }
            ("Ljava/util/UUID;", "randomUUID") if sig == "()Ljava/util/UUID;" => {
                return self.named(owner, &uuid::Uuid::new_v4().to_string());
            }
            ("Ljava/util/UUID;", "fromString") if sig == "(Ljava/lang/String;)Ljava/util/UUID;" => {
                let Ok(uuid) = uuid::Uuid::parse_str(&self.obj(this)?.text) else {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "UUID 格式錯誤");
                };
                return self.named(owner, &uuid.to_string());
            }
            ("Ljava/util/UUID;", "equals") if sig == "(Ljava/lang/Object;)Z" => {
                return Ok(self.equal(this, arg(1)?) as u32);
            }
            ("Ljava/util/UUID;", "hashCode") if sig == "()I" => {
                let bits = uuid::Uuid::parse_str(&self.obj(this)?.text)?.as_u128();
                let halves = (bits >> 64) as u64 ^ bits as u64;
                return Ok((halves ^ (halves >> 32)) as u32);
            }
            ("Ljava/util/UUID;", "toString") if sig == "()Ljava/lang/String;" => {
                return self.string(&self.text(this)?);
            }
            (
                "Ljava/lang/String;"
                | "Ljava/lang/StringBuilder;"
                | "Ljava/lang/StringBuffer;"
                | "Ljava/lang/CharSequence;",
                "substring" | "subSequence",
            ) if matches!(
                (name, sig),
                (
                    "substring",
                    "(I)Ljava/lang/String;" | "(II)Ljava/lang/String;"
                ) | ("subSequence", "(II)Ljava/lang/CharSequence;")
            ) =>
            {
                return self.sequence_slice(this, arg(1)?, args.get(2).copied());
            }
            ("Ljava/lang/AssertionError;", "<init>")
                if matches!(
                    sig,
                    "(C)V" | "(Z)V" | "(I)V" | "(F)V" | "(D)V" | "(J)V" | "(Ljava/lang/Object;)V"
                ) =>
            {
                let value = arg(1)?;
                let detail = match sig {
                    "(D)V" => decimal_text(f64::from_bits(pair(args, 1)?)),
                    "(J)V" => (pair(args, 1)? as i64).to_string(),
                    "(Ljava/lang/Object;)V" if value != 0 => {
                        if self.is_type(value, "Ljava/lang/Throwable;")? {
                            self.obj_mut(this)?.listener = value;
                            self.obj_mut(this)?.id = 1;
                        }
                        let text = self.invoke(
                            &Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;"),
                            &[value],
                            0x6e,
                        )? as u32;
                        self.text(text)?
                    }
                    _ => self.value_text(sig, value)?,
                };
                self.charge(detail.len())?;
                self.obj_mut(this)?.text = detail;
                self.capture_stack(this)?;
            }
            (_, "<init>")
                if (owner.starts_with("Ljava/")
                    || types::methods(owner).any(|(n, s, _)| n == "<init>" && s == sig))
                    && matches!(
                        sig,
                        "()V"
                            | "(Ljava/lang/String;)V"
                            | "(Ljava/lang/String;Ljava/lang/Throwable;)V"
                            | "(Ljava/lang/Throwable;)V"
                    )
                    && self.subtype(owner.to_owned(), "Ljava/lang/Throwable;")?
                    && self.is_type(this, owner)? =>
            {
                if sig != "()V" && arg(1)? != 0 {
                    let mut reason = self.text(arg(1)?)?;
                    if sig == "(Ljava/lang/Throwable;)V" {
                        let cause = arg(1)?;
                        reason = self.throwable_text(cause)?;
                        self.obj_mut(this)?.listener = cause;
                    }
                    self.charge(reason.len())?;
                    self.obj_mut(this)?.text = reason;
                }
                if sig == "(Ljava/lang/String;Ljava/lang/Throwable;)V" {
                    self.obj_mut(this)?.listener = arg(2)?;
                }
                // 顯式指定 null 後也不可再覆寫原因。
                if sig.ends_with("Ljava/lang/Throwable;)V") {
                    self.obj_mut(this)?.id = 1;
                }
                self.capture_stack(this)?;
            }
            ("Ljava/lang/ref/Reference;", "reachabilityFence")
                if sig == "(Ljava/lang/Object;)V" =>
            {
                // 工作階段保留物件至結束，參照必定存活至此呼叫。允許 null。
                if this != 0 {
                    self.obj(this)?;
                }
                return Ok(0);
            }
            ("Ljava/lang/ref/ReferenceQueue;", "<init>") if sig == "()V" => {
                self.obj_mut(this)?.items.clear()
            }
            ("Ljava/lang/ref/ReferenceQueue;", "poll") if sig == "()Ljava/lang/ref/Reference;" => {
                return self.poll_reference(this);
            }
            ("Ljava/lang/ref/ReferenceQueue;", "remove")
                if matches!(
                    sig,
                    "()Ljava/lang/ref/Reference;" | "(J)Ljava/lang/ref/Reference;"
                ) =>
            {
                let duration = if sig.starts_with("(J") {
                    pair(args, 1)? as i64
                } else {
                    0
                };
                return self.remove_reference(this, duration);
            }
            (
                "Ljava/lang/ref/WeakReference;"
                | "Ljava/lang/ref/SoftReference;"
                | "Ljava/lang/ref/PhantomReference;",
                "<init>",
            ) if matches!(
                sig,
                "(Ljava/lang/Object;)V" | "(Ljava/lang/Object;Ljava/lang/ref/ReferenceQueue;)V"
            ) =>
            {
                let reference = self.obj_mut(this)?;
                // PhantomReference.get 永遠回傳 null。工作階段仍只處理明確的 enqueue。
                reference.listener = if owner == "Ljava/lang/ref/PhantomReference;" {
                    0
                } else {
                    arg(1)?
                };
                reference.scalar = args.get(2).copied().unwrap_or(0).into();
            }
            (
                "Ljava/lang/ref/WeakReference;"
                | "Ljava/lang/ref/SoftReference;"
                | "Ljava/lang/ref/PhantomReference;",
                "isEnqueued",
            ) if sig == "()Z" => {
                return Ok((self.obj(this)?.scalar >> 32) as u32);
            }
            (
                "Ljava/lang/ref/WeakReference;"
                | "Ljava/lang/ref/SoftReference;"
                | "Ljava/lang/ref/PhantomReference;",
                "enqueue",
            ) if sig == "()Z" => {
                let queue = self.obj(this)?.scalar;
                if queue == 0 || queue >> 32 != 0 {
                    return Ok(0);
                }
                self.charge(4)?;
                self.obj_mut(queue as u32)?.items.insert(0, this);
                self.obj_mut(this)?.scalar |= 1 << 32;
                return Ok(1);
            }
            (
                "Ljava/lang/ref/WeakReference;"
                | "Ljava/lang/ref/SoftReference;"
                | "Ljava/lang/ref/PhantomReference;",
                "get",
            ) => {
                return Ok(self.obj(this)?.listener);
            }
            (
                "Ljava/lang/ref/WeakReference;"
                | "Ljava/lang/ref/SoftReference;"
                | "Ljava/lang/ref/PhantomReference;",
                "clear",
            ) => self.obj_mut(this)?.listener = 0,
            (
                "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;",
                "<init>",
            ) if matches!(sig, "(I)V" | "(IF)V") => ensure!(arg(1)? as i32 >= 0, "容量不能為負數"),
            ("Ljava/util/ArrayList;", "<init>" | "ensureCapacity") if sig == "(I)V" => {
                let count = arg(1)? as i32;
                if count < 0 && name == "<init>" {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "容量不能為負數");
                }
                let cap = count.max(0) as usize;
                let items = &self.obj(this)?.items;
                if cap > items.capacity() {
                    let additional = cap - items.len();
                    self.charge(
                        (cap - items.capacity())
                            .checked_mul(4)
                            .context("清單容量溢位")?,
                    )?;
                    self.obj_mut(this)?
                        .items
                        .try_reserve_exact(additional)
                        .context("清單無法擴充")?;
                }
            }
            ("Ljava/util/ArrayList;", "trimToSize") if sig == "()V" => {
                self.obj_mut(this)?.items.shrink_to_fit()
            }
            ("Ljava/util/LinkedHashMap;", "<init>") if sig == "(IFZ)V" => {
                let load = f32::from_bits(arg(2)?);
                if (arg(1)? as i32) < 0 || load <= 0. || load.is_nan() {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "容量或負載係數無效");
                }
                self.obj_mut(this)?.scalar = u64::from(arg(3)? != 0);
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/EnumSet;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;"
                | "Ljava/util/ArrayDeque;"
                | "Ljava/util/TreeSet;"
                | "Ljava/util/Collections$SetFromMap;"
                | "Ljava/util/PriorityQueue;"
                | concurrent::PRIORITY_BLOCKING,
                "addAll" | "<init>",
            ) if matches!(
                (name, sig),
                (
                    "addAll",
                    "(Ljava/util/Collection;)Z" | "(ILjava/util/Collection;)Z"
                ) | ("<init>", "(Ljava/util/Collection;)V")
            ) =>
            {
                let len = self.obj(this)?.items.len();
                let (index, source) = if sig.starts_with("(I") {
                    (arg(1)? as usize, arg(2)?)
                } else {
                    (len, arg(1)?)
                };
                if index > len {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "索引超出範圍");
                }
                let iterator = Member::new(
                    "Ljava/util/Collection;",
                    "iterator",
                    "()Ljava/util/Iterator;",
                );
                let has_next = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                let priority = matches!(
                    owner,
                    "Ljava/util/PriorityQueue;" | concurrent::PRIORITY_BLOCKING
                );
                if priority && source == this {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "佇列不可加入自身");
                }
                if priority
                    && name == "<init>"
                    && source != 0
                    && matches!(
                        self.obj(source)?.ty.as_str(),
                        "Ljava/util/TreeSet;"
                            | "Ljava/util/PriorityQueue;"
                            | concurrent::PRIORITY_BLOCKING
                    )
                {
                    self.obj_mut(this)?.listener = self.obj(source)?.listener;
                }
                let cursor = self.invoke(&iterator, &[source], 0x72)? as u32;
                if priority
                    || owner.ends_with("Set;")
                    || matches!(
                        owner,
                        "Ljava/util/ArrayDeque;" | "Ljava/util/Collections$SetFromMap;"
                    )
                {
                    ensure!(args.len() == 2, "集合不可指定插入位置");
                    let queue_owner = if self.obj(this)?.ty == concurrent::BLOCKING_DEQUE {
                        concurrent::BLOCKING
                    } else {
                        owner
                    };
                    let add = Member::new(queue_owner, "add", "(Ljava/lang/Object;)Z");
                    let mut changed = false;
                    while self.invoke(&has_next, &[cursor], 0x72)? != 0 {
                        let value = self.invoke(&next, &[cursor], 0x72)? as u32;
                        changed |= self.api(&add, &[this, value])? != 0;
                    }
                    return Ok((name == "addAll" && changed) as u32);
                }
                let mut added = Vec::new();
                while self.invoke(&has_next, &[cursor], 0x72)? != 0 {
                    self.charge(4)?;
                    added.push(self.invoke(&next, &[cursor], 0x72)? as u32);
                }
                if added.is_empty() {
                    return Ok(0);
                }
                self.obj_mut(this)?.items.splice(index..index, added);
                return Ok((name == "addAll") as u32);
            }
            ("Ljava/util/Objects;", "toString") => {
                if this == 0 {
                    return if sig.starts_with("(Ljava/lang/Object;Ljava/lang/String;") {
                        arg(1)
                    } else {
                        self.string("null")
                    };
                }
                let key = Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;");
                return Ok(self.invoke(&key, &[this], 0x6e)? as u32);
            }
            ("Ljava/util/Objects;", "requireNonNull") => {
                if this != 0 {
                    return Ok(this);
                }
                let msg = match sig {
                    "(Ljava/lang/Object;)Ljava/lang/Object;" => 0,
                    "(Ljava/lang/Object;Ljava/lang/String;)Ljava/lang/Object;" => arg(1)?,
                    "(Ljava/lang/Object;Ljava/util/function/Supplier;)Ljava/lang/Object;"
                        if arg(1)? == 0 =>
                    {
                        0
                    }
                    "(Ljava/lang/Object;Ljava/util/function/Supplier;)Ljava/lang/Object;" => {
                        self.invoke(
                            &Member::new(
                                "Ljava/util/function/Supplier;",
                                "get",
                                "()Ljava/lang/Object;",
                            ),
                            &[arg(1)?],
                            0x72,
                        )? as u32
                    }
                    _ => bail!("無效的空參照檢查簽章"),
                };
                let text = if msg == 0 {
                    String::new()
                } else {
                    self.text(msg)?
                };
                return self.exception("Ljava/lang/NullPointerException;", &text);
            }
            ("Ljava/util/Objects;", "equals") => {
                return Ok(self.element_equal(this, arg(1)?)? as u32);
            }
            ("Ljava/lang/Integer;", "<init>") if sig == "(I)V" => {
                self.init_box(this, sig, arg(1)?)?
            }
            ("Ljava/lang/Byte;", "<init>") if sig == "(B)V" => self.init_box(this, sig, arg(1)?)?,
            ("Ljava/lang/Short;", "<init>") if sig == "(S)V" => {
                self.init_box(this, sig, arg(1)?)?
            }
            ("Ljava/lang/Boolean;", "<init>") if sig == "(Z)V" => {
                self.init_box(this, sig, arg(1)?)?
            }
            ("Ljava/lang/Character;", "<init>") if sig == "(C)V" => {
                self.init_box(this, sig, arg(1)?)?
            }
            ("Ljava/lang/Float;", "<init>") if sig == "(F)V" => {
                self.init_box(this, sig, arg(1)?)?
            }
            ("Ljava/lang/ThreadLocal;", "<init>") => (),
            ("Ljava/lang/ThreadLocal;", "initialValue") if sig == "()Ljava/lang/Object;" => {
                return Ok(0);
            }
            ("Ljava/lang/ThreadLocal;", "get" | "set" | "remove") => {
                return self.thread_local(name, args);
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/Hashtable;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;"
                | "Ljava/util/EnumMap;",
                "isEmpty",
            ) if sig == "()Z" => return Ok(self.obj(this)?.items.is_empty() as u32),
            (
                "Ljava/util/ArrayList;" | "Ljava/util/concurrent/CopyOnWriteArrayList;",
                "get" | "remove" | "set",
            ) if sig.starts_with("(I") => {
                let i = arg(1)? as usize;
                let list = &mut self.obj_mut(this)?.items;
                if i >= list.len() {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "索引超出範圍");
                }
                return Ok(match name {
                    "remove" => list.remove(i),
                    "set" => std::mem::replace(&mut list[i], arg(2)?),
                    _ => list[i],
                });
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;"
                | "Ljava/util/Hashtable;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/EnumMap;",
                "clear",
            ) if sig == "()V" => self.obj_mut(this)?.items.clear(),
            (
                "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;",
                "add" | "remove" | "contains",
            ) => {
                let item = arg(1)?;
                let pos = self.key_position(this, item, 1, false)?;
                if name == "add" && pos.is_none() {
                    self.charge(4)?;
                    self.obj_mut(this)?.items.push(item);
                    return Ok(1);
                }
                if let Some(i) = pos {
                    if name == "remove" {
                        self.obj_mut(this)?.items.remove(i);
                    }
                    return Ok((name != "add") as u32);
                }
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/ArrayDeque;"
                | concurrent::LINKED
                | concurrent::BLOCKING
                | "Ljava/util/concurrent/CopyOnWriteArraySet;",
                "retainAll" | "removeAll",
            ) if sig == "(Ljava/util/Collection;)Z" => {
                let other = arg(1)?;
                if other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "集合不可為空");
                }
                let initial = self.obj(this)?.items.clone();
                let mut keep = Vec::with_capacity(initial.len());
                let method = Member::new(
                    "Ljava/util/Collection;",
                    "contains",
                    "(Ljava/lang/Object;)Z",
                );
                for &item in &initial {
                    let found = self.invoke(&method, &[other, item], 0x72)? != 0;
                    if found == (name == "retainAll") {
                        keep.push(item);
                    }
                }
                if self.obj(this)?.items != initial {
                    return self.exception(
                        "Ljava/util/ConcurrentModificationException;",
                        "比較期間集合已變更",
                    );
                }
                let changed = keep.len() != initial.len();
                if changed {
                    let set = self.obj(this)?;
                    if set.ty == "Ljava/util/LinkedHashSet;" && set.listener != 0 {
                        let tree = self.obj_mut(set.listener)?;
                        let mut kept = keep.iter().copied().peekable();
                        let mut write = 0;
                        for i in (0..tree.items.len()).step_by(2) {
                            if kept.peek() == Some(&tree.items[i]) {
                                kept.next();
                                tree.items.copy_within(i..i + 2, write);
                                write += 2;
                            }
                        }
                        tree.items.truncate(write);
                        tree.scalar += 1;
                    }
                    self.obj_mut(this)?.items = keep;
                }
                return Ok(changed.into());
            }
            (
                "Ljava/util/EnumSet;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/ArrayList;"
                | "Ljava/util/AbstractCollection;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/AbstractSequentialList;"
                | "Ljava/util/AbstractSet;"
                | "Ljava/util/AbstractQueue;"
                | "Ljava/util/TreeSet;"
                | "Ljava/util/LinkedList;"
                | "Ljava/util/Vector;"
                | "Ljava/util/Stack;"
                | "Ljava/util/ArrayDeque;"
                | "Ljava/util/PriorityQueue;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/Arrays$ArrayList;"
                | arrays::SUB_LIST
                | "Ljava/util/Collections$UnmodifiableList;"
                | "Ljava/util/Collections$UnmodifiableSet;",
                "toString",
            ) if sig == "()Ljava/lang/String;" => {
                ensure!(self.platform_depth < 32, "集合巢狀過深");
                let cursor = self.invoke(
                    &Member::new(
                        "Ljava/util/Collection;",
                        "iterator",
                        "()Ljava/util/Iterator;",
                    ),
                    &[this],
                    0x72,
                )? as u32;
                let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                let stringify =
                    Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;");
                let mut text = String::from("[");
                let mut first = true;
                while self.invoke(&has, &[cursor], 0x72)? != 0 {
                    let item = self.invoke(&next, &[cursor], 0x72)? as u32;
                    if !first {
                        text.push_str(", ");
                    }
                    first = false;
                    if item == this {
                        text.push_str("(this Collection)");
                    } else if item == 0 {
                        text.push_str("null");
                    } else {
                        let string = self.invoke(&stringify, &[item], 0x6e)? as u32;
                        text.push_str(&self.text(string)?);
                    }
                    ensure!(text.len() < STREAM_TEXT_LIMIT, "集合文字過長");
                }
                text.push(']');
                return self.string(&text);
            }
            ("Ljava/lang/Class;", "getEnumConstants") if sig == "()[Ljava/lang/Object;" => {
                return self.enum_constants(this);
            }
            (
                "Ljava/util/EnumSet;",
                "of" | "clone" | "allOf" | "copyOf" | "complementOf" | "range",
            ) => return self.enum_factory(m, args),
            ("Ljava/util/EnumSet;", "noneOf")
                if sig == "(Ljava/lang/Class;)Ljava/util/EnumSet;" =>
            {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少列舉類別");
                }
                let ty = self.text(this)?;
                if !constants::enum_type(&ty)
                    && self.api(&Member::new("Ljava/lang/Class;", "isEnum", "()Z"), &[this])? == 0
                {
                    return self.exception("Ljava/lang/ClassCastException;", "需要列舉類別");
                }
                let set = self.named(owner, "")?;
                self.obj_mut(set)?.listener = this;
                return Ok(set);
            }
            ("Ljava/util/EnumSet;", "add")
                if matches!(sig, "(Ljava/lang/Object;)Z" | "(Ljava/lang/Enum;)Z") =>
            {
                let value = arg(1)?;
                if value == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "列舉不可為空");
                }
                let ty = self.text(self.obj(this)?.listener)?;
                if !self.is_type(value, &ty)? {
                    return self.exception("Ljava/lang/ClassCastException;", "列舉型別不同");
                }
                let ordinal = self.obj(value)?.scalar;
                let entries = &self.obj(this)?.items;
                let index =
                    entries.partition_point(|&item| self.objects[item as usize].scalar < ordinal);
                if entries.get(index) == Some(&value) {
                    return Ok(0);
                }
                self.charge(4)?;
                self.obj_mut(this)?.items.insert(index, value);
                return Ok(1);
            }
            (
                "Ljava/util/EnumSet;",
                "iterator" | "remove" | "contains" | "clear" | "toArray" | "size" | "isEmpty"
                | "hashCode" | "retainAll" | "removeAll",
            ) => {
                return self.api(&Member::new("Ljava/util/LinkedHashSet;", name, sig), args);
            }
            ("Ljava/util/EnumMap;", "<init>") if sig == "(Ljava/lang/Class;)V" => {
                self.obj_mut(this)?.listener = arg(1)?
            }
            ("Ljava/util/Collections;", "newSetFromMap")
                if sig == "(Ljava/util/Map;)Ljava/util/Set;" =>
            {
                if self.invoke(
                    &Member::new("Ljava/util/Map;", "isEmpty", "()Z"),
                    &[this],
                    0x72,
                )? == 0
                {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "底層對照表必須為空");
                }
                let id = self.named("Ljava/util/Collections$SetFromMap;", "")?;
                self.obj_mut(id)?.listener = this;
                return Ok(id);
            }
            ("Ljava/util/Collections$SetFromMap;", _) => {
                let map = self.obj(this)?.listener;
                let call = |name: &str, sig: &str| Member::new("Ljava/util/Map;", name, sig);
                return Ok(match (name, sig) {
                    ("size", "()I") | ("clear", "()V") | ("isEmpty", "()Z") => {
                        self.invoke(&call(name, sig), &[map], 0x72)? as u32
                    }
                    ("contains", "(Ljava/lang/Object;)Z") => {
                        self.invoke(&call("containsKey", sig), &[map, arg(1)?], 0x72)? as u32
                    }
                    ("remove", "(Ljava/lang/Object;)Z") => {
                        (self.invoke(
                            &call("remove", "(Ljava/lang/Object;)Ljava/lang/Object;"),
                            &[map, arg(1)?],
                            0x72,
                        )? != 0) as u32
                    }
                    ("add", "(Ljava/lang/Object;)Z") => {
                        let value = self.static_field(&Member::new(
                            "Ljava/lang/Boolean;",
                            "TRUE",
                            "Ljava/lang/Boolean;",
                        ))? as u32;
                        (self.invoke(
                            &call(
                                "put",
                                "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                            ),
                            &[map, arg(1)?, value],
                            0x72,
                        )? == 0) as u32
                    }
                    ("removeAll" | "retainAll", "(Ljava/util/Collection;)Z") => {
                        let other = arg(1)?;
                        if other == 0 {
                            return self
                                .exception("Ljava/lang/NullPointerException;", "集合不可為空");
                        }
                        let iter = self.api(
                            &Member::new(owner, "iterator", "()Ljava/util/Iterator;"),
                            &[this],
                        )?;
                        let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                        let next =
                            Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                        let contains = Member::new(
                            "Ljava/util/Collection;",
                            "contains",
                            "(Ljava/lang/Object;)Z",
                        );
                        let remove = Member::new(owner, "remove", "(Ljava/lang/Object;)Z");
                        let mut drop = vec![];
                        while self.invoke(&has, &[iter], 0x72)? != 0 {
                            let element = self.invoke(&next, &[iter], 0x72)? as u32;
                            if (self.invoke(&contains, &[other, element], 0x72)? != 0)
                                == (name == "removeAll")
                            {
                                self.charge(4)?;
                                drop.push(element);
                            }
                        }
                        let mut changed = 0;
                        for element in drop {
                            changed |= self.api(&remove, &[this, element])?;
                        }
                        changed
                    }
                    ("iterator", "()Ljava/util/Iterator;")
                    | (
                        "toArray",
                        "()[Ljava/lang/Object;" | "([Ljava/lang/Object;)[Ljava/lang/Object;",
                    )
                    | ("hashCode", "()I")
                    | ("equals", "(Ljava/lang/Object;)Z") => {
                        let keys =
                            self.invoke(&call("keySet", "()Ljava/util/Set;"), &[map], 0x72)? as u32;
                        let mut params = args.to_vec();
                        params[0] = keys;
                        self.invoke(&Member::new("Ljava/util/Set;", name, sig), &params, 0x72)?
                            as u32
                    }
                    _ => bail!("尚未支援此集合操作"),
                });
            }
            ("Ljava/util/Collections;", "emptyList" | "emptySet" | "emptyMap")
                if args.is_empty() =>
            {
                let field = match name {
                    "emptyList" => "EMPTY_LIST",
                    "emptySet" => "EMPTY_SET",
                    _ => "EMPTY_MAP",
                };
                return self
                    .static_field(&Member::new(
                        owner,
                        field,
                        sig.strip_prefix("()").context("方法原型錯誤")?,
                    ))
                    .map(|id| id as u32);
            }
            (
                "Ljava/util/Collections$UnmodifiableMap;"
                | "Ljava/util/Collections$UnmodifiableSet;",
                "equals",
            ) if sig == "(Ljava/lang/Object;)Z" => {
                let other = arg(1)?;
                if this == other {
                    return Ok(1);
                }
                let source = self.obj(this)?.listener;
                return Ok(self.invoke(m, &[source, other], 0x6e)? as u32);
            }
            ("Ljava/util/Collections;", "singletonMap")
                if sig == "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/util/Map;" =>
            {
                let pair = [arg(0)?, arg(1)?];
                let map = self.named("Ljava/util/HashMap;", "")?;
                self.charge(8)?;
                self.obj_mut(map)?.items.extend(pair);
                let id = self.named("Ljava/util/Collections$UnmodifiableMap;", "")?;
                self.obj_mut(id)?.listener = map;
                return Ok(id);
            }
            ("Ljava/util/Collections;", "singletonList" | "singleton" | "nCopies")
                if matches!(
                    (name, sig),
                    ("singletonList", "(Ljava/lang/Object;)Ljava/util/List;")
                        | ("nCopies", "(ILjava/lang/Object;)Ljava/util/List;")
                        | ("singleton", "(Ljava/lang/Object;)Ljava/util/Set;")
                ) =>
            {
                let (collection, wrapper) = if name == "singleton" {
                    (
                        "Ljava/util/LinkedHashSet;",
                        "Ljava/util/Collections$UnmodifiableSet;",
                    )
                } else {
                    (
                        "Ljava/util/ArrayList;",
                        "Ljava/util/Collections$UnmodifiableList;",
                    )
                };
                let (count, element) = if name == "nCopies" {
                    let n = arg(0)? as i32;
                    if n < 0 {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "重複次數不可為負");
                    }
                    (n as usize, arg(1)?)
                } else {
                    (1, arg(0)?)
                };
                let list = self.named(collection, "")?;
                self.charge(count.checked_mul(4).context("重複清單容量溢位")?)?;
                self.obj_mut(list)?.items.resize(count, element);
                let id = self.named(wrapper, "")?;
                self.obj_mut(id)?.listener = list;
                return Ok(id);
            }
            (
                "Ljava/util/Collections;",
                "unmodifiableMap" | "unmodifiableList" | "unmodifiableSet",
            ) if matches!(
                sig,
                "(Ljava/util/Map;)Ljava/util/Map;"
                    | "(Ljava/util/List;)Ljava/util/List;"
                    | "(Ljava/util/Set;)Ljava/util/Set;"
            ) =>
            {
                self.obj(this)?;
                let id = self.named(
                    match name {
                        "unmodifiableMap" => "Ljava/util/Collections$UnmodifiableMap;",
                        "unmodifiableList" => "Ljava/util/Collections$UnmodifiableList;",
                        _ => "Ljava/util/Collections$UnmodifiableSet;",
                    },
                    "",
                )?;
                self.obj_mut(id)?.listener = this;
                return Ok(id);
            }
            (
                "Ljava/util/Collections$UnmodifiableMap;"
                | "Ljava/util/Collections$UnmodifiableList;"
                | "Ljava/util/Collections$UnmodifiableSet;",
                "put" | "remove" | "clear" | "putAll" | "add" | "addAll" | "set" | "removeAll"
                | "retainAll",
            ) => return self.exception("Ljava/lang/UnsupportedOperationException;", "唯讀對照表"),
            (
                "Ljava/util/Collections$UnmodifiableMap;"
                | "Ljava/util/Collections$UnmodifiableList;"
                | "Ljava/util/Collections$UnmodifiableSet;",
                "get" | "containsKey" | "containsValue" | "size" | "isEmpty" | "contains"
                | "iterator" | "entrySet" | "keySet" | "values" | "toArray" | "indexOf"
                | "lastIndexOf" | "hashCode",
            ) => {
                let mut values = args.to_vec();
                values[0] = self.obj(this)?.listener;
                let value = self.invoke(m, &values, 0x6e)? as u32;
                if name == "entrySet" && self.obj(value)?.ty == "Ljava/util/LinkedHashSet;" {
                    // 平台對照表每次產生新的項目集合。唯讀包裝只允許讀取。
                    for entry in self.obj(value)?.items.clone() {
                        if self.obj(entry)?.ty == "Ljava/util/AbstractMap$SimpleEntry;"
                            && self.obj(entry)?.listener == values[0]
                        {
                            self.obj_mut(entry)?.ty =
                                "Ljava/util/AbstractMap$SimpleImmutableEntry;".into();
                        }
                    }
                    let wrapper = self.named("Ljava/util/Collections$UnmodifiableSet;", "")?;
                    self.obj_mut(wrapper)?.listener = value;
                    return Ok(wrapper);
                }
                if name == "iterator" && self.obj(value)?.ty == "Ljava/util/Iterator;" {
                    self.obj_mut(value)?.id = 0;
                }
                return Ok(value);
            }
            (
                "Ljava/util/Hashtable;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/EnumMap;",
                "hashCode",
            ) if sig == "()I" => {
                let items = self.obj(this)?.items.clone();
                ensure!(items.len() % 2 == 0, "對照表鍵值不完整");
                let mut hash = 0u32;
                for entry in items.chunks_exact(2) {
                    let h = if owner == "Ljava/util/IdentityHashMap;" {
                        entry[0] ^ entry[1]
                    } else {
                        self.element_hash(entry[0])? ^ self.element_hash(entry[1])?
                    };
                    hash = hash.wrapping_add(h);
                }
                return Ok(hash);
            }
            (
                "Ljava/util/Hashtable;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/EnumMap;",
                "equals",
            ) if sig == "(Ljava/lang/Object;)Z" => return self.map_equal(this, arg(1)?),
            (
                "Ljava/util/Hashtable;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/EnumMap;",
                "size",
            ) => return Ok((self.obj(this)?.items.len() / 2) as u32),
            (
                "Ljava/util/Hashtable;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/LinkedHashMap;"
                | "Ljava/util/EnumMap;",
                "get" | "put" | "containsKey" | "remove",
            ) if name != "remove"
                || matches!(
                    sig,
                    "(Ljava/lang/Object;)Ljava/lang/Object;"
                        | "(Ljava/lang/Object;Ljava/lang/Object;)Z"
                ) =>
            {
                let key = arg(1)?;
                let pos =
                    self.key_position(this, key, 2, owner == "Ljava/util/IdentityHashMap;")?;
                if name == "containsKey" {
                    return Ok(pos.is_some() as u32);
                }
                if let Some(i) = pos {
                    let previous = self.obj(this)?.items[2 * i + 1];
                    if name == "put" {
                        self.obj_mut(this)?.items[2 * i + 1] = arg(2)?;
                    } else if name == "remove" {
                        let conditional = sig.ends_with(")Z");
                        if conditional
                            && (if owner == "Ljava/util/IdentityHashMap;" {
                                previous != arg(2)?
                            } else {
                                !self.element_equal(arg(2)?, previous)?
                            })
                        {
                            return Ok(0);
                        }
                        if self.obj(this)?.items.get(2 * i + 1) != Some(&previous) {
                            return self.exception(
                                "Ljava/util/ConcurrentModificationException;",
                                "比較期間集合已變更",
                            );
                        }
                        self.obj_mut(this)?.items.drain(2 * i..2 * i + 2);
                        if conditional {
                            return Ok(1);
                        }
                    }
                    if name != "remove"
                        && owner == "Ljava/util/LinkedHashMap;"
                        && self.obj(this)?.scalar != 0
                    {
                        self.obj_mut(this)?.items[2 * i..].rotate_left(2);
                    }
                    return Ok(previous);
                }
                if name == "put" {
                    self.charge(8)?;
                    self.obj_mut(this)?.items.extend([key, arg(2)?])
                }
            }
            (
                "Ljava/util/LinkedHashMap;"
                | "Ljava/util/HashMap;"
                | "Ljava/util/WeakHashMap;"
                | "Ljava/util/IdentityHashMap;"
                | "Ljava/util/EnumMap;"
                | "Ljava/util/TreeMap;"
                | "Ljava/util/Hashtable;",
                "entrySet" | "keySet" | "values",
            ) => {
                // 與 RustyDroid 相同，建立有順序的快照，避免迭代時借用原物件。
                let items = self.obj(this)?.items.clone();
                self.charge(items.len() * 4)?;
                let id = self.named(
                    if name == "values" {
                        "Ljava/util/ArrayList;"
                    } else {
                        "Ljava/util/LinkedHashSet;"
                    },
                    "",
                )?;
                for pair in items.chunks_exact(2) {
                    let item = if name == "entrySet" {
                        let e = self.named("Ljava/util/AbstractMap$SimpleEntry;", "")?;
                        self.obj_mut(e)?.listener = this;
                        self.obj_mut(e)?.items.extend_from_slice(pair);
                        e
                    } else {
                        pair[usize::from(name == "values")]
                    };
                    self.obj_mut(id)?.items.push(item);
                }
                return Ok(id);
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/ArrayDeque;"
                | concurrent::LINKED
                | concurrent::BLOCKING
                | concurrent::PRIORITY_BLOCKING
                | "Ljava/util/PriorityQueue;"
                | "Ljava/util/TreeSet;",
                "iterator",
            ) => {
                self.charge(self.obj(this)?.items.len() * 4)?;
                let id = self.named("Ljava/util/Iterator;", "")?;
                self.obj_mut(id)?.items = self.obj(this)?.items.clone();
                self.obj_mut(id)?.items.reverse();
                if !owner.starts_with("Ljava/util/concurrent/CopyOnWrite") {
                    self.obj_mut(id)?.id = this;
                }
                return Ok(id);
            }
            (
                "Ljava/util/AbstractList;"
                | "Ljava/util/AbstractCollection;"
                | "Ljava/util/AbstractSet;"
                | "Ljava/util/AbstractQueue;",
                "contains" | "remove",
            ) if sig == "(Ljava/lang/Object;)Z" => {
                let value = arg(1)?;
                let it = self.invoke(
                    &Member::new(
                        "Ljava/util/Collection;",
                        "iterator",
                        "()Ljava/util/Iterator;",
                    ),
                    &[this],
                    0x72,
                )? as u32;
                let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                while self.invoke(&has, &[it], 0x72)? != 0 {
                    let item = self.invoke(&next, &[it], 0x72)? as u32;
                    if self.element_equal(value, item)? {
                        if name == "remove" {
                            self.invoke(
                                &Member::new("Ljava/util/Iterator;", "remove", "()V"),
                                &[it],
                                0x72,
                            )?;
                        }
                        return Ok(1);
                    }
                }
                return Ok(0);
            }
            ("Ljava/util/AbstractList;", "remove") if sig == "(I)Ljava/lang/Object;" => {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "此清單沒有提供移除方法",
                );
            }
            ("Ljava/util/AbstractList;", "iterator") if sig == "()Ljava/util/Iterator;" => {
                let it = self.named("Ljava/util/Iterator;", "")?;
                self.obj_mut(it)?.listener = this;
                return Ok(it);
            }
            ("Ljava/util/Iterator;", "hasNext" | "next" | "remove")
                if self.obj(this)?.listener != 0 =>
            {
                return self.list_iterator(m, args);
            }
            ("Ljava/util/Iterator;", "hasNext") => {
                return Ok((!self.obj(this)?.items.is_empty()) as u32);
            }
            ("Ljava/util/Iterator;", "next") => {
                if let Some(id) = self.obj_mut(this)?.items.pop() {
                    self.obj_mut(this)?.scalar = u64::from(id) + 1;
                    return Ok(id);
                }
                return self.exception("Ljava/util/NoSuchElementException;", "已無下一筆");
            }
            ("Ljava/util/Iterator;", "remove") if sig == "()V" => {
                let it = self.obj(this)?;
                if it.id == 0 {
                    return self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "走訪器不能移除項目",
                    );
                }
                if it.scalar == 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "尚未取得項目");
                }
                let (source, remaining, last) = (it.id, it.items.len(), (it.scalar - 1) as u32);
                if self.obj(source)?.ty == "Ljava/util/LinkedHashSet;"
                    && self.obj(source)?.listener != 0
                {
                    self.api(
                        &Member::new(
                            "Ljava/util/LinkedHashSet;",
                            "remove",
                            "(Ljava/lang/Object;)Z",
                        ),
                        &[source, last],
                    )?;
                    self.obj_mut(this)?.scalar = 0;
                    return Ok(0);
                }
                if self.obj(source)?.ty == "Ljava/util/concurrent/ConcurrentSkipListSet;"
                    || self.tree_ranges.contains_key(&source)
                {
                    // 走訪建立時的快照。即使其他工作插入新項目，移除仍依比較值找回原項目。
                    self.tree_set(
                        &Member::new("Ljava/util/TreeSet;", "remove", "(Ljava/lang/Object;)Z"),
                        &[source, last],
                    )?;
                    self.obj_mut(this)?.scalar = 0;
                    return Ok(0);
                }
                let descending = it.base_context != 0;
                let items = &mut self.obj_mut(source)?.items;
                let index = if descending {
                    Some(remaining)
                } else {
                    items.len().checked_sub(remaining + 1)
                };
                let Some(pos) = index.filter(|&p| items.get(p) == Some(&last)) else {
                    return self.exception(
                        "Ljava/util/ConcurrentModificationException;",
                        "走訪期間集合已變更",
                    );
                };
                items.remove(pos);
                self.obj_mut(this)?.scalar = 0;
            }
            ("Ljava/util/Vector;" | "Ljava/util/Stack;", _) => {
                let list = "Ljava/util/ArrayList;";
                let values = &self.obj(this)?.items;
                match (name, sig, &args[1..]) {
                    ("<init>", "(I)V" | "(II)V", [n, ..]) => {
                        if (*n as i32) < 0 {
                            return self
                                .exception("Ljava/lang/IllegalArgumentException;", "容量不可為負");
                        }
                        return Ok(0);
                    }
                    ("empty", "()Z", []) => return Ok(values.is_empty().into()),
                    ("peek" | "pop", "()Ljava/lang/Object;", []) => {
                        let Some(&top) = values.last() else {
                            return self.exception("Ljava/util/EmptyStackException;", "堆疊為空");
                        };
                        if name == "pop" {
                            self.obj_mut(this)?.items.pop();
                        }
                        return Ok(top);
                    }
                    ("firstElement" | "lastElement", "()Ljava/lang/Object;", []) => {
                        let element = if name == "firstElement" {
                            values.first()
                        } else {
                            values.last()
                        };
                        return if let Some(&v) = element {
                            Ok(v)
                        } else {
                            self.exception("Ljava/util/NoSuchElementException;", "向量為空")
                        };
                    }
                    (
                        "push" | "addElement",
                        "(Ljava/lang/Object;)Ljava/lang/Object;" | "(Ljava/lang/Object;)V",
                        [value],
                    ) => {
                        self.charge(4)?;
                        self.obj_mut(this)?.items.push(*value);
                        return Ok(if name == "push" { *value } else { 0 });
                    }
                    ("search", "(Ljava/lang/Object;)I", [value]) => {
                        return Ok(values
                            .iter()
                            .rev()
                            .position(|&v| self.equal(v, *value))
                            .map_or(u32::MAX, |n| n as u32 + 1));
                    }
                    ("elements", "()Ljava/util/Enumeration;", []) => {
                        let e = self.named("Ljava/util/Enumeration;", "")?;
                        self.obj_mut(e)?.listener = this;
                        return Ok(e);
                    }
                    ("elementAt", "(I)Ljava/lang/Object;", [i]) => {
                        return if let Some(&v) = values.get(*i as usize) {
                            Ok(v)
                        } else {
                            self.exception(
                                "Ljava/lang/ArrayIndexOutOfBoundsException;",
                                "向量索引越界",
                            )
                        };
                    }
                    ("removeAllElements", "()V", []) => self.obj_mut(this)?.items.clear(),
                    ("removeElement", "(Ljava/lang/Object;)Z", [_]) => {
                        return self.api(&Member::new(list, "remove", sig), args);
                    }
                    ("removeElementAt", "(I)V", [i]) => {
                        if *i as usize >= values.len() {
                            return self.exception(
                                "Ljava/lang/ArrayIndexOutOfBoundsException;",
                                "向量索引越界",
                            );
                        }
                        self.obj_mut(this)?.items.remove(*i as usize);
                    }
                    ("setElementAt" | "insertElementAt", "(Ljava/lang/Object;I)V", [v, i]) => {
                        if *i as usize > values.len()
                            || *i as usize == values.len() && name == "setElementAt"
                        {
                            return self.exception(
                                "Ljava/lang/ArrayIndexOutOfBoundsException;",
                                "向量索引越界",
                            );
                        }
                        if name == "setElementAt" {
                            self.obj_mut(this)?.items[*i as usize] = *v
                        } else {
                            self.charge(4)?;
                            self.obj_mut(this)?.items.insert(*i as usize, *v);
                        }
                    }
                    _ => return self.api(&Member::new(list, name, sig), args),
                }
            }
            (charset::TOKENIZER, _)
            | ("Ljava/util/Enumeration;", "hasMoreElements" | "nextElement")
                if self.obj(this)?.ty == charset::TOKENIZER =>
            {
                return self.tokenize(m, args);
            }
            ("Ljava/util/Enumeration;", "hasMoreElements" | "nextElement")
                if self.obj(this)?.listener != 0 =>
            {
                let state = self.obj(this)?;
                let value = self
                    .obj(state.listener)?
                    .items
                    .get(state.scalar as usize)
                    .copied();
                if name == "hasMoreElements" {
                    return Ok(value.is_some().into());
                }
                let Some(value) = value else {
                    return self.exception("Ljava/util/NoSuchElementException;", "列舉已結束");
                };
                self.obj_mut(this)?.scalar += 1;
                return Ok(value);
            }
            ("Ljava/util/Hashtable;", "keys") => {
                let keys = self
                    .obj(this)?
                    .items
                    .chunks_exact(2)
                    .map(|p| p[0])
                    .collect::<Vec<_>>();
                self.charge(keys.len() * 4)?;
                let id = self.named("Ljava/util/Enumeration;", "")?;
                self.obj_mut(id)?.items = keys;
                return Ok(id);
            }
            ("Ljava/util/Enumeration;", "hasMoreElements") => {
                return Ok((!self.obj(this)?.items.is_empty()) as u32);
            }
            ("Ljava/util/Enumeration;", "nextElement") => {
                if let Some(item) = self.obj_mut(this)?.items.pop() {
                    return Ok(item);
                }
                return self.exception("Ljava/util/NoSuchElementException;", "列舉已結束");
            }
            (concurrent::MARKABLE | concurrent::STAMPED, _)
                if !matches!(name, "equals" | "hashCode" | "getClass" | "toString") =>
            {
                return self.atomic_pair(m, args);
            }
            (
                "Ljava/util/concurrent/atomic/AtomicBoolean;"
                | "Ljava/util/concurrent/atomic/AtomicInteger;"
                | "Ljava/util/concurrent/atomic/AtomicReference;",
                op,
            ) => {
                let v = self.obj_mut(this)?;
                match op {
                    "<init>" => v.listener = args.get(1).copied().unwrap_or_default(),
                    "get" => return Ok(v.listener),
                    "set" | "lazySet" => v.listener = arg(1)?,
                    "getAndSet" => return Ok(std::mem::replace(&mut v.listener, arg(1)?)),
                    "getAndIncrement" | "getAndDecrement" | "incrementAndGet"
                    | "decrementAndGet" | "addAndGet" | "getAndAdd"
                        if owner == "Ljava/util/concurrent/atomic/AtomicInteger;" =>
                    {
                        let old = v.listener;
                        v.listener = match op {
                            "getAndIncrement" | "incrementAndGet" => old.wrapping_add(1),
                            "getAndDecrement" | "decrementAndGet" => old.wrapping_sub(1),
                            _ => old.wrapping_add(arg(1)?),
                        };
                        return Ok(if op.starts_with("get") {
                            old
                        } else {
                            v.listener
                        });
                    }
                    "compareAndSet" => {
                        if v.listener == arg(1)? {
                            v.listener = arg(2)?;
                            return Ok(1);
                        }
                    }
                    _ => bail!("尚未支援此原子操作"),
                }
            }
            ("Ljava/lang/Boolean;", "valueOf" | "parseBoolean")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)Ljava/lang/Boolean;" | "(Ljava/lang/String;)Z"
                ) =>
            {
                let truth = this != 0 && self.obj(this)?.text.eq_ignore_ascii_case("true");
                if name == "parseBoolean" {
                    return Ok(truth as u32);
                }
                return Ok(self.static_field(&Member::new(
                    owner,
                    if truth { "TRUE" } else { "FALSE" },
                    owner,
                ))? as u32);
            }
            (
                "Ljava/lang/Integer;"
                | "Ljava/lang/Long;"
                | "Ljava/lang/Byte;"
                | "Ljava/lang/Short;",
                "valueOf" | "decode",
            ) if sig.starts_with("(Ljava/lang/String;)")
                || name == "valueOf" && sig.starts_with("(Ljava/lang/String;I)") =>
            {
                let (kind, bits) = match owner {
                    "Ljava/lang/Integer;" => ("I", 32),
                    "Ljava/lang/Long;" => ("J", 64),
                    "Ljava/lang/Short;" => ("S", 16),
                    _ => ("B", 8),
                };
                if name == "decode" && this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少整數字串");
                }
                let n = self.integral_value(args, bits, name == "decode")?;
                return self.box_result(kind, n);
            }
            ("Ljava/lang/Boolean;", "valueOf") if sig == "(Z)Ljava/lang/Boolean;" => {
                return Ok(self.static_field(&Member::new(
                    owner,
                    if this == 0 { "FALSE" } else { "TRUE" },
                    owner,
                ))? as u32);
            }
            (
                "Ljava/lang/Integer;"
                | "Ljava/lang/Byte;"
                | "Ljava/lang/Short;"
                | "Ljava/lang/Float;"
                | "Ljava/lang/Character;",
                "valueOf",
            ) if matches!(
                sig.as_bytes().get(1),
                Some(b'I' | b'B' | b'S' | b'F' | b'C')
            ) =>
            {
                let kind = sig.as_bytes()[1];
                let cached = match (kind, owner) {
                    (b'I', "Ljava/lang/Integer;")
                    | (b'B', "Ljava/lang/Byte;")
                    | (b'S', "Ljava/lang/Short;") => i8::try_from(this as i32).is_ok(),
                    (b'C', "Ljava/lang/Character;") => this <= 127,
                    _ => false,
                };
                if cached && let Some(&id) = self.boxed_integers.get(&(kind, this)) {
                    return Ok(id);
                }
                let id = self.named(owner, &self.value_text(sig, this)?)?;
                self.obj_mut(id)?.scalar = this.into();
                if cached {
                    self.charge(24)?;
                    self.boxed_integers.insert((kind, this), id);
                }
                return Ok(id);
            }
            (ty, "intValue" | "byteValue" | "shortValue" | "floatValue") if boxed_number(ty) => {
                return Ok(self.convert_number(m, args)? as u32);
            }
            ("Ljava/lang/Character;", "charValue") if sig == "()C" => {
                return Ok(self.obj(this)?.scalar as u16 as u32);
            }
            ("Ljava/math/RoundingMode;", "valueOf") if sig == "(I)Ljava/math/RoundingMode;" => {
                let Some(&name) = constants::enum_order(owner).unwrap().get(this as usize) else {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "捨入模式無效");
                };
                return Ok(self.static_field(&Member::new(owner, name, owner))? as u32);
            }
            (_, "values")
                if constants::enum_order(owner).is_some() && sig == format!("()[{owner}") =>
            {
                let order = constants::enum_order(owner).unwrap();
                let array = self.array(&format!("[{owner}"), order.len())?;
                for (i, name) in order.iter().enumerate() {
                    let value = self.static_field(&Member::new(owner, name, owner))? as u32;
                    self.obj_mut(array)?.items[i] = value;
                }
                return Ok(array);
            }
            (_, "ordinal") if sig == "()I" && constants::enum_order(owner).is_some() => {
                ensure!(self.obj(this)?.ty == owner, "列舉實例型別不符");
                return Ok(self.obj(this)?.scalar as u32);
            }
            (_, "name" | "toString")
                if sig == "()Ljava/lang/String;"
                    && constants::enum_type(owner)
                    && (name == "name"
                        || !types::methods(owner).any(|(n, s, _)| n == name && s == sig)) =>
            {
                ensure!(self.obj(this)?.ty == owner, "列舉型別不符");
                return self.string(&self.text(this)?);
            }
            (_, "equals") if sig == "(Ljava/lang/Object;)Z" && constants::enum_type(owner) => {
                return Ok((this == arg(1)?).into());
            }
            (_, "valueOf")
                if sig.starts_with("(Ljava/lang/String;)")
                    && constants::enum_type(owner)
                    && sig == format!("(Ljava/lang/String;){owner}") =>
            {
                let value = self.text(this)?;
                if !constants::enum_name(owner, &value) {
                    return self.exception("Ljava/lang/IllegalArgumentException;", &value);
                }
                return Ok(self.static_field(&Member::new(owner, &value, owner))? as u32);
            }
            ("Ljava/lang/Enum;", "valueOf")
                if sig == "(Ljava/lang/Class;Ljava/lang/String;)Ljava/lang/Enum;" =>
            {
                if this == 0 || arg(1)? == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "列舉型別及名稱不可為空");
                }
                let ty = self.text(this)?;
                let name = self.text(arg(1)?)?;
                if constants::enum_name(&ty, &name) {
                    return Ok(self.static_field(&Member::new(&ty, &name, &ty))? as u32);
                }
                if !self.provided(&ty) && self.class(&ty)?.1.parent == "Ljava/lang/Enum;" {
                    self.initialize(&ty)?;
                    // 混淆後的欄位名稱不一定與建構子收到的列舉名稱相同。
                    for (field, flags) in self.reflect_fields(&ty)? {
                        if flags & 0x4008 == 0x4008 && field.sig == ty {
                            let v = self.static_field(&field)? as u32;
                            if v != 0 && self.obj(v)?.text == name {
                                return Ok(v);
                            }
                        }
                    }
                }
                return self.exception("Ljava/lang/IllegalArgumentException;", &name);
            }
            ("Ljava/lang/Enum;", "<init>") if sig == "(Ljava/lang/String;I)V" => {
                let text = self.text(arg(1)?)?;
                self.charge(text.len())?;
                let obj = self.obj_mut(this)?;
                obj.text = text;
                obj.scalar = arg(2)?.into();
            }
            (_, "getDeclaringClass")
                if sig == "()Ljava/lang/Class;"
                    && (owner == "Ljava/lang/Enum;" || constants::enum_type(owner)) =>
            {
                return self.enum_class(this);
            }
            (_, "compareTo")
                if matches!(sig, "(Ljava/lang/Object;)I" | "(Ljava/lang/Enum;)I")
                    && (owner == "Ljava/lang/Enum;" || constants::enum_type(owner)) =>
            {
                let other = arg(1)?;
                if self.enum_class(this)? != self.enum_class(other)? {
                    return self.exception("Ljava/lang/ClassCastException;", "列舉型別不符");
                }
                return Ok(
                    (self.obj(this)?.scalar as u32).wrapping_sub(self.obj(other)?.scalar as u32)
                );
            }
            (_, "hashCode")
                if sig == "()I" && (owner == "Ljava/lang/Enum;" || constants::enum_type(owner)) =>
            {
                return Ok(this);
            }
            ("Ljava/lang/Enum;", "ordinal") => return Ok(self.obj(this)?.scalar as u32),
            ("Ljava/lang/Enum;", "name" | "toString")
            | (
                "Ljava/lang/Integer;" | "Ljava/lang/Boolean;" | "Ljava/lang/Character;",
                "toString",
            ) if sig == "()Ljava/lang/String;" => return self.string(&self.text(this)?),
            ("Ljava/lang/Enum;" | "Ljava/lang/Integer;" | "Ljava/lang/Boolean;", "equals") => {
                return Ok(self.equal(this, arg(1)?) as u32);
            }
            ("Ljava/lang/Object;", "clone") if sig == "()Ljava/lang/Object;" => {
                let ty = self.obj(this)?.ty.clone();
                if ty.starts_with('[') {
                    return self.copy_array(this, 0, self.obj(this)?.array_len() as i32, false);
                }
                if !self.is_type(this, "Ljava/lang/Cloneable;")? {
                    return self.exception("Ljava/lang/CloneNotSupportedException;", &ty);
                }
                // 只複製 DEX 實例欄位。參照保留原物件，建構子與主機資源不會再次建立。
                let o = self.obj(this)?;
                ensure!(
                    !self.provided(&ty)
                        && o.view.is_none()
                        && o.member.is_none()
                        && o.items.is_empty()
                        && o.bytes.is_empty()
                        && o.base_context == 0
                        && o.id == 0
                        && o.listener == 0
                        && o.scalar == 0
                        && o.text.is_empty()
                        && o.high_words.is_empty(),
                    "尚未支援含平台狀態的物件複製 {ty}"
                );
                self.charge(o.fields.len() * 32)?;
                let result = self.named(&ty, "")?;
                self.obj_mut(result)?.fields = self.obj(this)?.fields.clone();
                return Ok(result);
            }
            (_, "clone") if owner.starts_with('[') => {
                return self.copy_array(this, 0, self.obj(this)?.array_len() as i32, false);
            }
            (
                "Ljava/util/AbstractMap$SimpleImmutableEntry;"
                | "Ljava/util/AbstractMap$SimpleEntry;",
                "<init>",
            ) => {
                let pair = match sig {
                    "(Ljava/lang/Object;Ljava/lang/Object;)V" => [arg(1)?, arg(2)?],
                    "(Ljava/util/Map$Entry;)V" => {
                        if arg(1)? == 0 {
                            return self
                                .exception("Ljava/lang/NullPointerException;", "缺少對照表項目");
                        }
                        self.entry_pair(arg(1)?)?
                    }
                    _ => bail!("對照表項目建構子原型錯誤"),
                };
                self.obj_mut(this)?.items = pair.to_vec();
            }
            (
                "Ljava/util/AbstractMap$SimpleImmutableEntry;"
                | "Ljava/util/AbstractMap$SimpleEntry;",
                _,
            ) if matches!(
                (name, sig),
                ("hashCode", "()I")
                    | ("equals", "(Ljava/lang/Object;)Z")
                    | ("toString", "()Ljava/lang/String;")
            ) =>
            {
                let [key, val] = self.entry_pair(this)?;
                match name {
                    "hashCode" => return Ok(self.element_hash(key)? ^ self.element_hash(val)?),
                    "equals" => {
                        let other = arg(1)?;
                        if other == this {
                            return Ok(1);
                        }
                        if other == 0 || !self.is_type(other, "Ljava/util/Map$Entry;")? {
                            return Ok(0);
                        }
                        let [k, v] = self.entry_pair(other)?;
                        return Ok(
                            (self.element_equal(key, k)? && self.element_equal(val, v)?).into()
                        );
                    }
                    _ => {
                        let text = Member::new(
                            "Ljava/lang/String;",
                            "valueOf",
                            "(Ljava/lang/Object;)Ljava/lang/String;",
                        );
                        let a = self.invoke(&text, &[key], 0x71)? as u32;
                        let b = self.invoke(&text, &[val], 0x71)? as u32;
                        return self.string(&format!("{}={}", self.text(a)?, self.text(b)?));
                    }
                }
            }
            (
                "Ljava/util/AbstractMap$SimpleImmutableEntry;"
                | "Ljava/util/AbstractMap$SimpleEntry;",
                "getKey" | "getValue" | "setValue",
            ) => {
                let entry = self.obj(this)?;
                let [key, mut old] = entry.items[..] else {
                    bail!("缺少對照表項目")
                };
                if name == "getKey" {
                    return Ok(key);
                }
                let source = entry.listener;
                let writing = name == "setValue";
                if writing && owner == "Ljava/util/AbstractMap$SimpleImmutableEntry;" {
                    return self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "唯讀對照表項目",
                    );
                }
                if source != 0 {
                    let map = self.obj(source)?;
                    // 記住原鍵的參照。既有項目只改值，不改變 LinkedHashMap 的存取次序。
                    if let Some(i) = map.items.chunks_exact(2).position(|pair| pair[0] == key) {
                        old = map.items[2 * i + 1];
                        if writing {
                            let next = arg(1)?;
                            if next == 0
                                && matches!(
                                    map.ty.as_str(),
                                    "Ljava/util/concurrent/ConcurrentHashMap;"
                                        | "Ljava/util/Hashtable;"
                                )
                            {
                                return self
                                    .exception("Ljava/lang/NullPointerException;", "不允許空值");
                            }
                            self.obj_mut(source)?.items[2 * i + 1] = next;
                        }
                    } else if writing {
                        return self.exception("Ljava/lang/IllegalStateException;", "項目已移除");
                    }
                }
                self.obj_mut(this)?.items[1] = if writing { arg(1)? } else { old };
                return Ok(old);
            }
            ("Ljava/lang/Boolean;", "booleanValue") => {
                return Ok((self.obj(this)?.text == "true") as u32);
            }
            (
                "Ljava/lang/Object;"
                | "Ljava/util/AbstractList;"
                | "Ljava/util/AbstractSet;"
                | "Ljava/util/AbstractMap;"
                | "Ljava/util/AbstractCollection;"
                | "Ljava/util/AbstractQueue;"
                | "Ljava/util/concurrent/AbstractExecutorService;"
                | "Ljava/security/SecureRandom;"
                | "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Landroid/app/Application;"
                | "Landroid/content/BroadcastReceiver;"
                | "Landroid/view/GestureDetector$SimpleOnGestureListener;",
                "<init>",
            ) if sig == "()V" => (),
            (_, "<init>") if activity && sig == "()V" => (),
            (_, "<init>") if view && sig.starts_with("(Landroid/content/Context;") => {
                if owner == "Landroid/widget/LinearLayout;" {
                    let orientation = args
                        .get(2)
                        .and_then(|id| self.xml_parsers.get(id))
                        .map(|parser| parser.value(0x010100c4))
                        .transpose()?
                        .flatten()
                        .map_or(0, |a| a.data);
                    self.view_mut(this)?.horizontal = orientation == 0;
                }
                if matches!(
                    owner,
                    "Landroid/widget/EditText;"
                        | "Landroid/widget/AutoCompleteTextView;"
                        | "Landroid/widget/MultiAutoCompleteTextView;"
                ) {
                    let state = self.view_mut(this)?;
                    state.custom_editor = true;
                    state.focusable = 1;
                    state.focusable_in_touch = true;
                }
            }
            (gestures::SIMPLE_SCALE, "<init>" | "onScaleEnd" | "onScale" | "onScaleBegin") => {
                return Ok((name == "onScaleBegin").into());
            }
            (gestures::DETECTOR, _) if !matches!(name, "equals" | "hashCode" | "toString") => {
                return self.gesture_api(m, args);
            }
            (
                gestures::SIMPLE,
                "onDown"
                | "onFling"
                | "onScroll"
                | "onLongPress"
                | "onShowPress"
                | "onSingleTapUp"
                | "onDoubleTap"
                | "onDoubleTapEvent"
                | "onSingleTapConfirmed"
                | "onContextClick",
            ) => return Ok(0),
            (gestures::VELOCITY, _) if !matches!(name, "hashCode" | "equals" | "toString") => {
                return self.velocity_tracker(name, args);
            }
            ("Landroid/view/MotionEvent;", _) if !matches!(name, "hashCode" | "equals") => {
                return self.motion_api(name, sig, args);
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "min" | "max") if sig == "(II)I" => {
                let (a, b) = (this as i32, arg(1)? as i32);
                return Ok(if name == "max" { a.max(b) } else { a.min(b) } as u32);
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "abs") if sig == "(I)I" => {
                return Ok((this as i32).wrapping_abs() as u32);
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "signum") if sig == "(F)F" => {
                let v = f32::from_bits(this);
                return Ok(if v == 0.0 || v.is_nan() {
                    this
                } else {
                    v.signum().to_bits()
                });
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "getExponent")
                if matches!(sig, "(D)I" | "(F)I") =>
            {
                return Ok(if sig == "(D)I" {
                    ((pair(args, 0)? >> 52 & 2047) as i32 - 1023) as u32
                } else {
                    ((this >> 23 & 255) as i32 - 127) as u32
                });
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "copySign") if sig == "(FF)F" => {
                let sign = f32::from_bits(arg(1)?);
                let v = f32::from_bits(this);
                return Ok(if owner == "Ljava/lang/StrictMath;" && sign.is_nan() {
                    v.abs()
                } else {
                    v.copysign(sign)
                }
                .to_bits());
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "scalb") if sig == "(FI)F" => {
                let factor = 2f64.powi((arg(1)? as i32).clamp(-512, 512));
                return Ok(((f64::from(f32::from_bits(this)) * factor) as f32).to_bits());
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "ulp") if sig == "(F)F" => {
                let exp = this >> 23 & 255;
                return Ok(match exp {
                    255 => this & 0x7fffffff,
                    0 | 1 => 1,
                    2..=23 => 1 << (exp - 1),
                    _ => (exp - 23) << 23,
                });
            }
            ("Ljava/lang/Math;" | "Ljava/lang/StrictMath;", "abs") if sig == "(F)F" => {
                return Ok(f32::from_bits(this).abs().to_bits());
            }
            ("Ljava/io/StringWriter;" | "Ljava/io/CharArrayWriter;", _) => {
                return self.string_writer(m, args);
            }
            ("Ljava/lang/System;", "setOut" | "setErr") if sig == "(Ljava/io/PrintStream;)V" => {
                let field = Member::new(
                    owner,
                    if name == "setOut" { "out" } else { "err" },
                    "Ljava/io/PrintStream;",
                );
                self.statics.insert(field, this.into());
            }
            ("Ljava/io/PrintStream;" | "Ljava/io/PrintWriter;", "<init>")
                if matches!(
                    (owner, sig),
                    (
                        "Ljava/io/PrintStream;",
                        "(Ljava/io/OutputStream;)V" | "(Ljava/io/OutputStream;Z)V"
                    ) | (
                        "Ljava/io/PrintWriter;",
                        "(Ljava/io/Writer;)V" | "(Ljava/io/Writer;Z)V"
                    )
                ) =>
            {
                let stream = arg(1)?;
                if stream == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少輸出串流");
                }
                self.obj(stream)?;
                ensure!(stream != this, "串流不可指向自己");
                self.obj_mut(this)?.listener = stream;
                self.obj_mut(this)?.scalar = u64::from(args.get(2).copied().unwrap_or(0) != 0);
            }
            ("Ljava/io/PrintWriter;", "printf" | "format")
                if sig == "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/io/PrintWriter;" =>
            {
                let s = self.formatted(&self.text(arg(1)?)?, arg(2)?)?;
                let text = self.string(&s)?;
                self.invoke(
                    &Member::new(owner, "print", "(Ljava/lang/String;)V"),
                    &[this, text],
                    0x6e,
                )?;
                if self.obj(this)?.scalar != 0 {
                    self.invoke(&Member::new(owner, "flush", "()V"), &[this], 0x6e)?;
                }
                return Ok(this);
            }
            (
                "Ljava/io/PrintStream;" | "Ljava/io/PrintWriter;",
                "println" | "print" | "write" | "flush" | "close",
            ) => {
                let writer = owner == "Ljava/io/PrintWriter;";
                let output = self.obj(this)?.listener;
                // 沒有綁定接收者的標準輸出不得混入桌面或 JSON 通訊。
                if output == 0 {
                    return Ok(0);
                }
                ensure!(self.platform_depth < 32, "輸出串流過深");
                let ty = if writer {
                    "Ljava/io/Writer;"
                } else {
                    "Ljava/io/OutputStream;"
                };
                if matches!(name, "flush" | "close" | "write") {
                    let mut values = args.to_vec();
                    values[0] = output;
                    if name == "close" {
                        self.obj_mut(this)?.listener = 0;
                    }
                    self.invoke(&Member::new(ty, name, sig), &values, 0x6e)?;
                } else {
                    let mut s = match sig {
                        "()V" => String::new(),
                        "(J)V" => (pair(args, 1)? as i64).to_string(),
                        "(D)V" => f64::from_bits(pair(args, 1)?).to_string(),
                        "(Ljava/lang/Object;)V" if arg(1)? != 0 => {
                            let key = Member::new(
                                "Ljava/lang/Object;",
                                "toString",
                                "()Ljava/lang/String;",
                            );
                            let value = self.invoke(&key, &[arg(1)?], 0x6e)? as u32;
                            self.text(value)?
                        }
                        "([C)V" => String::from_utf16_lossy(
                            &self
                                .obj(arg(1)?)?
                                .items
                                .iter()
                                .map(|v| *v as u16)
                                .collect::<Vec<_>>(),
                        ),
                        _ => self.value_text(sig, arg(1)?)?,
                    };
                    if name == "println" {
                        s.push('\n');
                    }
                    if writer {
                        let text = self.string(&s)?;
                        self.invoke(
                            &Member::new(ty, "write", "(Ljava/lang/String;)V"),
                            &[output, text],
                            0x6e,
                        )?;
                        if self.obj(this)?.scalar != 0 && name == "println" {
                            self.invoke(&Member::new(ty, "flush", "()V"), &[output], 0x6e)?;
                        }
                        return Ok(0);
                    }
                    let buffer = self.array("[B", s.len())?;
                    self.obj_mut(buffer)?.bytes.copy_from_slice(s.as_bytes());
                    self.invoke(
                        &Member::new(ty, "write", "([BII)V"),
                        &[output, buffer, 0, s.len() as u32],
                        0x6e,
                    )?;
                    if self.obj(this)?.scalar != 0 && s.contains('\n') {
                        self.invoke(&Member::new(ty, "flush", "()V"), &[output], 0x6e)?;
                    }
                }
            }
            (
                "Ljava/lang/StringBuilder;"
                | "Ljava/lang/StringBuffer;"
                | "Landroid/text/SpannableStringBuilder;",
                "<init>",
            ) => {
                if matches!(sig, "(Ljava/lang/String;)V" | "(Ljava/lang/CharSequence;)V") {
                    self.obj_mut(this)?.text = self.text(arg(1)?)?
                }
            }
            (
                "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;",
                "setLength" | "setCharAt" | "ensureCapacity" | "delete" | "deleteCharAt" | "insert"
                | "replace",
            ) => return self.builder_edit(m, args),
            ("Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;", "charAt")
                if sig == "(I)C" =>
            {
                return self.string_unit(this, Some(arg(1)? as usize));
            }
            ("Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;", "toString")
                if sig == "()Ljava/lang/String;" =>
            {
                return self.sequence_slice(this, 0, None);
            }
            (
                "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;",
                "append" | "appendCodePoint",
            ) => {
                let raw = match (name, sig.split_once(')').map(|p| p.0), &args[1..]) {
                    ("append", Some("(C"), [v]) | ("appendCodePoint", Some("(I"), [v])
                        if (0xd800..=0xdfff).contains(v) =>
                    {
                        Some(vec![*v as u16])
                    }
                    ("append", Some("(Ljava/lang/String;" | "(Ljava/lang/CharSequence;"), [id]) => {
                        self.string_units.get(id).cloned().flatten()
                    }
                    _ => None,
                };
                if let Some(extra) = raw {
                    let mut u = self.sequence_units(this)?;
                    u.extend(extra);
                    self.store_builder(this, u)?;
                    return Ok(this);
                }
                let text = match (name, sig.split_once(')').map(|p| p.0), &args[1..]) {
                    ("appendCodePoint", Some("(I"), [c]) => {
                        let Some(c) = char::from_u32(*c) else {
                            return self
                                .exception("Ljava/lang/IllegalArgumentException;", "無效碼點");
                        };
                        c.to_string()
                    }
                    ("append", Some("(J"), [_, _]) => (pair(args, 1)? as i64).to_string(),
                    ("append", Some("(D"), [_, _]) => decimal_text(f64::from_bits(pair(args, 1)?)),
                    ("append", Some("([C" | "([CII"), [a, ..]) => {
                        if *a == 0 {
                            return self
                                .exception("Ljava/lang/NullPointerException;", "缺少字元陣列");
                        }
                        let array = self.obj(*a)?;
                        ensure!(array.ty == "[C", "需要字元陣列");
                        let (start, n) = if let [_, _, i, len] = args {
                            (*i as usize, *len as usize)
                        } else {
                            (0, array.items.len())
                        };
                        let Some(data) = array.items.get(start..start.saturating_add(n)) else {
                            return self.exception(
                                "Ljava/lang/IndexOutOfBoundsException;",
                                "字元範圍越界",
                            );
                        };
                        String::from_utf16_lossy(
                            &data.iter().map(|&c| c as u16).collect::<Vec<_>>(),
                        )
                    }
                    ("append", Some("(Ljava/lang/CharSequence;II"), [s, i, end]) => {
                        let units = self.text(*s)?.encode_utf16().collect::<Vec<_>>();
                        let Some(slice) = units.get(*i as usize..*end as usize) else {
                            return self.exception(
                                "Ljava/lang/IndexOutOfBoundsException;",
                                "序列範圍越界",
                            );
                        };
                        String::from_utf16_lossy(slice)
                    }
                    ("append", _, [v]) => self.value_text(sig, *v)?,
                    _ => bail!("不支援此字串附加操作"),
                };
                let s = text;
                if let Some(Some(mut raw)) = self.string_units.remove(&this) {
                    raw.extend(s.encode_utf16());
                    self.store_builder(this, raw)?;
                    return Ok(this);
                }
                self.charge(s.len())?;
                let v = self.obj_mut(this)?;
                ensure!(v.text.len() + s.len() <= 65536, "字串過長");
                v.text += &s;
                return Ok(this);
            }
            ("Ljava/lang/String;", "valueOf") | ("Ljava/lang/Double;", "toString")
                if sig == "(D)Ljava/lang/String;" =>
            {
                return self.string(&decimal_text(f64::from_bits(pair(args, 0)?)));
            }
            ("Ljava/lang/Float;", "toString") if sig == "(F)Ljava/lang/String;" => {
                return self.string(&decimal_text(f32::from_bits(this)));
            }
            ("Ljava/lang/String;", "valueOf") | ("Ljava/lang/Long;", "toString")
                if sig == "(J)Ljava/lang/String;" =>
            {
                return self.string(&(pair(args, 0)? as i64).to_string());
            }
            ("Ljava/lang/String;", "valueOf") | ("Ljava/lang/Integer;", "toString")
                if sig != "()Ljava/lang/String;" =>
            {
                return self.string(&self.value_text(sig, this)?);
            }
            (
                "Ljava/lang/String;"
                | "Landroid/text/SpannableStringBuilder;"
                | "Landroid/text/Editable;"
                | "Landroid/text/SpannableString;"
                | text_layout::SPANNED
                | "Landroid/text/Spanned;"
                | "Ljava/lang/CharSequence;",
                "toString",
            ) => return self.string(&self.text(this)?),
            ("Ljava/lang/String;", "contentEquals")
                if matches!(
                    sig,
                    "(Ljava/lang/CharSequence;)Z" | "(Ljava/lang/StringBuffer;)Z"
                ) =>
            {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "CharSequence");
                }
                return Ok((self.obj(this)?.text == self.obj(arg(1)?)?.text).into());
            }
            ("Ljava/lang/String;", "replace")
                if sig
                    == "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Ljava/lang/String;" =>
            {
                if arg(1)? == 0 || arg(2)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "CharSequence");
                }
                let (source, pattern, value) = (
                    &self.obj(this)?.text,
                    &self.obj(arg(1)?)?.text,
                    &self.obj(arg(2)?)?.text,
                );
                if pattern == value {
                    return Ok(this);
                }
                let count = source.matches(pattern).count();
                if count == 0 {
                    return Ok(this);
                }
                if pattern.is_empty() {
                    ensure!(
                        source.chars().all(|c| c.len_utf16() == 1),
                        "尚未支援在代理碼元間插入文字"
                    );
                }
                let size = source.len() - pattern.len() * count;
                ensure!(
                    size.saturating_add(count.saturating_mul(value.len())) <= 65536,
                    "替換後的文字過長"
                );
                return self.string(&source.replace(pattern, value));
            }
            ("Ljava/lang/String;", "replace") if sig == "(CC)Ljava/lang/String;" => {
                let (old, new) = (arg(1)? as u16, arg(2)? as u16);
                let text = &self.obj(this)?.text;
                if old == new || !text.encode_utf16().any(|c| c == old) {
                    return Ok(this);
                }
                let units: Vec<u16> = text
                    .encode_utf16()
                    .map(|c| if c == old { new } else { c })
                    .collect();
                return self.string(&String::from_utf16(&units).context("尚未支援獨立代理碼元")?);
            }
            ("Ljava/lang/String;", "equals") => return Ok(u32::from(self.equal(this, arg(1)?))),
            (
                "Ljava/lang/String;"
                | "Ljava/lang/StringBuilder;"
                | "Ljava/lang/StringBuffer;"
                | "Landroid/text/SpannableStringBuilder;"
                | "Landroid/text/SpannableString;",
                "length",
            ) => {
                return Ok(self.obj(this)?.text.encode_utf16().count() as u32);
            }
            ("Ljava/lang/String;", "concat") => {
                return self.string(&(self.text(this)? + &self.text(arg(1)?)?));
            }
            ("Ljava/lang/String;", "split" | "matches" | "replaceFirst" | "replaceAll")
            | ("Ljava/util/regex/Pattern;" | "Ljava/util/regex/Matcher;", _) => {
                return self.pattern(m, args);
            }
            ("Landroid/text/TextUtils;", "concat")
                if sig == "([Ljava/lang/CharSequence;)Ljava/lang/CharSequence;" =>
            {
                return self.concat_text(this);
            }
            ("Landroid/text/TextUtils;", "ellipsize")
                if matches!(
                    sig,
                    "(Ljava/lang/CharSequence;Landroid/text/TextPaint;FLandroid/text/TextUtils$TruncateAt;)Ljava/lang/CharSequence;"
                        | "(Ljava/lang/CharSequence;Landroid/text/TextPaint;FLandroid/text/TextUtils$TruncateAt;ZLandroid/text/TextUtils$EllipsizeCallback;)Ljava/lang/CharSequence;"
                ) =>
            {
                return self.ellipsize(args);
            }
            ("Landroid/text/TextUtils;", "join")
                if matches!(
                    sig,
                    "(Ljava/lang/CharSequence;[Ljava/lang/Object;)Ljava/lang/String;"
                        | "(Ljava/lang/CharSequence;Ljava/lang/Iterable;)Ljava/lang/String;"
                ) =>
            {
                let source = arg(1)?;
                if source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少文字集合");
                }
                let delimiter = self.text(this)?;
                let mut out = String::new();
                let iter = if sig.contains("Iterable") {
                    self.invoke(
                        &Member::new("Ljava/lang/Iterable;", "iterator", "()Ljava/util/Iterator;"),
                        &[source],
                        0x72,
                    )? as u32
                } else {
                    0
                };
                for index in 0.. {
                    let id = if iter == 0 {
                        let Some(&v) = self.obj(source)?.items.get(index) else {
                            break;
                        };
                        v
                    } else {
                        if self.invoke(
                            &Member::new("Ljava/util/Iterator;", "hasNext", "()Z"),
                            &[iter],
                            0x72,
                        )? == 0
                        {
                            break;
                        }
                        self.invoke(
                            &Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;"),
                            &[iter],
                            0x72,
                        )? as u32
                    };
                    self.tick()?;
                    if index != 0 {
                        out.push_str(&delimiter);
                    }
                    let text = if id == 0 || self.obj(id)?.ty == "Ljava/lang/String;" {
                        id
                    } else {
                        self.invoke(
                            &Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;"),
                            &[id],
                            0x6e,
                        )? as u32
                    };
                    out.push_str(&self.text(text)?);
                    ensure!(out.len() <= 65536, "結合後的文字過長");
                }
                return self.string(&out);
            }
            ("Landroid/text/TextUtils;", "equals")
                if sig == "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Z" =>
            {
                let other = arg(1)?;
                if this == other {
                    return Ok(1);
                }
                if this == 0 || other == 0 {
                    return Ok(0);
                }
                let plain = |ty: &str| {
                    matches!(
                        ty,
                        "Ljava/lang/String;"
                            | "Ljava/lang/StringBuilder;"
                            | "Ljava/lang/StringBuffer;"
                            | "Landroid/text/SpannableString;"
                            | text_layout::SPANNED
                            | "Landroid/text/SpannableStringBuilder;"
                    )
                };
                let (a, b) = (self.obj(this)?, self.obj(other)?);
                if plain(&a.ty) && plain(&b.ty) {
                    return Ok((a.text == b.text).into());
                }
                let length = Member::new("Ljava/lang/CharSequence;", "length", "()I");
                let at = Member::new("Ljava/lang/CharSequence;", "charAt", "(I)C");
                let n = self.invoke(&length, &[this], 0x72)? as u32;
                if self.invoke(&length, &[other], 0x72)? != u64::from(n) {
                    return Ok(0);
                }
                for i in 0..n {
                    if self.invoke(&at, &[this, i], 0x72)? != self.invoke(&at, &[other, i], 0x72)? {
                        return Ok(0);
                    }
                }
                return Ok(1);
            }
            ("Landroid/text/TextUtils;", "getTrimmedLength")
                if sig == "(Ljava/lang/CharSequence;)I" =>
            {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少文字");
                }
                let length = Member::new("Ljava/lang/CharSequence;", "length", "()I");
                let at = Member::new("Ljava/lang/CharSequence;", "charAt", "(I)C");
                let mut end = self.invoke(&length, &[this], 0x72)? as u32;
                let mut start = 0;
                while start < end && self.invoke(&at, &[this, start], 0x72)? <= 32 {
                    start += 1;
                }
                while start < end && self.invoke(&at, &[this, end - 1], 0x72)? <= 32 {
                    end -= 1;
                }
                return Ok(end - start);
            }
            ("Landroid/text/TextUtils;", "isEmpty") if sig == "(Ljava/lang/CharSequence;)Z" => {
                if this == 0 {
                    return Ok(1);
                }
                return Ok((self.invoke(
                    &Member::new("Ljava/lang/CharSequence;", "length", "()I"),
                    &[this],
                    0x72,
                )? == 0)
                    .into());
            }
            (_, "onContentChanged") if activity && sig == "()V" => (),
            ("Ljava/lang/String;", "isEmpty") => {
                return Ok(u32::from(self.obj(this)?.text.is_empty()));
            }
            (
                "Ljava/util/Collections;",
                "synchronizedList" | "synchronizedMap" | "synchronizedSet",
            ) => return arg(0),
            ("Ljava/util/Arrays;", "copyOf" | "copyOfRange")
                if matches!(
                    sig,
                    "([Ljava/lang/Object;ILjava/lang/Class;)[Ljava/lang/Object;"
                        | "([Ljava/lang/Object;IILjava/lang/Class;)[Ljava/lang/Object;"
                ) =>
            {
                let range = name == "copyOfRange";
                let index = if range { 2 } else { 1 };
                return self.copy_array_as(
                    this,
                    if range { arg(1)? as i32 } else { 0 },
                    arg(index)? as i32,
                    range,
                    Some(arg(index + 1)?),
                );
            }
            ("Ljava/util/Arrays;", "copyOf" | "copyOfRange")
                if sig.starts_with("([") && args.len() == if name == "copyOf" { 2 } else { 3 } =>
            {
                let range = name == "copyOfRange";
                let start = if range { arg(1)? as i32 } else { 0 };
                let end = arg(args.len() - 1)? as i32;
                return self.copy_array(this, start, end, range);
            }
            ("Ljava/lang/Double;", "isNaN" | "isInfinite" | "isFinite") if sig == "(D)Z" => {
                let v = f64::from_bits(pair(args, 0)?);
                return Ok(match name {
                    "isNaN" => v.is_nan(),
                    "isInfinite" => v.is_infinite(),
                    _ => v.is_finite(),
                } as u32);
            }
            ("Ljava/text/MessageFormat;", "format")
                if sig == "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;" =>
            {
                return self.message_format(this, arg(1)?);
            }
            ("Ljava/lang/String;", "format")
                if matches!(
                    sig,
                    "(Ljava/util/Locale;Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;"
                        | "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;"
                ) =>
            {
                let offset = usize::from(sig.starts_with("(Ljava/util/Locale;"));
                if offset > 0 && this != 0 {
                    ensure!(
                        matches!(
                            self.obj(this)?.text.split('_').next(),
                            Some("" | "en" | "zh" | "ja" | "ko")
                        ),
                        "尚未支援此格式化語系"
                    );
                }
                let format = self.text(arg(offset)?)?;
                let values = arg(offset + 1)?;
                let text = self.formatted(&format, values)?;
                return self.string(&text);
            }
            ("Ljava/util/Arrays;", "fill") => {
                let arr = self.obj(this)?;
                ensure!(arr.ty.starts_with('['), "不是陣列");
                let wide = matches!(arr.ty.as_str(), "[J" | "[D");
                let ranged = args.len() == 4 + usize::from(wide);
                let (lo, hi, base) = if ranged {
                    (arg(1)? as usize, arg(2)? as usize, 3)
                } else {
                    (0, arr.array_len(), 1)
                };
                ensure!(
                    args.len() == base + 1 + usize::from(wide),
                    "陣列填充參數無效"
                );
                let a = self.obj_mut(this)?;
                if a.ty == "[B" {
                    a.bytes
                        .get_mut(lo..hi)
                        .context("陣列填充越界")?
                        .fill(arg(base)? as u8);
                    return Ok(0);
                }
                a.items
                    .get_mut(lo..hi)
                    .context("陣列填充越界")?
                    .fill(arg(base)?);
                if wide {
                    a.high_words
                        .get_mut(lo..hi)
                        .context("陣列填充越界")?
                        .fill(arg(base + 1)?);
                }
            }
            ("Ljava/lang/Integer;", "lowestOneBit") if sig == "(I)I" => {
                return Ok(this & this.wrapping_neg());
            }
            ("Ljava/lang/Integer;", "highestOneBit") if sig == "(I)I" => {
                return Ok(if this == 0 {
                    0
                } else {
                    1 << (31 - this.leading_zeros())
                });
            }
            (_, "getClassLoader")
                if (context || owner == "Ljava/lang/Class;")
                    && sig == "()Ljava/lang/ClassLoader;" =>
            {
                if owner == "Ljava/lang/Class;" {
                    return self.defining_loader(&self.obj(this)?.text.clone());
                }
                if let Some((_, loader)) = self.services.package_contexts.get(&this) {
                    return Ok(*loader);
                }
                return self.package_loader();
            }
            ("Ljava/lang/Class;", "forName")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)Ljava/lang/Class;"
                        | "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;"
                ) =>
            {
                let loader = if let Some(&id) = args.get(2) {
                    id
                } else if let Some(frame) = self.call_stack.last() {
                    self.defining_loader(&frame.owner.clone())?
                } else {
                    self.package_loader()?
                };
                return self.class_by_name(this, args.get(1).copied().unwrap_or(1) != 0, loader);
            }
            (dex_loader::PATH, "<init>")
                if matches!(
                    sig,
                    "(Ljava/lang/String;Ljava/lang/ClassLoader;)V"
                        | "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/ClassLoader;)V"
                ) =>
            {
                return self.path_loader(args);
            }
            (dex_loader::LOADER, "<init>")
                if sig
                    == "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/ClassLoader;)V" =>
            {
                return self.path_loader(args);
            }
            ("Ljava/lang/ClassLoader;", "<init>")
                if matches!(sig, "()V" | "(Ljava/lang/ClassLoader;)V") =>
            {
                let parent = if args.len() == 1 {
                    self.system_loader()?
                } else {
                    arg(1)?
                };
                if !self.known_loader(parent) {
                    return self.exception("Ljava/lang/SecurityException;", "未登記的父載入器");
                }
                ensure!(
                    this != parent
                        && !self.delegated_loaders.contains_key(&this)
                        && self.delegated_loaders.len() < 4096,
                    "類別載入器數量或父關係無效"
                );
                self.charge(32)?;
                self.delegated_loaders.insert(this, parent);
                return Ok(0);
            }
            (
                "Ljava/lang/ClassLoader;"
                | dex_loader::BASE
                | dex_loader::PATH
                | dex_loader::LOADER,
                "loadClass",
            ) if matches!(
                sig,
                "(Ljava/lang/String;)Ljava/lang/Class;" | "(Ljava/lang/String;Z)Ljava/lang/Class;"
            ) =>
            {
                let requested = arg(1)?;
                if let Some(&parent) = self.delegated_loaders.get(&this) {
                    if args.len() == 2 {
                        let method = Member::new(
                            "Ljava/lang/ClassLoader;",
                            "loadClass",
                            "(Ljava/lang/String;Z)Ljava/lang/Class;",
                        );
                        return Ok(self.invoke(&method, &[this, requested, 0], 0x6e)? as u32);
                    }
                    let result = if parent == 0 {
                        self.class_by_name(requested, false, 0)
                    } else {
                        let method = Member::new(
                            "Ljava/lang/ClassLoader;",
                            "loadClass",
                            "(Ljava/lang/String;)Ljava/lang/Class;",
                        );
                        self.invoke(&method, &[parent, requested], 0x6e)
                            .map(|v| v as u32)
                    };
                    if let Err(e) = &result
                        && let Some(error) = exceptions::thrown_id(e)
                        && self.obj(error)?.ty == "Ljava/lang/ClassNotFoundException;"
                    {
                        let find = Member::new(
                            "Ljava/lang/ClassLoader;",
                            "findClass",
                            "(Ljava/lang/String;)Ljava/lang/Class;",
                        );
                        return Ok(self.invoke(&find, &[this, requested], 0x6e)? as u32);
                    }
                    return result;
                }
                return self.class_by_name(requested, false, this);
            }
            (
                "Ljava/lang/ClassLoader;"
                | dex_loader::BASE
                | dex_loader::PATH
                | dex_loader::LOADER,
                "findClass" | "findLoadedClass",
            ) if sig == "(Ljava/lang/String;)Ljava/lang/Class;" => {
                return self.find_loader_class(this, arg(1)?, name == "findLoadedClass");
            }
            (
                "Ljava/lang/ClassLoader;"
                | dex_loader::BASE
                | dex_loader::PATH
                | dex_loader::LOADER,
                "getParent",
            ) if sig == "()Ljava/lang/ClassLoader;" => {
                return Ok(self
                    .delegated_loaders
                    .get(&this)
                    .copied()
                    .unwrap_or(self.obj(this)?.listener));
            }
            // Android 的 ClassLoader.resolveClass 不執行額外連結，亦不觸發 <clinit>。
            (
                "Ljava/lang/ClassLoader;"
                | dex_loader::BASE
                | dex_loader::PATH
                | dex_loader::LOADER,
                "resolveClass",
            ) if sig == "(Ljava/lang/Class;)V" => return Ok(0),
            ("Ljava/lang/ClassLoader;", "getSystemClassLoader")
                if sig == "()Ljava/lang/ClassLoader;" =>
            {
                return self.system_loader();
            }
            (
                "Ljava/lang/Class;"
                | "Ljava/lang/reflect/Constructor;"
                | "Ljava/lang/reflect/Method;"
                | "Ljava/lang/reflect/Field;",
                "getDeclaredAnnotations"
                | "getAnnotations"
                | "getAnnotation"
                | "getDeclaredAnnotation"
                | "isAnnotationPresent"
                | "getParameterAnnotations"
                | "getDefaultValue"
                | "isAnnotation",
            ) => {
                return self.annotation_api(m, args);
            }
            ("Ljava/lang/Class;", "isInterface" | "isEnum" | "isSynthetic" | "getModifiers")
                if sig == if name == "getModifiers" { "()I" } else { "()Z" } =>
            {
                let ty = self.text(this)?;
                let flags = if ty.starts_with('[') || ty.len() == 1 {
                    0x411
                } else if self.provided(&ty) {
                    types::class_flags(&ty)
                        .with_context(|| format!("SDK 未提供 {ty} 的型別旗標"))?
                } else {
                    self.class(&ty)?.1.flags
                };
                return Ok(match name {
                    "isInterface" => (flags & 0x200 != 0).into(),
                    "isEnum" => (flags & 0x4000 != 0).into(),
                    "isSynthetic" => (flags & 0x1000 != 0).into(),
                    _ => flags & 0xffff,
                });
            }
            ("Ljava/io/ObjectStreamField;", "<init>")
                if matches!(
                    sig,
                    "(Ljava/lang/String;Ljava/lang/Class;)V"
                        | "(Ljava/lang/String;Ljava/lang/Class;Z)V"
                ) =>
            {
                let (label, ty) = (arg(1)?, arg(2)?);
                if label == 0 || ty == 0 {
                    return self.exception(
                        "Ljava/lang/NullPointerException;",
                        "缺少序列化欄位名稱或型別",
                    );
                }
                ensure!(
                    self.obj(label)?.ty == "Ljava/lang/String;"
                        && self.obj(ty)?.ty == "Ljava/lang/Class;",
                    "序列化欄位型別不符"
                );
                let o = self.obj_mut(this)?;
                o.listener = label;
                o.id = ty;
                o.scalar = u64::from(args.get(3).is_some_and(|v| *v != 0));
            }
            ("Ljava/io/ObjectStreamField;", _) => {
                let o = self.obj(this)?;
                let ty = &self.obj(o.id)?.text;
                let code = *ty.as_bytes().first().context("序列化欄位型別為空")?;
                let primitive = !matches!(code, b'[' | b'L');
                return match (name, sig) {
                    ("getName", "()Ljava/lang/String;") => Ok(o.listener),
                    ("getType", "()Ljava/lang/Class;") => Ok(o.id),
                    ("getTypeCode", "()C") => Ok(code.into()),
                    ("getTypeString", "()Ljava/lang/String;") => {
                        if primitive {
                            Ok(0)
                        } else {
                            self.string(&ty.clone())
                        }
                    }
                    ("isPrimitive", "()Z") => Ok(primitive.into()),
                    ("isUnshared", "()Z") => Ok(o.scalar as u32),
                    ("compareTo", "(Ljava/lang/Object;)I") => {
                        let other = self.obj(arg(1)?)?;
                        ensure!(other.ty == owner, "序列化欄位比較型別不符");
                        let other_primitive = self.obj(other.id)?.text.len() == 1;
                        if primitive != other_primitive {
                            return Ok(if primitive { u32::MAX } else { 1 });
                        }
                        let (a, b) = (o.listener, other.listener);
                        self.api(
                            &Member::new(
                                "Ljava/lang/String;",
                                "compareTo",
                                "(Ljava/lang/String;)I",
                            ),
                            &[a, b],
                        )
                    }
                    _ => bail!("尚未支援此序列化欄位操作"),
                };
            }
            ("Ljava/lang/Class;", "isPrimitive") if sig == "()Z" => {
                return Ok(matches!(
                    self.obj(this)?.text.as_str(),
                    "V" | "Z" | "B" | "S" | "C" | "I" | "J" | "F" | "D"
                )
                .into());
            }
            ("Ljava/lang/Class;", "isArray") if sig == "()Z" => {
                return Ok(self.obj(this)?.text.starts_with('[').into());
            }
            ("Ljava/lang/Class;", "getComponentType") if sig == "()Ljava/lang/Class;" => {
                let ty = self.text(this)?;
                return match ty.strip_prefix('[') {
                    Some(component) => self.class_value(component),
                    None => Ok(0),
                };
            }
            (
                "Ljava/lang/Class;",
                "getEnclosingMethod"
                | "getEnclosingConstructor"
                | "getEnclosingClass"
                | "getDeclaringClass",
            ) if matches!(
                (name, sig),
                (
                    "getEnclosingClass" | "getDeclaringClass",
                    "()Ljava/lang/Class;"
                ) | ("getEnclosingMethod", "()Ljava/lang/reflect/Method;")
                    | (
                        "getEnclosingConstructor",
                        "()Ljava/lang/reflect/Constructor;"
                    )
            ) =>
            {
                return self.enclosing(&self.text(this)?, name);
            }
            ("Ljava/lang/Class;", "getInterfaces") if sig == "()[Ljava/lang/Class;" => {
                return self.reflected_interfaces(&self.text(this)?);
            }
            ("Ljava/lang/Class;", "getGenericSuperclass" | "getSuperclass")
                if matches!(
                    (name, sig),
                    ("getGenericSuperclass", "()Ljava/lang/reflect/Type;")
                        | ("getSuperclass", "()Ljava/lang/Class;")
                ) =>
            {
                return self.reflected_parent(&self.text(this)?, name == "getGenericSuperclass");
            }
            (annotations::WILDCARD, "getUpperBounds" | "getLowerBounds")
                if sig == "()[Ljava/lang/reflect/Type;" =>
            {
                let obj = self.obj(this)?;
                let bound = if name == "getUpperBounds" {
                    obj.listener
                } else {
                    obj.id
                };
                let array = self.array("[Ljava/lang/reflect/Type;", usize::from(bound != 0))?;
                if bound != 0 {
                    self.obj_mut(array)?.items[0] = bound;
                }
                return Ok(array);
            }
            (annotations::PARAMETERIZED, "getRawType") if sig == "()Ljava/lang/reflect/Type;" => {
                return Ok(self.obj(this)?.listener);
            }
            (annotations::PARAMETERIZED, "getOwnerType") if sig == "()Ljava/lang/reflect/Type;" => {
                return self.enclosing(&self.text(self.obj(this)?.listener)?, "getDeclaringClass");
            }
            (annotations::PARAMETERIZED, "getActualTypeArguments")
                if sig == "()[Ljava/lang/reflect/Type;" =>
            {
                let values = self.obj(this)?.items.clone();
                let result = self.array("[Ljava/lang/reflect/Type;", values.len())?;
                self.obj_mut(result)?.items = values;
                return Ok(result);
            }
            ("Ljava/lang/Class;", "isAnonymousClass" | "isLocalClass" | "isMemberClass")
                if sig == "()Z" =>
            {
                let ty = self.text(this)?;
                if !ty.starts_with('L') {
                    return Ok(0);
                }
                if self.provided(&ty) {
                    // SDK 的公開型別沒有匿名類別或區域類別。
                    return Ok((name == "isMemberClass" && ty.contains('$')).into());
                }
                let (index, class) = self.class(&ty)?;
                let (index, offset) = (*index, class.annotations);
                let nesting = self.dex[index].nesting(offset)?;
                return Ok(match name {
                    "isAnonymousClass" => nesting.anonymous,
                    "isLocalClass" => nesting.local(),
                    _ => nesting.member(),
                }
                .into());
            }
            ("Ljava/lang/Class;", "isAssignableFrom") if sig == "(Ljava/lang/Class;)Z" => {
                let other = arg(1)?;
                if other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "Class");
                }
                return self
                    .subtype(self.text(other)?, &self.text(this)?)
                    .map(u32::from);
            }
            ("Ljava/lang/Class;", "asSubclass")
                if sig == "(Ljava/lang/Class;)Ljava/lang/Class;" =>
            {
                let base = arg(1)?;
                if base == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "Class");
                }
                if !self.subtype(self.text(this)?, &self.text(base)?)? {
                    return self.exception("Ljava/lang/ClassCastException;", &self.text(this)?);
                }
                return Ok(this);
            }
            ("Ljava/lang/Class;", "cast" | "isInstance") => {
                let ty = self.text(this)?;
                let obj = arg(1)?;
                let valid = obj != 0 && self.is_type(obj, &ty)?;
                if name == "isInstance" {
                    return Ok(valid as u32);
                }
                if obj != 0 && !valid {
                    return self.exception(
                        "Ljava/lang/ClassCastException;",
                        &format!("無法轉型為 {ty}"),
                    );
                }
                return Ok(obj);
            }
            ("Ljava/lang/Class;", "newInstance") if sig == "()Ljava/lang/Object;" => {
                return self.new_reflected_instance(&self.text(this)?);
            }
            ("Ljava/lang/Class;", "getMethods" | "getDeclaredMethods")
                if sig == "()[Ljava/lang/reflect/Method;" =>
            {
                return self.reflect_methods(&self.text(this)?, name == "getMethods");
            }
            (
                "Ljava/lang/reflect/Method;"
                | "Ljava/lang/reflect/Field;"
                | "Ljava/lang/reflect/Constructor;",
                "getDeclaringClass",
            ) if sig == "()Ljava/lang/Class;" => {
                let owner = self
                    .obj(this)?
                    .member
                    .as_ref()
                    .context("缺少成員")?
                    .owner
                    .clone();
                return self.class_value(&owner);
            }
            ("Ljava/lang/reflect/Method;", "getReturnType") if sig == "()Ljava/lang/Class;" => {
                let ty = self
                    .obj(this)?
                    .member
                    .as_ref()
                    .context("缺少方法")?
                    .sig
                    .split_once(')')
                    .context("缺少回傳型別")?
                    .1
                    .to_owned();
                return self.class_value(&ty);
            }
            ("Ljava/lang/reflect/Method;", "isBridge" | "isSynthetic" | "isVarArgs")
            | ("Ljava/lang/reflect/Constructor;", "isSynthetic" | "isVarArgs")
            | ("Ljava/lang/reflect/Field;", "isSynthetic" | "isEnumConstant")
                if sig == "()Z" =>
            {
                let bit = match name {
                    "isEnumConstant" => 0x4000,
                    "isBridge" => 0x40,
                    "isVarArgs" => 0x80,
                    _ => 0x1000,
                };
                return Ok((self.obj(this)?.scalar & bit != 0).into());
            }
            ("Ljava/lang/Class;", "getConstructors" | "getDeclaredConstructors")
                if sig == "()[Ljava/lang/reflect/Constructor;" =>
            {
                return self.reflect_constructors(&self.text(this)?, name == "getConstructors");
            }
            (
                "Ljava/lang/reflect/Constructor;" | "Ljava/lang/reflect/Method;",
                "getParameterTypes",
            ) if sig == "()[Ljava/lang/Class;" => {
                let values = self.obj(this)?.items.clone();
                let array = self.array("[Ljava/lang/Class;", values.len())?;
                self.obj_mut(array)?.items = values;
                return Ok(array);
            }
            (
                "Ljava/lang/reflect/Constructor;" | "Ljava/lang/reflect/Method;",
                "getParameterCount",
            ) if sig == "()I" => return Ok(self.obj(this)?.items.len() as u32),
            ("Ljava/lang/Class;", "getConstructor" | "getDeclaredConstructor")
                if sig == "([Ljava/lang/Class;)Ljava/lang/reflect/Constructor;" =>
            {
                return self.reflect_executable(
                    &self.text(this)?,
                    None,
                    arg(1)?,
                    name == "getConstructor",
                );
            }
            ("Ljava/lang/reflect/Array;", "newInstance")
                if sig == "(Ljava/lang/Class;[I)Ljava/lang/Object;" =>
            {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少陣列維度");
                }
                let shape = self.obj(arg(1)?)?;
                ensure!(shape.ty == "[I", "維度必須為 int[]");
                return self.reflect_array(this, &shape.items.clone());
            }
            ("Ljava/lang/reflect/Array;", "newInstance")
                if sig == "(Ljava/lang/Class;I)Ljava/lang/Object;" =>
            {
                return self.reflect_array(this, &[arg(1)?]);
            }
            ("Ljava/lang/reflect/Constructor;", "newInstance")
                if sig == "([Ljava/lang/Object;)Ljava/lang/Object;" =>
            {
                return self.invoke_method(this, 0, arg(1)?);
            }
            ("Ljava/lang/Class;", "getMethod" | "getDeclaredMethod")
                if sig == "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;" =>
            {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "name");
                }
                return self.reflect_method(
                    &self.text(this)?,
                    &self.text(arg(1)?)?,
                    arg(2)?,
                    name == "getMethod",
                );
            }
            ("Ljava/lang/reflect/Method;", "invoke")
                if sig == "(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;" =>
            {
                return self.invoke_method(this, arg(1)?, arg(2)?);
            }
            (
                "Ljava/lang/reflect/InvocationTargetException;",
                "getCause" | "getTargetException",
            ) if sig == "()Ljava/lang/Throwable;" => return Ok(self.obj(this)?.listener),
            ("Ljava/lang/Class;", "getDeclaredFields") if sig == "()[Ljava/lang/reflect/Field;" => {
                let class = self.text(this)?;
                let fields = self.reflect_fields(&class)?;
                let array = self.array("[Ljava/lang/reflect/Field;", fields.len())?;
                for (i, (key, flags)) in fields.into_iter().enumerate() {
                    let id = self.reflect_field(key, flags)?;
                    self.obj_mut(array)?.items[i] = id;
                }
                return Ok(array);
            }
            ("Ljava/lang/Class;", "getDeclaredField" | "getField")
                if sig == "(Ljava/lang/String;)Ljava/lang/reflect/Field;" =>
            {
                let class = self.text(this)?;
                let field = self.text(arg(1)?)?;
                return self.field_by_name(class, &field, name == "getField");
            }
            ("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "newUpdater") => {
                let class = self.text(this)?;
                let field = self.text(arg(2)?)?;
                let ty = self.text(arg(1)?)?;
                if !self.provided(&class)
                    && ty.starts_with(['L', '['])
                    && let Some((key, _)) = self
                        .class(&class)?
                        .1
                        .declared
                        .iter()
                        .find(|(k, f)| k.name == field && k.sig == ty && **f & 8 == 0)
                {
                    let key = key.clone();
                    let id = self.named(owner, &field)?;
                    self.bind_member(id, key)?;
                    return Ok(id);
                }
                return self.exception("Ljava/lang/RuntimeException;", &field);
            }
            (
                "Ljava/lang/reflect/Field;"
                | "Ljava/lang/reflect/Method;"
                | "Ljava/lang/reflect/Constructor;",
                "setAccessible",
            ) if sig == "(Z)V" => {
                let accessible = arg(1)? != 0;
                let obj = self.obj_mut(this)?;
                ensure!(obj.member.is_some(), "無效的反射成員");
                obj.scalar = (obj.scalar & 0xffffffff) | ((accessible as u64) << 32);
                return Ok(0);
            }
            (
                "Ljava/lang/reflect/Field;"
                | "Ljava/lang/reflect/Method;"
                | "Ljava/lang/reflect/Constructor;",
                "isAccessible",
            ) if sig == "()Z" => {
                return Ok((self.obj(this)?.scalar >> 32) as u32);
            }
            (
                "Ljava/lang/reflect/Field;"
                | "Ljava/lang/reflect/Method;"
                | "Ljava/lang/reflect/Constructor;",
                "getModifiers",
            ) if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            ("Ljava/lang/reflect/Modifier;", _) if sig == "(I)Z" => {
                let mask = match name {
                    "isPublic" => 1,
                    "isPrivate" => 2,
                    "isProtected" => 4,
                    "isStatic" => 8,
                    "isFinal" => 0x10,
                    "isSynchronized" => 0x20,
                    "isVolatile" => 0x40,
                    "isTransient" => 0x80,
                    "isNative" => 0x100,
                    "isInterface" => 0x200,
                    "isAbstract" => 0x400,
                    "isStrict" => 0x800,
                    _ => bail!("不支援此修飾詞判斷"),
                };
                return Ok(u32::from(arg(0)? & mask != 0));
            }
            ("Ljava/lang/reflect/Field;", "set")
                if sig == "(Ljava/lang/Object;Ljava/lang/Object;)V" =>
            {
                return self.reflect_write(this, arg(1)?, arg(2)?);
            }
            ("Ljava/lang/reflect/Field;", "get")
                if sig == "(Ljava/lang/Object;)Ljava/lang/Object;" =>
            {
                return self.reflect_read(this, arg(1)?);
            }
            ("Ljava/lang/Runnable;", "run")
                if self.obj(this)?.ty == "Ljava/lang/Runnable;"
                    && self.obj(this)?.text == "strict-mode" =>
            {
                return self.deliver_violation(this);
            }
            ("Ljava/lang/Runnable;", "run")
                if self.obj(this)?.ty == "Ljava/lang/Runnable;"
                    && self.obj(this)?.listener != 0
                    && self.obj(this)?.text == "thermal" =>
            {
                let listener = self.obj(this)?.listener;
                if self.thermal_listeners.get(&listener) == Some(&this) {
                    self.invoke(
                        &Member::new(
                            "Landroid/os/PowerManager$OnThermalStatusChangedListener;",
                            "onThermalStatusChanged",
                            "(I)V",
                        ),
                        &[listener, 0],
                        0x72,
                    )?;
                }
                return Ok(0);
            }
            ("Ljava/lang/Runnable;", "run")
                if self.obj(this)?.id != 0 && self.obj(this)?.ty == "Ljava/lang/Runnable;" =>
            {
                self.deliver_connection(self.obj(this)?.id)?;
                return Ok(0);
            }
            (async_task::TY, _) | ("Ljava/lang/Runnable;", "run") => {
                return self.async_api(m, args);
            }
            (jni::MEMORY, _) => return Ok(self.memory_access(m, args)? as u32),
            (reflection::ATOMIC, _) => return Ok(self.atomic_field(name, sig, args)? as u32),
            ("Ljava/lang/reflect/Field;", "getType") => {
                let ty = self
                    .obj(this)?
                    .member
                    .as_ref()
                    .context("缺少欄位")?
                    .sig
                    .clone();
                return self.class_value(&ty);
            }
            (
                "Ljava/lang/reflect/Field;"
                | "Ljava/lang/reflect/Method;"
                | "Ljava/lang/reflect/Constructor;",
                "getName",
            ) => {
                return self.string(&self.text(this)?);
            }
            (
                "Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;",
                "get" | "getAndSet" | "set" | "lazySet" | "compareAndSet",
            ) => {
                let key = self
                    .obj(this)?
                    .member
                    .as_deref()
                    .cloned()
                    .context("缺少欄位")?;
                let id = arg(1)?;
                ensure!(self.is_type(id, &key.owner)?, "原子欄位物件不符");
                let old = *self.obj(id)?.fields.get(&key).unwrap_or(&0) as u32;
                if name == "get" {
                    return Ok(old);
                }
                if name == "compareAndSet" && old != arg(2)? {
                    return Ok(0);
                }
                let new = arg(if name == "compareAndSet" { 3 } else { 2 })?;
                ensure!(new == 0 || self.is_type(new, &key.sig)?, "原子參照型別不符");
                if !self.obj(id)?.fields.contains_key(&key) {
                    self.charge(key.name.len() + key.owner.len() + key.sig.len() + 96)?;
                }
                self.obj_mut(id)?.fields.insert(key, new.into());
                return Ok(if name == "getAndSet" {
                    old
                } else {
                    u32::from(name == "compareAndSet")
                });
            }
            ("Ljava/lang/Class;", "getPackage") if sig == "()Ljava/lang/Package;" => {
                let raw = &self.obj(this)?.text;
                let scope = dex::scope(raw);
                let ty = dex::unqualified(raw);
                let Some((package, _)) = ty.strip_prefix('L').and_then(|ty| ty.rsplit_once('/'))
                else {
                    return Ok(0);
                };
                let name = package.replace('/', ".");
                let key = format!("{scope}:{name}");
                if let Some(id) = self.package_values.get(&key) {
                    return Ok(*id);
                }
                let id = self.named("Ljava/lang/Package;", &name)?;
                self.package_values.insert(key, id);
                return Ok(id);
            }
            ("Ljava/lang/Package;", "getName") if sig == "()Ljava/lang/String;" => {
                return self.string(&self.obj(this)?.text.clone());
            }
            ("Ljava/lang/Class;", "getCanonicalName") if sig == "()Ljava/lang/String;" => {
                let raw = self.text(this)?;
                let ty = raw.trim_start_matches('[');
                let dimensions = raw.len() - ty.len();
                let visible = dex::unqualified(ty);
                let mut name = match visible.as_str() {
                    "V" => "void",
                    "Z" => "boolean",
                    "B" => "byte",
                    "C" => "char",
                    "S" => "short",
                    "I" => "int",
                    "F" => "float",
                    "J" => "long",
                    "D" => "double",
                    _ => visible
                        .strip_prefix('L')
                        .and_then(|s| s.strip_suffix(';'))
                        .context("類別名稱錯誤")?,
                }
                .replace('/', ".");
                if ty.starts_with('L') && !self.provided(ty) {
                    let (index, class) = self.class(ty)?;
                    let (index, offset) = (*index, class.annotations);
                    let nesting = self.dex[index].nesting(offset)?;
                    if nesting.anonymous || nesting.local() {
                        return Ok(0);
                    }
                    if nesting.member() {
                        name = name.replace('$', ".");
                    }
                } else {
                    name = name.replace('$', ".");
                }
                name.push_str(&"[]".repeat(dimensions));
                return self.string(&name);
            }
            ("Ljava/lang/Class;", "getName" | "getSimpleName" | "toString") => {
                let raw = dex::unqualified(&self.text(this)?);
                let mut text = raw
                    .strip_prefix('L')
                    .and_then(|s| s.strip_suffix(';'))
                    .unwrap_or(&raw)
                    .replace('/', ".");
                if name == "getSimpleName" {
                    text = text.rsplit(['.', '$']).next().unwrap_or("").into();
                }
                if name == "toString" {
                    text = format!("class {text}");
                }
                return self.string(&text);
            }
            ("Ljava/lang/String;", "hashCode") => {
                if let Some(Some(words)) = self.string_units.get(&this) {
                    return Ok(words.iter().fold(0u32, |hash, &c| {
                        hash.wrapping_mul(31).wrapping_add(c as u32)
                    }));
                }
                return Ok(services::string_hash(&self.obj(this)?.text));
            }
            ("Ljava/lang/Integer;", "parseInt")
            | ("Ljava/lang/Short;", "parseShort")
            | ("Ljava/lang/Byte;", "parseByte")
                if sig.starts_with("(Ljava/lang/String;)")
                    || sig.starts_with("(Ljava/lang/String;I)") =>
            {
                return Ok(self.parse_integral(
                    args,
                    match name {
                        "parseInt" => 32,
                        "parseShort" => 16,
                        _ => 8,
                    },
                )? as u32);
            }
            ("Ljava/util/ArrayList;" | "Ljava/util/concurrent/CopyOnWriteArrayList;", "add")
                if sig.starts_with("(Ljava/lang/Object;") =>
            {
                self.charge(4)?;
                self.obj_mut(this)?.items.push(arg(1)?);
                return Ok(1);
            }
            (
                "Ljava/util/ArrayList;"
                | "Ljava/util/concurrent/CopyOnWriteArrayList;"
                | "Ljava/util/HashSet;"
                | "Ljava/util/LinkedHashSet;"
                | "Ljava/util/concurrent/CopyOnWriteArraySet;",
                "size",
            ) if sig == "()I" => {
                return Ok(self.obj(this)?.items.len() as u32);
            }

            (_, "registerComponentCallbacks" | "unregisterComponentCallbacks")
                if context && sig == "(Landroid/content/ComponentCallbacks;)V" =>
            {
                let listener = arg(1)?;
                self.obj(listener)?;
                if name == "registerComponentCallbacks" {
                    self.charge(4)?;
                    self.view_mut(self.application)?.watchers.push(listener);
                } else {
                    self.view_mut(self.application)?
                        .watchers
                        .retain(|&id| id != listener);
                }
            }
            (
                "Landroid/widget/NumberPicker;",
                "setMinValue"
                | "setMaxValue"
                | "setValue"
                | "getMinValue"
                | "getMaxValue"
                | "getValue"
                | "setWrapSelectorWheel"
                | "getWrapSelectorWheel",
            ) => {
                let picker = self.obj_mut(this)?;
                if picker.items.is_empty() {
                    picker.items = vec![0, 0, 0, 0];
                }
                ensure!(picker.items.len() == 4, "數字選擇器狀態錯誤");
                let index = match name {
                    "setMinValue" | "getMinValue" => 0,
                    "setMaxValue" | "getMaxValue" => 1,
                    "setWrapSelectorWheel" | "getWrapSelectorWheel" => 3,
                    _ => 2,
                };
                if name.starts_with("get") {
                    return Ok(picker.items[index]);
                }
                let value = arg(1)?;
                if index <= 1 && (value as i32) < 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "數字選擇器上下限必須非負",
                    );
                }
                picker.items[index] = value;
                let (lo, hi) = (picker.items[0], picker.items[1]);
                if lo <= hi {
                    picker.items[2] = (picker.items[2] as i32).clamp(lo as i32, hi as i32) as u32;
                    picker.text = picker.items[2].to_string();
                }
            }
            ("Landroid/app/Application;", "onCreate") if sig == "()V" => (),
            ("Landroid/content/ContextWrapper;", "<init>") | (_, "attachBaseContext")
                if context && sig == "(Landroid/content/Context;)V" =>
            {
                let base = arg(1)?;
                if base != 0 {
                    self.obj(base)?;
                }
                if name == "attachBaseContext" && self.obj(this)?.base_context != 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "已經指定基礎環境");
                }
                self.obj_mut(this)?.base_context = base;
            }
            // 基底回呼不會替換最初的 Intent，Activity 可自行呼叫 setIntent。
            (_, "onNewIntent") if activity && sig == "(Landroid/content/Intent;)V" => (),
            (_, "onPostCreate") if activity && sig == "(Landroid/os/Bundle;)V" => (),
            (_, "onPostResume") if activity && sig == "()V" => (),
            (_, "onCreate" | "onStart" | "onResume" | "onPause" | "onStop" | "onDestroy")
                if activity =>
            {
                ()
            }
            (_, "requestWindowFeature") if activity && sig == "(I)Z" => {
                let window = self.api(
                    &Member::new(
                        "Landroid/app/Activity;",
                        "getWindow",
                        "()Landroid/view/Window;",
                    ),
                    &[this],
                )?;
                return self.api(
                    &Member::new("Landroid/view/Window;", "requestFeature", "(I)Z"),
                    &[window, arg(1)?],
                );
            }
            ("Landroid/view/Window;", "requestFeature" | "hasFeature") if sig == "(I)Z" => {
                let feature = arg(1)?;
                if feature > 13 {
                    return Ok(0);
                }
                // 預設啟用選項面板與內容選單。無標題優先於視窗動作列。
                let mut mask = self.obj(this)?.id | 0x41;
                if name == "requestFeature" {
                    if feature == 8 && mask & 2 != 0 {
                        return Ok(0);
                    }
                    if feature == 1 {
                        mask &= !(1 << 8);
                    }
                    mask |= 1 << feature;
                    self.obj_mut(this)?.id = mask;
                }
                return Ok(((mask & (1 << feature)) != 0).into());
            }
            // 桌面尚無可開啟的外部選單面板，關閉未開啟的面板不派送回呼。
            ("Landroid/view/MenuInflater;", "<init>") if sig == "(Landroid/content/Context;)V" => {
                let context = arg(1)?;
                self.obj(context)?;
                self.obj_mut(this)?.base_context = context;
            }
            (_, "getMenuInflater") if activity && sig == "()Landroid/view/MenuInflater;" => {
                let field = Member::new(
                    "Landroid/app/Activity;",
                    "mMenuInflater",
                    "Landroid/view/MenuInflater;",
                );
                if let Some(&id) = self.obj(this)?.fields.get(&field) {
                    return Ok(id as u32);
                }
                let id = self.named(&field.sig, "")?;
                self.obj_mut(id)?.base_context = this;
                self.put_instance_field(this, &field, id.into())?;
                return Ok(id);
            }
            (_, "onCreatePanelMenu") if activity && sig == "(ILandroid/view/Menu;)Z" => {
                if arg(1)? != 0 {
                    return Ok(0);
                }
                return self
                    .invoke(
                        &Member::new(
                            "Landroid/app/Activity;",
                            "onCreateOptionsMenu",
                            "(Landroid/view/Menu;)Z",
                        ),
                        &[this, arg(2)?],
                        0x6e,
                    )
                    .map(|v| v as u32);
            }
            (_, "onPreparePanel")
                if activity && sig == "(ILandroid/view/View;Landroid/view/Menu;)Z" =>
            {
                if arg(1)? != 0 || arg(3)? == 0 {
                    return Ok(1);
                }
                return self
                    .invoke(
                        &Member::new(
                            "Landroid/app/Activity;",
                            "onPrepareOptionsMenu",
                            "(Landroid/view/Menu;)Z",
                        ),
                        &[this, arg(3)?],
                        0x6e,
                    )
                    .map(|v| v as u32);
            }
            (_, "onCreateOptionsMenu" | "onPrepareOptionsMenu")
                if activity && sig == "(Landroid/view/Menu;)Z" =>
            {
                return Ok(1);
            }
            (_, "onCreatePanelView") if activity && sig == "(I)Landroid/view/View;" => {
                return Ok(0);
            }
            (_, "onMenuOpened") if activity && sig == "(ILandroid/view/Menu;)Z" => return Ok(1),
            (_, "onPanelClosed") if activity && sig == "(ILandroid/view/Menu;)V" => {
                let event = match arg(1)? {
                    0 => Some("onOptionsMenuClosed"),
                    6 => Some("onContextMenuClosed"),
                    _ => None,
                };
                if let Some(event) = event {
                    self.invoke(
                        &Member::new("Landroid/app/Activity;", event, "(Landroid/view/Menu;)V"),
                        &[this, arg(2)?],
                        0x6e,
                    )?;
                }
            }
            (_, "onMenuItemSelected") if activity && sig == "(ILandroid/view/MenuItem;)Z" => {
                let event = match arg(1)? {
                    0 => "onOptionsItemSelected",
                    6 => "onContextItemSelected",
                    _ => return Ok(0),
                };
                return self
                    .invoke(
                        &Member::new(
                            "Landroid/app/Activity;",
                            event,
                            "(Landroid/view/MenuItem;)Z",
                        ),
                        &[this, arg(2)?],
                        0x6e,
                    )
                    .map(|v| v as u32);
            }
            (_, "onOptionsItemSelected" | "onContextItemSelected")
                if activity && sig == "(Landroid/view/MenuItem;)Z" =>
            {
                return Ok(0);
            }
            (_, "onOptionsMenuClosed" | "onContextMenuClosed")
                if activity && sig == "(Landroid/view/Menu;)V" =>
            {
                return Ok(0);
            }
            (_, "closeOptionsMenu" | "closeContextMenu") if activity && sig == "()V" => {}
            ("Landroid/view/Window;", "closePanel") if sig == "(I)V" => {}
            (
                _,
                "createDeviceProtectedStorageContext" | "createCredentialProtectedStorageContext",
            ) if context && sig == "()Landroid/content/Context;" => {
                let id = self.named("Landroid/content/Context;", "")?;
                if self.is_restricted(this)? {
                    self.charge(16)?;
                    self.services.restricted_contexts.insert(id);
                }
                if name == "createDeviceProtectedStorageContext" {
                    self.charge(16)?;
                    self.services.device_storage.insert(id);
                }
                return Ok(id);
            }
            (_, "isRestricted") if context && sig == "()Z" => {
                return Ok(self.is_restricted(this)?.into());
            }
            (_, "isDeviceProtectedStorage") if context && sig == "()Z" => {
                return Ok(self.device_storage(this)?.into());
            }
            (_, "isCredentialProtectedStorage") if context && sig == "()Z" => {
                return Ok((!self.device_storage(this)?).into());
            }
            (_, "getApplicationContext") if context && sig == "()Landroid/content/Context;" => {
                // 逐層委派給包裝的環境，讓模組可以傳回自己的 Application。
                let mut current = this;
                for _ in 0..128 {
                    let base = self.obj(current)?.base_context;
                    if base == 0 || self.obj(current)?.ty == "Landroid/content/Context;" {
                        return Ok(self.application);
                    }
                    let mut method = Member::new(&self.obj(base)?.ty, name, sig);
                    if self.resolve(&mut method)? {
                        return Ok(self.invoke(
                            &Member::new("Landroid/content/Context;", name, sig),
                            &[base],
                            0x6e,
                        )? as u32);
                    }
                    current = base;
                }
                return self.exception("Ljava/lang/IllegalStateException;", "環境包裝過深或循環");
            }
            (_, "getApplication") if activity || owner == "Landroid/app/Service;" => {
                return Ok(self.application);
            }
            (_, "getBaseContext") if context && sig == "()Landroid/content/Context;" => {
                return Ok(self.obj(this)?.base_context);
            }
            (
                _,
                "getComponentName"
                | "getRequestedOrientation"
                | "setRequestedOrientation"
                | "getIntent"
                | "setIntent"
                | "startActivityForResult"
                | "setResult"
                | "setTaskDescription"
                | "isTaskRoot"
                | "reportFullyDrawn"
                | "getTaskId"
                | "getCallingActivity"
                | "getCallingPackage"
                | "getReferrer"
                | "isChild"
                | "isInMultiWindowMode"
                | "isInPictureInPictureMode"
                | "getParent"
                | "finishAffinity"
                | "finishAfterTransition"
                | "isFinishing"
                | "isDestroyed"
                | "finish"
                | "onBackPressed"
                | "onActivityResult"
                | "onRestart",
            ) if activity => return self.activity_api(m, args),
            (_, "startActivity") if context => return self.activity_api(m, args),
            (_, "getPackageManager") if context => {
                return self.named("Landroid/content/pm/PackageManager;", "");
            }
            (_, "revokeUriPermission")
                if context
                    && matches!(
                        sig,
                        "(Landroid/net/Uri;I)V" | "(Ljava/lang/String;Landroid/net/Uri;I)V"
                    ) =>
            {
                // 工作階段沒有授予 URI 權限，撤銷不會改動主機或提供者的權限。
                let uri = arg(if args.len() == 4 { 2 } else { 1 })?;
                if uri == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "URI 不可為空");
                }
                self.obj(uri)?;
                return Ok(0);
            }
            (_, "checkUriPermission") if context && sig == "(Landroid/net/Uri;III)I" => {
                // 這個多載僅查詢明確授予的 URI 權限。目前工作階段沒有 URI 授權來源，
                // 即使呼叫端能讀取提供者，也不能據此推定有可轉交的 URI 授權。
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "URI 不可為空");
                }
                return Ok(u32::MAX);
            }
            (_, "checkPermission") if context && sig == "(Ljava/lang/String;II)I" => {
                if arg(1)? == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "權限名稱不可為空");
                }
                return Ok(
                    if arg(3)? == self.process_uid()
                        && self.local_permission(&self.obj(arg(1)?)?.text)
                    {
                        0
                    } else {
                        u32::MAX
                    },
                );
            }
            (_, "checkSelfPermission" | "checkCallingOrSelfPermission")
                if context && sig == "(Ljava/lang/String;)I" =>
            {
                return Ok(if self.local_permission(&self.obj(arg(1)?)?.text) {
                    0
                } else {
                    u32::MAX
                });
            }
            (_, "shouldShowRequestPermissionRationale")
                if activity && sig == "(Ljava/lang/String;)Z" =>
            {
                return Ok(0);
            }
            (_, "requestPermissions") if activity && sig == "([Ljava/lang/String;I)V" => {
                let names = arg(1)?;
                ensure!(
                    self.obj(names)?.ty == "[Ljava/lang/String;" && self.permissions.len() < 32,
                    "權限要求無效"
                );
                self.permissions.push((this, arg(2)?, names));
            }
            (_, "onRequestPermissionsResult") if activity && sig == "(I[Ljava/lang/String;[I)V" => {
                ()
            }
            (_, "getTitle") if activity && sig == "()Ljava/lang/CharSequence;" => {
                if self.obj(this)?.items.is_empty() {
                    let class = self
                        .obj(this)?
                        .ty
                        .trim_start_matches('L')
                        .trim_end_matches(';')
                        .replace('/', ".");
                    let meta = &self.package.metadata;
                    let label = meta["activity_labels"]
                        .get(&class)
                        .unwrap_or(&meta["application_label"]);
                    let title = if let Some(res) = label.as_u64() {
                        let s = self.res_text(res as u32)?;
                        self.string(&s)?
                    } else {
                        self.string(&label.as_str().unwrap_or(&class).to_owned())?
                    };
                    self.obj_mut(this)?.items.push(title);
                }
                return Ok(self.obj(this)?.items[0]);
            }
            (_, "setTitle") if activity => {
                let title = if sig == "(I)V" {
                    let text = self.res_text(arg(1)?)?;
                    self.string(&text)?
                } else {
                    arg(1)?
                };
                self.obj_mut(this)?.items = vec![title];
            }
            (
                "Landroid/content/pm/PackageManager;",
                "queryIntentServices"
                | "queryBroadcastReceivers"
                | "queryIntentContentProviders"
                | "queryIntentActivities"
                | "resolveService"
                | "resolveActivity",
            ) if matches!(
                sig,
                "(Landroid/content/Intent;I)Ljava/util/List;"
                    | "(Landroid/content/Intent;I)Landroid/content/pm/ResolveInfo;"
            ) =>
            {
                return self.query_intent(name, arg(1)?, arg(2)?);
            }
            (
                "Landroid/content/pm/PackageManager;",
                "getServiceInfo" | "getReceiverInfo" | "getActivityInfo" | "getProviderInfo",
            ) if sig.starts_with("(Landroid/content/ComponentName;I)")
                && types::methods(owner).any(|(n, s, _)| n == name && s == sig) =>
            {
                return self.component_info(name, arg(1)?, arg(2)?);
            }
            (_, "getApplicationInfo")
                if context && sig == "()Landroid/content/pm/ApplicationInfo;" =>
            {
                let package = if let Some((pkg, _)) = self.services.package_contexts.get(&this) {
                    Some(self.string(&pkg.clone())?)
                } else {
                    None
                };
                return self.package_info(name, package, 0);
            }
            (
                "Landroid/content/pm/PackageManager;",
                "getApplicationEnabledSetting"
                | "setApplicationEnabledSetting"
                | "getComponentEnabledSetting"
                | "setComponentEnabledSetting",
            ) => return self.enabled_setting(m, args),
            (services::PACKAGE_INFO, "<init>") if sig == "()V" => {
                self.put_instance_field(
                    this,
                    &Member::new(services::PACKAGE_INFO, "installLocation", "I"),
                    u32::MAX as u64,
                )?;
                return Ok(0);
            }
            (services::PACKAGE_INFO, "setLongVersionCode") if sig == "(J)V" => {
                for (field, value) in [("versionCode", arg(1)?), ("versionCodeMajor", arg(2)?)] {
                    self.put_instance_field(
                        this,
                        &Member::new(services::PACKAGE_INFO, field, "I"),
                        u64::from(value),
                    )?;
                }
                return Ok(0);
            }
            (installed::SIGNATURE | installed::SIGNING, _)
                if !matches!(name, "getClass" | "toString") =>
            {
                return self.signing_api(m, args);
            }
            ("Landroid/content/pm/PackageManager;", "getResourcesForApplication")
                if matches!(
                    sig,
                    "(Ljava/lang/String;)Landroid/content/res/Resources;"
                        | "(Landroid/content/pm/ApplicationInfo;)Landroid/content/res/Resources;"
                ) =>
            {
                return self.app_resources(arg(1)?);
            }
            ("Landroid/content/pm/PackageManager;", "resolveContentProvider")
                if sig == "(Ljava/lang/String;I)Landroid/content/pm/ProviderInfo;" =>
            {
                return self.resolve_authority(arg(1)?, arg(2)?);
            }
            ("Landroid/content/pm/PackageManager;", "getPackagesForUid" | "getNameForUid")
                if matches!(sig, "(I)[Ljava/lang/String;" | "(I)Ljava/lang/String;") =>
            {
                let uid = arg(1)?;
                let package = if uid == self.process_uid() {
                    self.local_package_name(None)?
                } else if let Some((pkg, _)) = self
                    .services
                    .installed
                    .iter()
                    .find(|(_, entry)| entry.uid == uid)
                {
                    pkg.clone()
                } else {
                    return Ok(0);
                };
                let value = self.string(&package)?;
                if name == "getNameForUid" {
                    return Ok(value);
                }
                let result = self.array("[Ljava/lang/String;", 1)?;
                self.obj_mut(result)?.items[0] = value;
                return Ok(result);
            }
            ("Landroid/content/pm/PackageManager;", "getPackageInstaller")
                if sig == "()Landroid/content/pm/PackageInstaller;" =>
            {
                // 已驗簽的唯讀套件快照不屬於安裝中的工作階段。
                let key = Member::new(owner, "installer", "Landroid/content/pm/PackageInstaller;");
                if let Some(&id) = self.statics.get(&key) {
                    return Ok(id as u32);
                }
                let id = self.named(&key.sig, "")?;
                self.statics.insert(key, id.into());
                return Ok(id);
            }
            ("Landroid/content/pm/PackageInstaller;", "getAllSessions" | "getMySessions")
                if sig == "()Ljava/util/List;" =>
            {
                return self.named("Ljava/util/ArrayList;", "");
            }
            ("Landroid/content/pm/PackageInstaller;", "getSessionInfo")
                if sig == "(I)Landroid/content/pm/PackageInstaller$SessionInfo;" =>
            {
                return Ok(0);
            }
            ("Landroid/content/pm/PackageManager;", "isInstantApp")
                if matches!(sig, "()Z" | "(Ljava/lang/String;)Z") =>
            {
                // 僅載入完整 APK 或已合併的分割套件，不提供免安裝體驗。
                if sig != "()Z" && arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
                }
                return Ok(0);
            }
            ("Landroid/content/pm/PackageManager;", "getInstallerPackageName")
                if sig == "(Ljava/lang/String;)Ljava/lang/String;" =>
            {
                let id = arg(1)?;
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
                }
                let pkg = &self.obj(id)?.text;
                if Some(pkg.as_str()) == self.package.metadata["package"].as_str()
                    || self.services.installed.contains_key(pkg)
                {
                    // 工作階段只匯入本機封存檔，簽章相同不表示是由另一套件安裝。
                    return Ok(0);
                }
                return self.exception("Ljava/lang/IllegalArgumentException;", "未知套件");
            }
            ("Landroid/content/pm/PackageManager;", "getPackageInfo" | "getApplicationInfo")
                if matches!(
                    (name, sig),
                    (
                        "getPackageInfo",
                        "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;"
                    ) | (
                        "getApplicationInfo",
                        "(Ljava/lang/String;I)Landroid/content/pm/ApplicationInfo;"
                    )
                ) =>
            {
                return self.package_info(name, Some(arg(1)?), arg(2)?);
            }
            ("Landroid/content/pm/PackageManager;", "getApplicationLabel")
                if sig == "(Landroid/content/pm/ApplicationInfo;)Ljava/lang/CharSequence;" =>
            {
                return self.application_label(arg(1)?);
            }
            (
                "Landroid/content/pm/ComponentInfo;"
                | "Landroid/content/pm/ActivityInfo;"
                | "Landroid/content/pm/ProviderInfo;"
                | "Landroid/content/pm/ServiceInfo;",
                "isEnabled" | "getIconResource" | "loadXmlMetaData",
            ) => {
                let obj = self.obj(this)?;
                let field = |o: &Object, ty: &str, n: &str, t: &str| {
                    o.fields.get(&Member::new(ty, n, t)).copied().unwrap_or(0) as u32
                };
                let app = field(obj, owner, "applicationInfo", services::APP_INFO);
                if name == "isEnabled" && sig == "()Z" {
                    return Ok((field(obj, owner, "enabled", "Z") != 0
                        && app != 0
                        && field(self.obj(app)?, services::APP_INFO, "enabled", "Z") != 0)
                        .into());
                }
                if name == "getIconResource" && sig == "()I" {
                    let icon = field(obj, owner, "icon", "I");
                    return Ok(if icon != 0 || app == 0 {
                        icon
                    } else {
                        field(self.obj(app)?, services::APP_INFO, "icon", "I")
                    });
                }
                if name == "loadXmlMetaData"
                    && sig
                        == "(Landroid/content/pm/PackageManager;Ljava/lang/String;)Landroid/content/res/XmlResourceParser;"
                {
                    let data = field(obj, owner, "metaData", bundle::BUNDLE);
                    let pkg = field(obj, owner, "packageName", "Ljava/lang/String;");
                    if data == 0
                        || pkg == 0
                        || self.package.metadata["package"].as_str() != Some(&self.obj(pkg)?.text)
                    {
                        return Ok(0);
                    }
                    let res = self.bundle(
                        &Member::new(bundle::BUNDLE, "getInt", "(Ljava/lang/String;)I"),
                        &[data, arg(2)?],
                    )?;
                    if res == 0 {
                        return Ok(0);
                    }
                    return self.open_xml(res);
                }
                bail!("元件方法簽章無效");
            }
            (services::APP_INFO, "loadLabel")
                if sig == "(Landroid/content/pm/PackageManager;)Ljava/lang/CharSequence;" =>
            {
                return self.application_label(this);
            }
            ("Landroid/content/pm/PackageManager;", "checkPermission")
                if sig == "(Ljava/lang/String;Ljava/lang/String;)I" =>
            {
                let local =
                    self.package.metadata["package"].as_str() == Some(&self.obj(arg(2)?)?.text);
                return Ok(
                    if local && self.local_permission(&self.obj(arg(1)?)?.text) {
                        0
                    } else {
                        u32::MAX
                    },
                );
            }
            ("Landroid/app/ActivityThread;", "currentActivityThread")
                if sig == "()Landroid/app/ActivityThread;" =>
            {
                if self.activity_thread == 0 {
                    self.activity_thread = self.named(owner, "")?;
                }
                return Ok(self.activity_thread);
            }
            ("Landroid/app/ActivityThread;", "currentApplication" | "getApplication")
                if sig == "()Landroid/app/Application;" =>
            {
                return Ok(self.application);
            }
            ("Landroid/app/ActivityThread;", "getLooper") if sig == "()Landroid/os/Looper;" => {
                return self.api(
                    &Member::new("Landroid/os/Looper;", "getMainLooper", sig),
                    &[],
                );
            }
            ("Landroid/app/ActivityThread;", "isSystem") if sig == "()Z" => return Ok(0),
            ("Landroid/app/Application;", "getProcessName")
            | (
                "Landroid/app/ActivityThread;",
                "getProcessName"
                | "currentProcessName"
                | "currentPackageName"
                | "currentOpPackageName",
            ) if sig == "()Ljava/lang/String;" => {
                return self.string(
                    &self.package.metadata["package"]
                        .as_str()
                        .context("缺少程序名稱")?
                        .to_owned(),
                );
            }
            (logging::LEVEL | logging::LOGGER | logging::HANDLER | logging::RECORD, _)
                if owner == logging::LEVEL || !matches!(name, "equals" | "hashCode") =>
            {
                return self.log_api(m, args);
            }
            ("Landroid/util/Log;", "isLoggable") if sig == "(Ljava/lang/String;I)Z" => {
                // 工作階段沒有主機的 log.tag.* 屬性，沿用 Android 預設 INFO。
                return Ok((arg(1)? as i32 >= 4).into());
            }
            ("Landroid/util/Log;", "getStackTraceString")
                if sig == "(Ljava/lang/Throwable;)Ljava/lang/String;" =>
            {
                if this == 0 {
                    return self.string("");
                }
                let mut seen = std::collections::HashSet::new();
                let mut cause = this;
                while cause != 0 && seen.insert(cause) {
                    ensure!(seen.len() <= 256, "例外鏈過深");
                    if self.is_type(cause, "Ljava/net/UnknownHostException;")? {
                        return self.string("");
                    }
                    cause = self.obj(cause)?.listener;
                }
                let text = self.named("Ljava/io/StringWriter;", "")?;
                self.api(
                    &Member::new("Ljava/io/StringWriter;", "<init>", "()V"),
                    &[text],
                )?;
                let writer = self.named("Ljava/io/PrintWriter;", "")?;
                self.api(
                    &Member::new("Ljava/io/PrintWriter;", "<init>", "(Ljava/io/Writer;)V"),
                    &[writer, text],
                )?;
                self.invoke(
                    &Member::new(
                        "Ljava/lang/Throwable;",
                        "printStackTrace",
                        "(Ljava/io/PrintWriter;)V",
                    ),
                    &[this, writer],
                    0x6e,
                )?;
                return self.api(
                    &Member::new("Ljava/io/StringWriter;", "toString", "()Ljava/lang/String;"),
                    &[text],
                );
            }
            // 工作階段沒有系統事件緩衝區或標籤表。寫入量為零，不記錄客體事件內容。
            ("Landroid/util/EventLog;", "writeEvent")
                if matches!(
                    sig,
                    "(II)I"
                        | "(IF)I"
                        | "(IJ)I"
                        | "(ILjava/lang/String;)I"
                        | "(I[Ljava/lang/Object;)I"
                ) =>
            {
                return Ok(0);
            }
            ("Landroid/util/EventLog;", "getTagName") if sig == "(I)Ljava/lang/String;" => {
                return Ok(0);
            }
            ("Landroid/util/EventLog;", "getTagCode") if sig == "(Ljava/lang/String;)I" => {
                return Ok(u32::MAX);
            }
            ("Landroid/util/Log;", "v" | "d" | "i" | "w" | "e" | "wtf" | "println")
                if sig.ends_with(")I") =>
            {
                let (level, at) = match name {
                    "v" => (2, 0),
                    "d" => (3, 0),
                    "i" => (4, 0),
                    "w" => (5, 0),
                    "e" => (6, 0),
                    "wtf" => (7, 0),
                    _ => (this as i32, 1),
                };
                if level < 4 || self.diagnostics.len() >= 128 {
                    return Ok(0);
                }
                let tag = arg(at)?;
                let message = arg(at + 1)?;
                let label = if tag == 0 { "" } else { &self.obj(tag)?.text };
                let text = if message == 0 {
                    "null"
                } else {
                    &self.obj(message)?.text
                };
                let mut line = format!("{label:.128} {level} {text:.512}");
                if sig.ends_with("Ljava/lang/Throwable;)I")
                    && let Some(&error) = args.last()
                    && error != 0
                {
                    let trace = self.exception_detail(error)?;
                    line.push_str(&format!(" {trace:.1280}"));
                }
                let written = line.len() as u32;
                self.diagnostics.push(line);
                return Ok(written);
            }
            (broadcast::FILTER | broadcast::AUTHORITY | broadcast::PATTERN, _)
                if !matches!(name, "equals" | "toString" | "hashCode") =>
            {
                return self.intent_filter(m, args);
            }
            (
                "Landroid/content/BroadcastReceiver;",
                "getResultCode"
                | "getResultData"
                | "getResultExtras"
                | "setResult"
                | "setResultCode"
                | "setResultData"
                | "setResultExtras"
                | "abortBroadcast"
                | "clearAbortBroadcast"
                | "getAbortBroadcast"
                | "isOrderedBroadcast"
                | "isInitialStickyBroadcast",
            ) => return self.receiver_result(m, args),
            (
                _,
                "registerReceiver"
                | "unregisterReceiver"
                | "sendBroadcast"
                | "sendOrderedBroadcast",
            ) if context
                && types::methods("Landroid/content/Context;")
                    .any(|(n, s, _)| n == name && s == sig) =>
            {
                return self.broadcast_api(m, args);
            }
            (_, "createPackageContext")
                if context && sig == "(Ljava/lang/String;I)Landroid/content/Context;" =>
            {
                let flags = arg(2)?;
                let new = self.context_for_package(arg(1)?, flags)?;
                if flags & 4 != 0 {
                    self.charge(16)?;
                    self.services.restricted_contexts.insert(new);
                }
                return Ok(new);
            }
            (_, "bindService")
                if context
                    && sig == "(Landroid/content/Intent;Landroid/content/ServiceConnection;I)Z" =>
            {
                return self.bind_service(this, arg(1)?, arg(2)?, arg(3)?, 0);
            }
            (_, "bindService")
                if context
                    && sig
                        == "(Landroid/content/Intent;ILjava/util/concurrent/Executor;Landroid/content/ServiceConnection;)Z" =>
            {
                let executor = arg(3)?;
                if executor == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少服務回呼執行器");
                }
                return self.bind_service(this, arg(1)?, arg(4)?, arg(2)?, executor);
            }
            (_, "unbindService") if context && sig == "(Landroid/content/ServiceConnection;)V" => {
                return self.unbind_service(this, arg(1)?);
            }
            ("Landroid/app/Service;", "<init>" | "onCreate" | "onDestroy") if sig == "()V" => (),
            (_, "startService" | "startForegroundService")
                if context
                    && sig == "(Landroid/content/Intent;)Landroid/content/ComponentName;" =>
            {
                return self.start_or_stop_service(arg(1)?, false);
            }
            (_, "stopService") if context && sig == "(Landroid/content/Intent;)Z" => {
                return self.start_or_stop_service(arg(1)?, true);
            }
            ("Landroid/app/Service;", "stopForeground") if matches!(sig, "(Z)V" | "(I)V") => {
                return self.service_foreground(this, None);
            }
            ("Landroid/app/Service;", "startForeground")
                if matches!(
                    sig,
                    "(ILandroid/app/Notification;)V" | "(ILandroid/app/Notification;I)V"
                ) =>
            {
                return self.service_foreground(
                    this,
                    Some((arg(1)?, arg(2)?, args.get(3).copied().unwrap_or(0))),
                );
            }
            ("Landroid/app/Service;", "getForegroundServiceType") if sig == "()I" => {
                return Ok(self.service_foreground_type(this));
            }
            ("Landroid/app/Service;", "stopSelf" | "stopSelfResult")
                if matches!(sig, "()V" | "(I)V" | "(I)Z") =>
            {
                let stopped = self.stop_own_service(this, args.get(1).copied())?;
                return Ok(if name == "stopSelfResult" { stopped } else { 0 });
            }
            ("Landroid/app/Service;", "onStartCommand")
                if sig == "(Landroid/content/Intent;II)I" =>
            {
                self.lifecycle(
                    this,
                    "onStart",
                    "(Landroid/content/Intent;I)V",
                    &[this, arg(1)?, arg(3)?],
                )?;
                return Ok(1);
            }
            ("Landroid/app/Service;", "onStart") if sig == "(Landroid/content/Intent;I)V" => {
                return Ok(0);
            }
            ("Landroid/app/Service;", "onUnbind") if sig == "(Landroid/content/Intent;)Z" => {
                return Ok(0);
            }
            ("Landroid/content/ServiceConnection;", "onNullBinding" | "onBindingDied")
                if sig == "(Landroid/content/ComponentName;)V" =>
            {
                ()
            }
            (_, "getPackageName" | "getOpPackageName")
                if context && sig == "()Ljava/lang/String;" =>
            {
                if name == "getPackageName"
                    && let Some((pkg, _)) = self.services.package_contexts.get(&this)
                {
                    return self.string(&pkg.clone());
                }
                return self.string(
                    &self.package.metadata["package"]
                        .as_str()
                        .unwrap_or_default()
                        .to_owned(),
                );
            }
            ("Landroid/app/Dialog;" | "Landroid/app/AlertDialog;", "getWindow")
                if sig == "()Landroid/view/Window;" =>
            {
                let w = self.builders.get(&this).context("缺少對話框")?.window;
                if w != 0 {
                    return Ok(w);
                }
                let window = self.named("Landroid/view/Window;", "")?;
                self.obj_mut(window)?.listener = this;
                self.builders.get_mut(&this).unwrap().window = window;
                return Ok(window);
            }
            (_, "getWindow") if activity => {
                if self.window == 0 {
                    self.window = self.named("Landroid/view/Window;", "")?;
                    self.obj_mut(self.window)?.listener = this;
                }
                return Ok(self.window);
            }
            (_, "getTheme") if context => return self.context_theme(this),
            (_, "setTheme") if context && sig == "(I)V" => self.set_context_theme(this, arg(1)?)?,
            ("Landroid/view/ContextThemeWrapper;", "<init>") if sig == "()V" => (),
            ("Landroid/view/ContextThemeWrapper;", "<init>")
                if matches!(
                    sig,
                    "(Landroid/content/Context;I)V"
                        | "(Landroid/content/Context;Landroid/content/res/Resources$Theme;)V"
                ) =>
            {
                let base = arg(1)?;
                let style = arg(2)?;
                self.obj_mut(this)?.base_context = base;
                if sig.ends_with(";I)V") {
                    self.charge(32)?;
                    self.services.theme_overrides.insert(this, style);
                } else if style != 0 {
                    ensure!(
                        self.is_type(style, "Landroid/content/res/Resources$Theme;")?,
                        "主題物件型別錯誤"
                    );
                    self.services.themes.insert(this, style);
                }
            }
            ("Landroid/view/ContextThemeWrapper;", "applyOverrideConfiguration")
                if sig == "(Landroid/content/res/Configuration;)V" =>
            {
                if self.services.resources.contains_key(&this)
                    || self.services.themes.contains_key(&this)
                {
                    return self.exception("Ljava/lang/IllegalStateException;", "已取得環境資源");
                }
                let base = self.obj(this)?.base_context;
                let ctx = self.api(
                    &Member::new(
                        "Landroid/content/Context;",
                        "createConfigurationContext",
                        "(Landroid/content/res/Configuration;)Landroid/content/Context;",
                    ),
                    &[base, arg(1)?],
                )?;
                let res = self.services.resources[&ctx];
                self.services.resources.insert(this, res);
            }
            (
                "Landroid/view/Window;",
                "setStatusBarContrastEnforced" | "setNavigationBarContrastEnforced",
            ) if sig == "(Z)V" => {
                self.obj_mut(this)?
                    .fields
                    .insert(Member::new(owner, &name[3..], "Z"), arg(1)?.into());
            }
            (
                "Landroid/view/Window;",
                "isStatusBarContrastEnforced" | "isNavigationBarContrastEnforced",
            ) if sig == "()Z" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, &name[2..], "Z"))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (
                "Landroid/view/Window;",
                "setStatusBarColor" | "setNavigationBarColor" | "setNavigationBarDividerColor",
            ) if sig == "(I)V" => {
                self.obj_mut(this)?
                    .fields
                    .insert(Member::new(owner, &name[3..], "I"), arg(1)?.into());
            }
            (
                "Landroid/view/Window;",
                "getStatusBarColor" | "getNavigationBarColor" | "getNavigationBarDividerColor",
            ) if sig == "()I" => {
                let default = if name == "getNavigationBarDividerColor" {
                    0
                } else {
                    0xff000000
                };
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(owner, &name[3..], "I"))
                    .copied()
                    .map_or(default, |n| n as u32));
            }
            (_, "getTag" | "setTag") if view => {
                let keyed = sig.starts_with("(I");
                let key = if keyed { arg(1)? } else { 0 };
                if name == "getTag" {
                    return Ok(self.obj(this)?.tags.get(&key).copied().unwrap_or_default());
                }
                let value = arg(1 + usize::from(keyed))?;
                if value != 0 {
                    self.obj(value)?;
                }
                if !self.obj(this)?.tags.contains_key(&key) {
                    self.charge(32)?;
                }
                self.view_mut(this)?.tags.insert(key, value);
            }
            (_, "setSystemUiVisibility") if view && sig == "(I)V" => {
                let bits = arg(1)?;
                if self.obj(this)?.ui != bits {
                    self.view_mut(this)?.ui = bits;
                    if self.obj(this)?.attached {
                        self.invalidate_frame();
                    }
                }
            }
            (_, "setOnSystemUiVisibilityChangeListener")
                if view && sig == "(Landroid/view/View$OnSystemUiVisibilityChangeListener;)V" =>
            {
                self.view_mut(this)?.ui_listener = arg(1)?;
            }
            (_, "onWindowSystemUiVisibilityChanged") if view && sig == "(I)V" => (),
            (_, "dispatchSystemUiVisibilityChanged") if view && sig == "(I)V" => {
                let mut queue = vec![this];
                let mut seen = std::collections::HashSet::new();
                while let Some(id) = queue.pop() {
                    if !seen.insert(id) {
                        continue;
                    }
                    ensure!(seen.len() <= 2048, "檢視樹過大");
                    queue.extend(self.obj(id)?.children.iter().rev().copied());
                    self.notify_system_ui(id, arg(1)?)?;
                }
            }
            (_, "getSystemUiVisibility") if view => return Ok(self.obj(this)?.ui),
            // 目前桌面只派送單指事件，仍需保留各容器設定供查詢。
            (_, "setTouchscreenBlocksFocus") if view && sig == "(Z)V" => {
                self.view_mut(this)?.touch_blocks_focus = arg(1)? != 0;
            }
            (_, "getTouchscreenBlocksFocus") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.touch_blocks_focus.into());
            }
            (_, "setChildrenDrawingOrderEnabled") if view && sig == "(Z)V" => {
                self.view_mut(this)?.custom_drawing_order = arg(1)? != 0;
                self.invalidate_frame();
            }
            (_, "isChildrenDrawingOrderEnabled") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.custom_drawing_order as u32);
            }
            (_, "getChildDrawingOrder") if view && sig == "(II)I" => return arg(2),
            (_, "getChildDrawingOrder") if view && sig == "(I)I" => {
                let n = self.obj(this)?.children.len() as u32;
                return self
                    .invoke(
                        &Member::new("Landroid/view/ViewGroup;", "getChildDrawingOrder", "(II)I"),
                        &[this, n, arg(1)?],
                        0x6e,
                    )
                    .map(|n| n as u32);
            }
            (_, "setMotionEventSplittingEnabled") if view && sig == "(Z)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/view/ViewGroup;", "splitMotionEvents", "Z"),
                    arg(1)?.into(),
                );
            }
            (_, "isMotionEventSplittingEnabled") if view && sig == "()Z" => {
                let target = self.package.metadata["target_sdk"]
                    .as_u64()
                    .or_else(|| self.package.metadata["min_sdk"].as_u64())
                    .unwrap_or(1);
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/view/ViewGroup;",
                        "splitMotionEvents",
                        "Z",
                    ))
                    .copied()
                    .unwrap_or(u64::from(target >= 11)) as u32);
            }
            (_, "getAccessibilityDelegate")
                if view && sig == "()Landroid/view/View$AccessibilityDelegate;" =>
            {
                return Ok(self.obj(this)?.accessibility_delegate);
            }
            (_, "setClipChildren" | "setClipToPadding") if view => {
                let mask = if name == "setClipChildren" { 1 } else { 2 };
                if arg(1)? == 0 {
                    self.view_mut(this)?.no_clip |= mask
                } else {
                    self.view_mut(this)?.no_clip &= !mask
                }
            }
            (_, "getClipChildren" | "getClipToPadding") if view => {
                let mask = if name == "getClipChildren" { 1 } else { 2 };
                return Ok(u32::from(self.obj(this)?.no_clip & mask == 0));
            }
            (_, "getLayoutTransition") if view => return Ok(self.obj(this)?.transition),
            (_, "setLayoutTransition") if view => self.view_mut(this)?.transition = arg(1)?,
            ("Landroid/view/Window;", "getCallback")
                if sig == "()Landroid/view/Window$Callback;" =>
            {
                return Ok(self.obj(this)?.listener);
            }
            ("Landroid/view/Window;", "setCallback")
                if sig == "(Landroid/view/Window$Callback;)V" =>
            {
                self.obj_mut(this)?.listener = arg(1)?
            }
            (
                "Landroid/view/Window;",
                "getAttributes" | "setAttributes" | "addFlags" | "clearFlags" | "setFlags"
                | "setLayout" | "setGravity" | "setSoftInputMode" | "setDimAmount" | "setType",
            ) => return self.window_attributes(m, args),
            (
                "Landroid/view/Window;" | "Landroid/view/View;",
                "getInsetsController" | "getWindowInsetsController",
            ) if sig == "()Landroid/view/WindowInsetsController;" => {
                if self.insets_controller == 0 {
                    self.insets_controller =
                        self.named("Landroid/view/WindowInsetsController;", "")?;
                }
                return Ok(self.insets_controller);
            }
            ("Landroid/view/WindowInsetsController;", "hide" | "show") if sig == "(I)V" => {
                let obj = self.view_mut(this)?;
                if name == "hide" {
                    obj.no_clip |= arg(1)?
                } else {
                    obj.no_clip &= !arg(1)?
                }
            }
            ("Landroid/view/WindowInsetsController;", "setSystemBarsBehavior") if sig == "(I)V" => {
                self.obj_mut(this)?.scalar = arg(1)?.into()
            }
            ("Landroid/view/WindowInsetsController;", "getSystemBarsBehavior") if sig == "()I" => {
                return Ok(self.obj(this)?.scalar as u32);
            }
            ("Landroid/view/WindowInsetsController;", "getSystemBarsAppearance")
                if sig == "()I" =>
            {
                return Ok(self.obj(this)?.ui);
            }
            ("Landroid/view/WindowInsetsController;", "setSystemBarsAppearance")
                if sig == "(II)V" =>
            {
                let mask = arg(2)?;
                let v = self.view_mut(this)?;
                v.ui = (v.ui & !mask) | (arg(1)? & mask);
            }
            (_, "getCurrentFocus")
                if sig == "()Landroid/view/View;"
                    && (activity
                        || matches!(
                            owner,
                            "Landroid/view/Window;"
                                | "Landroid/app/Dialog;"
                                | "Landroid/app/AlertDialog;"
                        )) =>
            {
                if self.focus == 0 {
                    return Ok(0);
                }
                let root = if activity {
                    if this != self.activity {
                        return Ok(0);
                    }
                    self.activity_content()
                } else if owner == "Landroid/view/Window;" && this == self.window {
                    self.activity_content()
                } else {
                    let dialog = if owner == "Landroid/view/Window;" {
                        self.obj(this)?.listener
                    } else {
                        this
                    };
                    self.builders
                        .get(&dialog)
                        .map(|b| if b.screen != 0 { b.screen } else { b.view })
                        .unwrap_or_default()
                };
                if root == 0 {
                    return Ok(0);
                }
                return self.focus_operation(
                    &Member::new("Landroid/view/View;", "findFocus", "()Landroid/view/View;"),
                    &[root],
                );
            }
            ("Landroid/view/Window;", "findViewById") if sig == "(I)Landroid/view/View;" => {
                let decor = self.api(
                    &Member::new(owner, "getDecorView", "()Landroid/view/View;"),
                    &[this],
                )?;
                return self.find_view(decor, arg(1)?);
            }
            ("Landroid/view/Window;", "peekDecorView") if sig == "()Landroid/view/View;" => {
                return Ok(self.decor);
            }
            ("Landroid/view/Window;", "getDecorView") if sig == "()Landroid/view/View;" => {
                return self.ensure_decor();
            }
            (_, "getColor" | "getColorStateList")
                if (context || owner == "Landroid/content/res/Resources;")
                    && matches!(
                        sig,
                        "(I)I"
                            | "(ILandroid/content/res/Resources$Theme;)I"
                            | "(I)Landroid/content/res/ColorStateList;"
                            | "(ILandroid/content/res/Resources$Theme;)Landroid/content/res/ColorStateList;"
                    ) =>
            {
                let attr = self.resource(arg(1)?)?;
                if name == "getColor" && matches!(attr.kind, 28..=31) {
                    return Ok(attr.data);
                }
                let theme = if context {
                    this
                } else {
                    args.get(2).copied().unwrap_or_default()
                };
                let list = self.load_color_list(attr, theme, 0)?;
                if name == "getColor" {
                    return self.obj(list)?.background.context("顏色清單缺少預設值");
                }
                return Ok(list);
            }
            (_, "registerActivityLifecycleCallbacks" | "unregisterActivityLifecycleCallbacks")
                if (activity || owner == "Landroid/app/Application;")
                    && sig == "(Landroid/app/Application$ActivityLifecycleCallbacks;)V" =>
            {
                let listener = arg(1)?;
                self.obj(listener)?;
                let entries = self.activity_callbacks.entry(this).or_default();
                if name.starts_with("unregister") {
                    if let Some(i) = entries.iter().position(|&l| l == listener) {
                        entries.remove(i);
                    }
                } else {
                    ensure!(entries.len() < 256, "Activity 監聽器過多");
                    entries.push(listener);
                }
            }
            (_, "getAutofillId") if view && sig == "()Landroid/view/autofill/AutofillId;" => {
                let key = Member::new(
                    "Landroid/view/View;",
                    "autofillId",
                    "Landroid/view/autofill/AutofillId;",
                );
                if let Some(v) = self.obj(this)?.fields.get(&key) {
                    return Ok(*v as u32);
                }
                let id = self.named(&key.sig, "")?;
                self.obj_mut(id)?.scalar = this.into();
                self.obj_mut(this)?.fields.insert(key, id.into());
                return Ok(id);
            }
            ("Landroid/view/Window;", "setDecorFitsSystemWindows") if sig == "(Z)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new(owner, "decorFitsSystemWindows", "Z"),
                    arg(1)?.into(),
                );
            }
            (_, "getContentCaptureSession")
                if view && sig == "()Landroid/view/contentcapture/ContentCaptureSession;" =>
            {
                // 工作階段沒有將畫面交給內容擷取服務。
                return Ok(0);
            }
            (_, "setImportantForContentCapture") if view && sig == "(I)V" => {
                self.view_mut(this)?.content_capture = arg(1)?;
            }
            (_, "getImportantForContentCapture") if view && sig == "()I" => {
                return Ok(self.obj(this)?.content_capture);
            }
            (_, "setImportantForAutofill") if view && sig == "(I)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/view/View;", "ImportantForAutofill", "I"),
                    arg(1)?.into(),
                );
            }
            (_, "getImportantForAutofill") if view && sig == "()I" => {
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new(
                        "Landroid/view/View;",
                        "ImportantForAutofill",
                        "I",
                    ))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (
                "Landroid/view/autofill/AutofillValue;",
                "forText" | "forToggle" | "forList" | "forDate",
            ) => {
                let (kind, value) = match name {
                    "forDate" => (4, pair(args, 0)?),
                    "forList" => (3, this.into()),
                    "forToggle" => (2, (this != 0) as u64),
                    _ if this == 0 => return Ok(0),
                    _ => {
                        let text = self.text(this)?;
                        (1, self.string(&text)?.into())
                    }
                };
                let id = self.named(owner, "")?;
                let value_obj = self.obj_mut(id)?;
                value_obj.id = kind;
                value_obj.scalar = value;
                return Ok(id);
            }
            (
                "Landroid/view/autofill/AutofillValue;",
                "isText" | "isToggle" | "isDate" | "isList" | "getTextValue" | "getListValue"
                | "getToggleValue" | "isEmpty",
            ) => {
                let v = self.obj(this)?;
                let kind = match name {
                    "isToggle" | "getToggleValue" => 2,
                    "isList" | "getListValue" => 3,
                    "isDate" => 4,
                    _ => 1,
                };
                if name == "isEmpty" {
                    return Ok((v.id == 1 && self.obj(v.scalar as u32)?.text.is_empty()).into());
                }
                if name.starts_with("is") {
                    return Ok((v.id == kind).into());
                }
                if v.id != kind {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "自動填寫值的型別不符");
                }
                return Ok(v.scalar as u32);
            }
            // 工作階段沒有自動填寫服務，註冊監聽者也不會接觸宿主的帳號資料。
            (
                "Landroid/view/autofill/AutofillManager;",
                "isEnabled"
                | "isAutofillSupported"
                | "hasEnabledAutofillServices"
                | "isFieldClassificationEnabled",
            ) if sig == "()Z" => return Ok(0),
            (
                "Landroid/view/autofill/AutofillManager;",
                "notifyViewVisibilityChanged"
                | "notifyValueChanged"
                | "notifyViewEntered"
                | "notifyViewExited"
                | "requestAutofill"
                | "commit"
                | "cancel"
                | "getAutofillServiceComponentName"
                | "getUserData"
                | "getUserDataId"
                | "getDefaultFieldClassificationAlgorithm",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => return Ok(0),
            (
                "Landroid/view/autofill/AutofillManager;",
                "registerCallback" | "unregisterCallback",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => {
                let listener = arg(1)?;
                self.obj(listener)?;
                let list = &mut self.view_mut(this)?.watchers;
                if name == "unregisterCallback" {
                    list.retain(|&v| v != listener);
                } else if !list.contains(&listener) {
                    ensure!(list.len() < 256, "自動填寫監聽器過多");
                    list.push(listener);
                }
            }
            (_, "getSystemService" | "getSystemServiceName")
                if context
                    && matches!(
                        sig,
                        "(Ljava/lang/Class;)Ljava/lang/Object;"
                            | "(Ljava/lang/Class;)Ljava/lang/String;"
                            | "(Ljava/lang/String;)Ljava/lang/Object;"
                    ) =>
            {
                return self.service(this, arg(1)?, name == "getSystemServiceName");
            }
            (services::SHORTCUTS | services::INFO | services::BUILDER | services::ICON, _)
                if !matches!(name, "equals" | "hashCode" | "toString") =>
            {
                return self.shortcut_api(m, args);
            }
            (_, "isChangingConfigurations") if activity && sig == "()Z" => return Ok(0),
            (services::WIDGETS, "getInstance")
                if sig == "(Landroid/content/Context;)Landroid/appwidget/AppWidgetManager;" =>
            {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少環境");
                }
                let key = self.string("appwidget")?;
                return self.service(this, key, false);
            }
            // 目前工作階段沒有 AppWidgetHost，也沒有已綁定的桌面小工具。
            (services::WIDGETS, "getInstalledProviders") if sig == "()Ljava/util/List;" => {
                return self.named("Ljava/util/ArrayList;", "");
            }
            (services::WIDGETS, "getAppWidgetIds")
                if sig == "(Landroid/content/ComponentName;)[I" =>
            {
                return self.array("[I", 0);
            }
            (services::WIDGETS, "getAppWidgetOptions") if sig == "(I)Landroid/os/Bundle;" => {
                return self.named(bundle::BUNDLE, "");
            }
            (services::WIDGETS, "getAppWidgetInfo")
                if sig == "(I)Landroid/appwidget/AppWidgetProviderInfo;" =>
            {
                return Ok(0);
            }
            (services::WIDGETS, "isRequestPinAppWidgetSupported") if sig == "()Z" => return Ok(0),
            (services::WIDGETS, "updateAppWidget")
                if matches!(
                    sig,
                    "(ILandroid/widget/RemoteViews;)V" | "([ILandroid/widget/RemoteViews;)V"
                ) =>
            {
                return Ok(0);
            }
            ("Landroid/appwidget/AppWidgetProvider;", "<init>") if sig == "()V" => return Ok(0),
            (services::UI_MANAGER, "getCurrentModeType") if sig == "()I" => {
                return Ok(services::UI_MODE & 0xf);
            }
            (services::UI_MANAGER, "getNightMode") if sig == "()I" => {
                return Ok((services::UI_MODE & 0x30) >> 4);
            }
            (notifications::MANAGER | notifications::CHANNEL | notifications::GROUP, _)
                if !matches!(name, "equals" | "hashCode" | "toString" | "getClass") =>
            {
                return self.notification_api(m, args);
            }
            (services::CAPTIONS, "isEnabled") if sig == "()Z" => return Ok(0),
            (services::CAPTIONS, "getLocale") if sig == "()Ljava/util/Locale;" => return Ok(0),
            (services::CAPTIONS, "getFontScale") if sig == "()F" => return Ok(1f32.to_bits()),
            (services::CAPTIONS, "getUserStyle")
                if sig == "()Landroid/view/accessibility/CaptioningManager$CaptionStyle;" =>
            {
                let mut style = self.obj(this)?.listener;
                if style == 0 {
                    style = self.named(services::CAPTION_STYLE, "")?;
                    for (field, value) in [
                        ("foregroundColor", 0xffffffffu32),
                        ("backgroundColor", 0xff000000),
                        ("edgeColor", 0xff000000),
                        ("edgeType", 0),
                        ("windowColor", 0xff),
                    ] {
                        self.obj_mut(style)?.fields.insert(
                            Member::new(services::CAPTION_STYLE, field, "I"),
                            value.into(),
                        );
                    }
                    self.obj_mut(this)?.listener = style;
                }
                return Ok(style);
            }
            (
                services::CAPTIONS,
                "addCaptioningChangeListener" | "removeCaptioningChangeListener",
            ) if sig
                == "(Landroid/view/accessibility/CaptioningManager$CaptioningChangeListener;)V" =>
            {
                let listener = arg(1)?;
                self.obj(listener)?;
                let list = &mut self.view_mut(this)?.watchers;
                if name.starts_with("add") {
                    ensure!(list.len() < 512, "字幕監聽器過多");
                    list.push(listener);
                } else if let Some(i) = list.iter().position(|&x| x == listener) {
                    list.remove(i);
                }
                return Ok(0);
            }
            (
                "Landroid/view/accessibility/CaptioningManager$CaptioningChangeListener;",
                "<init>" | "onEnabledChanged" | "onFontScaleChanged" | "onLocaleChanged"
                | "onUserStyleChanged",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => return Ok(0),
            (services::CAPTION_STYLE, "getTypeface") if sig == "()Landroid/graphics/Typeface;" => {
                return Ok(0);
            }
            (
                services::CAPTION_STYLE,
                "hasBackgroundColor" | "hasForegroundColor" | "hasEdgeColor" | "hasEdgeType"
                | "hasWindowColor",
            ) if sig == "()Z" => return Ok(1),
            // 工作階段未接入主機的輔助功能服務。監聽者只跟隨這個管理器的生命週期。
            (
                "Landroid/view/accessibility/AccessibilityManager;",
                "isEnabled" | "isTouchExplorationEnabled",
            ) if sig == "()Z" => return Ok(0),
            (
                "Landroid/view/accessibility/AccessibilityManager;",
                "getEnabledAccessibilityServiceList" | "getInstalledAccessibilityServiceList",
            ) if matches!(sig, "(I)Ljava/util/List;" | "()Ljava/util/List;") => {
                return self.api(
                    &Member::new("Ljava/util/Collections;", "emptyList", "()Ljava/util/List;"),
                    &[],
                );
            }
            (
                "Landroid/view/accessibility/AccessibilityManager;",
                "addAccessibilityStateChangeListener"
                | "removeAccessibilityStateChangeListener"
                | "addTouchExplorationStateChangeListener"
                | "removeTouchExplorationStateChangeListener",
            ) if types::methods(owner).any(|(n, s, _)| n == name && s == sig) => {
                let listener = arg(1)?;
                self.obj(listener)?;
                let manager = self.view_mut(this)?;
                let entries = if name.contains("TouchExploration") {
                    &mut manager.attach_listeners
                } else {
                    &mut manager.watchers
                };
                if name.starts_with("remove") {
                    let Some(index) = entries.iter().position(|&id| id == listener) else {
                        return Ok(0);
                    };
                    entries.remove(index);
                } else {
                    ensure!(entries.len() < 512, "輔助功能監聽者過多");
                    if !entries.contains(&listener) {
                        entries.push(listener);
                    }
                }
                return Ok(sig.ends_with('Z') as u32);
            }
            ("Landroid/os/Parcelable$Creator;", "createFromParcel" | "newArray")
                if matches!(
                    self.obj(this)?.text.as_str(),
                    power::WORK
                        | services::HANDLE
                        | pending_intent::TYPE
                        | bundle::BUNDLE
                        | parcel::PERSIST
                ) =>
            {
                let ty = self.obj(this)?.text.clone();
                if name == "newArray" {
                    return self.array(&format!("[{ty}"), arg(1)? as usize);
                }
                let id = arg(1)?;
                ensure!(self.obj(id)?.ty == parcel::PARCEL, "需要 Parcel");
                if ty == pending_intent::TYPE {
                    return self.read_pending_token(id);
                }
                if ty == services::HANDLE {
                    let user = self.parcel_read(id, "I")? as u32;
                    return self.user_handle(user);
                }
                if ty == power::WORK {
                    return Ok(self.parcel_read(id, power::WORK)? as u32);
                }
                return self.read_local_bundle(id, &ty, 0, 0);
            }
            (power::WORK, _) if name != "getClass" => return self.work_source(m, args),
            // 工作階段未連接主機電池，遵守 BatteryManager 對不支援屬性的約定。
            (power::BATTERY, "isCharging") if sig == "()Z" => return Ok(0),
            (power::BATTERY, "getIntProperty") if sig == "(I)I" => {
                let meta = &self.package.metadata;
                let target = meta["target_sdk"]
                    .as_u64()
                    .or_else(|| meta["min_sdk"].as_u64())
                    .unwrap_or(1);
                return Ok(if target >= 28 { i32::MIN as u32 } else { 0 });
            }
            ("Landroid/os/PowerManager;", "isIgnoringBatteryOptimizations")
                if sig == "(Ljava/lang/String;)Z" =>
            {
                self.obj(arg(1)?)?;
                // 工作階段未授予任何套件背景電源限制的豁免。
                return Ok(0);
            }
            (
                power::MANAGER | power::LOCK | power::WIFI | power::WIFI_INFO | power::WIFI_LOCK,
                _,
            ) if !matches!(name, "equals" | "hashCode") => {
                return self.power_api(m, args);
            }
            (clip::CLIP | clip::DESC | clip::ITEM | clip::MANAGER, _)
                if !matches!(name, "equals" | "toString" | "getClass" | "hashCode") =>
            {
                return self.clipboard_api(m, args);
            }
            ("Landroid/webkit/WebView;", "setDataDirectorySuffix")
                if sig == "(Ljava/lang/String;)V" =>
            {
                if this == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少網頁資料夾後綴");
                }
                if self.obj(this)?.text.contains('/') {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "資料夾後綴不可包含路徑分隔符",
                    );
                }
                self.services.webview_suffix = this;
                return Ok(0);
            }
            ("Landroid/webkit/WebView;", "disableWebView") if sig == "()V" => {
                self.services.webview_disabled = true;
                return Ok(0);
            }
            // 沒有安裝網頁引擎。設定資料目錄本身不會建立 WebView。
            ("Landroid/webkit/WebView;", "getCurrentWebViewPackage")
                if sig == "()Landroid/content/pm/PackageInfo;" =>
            {
                return Ok(0);
            }
            ("Landroid/graphics/Color;", "parseColor") => return parse_color(&self.text(this)?),
            ("Landroid/content/res/Resources;", "getSystem")
                if sig == "()Landroid/content/res/Resources;" =>
            {
                let key = Member::new(owner, "mSystem", owner);
                if let Some(id) = self.statics.get(&key) {
                    return Ok(*id as u32);
                }
                let system = self.named(owner, "")?;
                self.statics.insert(key, system.into());
                return Ok(system);
            }
            (_, "createConfigurationContext")
                if context
                    && sig == "(Landroid/content/res/Configuration;)Landroid/content/Context;" =>
            {
                let delta = arg(1)?;
                if delta == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少資源配置");
                }
                let base = self.api(
                    &Member::new(owner, "getResources", "()Landroid/content/res/Resources;"),
                    &[this],
                )?;
                let src = self.api(
                    &Member::new(
                        "Landroid/content/res/Resources;",
                        "getConfiguration",
                        "()Landroid/content/res/Configuration;",
                    ),
                    &[base],
                )?;
                let config = self.named(configuration::TY, "")?;
                self.api(
                    &Member::new(
                        configuration::TY,
                        "setTo",
                        "(Landroid/content/res/Configuration;)V",
                    ),
                    &[config, src],
                )?;
                self.configuration_changes(config, delta, true)?;
                let ctx = self.named("Landroid/content/Context;", "")?;
                let resources = self.named("Landroid/content/res/Resources;", "")?;
                self.obj_mut(resources)?.listener = config;
                self.charge(32)?;
                self.services.resources.insert(ctx, resources);
                if self.device_storage(this)? {
                    self.services.device_storage.insert(ctx);
                }
                return Ok(ctx);
            }
            (_, "getResources") if context || view => {
                if let Some((pkg, _)) = self.services.package_contexts.get(&this).cloned() {
                    let key = self.string(&pkg)?;
                    return self.app_resources(key);
                }
                let mut id = this;
                for _ in 0..32 {
                    if let Some(&value) = self.services.resources.get(&id) {
                        return Ok(value);
                    }
                    let next = self.obj(id)?.base_context;
                    if next == 0 {
                        break;
                    }
                    id = next;
                }
                let resources = self.named("Landroid/content/res/Resources;", "")?;
                self.charge(32)?;
                self.services.resources.insert(id, resources);
                return Ok(resources);
            }
            (_, "getString" | "getText")
                if context || owner == "Landroid/content/res/Resources;" =>
            {
                let mut s = self.res_text(arg(1)?)?;
                if sig.starts_with("(I[Ljava/lang/Object;") {
                    s = self.formatted(&s, arg(2)?)?;
                }
                return self.string(&s);
            }
            ("Landroid/content/res/Resources;", "getQuantityString" | "getQuantityText")
                if matches!(
                    sig,
                    "(II)Ljava/lang/String;"
                        | "(II[Ljava/lang/Object;)Ljava/lang/String;"
                        | "(II)Ljava/lang/CharSequence;"
                ) =>
            {
                let mut value = self.quantity_text(arg(1)?, arg(2)? as i32)?;
                if args.len() == 4 {
                    value = self.formatted(&value, arg(3)?)?;
                }
                return self.string(&value);
            }
            ("Landroid/content/res/Resources;", "obtainTypedArray")
                if sig == "(I)Landroid/content/res/TypedArray;" =>
            {
                return self.obtain_array(this, arg(1)?);
            }
            ("Landroid/content/res/Resources;", "getStringArray" | "getTextArray")
                if matches!(
                    sig,
                    "(I)[Ljava/lang/String;" | "(I)[Ljava/lang/CharSequence;"
                ) =>
            {
                return self.string_array(arg(1)?);
            }
            ("Landroid/content/res/Resources;", "getInteger" | "getBoolean") => {
                return Ok(self.resource(arg(1)?)?.data);
            }
            (_, "getDrawable") if context || owner == "Landroid/content/res/Resources;" => {
                return self.image_drawable(arg(1)?);
            }
            ("Landroid/graphics/drawable/BitmapDrawable;", "<init>")
                if matches!(
                    sig,
                    "(Landroid/content/res/Resources;Landroid/graphics/Bitmap;)V"
                        | "(Landroid/graphics/Bitmap;)V"
                ) =>
            {
                let bitmap = arg(if args.len() == 3 { 2 } else { 1 })?;
                ensure!(
                    bitmap == 0 || self.graphics.bitmaps.contains_key(&bitmap),
                    "點陣圖來源不符"
                );
                self.obj_mut(this)?.listener = bitmap;
            }
            (_, "getPaint" | "setAntiAlias" | "draw")
                if owner.starts_with("Landroid/graphics/drawable/")
                    && self.obj(this)?.ty == "Landroid/graphics/drawable/BitmapDrawable;"
                    && matches!(
                        (name, sig),
                        ("getPaint", "()Landroid/graphics/Paint;")
                            | ("setAntiAlias", "(Z)V")
                            | ("draw", "(Landroid/graphics/Canvas;)V")
                    ) =>
            {
                let field = Member::new(
                    "Landroid/graphics/drawable/BitmapDrawable;",
                    "paint",
                    graphics::PAINT,
                );
                let paint = if let Some(p) = self.obj(this)?.fields.get(&field) {
                    *p as u32
                } else {
                    let p = self.named(graphics::PAINT, "")?;
                    self.brush_api(&Member::new(graphics::PAINT, "<init>", "(I)V"), &[p, 6])?;
                    self.put_instance_field(this, &field, p.into())?;
                    p
                };
                if name == "getPaint" {
                    return Ok(paint);
                }
                if name == "setAntiAlias" {
                    return self
                        .brush_api(&Member::new(graphics::PAINT, name, sig), &[paint, arg(1)?]);
                }
                let obj = self.obj(this)?;
                let (bmp, rect, alpha) = (obj.listener, obj.drawable_rect, obj.drawable_alpha);
                if bmp == 0 || rect == 0 {
                    return Ok(0);
                }
                if let Some(a) = alpha {
                    self.brush_api(
                        &Member::new(graphics::PAINT, "setAlpha", "(I)V"),
                        &[paint, a.into()],
                    )?;
                }
                return self.canvas_api(&Member::new(graphics::CANVAS,"drawBitmap","(Landroid/graphics/Bitmap;Landroid/graphics/Rect;Landroid/graphics/Rect;Landroid/graphics/Paint;)V"),&[arg(1)?,bmp,0,rect,paint]);
            }
            ("Landroid/graphics/drawable/BitmapDrawable;", "getBitmap")
                if sig == "()Landroid/graphics/Bitmap;" =>
            {
                return Ok(self.obj(this)?.listener);
            }
            ("Landroid/graphics/ColorSpace;", "get")
                if sig == "(Landroid/graphics/ColorSpace$Named;)Landroid/graphics/ColorSpace;" =>
            {
                let space = self.obj(this)?;
                ensure!(
                    space.ty == "Landroid/graphics/ColorSpace$Named;" && space.text == "SRGB",
                    "目前只支援 sRGB 色彩空間"
                );
                return self.srgb();
            }
            ("Landroid/graphics/ColorSpace;", "isSrgb") if sig == "()Z" => {
                return Ok((this == self.srgb()?).into());
            }
            ("Landroid/graphics/ColorSpace;", "getId")
                if sig == "()I" && this == self.srgb()? =>
            {
                return Ok(0);
            }
            (bitmap_factory::OPTIONS, "<init>") | (bitmap_factory::FACTORY, _) => {
                return self.bitmap_factory(m, args);
            }
            ("Landroid/graphics/Bitmap;", _) => {
                return self.bitmap_api(m, args);
            }
            (_, "setContentView") if activity || owner == "Landroid/view/Window;" => {
                let value = arg(1)?;
                let content = if sig == "(I)V" {
                    self.inflate(value, 0)?
                } else {
                    self.obj(value)?;
                    value
                };
                if let Some(first) = self.dialogs.first_mut() {
                    first.1 = content;
                } else {
                    self.root = content;
                }
                self.ensure_decor()?;
                if content != self.decor {
                    self.view_mut(self.decor)?.children = vec![content];
                }
            }
            (_, "getLayoutInflater") if activity => return self.layout_inflater(this),
            (services::INFLATER, "from")
                if sig == "(Landroid/content/Context;)Landroid/view/LayoutInflater;" =>
            {
                return self.layout_inflater(this);
            }
            (services::INFLATER, "cloneInContext")
                if sig == "(Landroid/content/Context;)Landroid/view/LayoutInflater;" =>
            {
                let ctx = arg(1)?;
                if ctx == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 Context");
                }
                let source = self.obj(this)?;
                let mut chain = Vec::new();
                if let Some((f, method)) = &source.click {
                    chain.extend([*f, (method == "setFactory2") as u32])
                }
                chain.extend_from_slice(&source.items);
                ensure!(chain.len() <= 64, "版面工廠巢狀過深");
                self.charge(chain.len() * 4)?;
                let copy = self.named(services::INFLATER, "")?;
                self.obj_mut(copy)?.listener = ctx;
                self.obj_mut(copy)?.items = chain;
                return Ok(copy);
            }
            (services::INFLATER, "getContext") if sig == "()Landroid/content/Context;" => {
                return Ok(self.obj(this)?.listener);
            }
            (services::INFLATER, "getFactory" | "getFactory2" | "setFactory" | "setFactory2")
                if types::methods(owner).any(|(n, s, _)| n == name && s == sig) =>
            {
                let current = self.obj(this)?.click.as_ref();
                if name.starts_with("get") {
                    return Ok(current
                        .filter(|(_, setter)| name == "getFactory" || setter == "setFactory2")
                        .map_or_else(
                            || {
                                self.objects[this as usize]
                                    .items
                                    .chunks_exact(2)
                                    .find(|item| name == "getFactory" || item[1] != 0)
                                    .map_or(0, |item| item[0])
                            },
                            |(id, _)| *id,
                        ));
                }
                if current.is_some() {
                    return self.exception("Ljava/lang/IllegalStateException;", "Factory 已設定");
                }
                let factory = arg(1)?;
                if factory == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 Factory");
                }
                self.view_mut(this)?.click = Some((factory, name.to_owned()));
            }
            (_, "inflate")
                if view
                    && sig
                        == "(Landroid/content/Context;ILandroid/view/ViewGroup;)Landroid/view/View;" =>
            {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少版面環境");
                }
                let inflater = self.layout_inflater(this)?;
                return self
                    .invoke(
                        &Member::new(
                            services::INFLATER,
                            "inflate",
                            "(ILandroid/view/ViewGroup;)Landroid/view/View;",
                        ),
                        &[inflater, arg(1)?, arg(2)?],
                        0x6e,
                    )
                    .map(|v| v as u32);
            }
            ("Landroid/view/LayoutInflater;", "inflate")
                if matches!(
                    sig,
                    "(ILandroid/view/ViewGroup;Z)Landroid/view/View;"
                        | "(ILandroid/view/ViewGroup;)Landroid/view/View;"
                ) =>
            {
                let parent = arg(2)?;
                let attach = parent != 0 && args.get(3).copied().unwrap_or(1) != 0;
                let view = self.inflate_layout(this, arg(1)?, 0, parent, false, attach)?;
                if attach && view != parent {
                    self.charge(4)?;
                    self.view_mut(parent)?.children.push(view);
                    self.hierarchy_changed(parent, view, true)?;
                    return Ok(parent);
                }
                return Ok(view);
            }
            (_, "requireViewById")
                if sig == "(I)Landroid/view/View;"
                    && (view
                        || activity
                        || matches!(
                            owner,
                            "Landroid/view/Window;"
                                | "Landroid/app/Dialog;"
                                | "Landroid/app/AlertDialog;"
                        )) =>
            {
                let found =
                    self.invoke(&Member::new(owner, "findViewById", sig), args, 0x6e)? as u32;
                if found == 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "指定的 ID 不在此檢視樹中",
                    );
                }
                return Ok(found);
            }
            (_, "findViewById") if activity || view => {
                return self.find_view(
                    if activity {
                        self.activity_content()
                    } else {
                        this
                    },
                    arg(1)?,
                );
            }
            (_, "setSupportActionBar" | "setActionBar") if activity => (),
            ("Landroid/app/AlertDialog$Builder;", _) => return self.dialog(name, sig, args),
            (_, "setDefaultKeyMode") if activity && sig == "(I)V" => {
                let mode = arg(1)?;
                if mode > 4 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "不支援的預設按鍵模式",
                    );
                }
                self.put_instance_field(
                    this,
                    &Member::new("Landroid/app/Activity;", "mDefaultKeyMode", "I"),
                    mode.into(),
                )?;
            }
            (_, "showDialog" | "dismissDialog" | "removeDialog") if activity && sig == "(I)V" => {
                self.managed_dialog(this, arg(1)?, name)?
            }
            (_, "onPrepareDialog") if activity && sig == "(ILandroid/app/Dialog;)V" => (),
            ("Landroid/app/Dialog;" | "Landroid/app/AlertDialog;", "cancel") if sig == "()V" => {
                self.cancel_dialog(this)?
            }
            ("Landroid/app/Dialog;" | "Landroid/app/AlertDialog;", "dismiss") if sig == "()V" => {
                self.dismiss(this)?
            }
            ("Landroid/app/AlertDialog;", "getButton") if sig == "(I)Landroid/widget/Button;" => {
                let code = arg(1)?;
                let screen = self.builders.get(&this).context("缺少對話框")?.screen;
                if screen == 0 {
                    return Ok(0);
                }
                return Ok(self
                    .obj(screen)?
                    .children
                    .iter()
                    .copied()
                    .find(|&id| self.objects[id as usize].dialog == Some((this, code)))
                    .unwrap_or(0));
            }
            ("Landroid/app/Dialog;" | "Landroid/app/AlertDialog;", "show") if sig == "()V" => {
                self.show_dialog(this)?
            }
            ("Landroid/app/Dialog;" | "Landroid/app/AlertDialog;", "isShowing") if sig == "()Z" => {
                return Ok(self.dialogs.iter().any(|d| d.0 == this) as u32);
            }
            (
                "Landroid/app/Dialog;" | "Landroid/app/AlertDialog;",
                "<init>"
                | "setTitle"
                | "setMessage"
                | "setCancelable"
                | "setOnCancelListener"
                | "setCanceledOnTouchOutside"
                | "setOnShowListener"
                | "setOnDismissListener",
            ) => return self.dialog(name, sig, args),
            ("Landroid/app/Dialog;", "setContentView")
                if matches!(sig, "(I)V" | "(Landroid/view/View;)V") =>
            {
                let child = if sig == "(I)V" {
                    self.inflate(arg(1)?, 0)?
                } else {
                    arg(1)?
                };
                self.builders.get_mut(&this).context("找不到對話框")?.view = child;
            }
            ("Landroid/app/Dialog;" | "Landroid/app/AlertDialog;", "findViewById")
                if sig == "(I)Landroid/view/View;" =>
            {
                let root = self.builders.get(&this).context("找不到對話框")?.view;
                return self.find_view(root, arg(1)?);
            }
            (_, "getLastNonConfigurationInstance") if activity => return Ok(0),
            (_, "performClick") if view && sig == "()Z" => {
                return Ok(self.perform_click(this)? as u32);
            }
            (_, "isClickable" | "isLongClickable" | "isContextClickable" | "isHovered")
                if view && sig == "()Z" =>
            {
                let clickable_button = name == "isClickable"
                    && (self.is_type(this, "Landroid/widget/Button;")?
                        || self.is_type(this, "Landroid/widget/ImageButton;")?);
                let o = self.obj(this)?;
                let base = match name {
                    "isClickable" => {
                        o.click.is_some()
                            || o.is_toggle()
                            || clickable_button
                            || owner == "Landroid/widget/EditText;"
                    }
                    "isLongClickable" => o.long_click != 0 || owner == "Landroid/widget/EditText;",
                    _ => false,
                };
                return Ok(o
                    .fields
                    .get(&Member::new("Landroid/view/View;", &name[2..], "Z"))
                    .copied()
                    .unwrap_or(base as u64) as u32);
            }
            (_, "setClickable" | "setLongClickable" | "setContextClickable" | "setHovered")
                if view && sig == "(Z)V" =>
            {
                self.obj_mut(this)?.fields.insert(
                    Member::new("Landroid/view/View;", &name[3..], "Z"),
                    arg(1)?.into(),
                );
            }
            (_, "hasOnClickListeners") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.click.is_some().into());
            }
            (_, "setOnClickListener") if view => {
                self.view_mut(this)?.click = (arg(1)? != 0).then_some((arg(1)?, "onClick".into()))
            }
            (_, "setOnDragListener") if view && sig == "(Landroid/view/View$OnDragListener;)V" => {
                let listener = arg(1)?;
                if listener != 0 {
                    self.obj(listener)?;
                }
                self.obj_mut(this)?.fields.insert(
                    Member::new(
                        "Landroid/view/View;",
                        "dragListener",
                        "Landroid/view/View$OnDragListener;",
                    ),
                    listener.into(),
                );
            }
            (_, "dispatchDragEvent") if view && sig == "(Landroid/view/DragEvent;)Z" => {
                let key = Member::new(
                    "Landroid/view/View;",
                    "dragListener",
                    "Landroid/view/View$OnDragListener;",
                );
                let listener = self.obj(this)?.fields.get(&key).copied().unwrap_or(0) as u32;
                if listener != 0
                    && self.invoke(
                        &Member::new(
                            &key.sig,
                            "onDrag",
                            "(Landroid/view/View;Landroid/view/DragEvent;)Z",
                        ),
                        &[listener, this, arg(1)?],
                        0x72,
                    )? != 0
                {
                    return Ok(1);
                }
                return self
                    .invoke(
                        &Member::new("Landroid/view/View;", "onDragEvent", sig),
                        args,
                        0x6e,
                    )
                    .map(|v| v as u32);
            }
            (_, "onDragEvent") if view && sig == "(Landroid/view/DragEvent;)Z" => return Ok(0),
            (_, "setOnTouchListener") if view => self.view_mut(this)?.touch = arg(1)?,
            (_, "getTextLocale" | "getTextLocales" | "setTextLocale" | "setTextLocales")
                if view =>
            {
                let mut words = args.to_vec();
                words[0] = self.view_paint(this)?;
                let result = self.brush_api(&Member::new(graphics::PAINT, name, sig), &words)?;
                if name.starts_with("set") {
                    self.view_mut(this)?.layout_requested = true;
                    self.invalidate_frame();
                }
                return Ok(result);
            }
            (_, "getPaint") if view && sig == "()Landroid/text/TextPaint;" => {
                return self.view_paint(this);
            }
            (_, "getTextSize" | "getTypeface" | "getLetterSpacing" | "getPaintFlags")
                if view && sig.starts_with("()") =>
            {
                let p = self.view_paint(this)?;
                return self.brush_api(
                    &Member::new(
                        graphics::PAINT,
                        if name == "getPaintFlags" {
                            "getFlags"
                        } else {
                            name
                        },
                        sig,
                    ),
                    &[p],
                );
            }
            (_, "setTypeface")
                if view
                    && matches!(
                        sig,
                        "(Landroid/graphics/Typeface;)V" | "(Landroid/graphics/Typeface;I)V"
                    ) =>
            {
                let mut face = arg(1)?;
                let style = args.get(2).copied().unwrap_or(0) as i32;
                if style > 0 {
                    face = self.typeface_api(
                        &Member::new(
                            graphics::TYPEFACE,
                            "create",
                            "(Landroid/graphics/Typeface;I)Landroid/graphics/Typeface;",
                        ),
                        &[face, style as u32],
                    )?;
                }
                let p = self.view_paint(this)?;
                self.brush_api(
                    &Member::new(
                        graphics::PAINT,
                        name,
                        "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;",
                    ),
                    &[p, face],
                )?;
                if args.len() == 3 {
                    self.brush_api(
                        &Member::new(graphics::PAINT, "setFakeBoldText", "(Z)V"),
                        &[p, 0],
                    )?;
                    self.brush_api(
                        &Member::new(graphics::PAINT, "setTextSkewX", "(F)V"),
                        &[p, 0],
                    )?;
                }
                self.view_mut(this)?.layout_requested = true;
                self.invalidate_frame();
            }
            (
                _,
                "setAutoSizeTextTypeUniformWithPresetSizes"
                | "setAutoSizeTextTypeUniformWithConfiguration"
                | "setAutoSizeTextTypeWithDefaults"
                | "getAutoSizeMaxTextSize"
                | "getAutoSizeMinTextSize"
                | "getAutoSizeStepGranularity"
                | "getAutoSizeTextAvailableSizes"
                | "getAutoSizeTextType",
            ) if view => {
                return self.auto_size_api(this, m, &args[1..]);
            }
            (_, "setTextSize" | "setLetterSpacing" | "setPaintFlags")
                if view && matches!(sig, "(F)V" | "(IF)V" | "(I)V") =>
            {
                if name == "setTextSize" && self.obj(this)?.auto_size.is_some() {
                    return Ok(0);
                }
                let p = self.view_paint(this)?;
                let (op, f, v) = match name {
                    "setPaintFlags" => ("setFlags", "(I)V", arg(1)?),
                    "setTextSize" if sig == "(IF)V" => {
                        let factor = widget_measure::text_scale(arg(1)?);
                        (name, "(F)V", (factor * f32::from_bits(arg(2)?)).to_bits())
                    }
                    _ => (name, sig, arg(1)?),
                };
                self.brush_api(&Member::new(graphics::PAINT, op, f), &[p, v])?;
                self.view_mut(this)?.layout_requested = true;
                self.invalidate_frame();
            }
            (_, "setTextAlignment" | "setTextDirection") if view && sig == "(I)V" => {
                let value = arg(1)?;
                let alignment = name == "setTextAlignment";
                if value > if alignment { 6 } else { 7 } {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "未知的文字方向或對齊方式",
                    );
                }
                let v = self.view_mut(this)?;
                let attr = if alignment {
                    &mut v.text_alignment
                } else {
                    &mut v.text_direction
                };
                if *attr != value {
                    *attr = value;
                    self.layout_dirty = true;
                    self.invalidate_frame();
                }
            }
            (_, "getTextAlignment" | "getTextDirection") if view && sig == "()I" => {
                return self.text_mode(this, name == "getTextAlignment");
            }
            (
                _,
                "setShadowLayer" | "getShadowRadius" | "getShadowDx" | "getShadowDy"
                | "getShadowColor",
            ) if view
                && matches!(
                    (name, sig),
                    ("setShadowLayer", "(FFFI)V")
                        | ("getShadowRadius" | "getShadowDx" | "getShadowDy", "()F")
                        | ("getShadowColor", "()I")
                ) =>
            {
                let mut words = args.to_vec();
                words[0] = self.view_paint(this)?;
                let method = if name == "setShadowLayer" {
                    self.invalidate_frame();
                    name.to_owned()
                } else {
                    name.replace("Shadow", "ShadowLayer")
                };
                return self.brush_api(&Member::new(graphics::PAINT, &method, sig), &words);
            }
            (_, "setGravity") if view && sig == "(I)V" => {
                let g = view_gravity(arg(1)?);
                if self.obj(this)?.gravity != Some(g) {
                    self.view_mut(this)?.gravity = Some(g);
                    self.layout_dirty = true;
                }
            }
            (_, "getGravity") if view && sig == "()I" => {
                return Ok(self.obj(this)?.gravity.unwrap_or(0x00800033));
            }
            (_, "setHapticFeedbackEnabled" | "setKeepScreenOn") if view => (),
            (_, "onDescendantInvalidated")
                if view && sig == "(Landroid/view/View;Landroid/view/View;)V" =>
            {
                self.obj(arg(1)?)?;
                self.obj(arg(2)?)?;
                if self.obj(this)?.attached {
                    self.invalidate_frame();
                }
            }
            (_, "invalidate" | "postInvalidate" | "postInvalidateOnAnimation")
                if view
                    && (sig == "(IIII)V"
                        || name == "invalidate" && sig == "(Landroid/graphics/Rect;)V") =>
            {
                // 桌面重繪完整畫格，合併同輪的非空重繪區域。
                let [l, t, r, b] = if sig == "(IIII)V" {
                    [arg(1)?, arg(2)?, arg(3)?, arg(4)?].map(|v| v as i32)
                } else {
                    if arg(1)? == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "重繪區域不可為空");
                    }
                    self.edges(arg(1)?)?
                };
                if l < r && t < b && self.obj(this)?.attached {
                    self.invalidate_frame();
                }
            }
            // 要求重畫時，已配置的寬高與命中範圍仍然有效。
            (
                _,
                "requestLayout" | "invalidate" | "postInvalidate" | "postInvalidateOnAnimation",
            ) if view && sig == "()V" => {
                if name == "requestLayout" {
                    self.view_mut(this)?.layout_requested = true;
                }
                if self.obj(this)?.attached {
                    self.invalidate_frame()
                }
            }
            (
                "Landroid/widget/HorizontalScrollView;" | "Landroid/widget/ScrollView;",
                "setFillViewport",
            ) if sig == "(Z)V" => {
                let axis =
                    (arg(1)? != 0).then_some(usize::from(owner == "Landroid/widget/ScrollView;"));
                if self.obj(this)?.viewport_axis != axis {
                    let target = self.view_mut(this)?;
                    target.viewport_axis = axis;
                    target.layout_requested = true;
                    self.layout_dirty = true;
                    self.invalidate_frame();
                }
            }
            (_, "isFillViewport") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.viewport_axis.is_some().into());
            }
            (
                _,
                "computeHorizontalScrollRange"
                | "computeHorizontalScrollExtent"
                | "computeHorizontalScrollOffset"
                | "computeVerticalScrollRange"
                | "computeVerticalScrollExtent"
                | "computeVerticalScrollOffset",
            ) if view && sig == "()I" => return self.scroll_measure(this, name),
            (_, "canScrollHorizontally" | "canScrollVertically") if view && sig == "(I)Z" => {
                return self.can_scroll(
                    this,
                    usize::from(name == "canScrollVertically"),
                    arg(1)? as i32,
                );
            }
            (_, "getScrollBarStyle") if view && sig == "()I" => {
                return Ok(self.obj(this)?.scrollbar_style);
            }
            (_, "setScrollBarStyle") if view && sig == "(I)V" => {
                let style = arg(1)? & 0x03000000;
                if self.obj(this)?.scrollbar_style != style {
                    self.view_mut(this)?.scrollbar_style = style;
                    self.view_mut(this)?.layout_requested = true;
                    self.invalidate_frame();
                }
            }
            (_, "setFadingEdgeLength") if view && sig == "(I)V" => {
                self.view_mut(this)?.edge_length = Some((arg(1)? as i32).max(0) as u32);
                self.invalidate_frame();
            }
            (_, "setHorizontalFadingEdgeEnabled" | "setVerticalFadingEdgeEnabled")
                if view && sig == "(Z)V" =>
            {
                self.view_mut(this)?.edge_fade[usize::from(name.contains("Vertical"))] =
                    arg(1)? != 0;
                self.invalidate_frame();
            }
            (_, "isHorizontalFadingEdgeEnabled" | "isVerticalFadingEdgeEnabled")
                if view && sig == "()Z" =>
            {
                return Ok(
                    self.obj(this)?.edge_fade[usize::from(name.contains("Vertical"))].into(),
                );
            }
            (_, "getHorizontalFadingEdgeLength" | "getVerticalFadingEdgeLength")
                if view && sig == "()I" =>
            {
                let v = self.obj(this)?;
                return Ok(if v.edge_fade[usize::from(name.contains("Vertical"))] {
                    v.edge_length.unwrap_or(12)
                } else {
                    0
                });
            }
            (_, "setHorizontalScrollBarEnabled" | "setVerticalScrollBarEnabled")
                if view && sig == "(Z)V" =>
            {
                self.view_mut(this)?.scrollbars
                    [usize::from(name == "setVerticalScrollBarEnabled")] = Some(arg(1)? != 0);
                self.invalidate_frame();
            }
            (_, "isHorizontalScrollBarEnabled" | "isVerticalScrollBarEnabled")
                if view && sig == "()Z" =>
            {
                let axis = usize::from(name == "isVerticalScrollBarEnabled");
                let default = self.is_type(
                    this,
                    [
                        "Landroid/widget/HorizontalScrollView;",
                        "Landroid/widget/ScrollView;",
                    ][axis],
                )?;
                return Ok(self.obj(this)?.scrollbars[axis].unwrap_or(default).into());
            }
            (_, "isScrollbarFadingEnabled") if view && sig == "()Z" => {
                return Ok((!self.obj(this)?.fixed_scrollbars).into());
            }
            (_, "setScrollbarFadingEnabled") if view && sig == "(Z)V" => {
                let v = self.view_mut(this)?;
                v.fixed_scrollbars = arg(1)? == 0;
                v.scrollbar_fade = None;
                self.invalidate_frame();
            }
            (_, "awakenScrollBars") if view && matches!(sig, "()Z" | "(I)Z" | "(IZ)Z") => {
                if self.obj(this)?.fixed_scrollbars {
                    return Ok(0);
                }
                let mut enabled = false;
                for name in ["isHorizontalScrollBarEnabled", "isVerticalScrollBarEnabled"] {
                    if self.invoke(
                        &Member::new("Landroid/view/View;", name, "()Z"),
                        &[this],
                        0x6e,
                    )? != 0
                    {
                        enabled = true;
                        break;
                    }
                }
                if !enabled {
                    return Ok(0);
                }
                let mut delay = (args.get(1).copied().unwrap_or(300) as i32).max(0) as u64;
                let now = std::time::Instant::now();
                let v = self.view_mut(this)?;
                if v.scrollbar_fade
                    .is_none_or(|t| now >= t + std::time::Duration::from_millis(250))
                {
                    delay = delay.max(750);
                }
                v.scrollbar_fade = Some(now + std::time::Duration::from_millis(delay));
                if args.get(2).copied().unwrap_or(1) != 0 {
                    self.invalidate_frame();
                }
                return Ok(1);
            }
            (_, "setOverScrollMode") if view && sig == "(I)V" => {
                let mode = arg(1)?;
                if mode > 2 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的捲動模式");
                }
                self.view_mut(this)?.overscroll = mode;
            }
            (_, "getOverScrollMode") if view && sig == "()I" => {
                return Ok(self.obj(this)?.overscroll);
            }
            (_, "setNestedScrollingEnabled") if view && sig == "(Z)V" => {
                self.view_mut(this)?.nested_scroll = arg(1)? != 0
            }
            (_, "isNestedScrollingEnabled") if view && sig == "()Z" => {
                return Ok(self.obj(this)?.nested_scroll.into());
            }
            (_, "setScrollContainer") if view && sig == "(Z)V" => {
                self.view_mut(this)?.scroll_parent = Some(arg(1)? != 0)
            }
            (_, "isScrollContainer") if view && sig == "()Z" => {
                return Ok(self
                    .obj(this)?
                    .scroll_parent
                    .unwrap_or(matches!(
                        owner,
                        "Landroid/widget/ScrollView;" | "Landroid/widget/ListView;"
                    ))
                    .into());
            }
            (_, "setOnScrollChangeListener")
                if view && sig == "(Landroid/view/View$OnScrollChangeListener;)V" =>
            {
                self.view_mut(this)?.scroll_listener = arg(1)?;
            }
            (_, "setScrollIndicators") if view && matches!(sig, "(I)V" | "(II)V") => {
                let mask = args.get(2).copied().unwrap_or(u32::MAX) & 0x3f;
                let prev = self.obj(this)?.scroll_indicators;
                self.view_mut(this)?.scroll_indicators = (prev & !mask) | (arg(1)? & mask);
                self.invalidate_frame();
            }
            (_, "getScrollIndicators") if view && sig == "()I" => {
                return Ok(self.obj(this)?.scroll_indicators);
            }
            (_, "getScrollX" | "getScrollY") if view && sig == "()I" => {
                return Ok(self.obj(this)?.scroll[usize::from(name == "getScrollY")]);
            }
            (_, "scrollTo" | "scrollBy" | "setScrollX" | "setScrollY" | "smoothScrollTo")
                if view
                    && (matches!(name, "setScrollX" | "setScrollY") && sig == "(I)V"
                        || matches!(name, "scrollTo" | "scrollBy" | "smoothScrollTo")
                            && sig == "(II)V") =>
            {
                let [x, y] = self.obj(this)?.scroll;
                let [a, b] = match name {
                    "setScrollX" => [arg(1)?, y],
                    "setScrollY" => [x, arg(1)?],
                    "scrollBy" => [x.wrapping_add(arg(1)?), y.wrapping_add(arg(2)?)],
                    _ => [arg(1)?, arg(2)?],
                };
                if (x, y) != (a, b) {
                    self.view_mut(this)?.scroll = [a, b];
                    if self.obj(this)?.attached {
                        self.observers.scrolled = true;
                        self.invalidate_frame();
                    }
                    self.lifecycle(this, "onScrollChanged", "(IIII)V", &[this, a, b, x, y])?;
                    let listener = self.obj(this)?.scroll_listener;
                    if listener != 0 {
                        self.invoke(
                            &Member::new(
                                "Landroid/view/View$OnScrollChangeListener;",
                                "onScrollChange",
                                "(Landroid/view/View;IIII)V",
                            ),
                            &[listener, this, a, b, x, y],
                            0x72,
                        )?;
                    }
                }
            }
            (_, "onScrollChanged") if view && sig == "(IIII)V" => (),
            (_, "setScaleType") if view && sig == "(Landroid/widget/ImageView$ScaleType;)V" => {
                let scale = arg(1)?;
                if scale == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少圖片縮放模式");
                }
                let value = self.obj(scale)?;
                ensure!(
                    value.ty == "Landroid/widget/ImageView$ScaleType;" && value.scalar <= 7,
                    "無效的圖片縮放模式"
                );
                let index = value.scalar as u8;
                self.view_mut(this)?.image_scale = Some(index);
                self.invalidate_frame();
            }
            (_, "getScaleType") if view && sig == "()Landroid/widget/ImageView$ScaleType;" => {
                let ty = "Landroid/widget/ImageView$ScaleType;";
                let mode = constants::enum_order(ty).unwrap()
                    [self.obj(this)?.image_scale.unwrap_or(3) as usize];
                return Ok(self.static_field(&Member::new(ty, mode, ty))? as u32);
            }
            (_, "setImageBitmap") if view && sig == "(Landroid/graphics/Bitmap;)V" => {
                let bitmap = arg(1)?;
                let drawable = if bitmap == 0 {
                    0
                } else {
                    ensure!(self.graphics.bitmaps.contains_key(&bitmap), "無效的點陣圖");
                    let d = self.named("Landroid/graphics/drawable/BitmapDrawable;", "")?;
                    self.obj_mut(d)?.listener = bitmap;
                    d
                };
                self.change_drawable(this, self.obj(this)?.image_object, drawable)?;
                let image = self.view_mut(this)?;
                image.image = 0;
                image.image_object = drawable;
                self.invalidate_frame();
            }
            (_, "getDrawable") if view && sig == "()Landroid/graphics/drawable/Drawable;" => {
                let image = self.obj(this)?;
                if image.image_object == 0 && image.image != 0 {
                    let d = self.image_drawable(image.image)?;
                    self.change_drawable(this, self.obj(this)?.image_object, d)?;
                    self.view_mut(this)?.image_object = d;
                }
                return Ok(self.obj(this)?.image_object);
            }
            (_, "getId") if view => return Ok(self.obj(this)?.id),
            (_, "generateViewId") if view && sig == "()I" => {
                use std::sync::atomic::{AtomicU32, Ordering};
                // Android 資源 ID 的高位元組非零，動態 ID 僅佔用低 24 位元。
                static NEXT: AtomicU32 = AtomicU32::new(1);
                return Ok(NEXT
                    .fetch_update(Ordering::Relaxed, Ordering::Relaxed, |n| {
                        Some(if n == 0xffffff { 1 } else { n + 1 })
                    })
                    .unwrap());
            }
            (_, "getForeground") if view && sig == "()Landroid/graphics/drawable/Drawable;" => {
                return Ok(self.obj(this)?.foreground);
            }
            (_, "setForeground") if view && sig == "(Landroid/graphics/drawable/Drawable;)V" => {
                let drawable = arg(1)?;
                if drawable != 0 {
                    ensure!(
                        self.is_type(drawable, "Landroid/graphics/drawable/Drawable;")?,
                        "前景必須是 Drawable"
                    )
                }
                self.change_drawable(this, self.obj(this)?.foreground, drawable)?;
                self.view_mut(this)?.foreground = drawable;
                self.invalidate_frame();
            }
            (_, "setId") if view => self.obj_mut(this)?.id = arg(1)?,
            ("Landroid/widget/LinearLayout;", "getOrientation") if sig == "()I" => {
                return Ok((!self.obj(this)?.horizontal).into());
            }
            (_, "setOrientation") if view => self.view_mut(this)?.horizontal = arg(1)? == 0,
            (_, "indexOfChild") if view && sig == "(Landroid/view/View;)I" => {
                let child = arg(1)?;
                return Ok(self
                    .obj(this)?
                    .children
                    .iter()
                    .position(|&v| v == child)
                    .map_or(u32::MAX, |x| x as u32));
            }
            (_, "bringToFront") if view && sig == "()V" => {
                let parent = self.view_parent(this);
                if parent != 0 {
                    return self
                        .invoke(
                            &Member::new(
                                "Landroid/view/ViewGroup;",
                                "bringChildToFront",
                                "(Landroid/view/View;)V",
                            ),
                            &[parent, this],
                            0x6e,
                        )
                        .map(|n| n as u32);
                }
            }
            (_, "startViewTransition" | "endViewTransition")
                if view && sig == "(Landroid/view/View;)V" =>
            {
                let child = arg(1)?;
                let group = self.obj(this)?;
                if name == "startViewTransition" {
                    if group.children.contains(&child) && !group.transitioning.contains(&child) {
                        ensure!(group.transitioning.len() < 2048, "轉場子檢視過多");
                        self.charge(4)?;
                        self.view_mut(this)?.transitioning.push(child);
                    }
                } else if group.transitioning.contains(&child) {
                    self.view_mut(this)?.transitioning.retain(|&c| c != child);
                    if !self.obj(this)?.children.contains(&child) {
                        self.sync_child_window(child, false)?;
                    }
                    self.layout_dirty = true;
                    self.invalidate_frame();
                }
            }
            (_, "bringChildToFront") if view && sig == "(Landroid/view/View;)V" => {
                let child = arg(1)?;
                let list = &mut self.view_mut(this)?.children;
                if let Some(at) = list.iter().position(|&v| v == child) {
                    if at + 1 != list.len() {
                        list.remove(at);
                        list.push(child);
                        self.layout_dirty = true;
                        self.invalidate_frame();
                    }
                }
            }
            (_, "removeDetachedView") if view && sig == "(Landroid/view/View;Z)V" => {
                let child = arg(1)?;
                if self.obj(child)?.detached_parent != this {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "檢視並未由此容器暫時移除",
                    );
                }
                self.view_mut(child)?.detached_parent = 0;
                self.hierarchy_changed(this, child, false)?;
            }
            (
                _,
                "detachViewFromParent"
                | "detachViewsFromParent"
                | "detachAllViewsFromParent"
                | "removeView"
                | "removeViewInLayout"
                | "removeViewAt"
                | "removeViews"
                | "removeViewsInLayout"
                | "removeAllViews"
                | "removeAllViewsInLayout",
            ) if view => {
                let children = &self.obj(this)?.children;
                let (start, len) = match (name, sig) {
                    (
                        "removeAllViews" | "removeAllViewsInLayout" | "detachAllViewsFromParent",
                        "()V",
                    ) => (0, children.len()),
                    ("removeViews" | "removeViewsInLayout" | "detachViewsFromParent", "(II)V") => {
                        (arg(1)? as usize, arg(2)? as usize)
                    }
                    ("removeViewAt" | "detachViewFromParent", "(I)V") => (arg(1)? as usize, 1),
                    (
                        "removeView" | "removeViewInLayout" | "detachViewFromParent",
                        "(Landroid/view/View;)V",
                    ) => {
                        let child = arg(1)?;
                        let Some(at) = children.iter().position(|&v| v == child) else {
                            return Ok(0);
                        };
                        (at, 1)
                    }
                    _ => bail!("未支援此移除子檢視形式"),
                };
                if start > children.len() || len > children.len() - start {
                    return self.exception(
                        "Ljava/lang/IndexOutOfBoundsException;",
                        "移除的子檢視範圍越界",
                    );
                }
                let removed: Vec<_> = self
                    .view_mut(this)?
                    .children
                    .drain(start..start + len)
                    .collect();
                // 同一輪排版可取下子檢視並重新使用，這段期間保留視窗、焦點和監聽器。
                if name.starts_with("detach") {
                    for child in removed {
                        self.view_mut(child)?.detached_parent = this;
                    }
                    return Ok(0);
                }
                for child in removed {
                    self.hierarchy_changed(this, child, false)?
                }
                if !name.ends_with("InLayout") && len != 0 {
                    self.invalidate_frame();
                }
            }
            (_, "onViewAdded" | "onViewRemoved") if view && sig == "(Landroid/view/View;)V" => (),
            (_, "addView" | "addViewInLayout" | "attachViewToParent") if view => {
                let child = arg(1)?;
                let reattach = name == "attachViewToParent";
                if reattach && sig != "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)V"
                {
                    bail!("無效的重新掛接參數")
                }
                let previous = self.obj(child)?.detached_parent;
                if (reattach && previous != this) || (!reattach && previous != 0) {
                    return self.exception(
                        "Ljava/lang/IllegalStateException;",
                        "暫時移除的檢視須先由原容器掛回或移除",
                    );
                }
                if self.view_parent(child) != 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "檢視已有父容器");
                }
                let mut todo = vec![child];
                let mut n = 0;
                while let Some(v) = todo.pop() {
                    n += 1;
                    ensure!(n <= 2048 && v != this, "版面過大或循環");
                    todo.extend(&self.obj(v)?.children);
                    for &old in &self.obj(v)?.transitioning {
                        if !self.obj(v)?.children.contains(&old) {
                            todo.push(old);
                        }
                    }
                }
                let count = self.obj(this)?.children.len();
                let (at, params) = match sig {
                    "(Landroid/view/View;)V" => (u32::MAX, 0),
                    "(Landroid/view/View;I)V" => (arg(2)?, 0),
                    "(Landroid/view/View;II)V" => {
                        let ty = "Landroid/view/ViewGroup$LayoutParams;";
                        let p = self.named(ty, "")?;
                        self.api(&Member::new(ty, "<init>", "(II)V"), &[p, arg(2)?, arg(3)?])?;
                        (u32::MAX, p)
                    }
                    "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V" => {
                        (u32::MAX, arg(2)?)
                    }
                    "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)V"
                    | "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)Z"
                    | "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;Z)Z" => {
                        (arg(2)?, arg(3)?)
                    }
                    _ => bail!("未支援此加入子檢視形式"),
                };
                let index = if (at as i32) < 0 { count } else { at as usize };
                if index > count {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "子檢視位置越界");
                }
                let params = if reattach {
                    params
                } else {
                    self.child_params(this, child, params)?
                };
                ensure!(
                    self.obj(this)?.children.len() == count && self.view_parent(child) == 0,
                    "建立版面參數時子樹已變更"
                );
                self.view_mut(child)?.layout_params = params;
                self.charge(4)?;
                self.view_mut(this)?.children.insert(index, child);
                if reattach {
                    self.view_mut(child)?.detached_parent = 0;
                    return Ok(0);
                }
                self.hierarchy_changed(this, child, true)?;
                return Ok((name == "addViewInLayout").into());
            }
            (_, "getVisibility") if view && sig == "()I" => {
                let v = self.obj(this)?;
                return Ok(if !v.hidden {
                    0
                } else if v.invisible {
                    4
                } else {
                    8
                });
            }
            (_, "setVisibility") if view => {
                let vis = arg(1)? & 12;
                let v = self.view_mut(this)?;
                if v.hidden != (vis != 0) || v.invisible != (vis == 4) {
                    v.hidden = vis != 0;
                    v.invisible = vis == 4;
                    self.invalidate_frame();
                }
            }
            (_, "setBackgroundColor" | "setBackgroundResource") if view && sig == "(I)V" => {
                let value = arg(1)?;
                let (color, res) = if name == "setBackgroundColor" {
                    (Some(value), 0)
                } else if value == 0 {
                    (None, 0)
                } else {
                    let attr = self.resource(value)?;
                    if (28..=31).contains(&attr.kind) {
                        (Some(attr.data), 0)
                    } else {
                        (None, value)
                    }
                };
                self.change_drawable(this, self.obj(this)?.backdrop, 0)?;
                let v = self.view_mut(this)?;
                v.background = color;
                v.background_res = res;
                v.backdrop = 0;
                if v.attached {
                    self.invalidate_frame();
                }
            }
            (_, "setAllCaps") if view && sig == "(Z)V" => {
                self.obj_mut(this)?.fields.insert(
                    Member::new(
                        "Landroid/widget/TextView;",
                        &name[3..],
                        &sig[1..sig.len() - 2],
                    ),
                    arg(1)?.into(),
                );
                self.invalidate_frame();
            }
            (_, "isAllCaps") if view && sig.starts_with("()") => {
                let field = name.strip_prefix("get").unwrap_or(&name[2..]);
                return Ok(self
                    .obj(this)?
                    .fields
                    .get(&Member::new("Landroid/widget/TextView;", field, &sig[2..]))
                    .copied()
                    .unwrap_or(0) as u32);
            }
            (_, "setTextAppearance")
                if view && matches!(sig, "(I)V" | "(Landroid/content/Context;I)V") =>
            {
                let (context, style) = if sig == "(I)V" {
                    (this, arg(1)?)
                } else {
                    (arg(1)?, arg(2)?)
                };
                self.text_appearance(this, context, style)?;
            }
            (_, "getCurrentTextColor" | "getCurrentHintTextColor") if view && sig == "()I" => {
                let hint = name == "getCurrentHintTextColor";
                return Ok(self.text_color_for_state(this, hint)?.unwrap_or(if hint {
                    0xff757575
                } else {
                    0xff212121
                }));
            }
            (_, "getTextColors" | "getHintTextColors")
                if view && sig == "()Landroid/content/res/ColorStateList;" =>
            {
                let hint = name == "getHintTextColors";
                let v = self.obj(this)?;
                let list = v.text_colors[usize::from(hint)];
                if list != 0 {
                    return Ok(list);
                }
                let color = if hint {
                    v.hint_color.unwrap_or(0xff757575)
                } else {
                    v.color.unwrap_or(0xff212121)
                };
                let list = self.color_state_api(
                    &Member::new(
                        color_state::TY,
                        "valueOf",
                        "(I)Landroid/content/res/ColorStateList;",
                    ),
                    &[color],
                )?;
                self.view_mut(this)?.text_colors[usize::from(hint)] = list;
                return Ok(list);
            }
            (_, "setTextColor" | "setHintTextColor")
                if view && matches!(sig, "(I)V" | "(Landroid/content/res/ColorStateList;)V") =>
            {
                let c = arg(1)?;
                let color = if sig == "(I)V" {
                    Some(c)
                } else if c == 0 {
                    None
                } else {
                    self.obj(c)?.background
                };
                self.view_mut(this)?.text_colors[usize::from(name == "setHintTextColor")] =
                    if sig == "(I)V" { 0 } else { c };
                if name == "setTextColor" {
                    self.view_mut(this)?.color = color;
                } else {
                    self.view_mut(this)?.hint_color = color;
                }
                self.invalidate_frame();
            }
            (_, "setText" | "setHint") if view => {
                let s = if sig == "(I)V" {
                    self.res_text(arg(1)?)?
                } else if arg(1)? == 0 {
                    String::new()
                } else {
                    self.text(arg(1)?)?
                };
                if name == "setHint" {
                    self.charge(s.len())?;
                    self.view_mut(this)?.hint = s;
                    return Ok(0);
                }
                if name == "setText" {
                    self.reset_buffer(this)?;
                    let spans = if sig != "(I)V" && arg(1)? != 0 {
                        self.obj(arg(1)?)?.spans.clone()
                    } else {
                        vec![]
                    };
                    self.charge(spans.len() * 16)?;
                    self.view_mut(this)?.spans = spans;
                }
                let v = self.obj(this)?;
                if v.attached && v.measured.is_some() && v.text != s && self.wraps_content(this)? {
                    self.layout_dirty = true;
                }
                if name == "setText" && !self.obj(this)?.watchers.is_empty() {
                    let before = self.obj(this)?.text.encode_utf16().count() as u32;
                    let after = s.encode_utf16().count() as u32;
                    self.edit_text(this, s, 0, before, after)?;
                } else {
                    self.charge(s.len())?;
                    self.obj_mut(this)?.text = s;
                }
            }
            (_, "getTransformationMethod")
                if view && sig == "()Landroid/text/method/TransformationMethod;" =>
            {
                return Ok(self.obj(this)?.transformation);
            }
            (_, "setTransformationMethod")
                if view && sig == "(Landroid/text/method/TransformationMethod;)V" =>
            {
                let method = arg(1)?;
                if method != 0 {
                    self.obj(method)?;
                }
                self.view_mut(this)?.transformation = method;
                self.invalidate_frame();
            }
            (_, "getEditableText" | "getText")
                if view
                    && (sig == "()Landroid/text/Editable;"
                        || owner == "Landroid/widget/EditText;"
                        || self.obj(this)?.edit_factory != 0) =>
            {
                return self.editable_buffer(this);
            }
            (_, "getText") if view => return self.string(&self.text(this)?),
            (_, "setImageDrawable") if view && sig == "(Landroid/graphics/drawable/Drawable;)V" => {
                let d = arg(1)?;
                let res = if d == 0 { 0 } else { self.obj(d)?.image };
                self.change_drawable(this, self.obj(this)?.image_object, d)?;
                let image = self.view_mut(this)?;
                image.image_object = d;
                image.image = res;
                self.refresh_selectors(this)?;
                self.invalidate_frame();
            }
            (_, "setImageResource") if view && sig == "(I)V" => {
                self.change_drawable(this, self.obj(this)?.image_object, 0)?;
                let image = self.view_mut(this)?;
                image.image_object = 0;
                image.image = arg(1)?;
                self.invalidate_frame();
            }
            ("Landroid/widget/Toast;", "makeText")
            | ("Landroid/support/design/widget/Snackbar;", "make") => {
                let text = if sig.contains(";II)") {
                    self.res_text(arg(1)?)?
                } else {
                    self.text(arg(1)?)?
                };
                return self.named(owner, &text);
            }
            ("Landroid/support/design/widget/Snackbar;", "setAction") if arg(2)? == 0 => {
                return Ok(this);
            }
            ("Landroid/widget/Toast;" | "Landroid/support/design/widget/Snackbar;", "show") => {
                self.notice = self.text(this)?
            }
            (_, "draw") if owner.starts_with("Landroid/graphics/drawable/") => {
                bail!("尚未支援此圖示繪製 {}", self.obj(this)?.ty);
            }
            _ => bail!("尚未支援此 API"),
        }
        Ok(0)
    }
}

pub(super) fn view_gravity(mut gravity: u32) -> u32 {
    if gravity & 0x00800007 == 0 {
        gravity |= 0x00800003;
    }
    if gravity & 0x70 == 0 {
        gravity |= 0x30;
    }
    gravity
}

pub(super) fn absolute_gravity(gravity: u32, dir: u32) -> u32 {
    if gravity & 0x800000 == 0 {
        return gravity;
    }
    let mut g = gravity & !0x800000;
    if dir == 1 {
        if g & 3 == 3 {
            g = (g & !3) | 5;
        } else if g & 5 == 5 {
            g = (g & !5) | 3;
        }
    }
    g
}
