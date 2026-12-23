//! 對應 Configuration 的公開欄位與 ActivityInfo.CONFIG_* 變更旗標。
use super::*;
pub(super) const TY: &str = "Landroid/content/res/Configuration;";
const METRICS: &str = "Landroid/util/DisplayMetrics;";
const RES: &str = "Landroid/content/res/Resources;";
const DIRECTION: u32 = 0x2000;
const SCREEN_LAYOUT: u32 = 0x100;

// 複合欄位只覆蓋已指定的部分，其餘沿用原設定。
fn merge(mut old: u32, delta: u32, masks: &[u32]) -> u32 {
    for &mask in masks {
        if delta & mask != 0 {
            old = (old & !mask) | (delta & mask);
        }
    }
    old
}

impl App {
    pub(super) fn display_metrics(&mut self, dest: u32, src: Option<u32>) -> Result<()> {
        if dest == 0 || src == Some(0) {
            return self.exception("Ljava/lang/NullPointerException;", "缺少顯示參數");
        }
        ensure!(self.is_type(dest, METRICS)?, "顯示參數型別錯誤");
        for (name, kind, default) in [
            ("widthPixels", "I", self.width),
            ("heightPixels", "I", self.height),
            ("densityDpi", "I", 160),
            ("density", "F", 1f32.to_bits()),
            ("scaledDensity", "F", 1f32.to_bits()),
            ("xdpi", "F", 160f32.to_bits()),
            ("ydpi", "F", 160f32.to_bits()),
        ] {
            let key = Member::new(METRICS, name, kind);
            let value = if let Some(src) = src {
                self.obj(src)?.fields.get(&key).copied().unwrap_or(0)
            } else {
                default.into()
            };
            self.put_instance_field(dest, &key, value)?;
        }
        Ok(())
    }
    pub(super) fn resource_metrics(&mut self, res: u32, update: Option<(u32, u32)>) -> Result<u32> {
        let existing = self.obj(res)?.id;
        if existing != 0 && update.is_none() {
            return Ok(existing);
        }
        let config = self.api(
            &Member::new(
                RES,
                "getConfiguration",
                "()Landroid/content/res/Configuration;",
            ),
            &[res],
        )?;
        let (delta, source) = update.unwrap_or_default();
        if delta != 0 {
            self.configuration_changes(config, delta, true)?;
        }
        let metrics = if existing != 0 {
            existing
        } else {
            let m = self.named(METRICS, "")?;
            self.obj_mut(res)?.id = m;
            m
        };
        if existing == 0 || source != 0 {
            self.display_metrics(metrics, (source != 0).then_some(source))?;
        }
        let fields = &self.obj(config)?.fields;
        let get = |n, t| fields.get(&Member::new(TY, n, t)).copied().unwrap_or(0) as u32;
        let dpi = get("densityDpi", "I");
        let scale = f32::from_bits(get("fontScale", "F"));
        let den = dpi as f32 / 160.;
        let scaled = if scale > 0. { den * scale } else { den };
        for (n, t, v) in [
            ("densityDpi", "I", dpi),
            ("density", "F", den.to_bits()),
            ("scaledDensity", "F", scaled.to_bits()),
        ] {
            self.put_instance_field(metrics, &Member::new(METRICS, n, t), v.into())?;
        }
        Ok(metrics)
    }
    pub(super) fn metric_scales(&self, id: u32) -> Result<[f32; 3]> {
        let fields = &self.obj(id)?.fields;
        Ok(["density", "scaledDensity", "xdpi"].map(|key| {
            f32::from_bits(
                fields
                    .get(&Member::new(METRICS, key, "F"))
                    .copied()
                    .unwrap_or(0) as u32,
            )
        }))
    }
    pub(super) fn configuration_changes(
        &mut self,
        id: u32,
        other: u32,
        update: bool,
    ) -> Result<u32> {
        if other == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "Configuration");
        }
        ensure!(self.is_type(other, TY)?, "Configuration 來源型別錯誤");
        let current = &self.obj(id)?.fields;
        let delta = &self.obj(other)?.fields;
        let mut writes = Vec::new();
        let mut changes = 0;
        let layout = Member::new(TY, "screenLayout", "I");
        let old_layout = current.get(&layout).copied().unwrap_or(0) as u32;
        let mut next_layout = old_layout;
        for (key, &raw) in delta.iter().filter(|(key, _)| key.owner == TY) {
            let value = raw as u32;
            let old = current.get(key).copied().unwrap_or(0) as u32;
            let flag = match (key.name.as_str(), key.sig.as_str()) {
                ("fontScale", "F") if f32::from_bits(value) > 0.0 => 0x40000000,
                ("fontWeightAdjustment", "I") if value != i32::MAX as u32 => 0x10000000,
                ("locale", "Ljava/util/Locale;") if value != 0 => {
                    if old != 0 && self.obj(old)?.text == self.obj(value)?.text {
                        continue;
                    }
                    let rtl = locale_direction(&self.obj(value)?.text);
                    next_layout = (next_layout & !0xc0) | ((rtl + 1) << 6);
                    DIRECTION | 0x4
                }
                (_, "I") if value == 0 => continue,
                ("mcc", "I") => 1,
                ("mnc", "I") => 2,
                ("touchscreen", "I") => 8,
                ("keyboard", "I") => 0x10,
                ("keyboardHidden" | "hardKeyboardHidden" | "navigationHidden", "I") => 0x20,
                ("navigation", "I") => 0x40,
                ("orientation", "I") => 0x80,
                ("uiMode", "I") => 0x200,
                ("screenWidthDp" | "screenHeightDp", "I") => 0x400,
                ("smallestScreenWidthDp", "I") => 0x800,
                ("densityDpi", "I") => 0x1000,
                ("colorMode", "I") => 0x4000,
                _ => continue,
            };
            let new = match key.name.as_str() {
                "uiMode" => merge(old, value, &[0xf, 0x30]),
                "colorMode" => merge(old, value, &[3, 12]),
                _ => value,
            };
            if new != old || (key.name == "uiMode" && old != value) {
                changes |= flag;
                if new != old {
                    writes.push((key.clone(), u64::from(new)));
                }
            }
        }
        let screen = delta.get(&layout).copied().unwrap_or(0) as u32;
        if screen != 0 {
            const COMPAT: u32 = 0x10000000;
            next_layout = merge(next_layout, screen, &[0xf, 0x30, 0xc0, 0x300]);
            next_layout = (next_layout & !COMPAT) | (screen & COMPAT);
            let layout_changed = if update {
                (next_layout ^ old_layout) & !0xc0 != 0
            } else {
                screen & !0xc0 != 0 && (screen ^ old_layout) & !0xc0 != 0
            };
            if layout_changed {
                changes |= SCREEN_LAYOUT;
            }
        }
        if next_layout != old_layout {
            if (next_layout ^ old_layout) & 0xc0 != 0 {
                changes |= DIRECTION;
            }
            writes.push((layout.into(), u64::from(next_layout)));
        }
        if update {
            let added = writes
                .iter()
                .filter(|(key, _)| !current.contains_key(key))
                .count();
            self.charge(144 * added)?;
            self.obj_mut(id)?.fields.extend(writes);
        }
        Ok(changes)
    }
}

// Locale.toString 以 language_region_#Script 表示，BCP 47 則以語言、文字、地域排序。
fn iso_codes() -> impl Iterator<Item = (&'static str, &'static str)> {
    include_str!("../../../../assets/android-iso.tsv")
        .lines()
        .filter_map(|line| line.split_once('\t'))
}
fn parts(locale: &str) -> (&str, &str, &str, &str, &str) {
    let (base, extra) = locale.split_once("_#").unwrap_or((locale, ""));
    let mut parts = base.splitn(3, '_');
    let (script, ext) = if extra.starts_with("u-") {
        ("", extra)
    } else {
        (extra, "")
    };
    (
        parts.next().unwrap_or_default(),
        parts.next().unwrap_or_default(),
        script,
        parts.next().unwrap_or_default(),
        ext,
    )
}
fn language_tag(locale: &str) -> String {
    let (language, country, script, variant, extra) = parts(locale);
    if (language, country, variant) == ("no", "NO", "NY") {
        return "nn-NO".into();
    }
    let language = match language {
        "" => "und",
        "iw" => "he",
        "in" => "id",
        "ji" => "yi",
        code => code,
    };
    let mut output = [language, script, country]
        .into_iter()
        .filter(|s| !s.is_empty())
        .collect::<Vec<_>>();
    let mut private = Vec::new();
    for code in variant.split('_') {
        if !(1..=8).contains(&code.len()) || !code.bytes().all(|b| b.is_ascii_alphanumeric()) {
            break;
        }
        if private.is_empty()
            && (code.len() >= 5 || code.len() == 4 && code.as_bytes()[0].is_ascii_digit())
        {
            output.push(code);
        } else {
            private.push(code)
        }
    }
    if !extra.is_empty() {
        output.push(extra)
    }
    if !private.is_empty() {
        output.push("x-lvariant");
        output.extend(private);
    }
    output.join("-")
}
pub(super) fn locale_direction(locale: &str) -> u32 {
    static DATA: std::sync::OnceLock<HashMap<&'static str, u32>> = std::sync::OnceLock::new();
    let data = DATA.get_or_init(|| {
        include_str!("../../../../assets/android-rtl.tsv")
            .lines()
            .map(|row| {
                let (name, value) = row.split_once('\t').unwrap();
                (name, u32::from(value == "1"))
            })
            .collect()
    });
    let (language, _, script, _, _) = parts(locale);
    if !script.is_empty() {
        return data.get(script).copied().unwrap_or(0);
    }
    data.get(locale)
        .or_else(|| data.get(language))
        .copied()
        .unwrap_or(0)
}

pub(super) const LOCALE: &str = "Ljava/util/Locale;";
pub(super) const LIST: &str = "Landroid/os/LocaleList;";

// 語系由這次啟動指定，與主機程序和其他工作階段隔離。
#[derive(Clone, Debug)]
pub(super) struct Locale {
    pub language: String,
    pub country: String,
    pub java: String,
}
impl Default for Locale {
    fn default() -> Self {
        Self {
            language: "en".into(),
            country: "US".into(),
            java: "en_US".into(),
        }
    }
}

#[cfg(target_os = "macos")]
fn system_tag() -> Option<String> {
    use std::ffi::{CStr, c_char, c_void};
    type Ref = *const c_void;
    #[link(name = "CoreFoundation", kind = "framework")]
    unsafe extern "C" {
        fn CFLocaleCopyPreferredLanguages() -> Ref;
        fn CFArrayGetCount(list: Ref) -> isize;
        fn CFArrayGetValueAtIndex(list: Ref, n: isize) -> Ref;
        fn CFStringGetCString(s: Ref, buf: *mut c_char, cap: isize, encoding: u32) -> u8;
        fn CFRelease(obj: Ref);
    }
    // CFLocaleCopyPreferredLanguages 回傳持有的字串陣列，元素只在釋放前借用。
    unsafe {
        let list = CFLocaleCopyPreferredLanguages();
        if list.is_null() {
            return None;
        }
        let mut buf = [0 as c_char; 128];
        let ok = CFArrayGetCount(list) > 0
            && CFStringGetCString(
                CFArrayGetValueAtIndex(list, 0),
                buf.as_mut_ptr(),
                buf.len() as isize,
                0x08000100,
            ) != 0;
        CFRelease(list);
        if ok {
            CStr::from_ptr(buf.as_ptr()).to_str().ok().map(String::from)
        } else {
            None
        }
    }
}
#[cfg(target_os = "linux")]
fn system_tag() -> Option<String> {
    // AgenticOS 的系統語言可與輸入法及登入環境不同，只讀桌面回覆的語言欄位。
    let mut channel = crate::open::desktop_channel(b'L', &[]).ok()?;
    channel
        .set_read_timeout(Some(std::time::Duration::from_millis(300)))
        .ok()?;
    let mut status = [1u8];
    channel.read_exact(&mut status).ok()?;
    if status[0] != 0 {
        return None;
    }
    let mut reply = String::new();
    channel.take(257).read_to_string(&mut reply).ok()?;
    if reply.len() > 256 {
        return None;
    }
    let lang = reply.strip_prefix("v1\t")?.split_once('\t')?.0;
    agenticos::LANGUAGES
        .contains(&lang)
        .then(|| lang.to_owned())
}
impl Locale {
    pub fn system() -> Self {
        system_tag()
            .or_else(|| {
                ["LC_ALL", "LC_MESSAGES", "LANG"]
                    .iter()
                    .filter_map(|k| std::env::var(k).ok())
                    .find(|s| !s.is_empty())
            })
            .and_then(|s| Self::parse(s.split(['.', '@']).next()?.replace('_', "-").as_str()).ok())
            .unwrap_or_default()
    }
    pub fn tag(&self) -> String {
        language_tag(&self.java)
    }
    pub fn script(&self) -> &str {
        parts(&self.java).2
    }
    pub fn parse(tag: &str) -> Result<Self> {
        let mut fields = tag.split('-');
        let lang = fields.next().unwrap_or_default();
        ensure!(
            (2..=3).contains(&lang.len()) && lang.bytes().all(|b| b.is_ascii_alphabetic()),
            "語言代碼無效"
        );
        let language = lang.to_ascii_lowercase();
        let mut next = fields.next();
        let mut script = String::new();
        if let Some(code) = next
            && code.len() == 4
            && code.bytes().all(|b| b.is_ascii_alphabetic())
        {
            script = code.to_ascii_lowercase();
            script[..1].make_ascii_uppercase();
            next = fields.next();
        }
        let country = if let Some(code) = next {
            ensure!(
                fields.next().is_none()
                    && ((code.len() == 2 && code.bytes().all(|b| b.is_ascii_alphabetic()))
                        || (code.len() == 3 && code.bytes().all(|b| b.is_ascii_digit()))),
                "語系地區代碼無效"
            );
            code.to_ascii_uppercase()
        } else {
            // 桌面設定只有語言時，沿用該語言的預設資源區域。
            match (language.as_str(), script.as_str()) {
                ("zh", "Hant") => "TW",
                ("zh", _) => "CN",
                ("en", _) => "US",
                ("ja", _) => "JP",
                ("ko", _) => "KR",
                _ => "",
            }
            .to_string()
        };
        let mut java = match language.as_str() {
            "he" => "iw",
            "id" => "in",
            "yi" => "ji",
            s => s,
        }
        .to_string();
        if !country.is_empty() || !script.is_empty() {
            java.push('_');
            java.push_str(&country);
        }
        if !script.is_empty() {
            java.push_str("_#");
            java.push_str(&script);
        }
        Ok(Self {
            language,
            country,
            java,
        })
    }
}
impl App {
    pub(super) fn default_locale(&mut self) -> Result<u32> {
        if self.locale.java == "en_US" {
            return Ok(self.static_field(&Member::new(LOCALE, "US", LOCALE))? as u32);
        }
        let key = Member::new(LOCALE, "<default>", LOCALE);
        if let Some(&v) = self.statics.get(&key) {
            return Ok(v as u32);
        }
        let id = self.named(LOCALE, &self.locale.java.clone())?;
        self.statics.insert(key, id.into());
        Ok(id)
    }
    // 配合目前桌面的單一語系與 Configuration.locale。不同來源的等值語系共用清單。
    pub(super) fn single_locale(&mut self, locale: u32) -> Result<u32> {
        let tag = if locale == 0 {
            String::new()
        } else {
            let item = self.obj(locale)?;
            ensure!(item.ty == LOCALE, "語系物件型別不符");
            language_tag(&item.text)
        };
        let cache = Member::new(LIST, &tag, LIST);
        if let Some(&id) = self.statics.get(&cache) {
            return Ok(id as u32);
        }
        let id = self.named(LIST, &tag)?;
        if locale != 0 {
            self.obj_mut(id)?.items.push(locale);
        }
        self.statics.insert(cache, id.into());
        Ok(id)
    }
    // 與 Android 9 Configuration.hashCode 使用相同欄位及順序，
    // 語系由本工作階段的 LocaleList 提供，不能使用物件編號。
    pub(super) fn configuration_hash(&mut self, id: u32) -> Result<u32> {
        let list = self.locale_call(
            &Member::new(TY, "getLocales", "()Landroid/os/LocaleList;"),
            &[id],
        )?;
        let locale_hash = services::string_hash(&self.obj(list)?.text);
        let fields = &self.obj(id)?.fields;
        let mut result = 17u32;
        for field in [
            "fontScale",
            "mcc",
            "mnc",
            "locale",
            "touchscreen",
            "keyboard",
            "keyboardHidden",
            "hardKeyboardHidden",
            "navigation",
            "navigationHidden",
            "orientation",
            "screenLayout",
            "colorMode",
            "uiMode",
            "screenWidthDp",
            "screenHeightDp",
            "smallestScreenWidthDp",
            "densityDpi",
            "assetsSeq",
        ] {
            let get = |sig| {
                fields
                    .get(&Member::new(TY, field, sig))
                    .copied()
                    .unwrap_or(0) as u32
            };
            let value = match field {
                "locale" => locale_hash,
                "fontScale" => {
                    let v = get("F");
                    if f32::from_bits(v).is_nan() {
                        0x7fc00000
                    } else {
                        v
                    }
                }
                _ => get("I"),
            };
            result = result.wrapping_mul(31).wrapping_add(value)
        }
        Ok(result)
    }
    pub(super) fn locale_call(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = args.first().copied().unwrap_or(0);
        let arg = || args.get(1).copied().context("缺少語系參數");
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str()) {
            (
                "Landroid/text/TextUtils;",
                "getLayoutDirectionFromLocale",
                "(Ljava/util/Locale;)I",
            ) => Ok(if id == 0 {
                0
            } else {
                locale_direction(&self.obj(id)?.text)
            }),
            (TY, "setLocale" | "setLayoutDirection", "(Ljava/util/Locale;)V") => {
                let locale = arg()?;
                let rtl = if locale == 0 {
                    0
                } else {
                    locale_direction(&self.obj(locale)?.text)
                };
                let fields = &mut self.obj_mut(id)?.fields;
                let layout = Member::new(TY, "screenLayout", "I");
                let current = fields.get(&layout).copied().unwrap_or(0);
                fields.insert(layout, (current & !0xc0) | (0x40 << rtl));
                if m.name == "setLocale" {
                    fields.insert(Member::new(TY, "locale", LOCALE), locale.into());
                }
                Ok(0)
            }
            (TY, "getLocales", "()Landroid/os/LocaleList;") => {
                let locale = self
                    .obj(id)?
                    .fields
                    .get(&Member::new(TY, "locale", LOCALE))
                    .copied()
                    .unwrap_or(0);
                self.single_locale(locale as u32)
            }
            (
                LOCALE,
                "<init>",
                "(Ljava/lang/String;)V"
                | "(Ljava/lang/String;Ljava/lang/String;)V"
                | "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
            ) => {
                let language = arg()?;
                let region = args.get(2).copied();
                let variant = args.get(3).copied();
                if language == 0 || region == Some(0) || variant == Some(0) {
                    return self.exception("Ljava/lang/NullPointerException;", "語系欄位不可為空");
                }
                let language = self.obj(language)?.text.to_ascii_lowercase();
                let mut locale = match language.as_str() {
                    "he" => "iw".to_string(),
                    "id" => "in".to_string(),
                    "yi" => "ji".to_string(),
                    _ => language,
                };
                if let Some(country) = region
                    && !self.obj(country)?.text.is_empty()
                {
                    locale.push('_');
                    locale.push_str(&self.obj(country)?.text.to_ascii_uppercase());
                }
                if let Some(var) = variant
                    && !self.obj(var)?.text.is_empty()
                {
                    if region.is_none_or(|r| self.obj(r).is_ok_and(|o| o.text.is_empty())) {
                        locale.push('_')
                    }
                    locale.push('_');
                    locale.push_str(&self.obj(var)?.text);
                    // Java Locale 對舊版日曆、泰文數字的相容延伸。
                    match locale.as_str() {
                        "ja_JP_JP" => locale.push_str("_#u-ca-japanese"),
                        "th_TH_TH" => locale.push_str("_#u-nu-thai"),
                        _ => (),
                    }
                }
                self.charge(locale.len())?;
                self.obj_mut(id)?.text = locale;
                Ok(0)
            }
            (LOCALE, "forLanguageTag", "(Ljava/lang/String;)Ljava/util/Locale;") => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少語系代碼");
                }
                let mut fields = self.obj(id)?.text.split('-');
                let language = fields.next().unwrap_or_default();
                if !(2..=8).contains(&language.len())
                    || !language.bytes().all(|b| b.is_ascii_alphabetic())
                {
                    return self.named(LOCALE, "");
                }
                let language = language.to_ascii_lowercase();
                let mut tag = match language.as_str() {
                    "und" => String::new(),
                    "he" => "iw".into(),
                    "id" => "in".into(),
                    "yi" => "ji".into(),
                    _ => language,
                };
                let mut region = fields.next();
                let mut script = String::new();
                if let Some(code) = region
                    && code.len() == 4
                    && code.bytes().all(|b| b.is_ascii_alphabetic())
                {
                    script = code.to_ascii_lowercase();
                    script[..1].make_ascii_uppercase();
                    region = fields.next();
                }
                if let Some(code) = region {
                    ensure!(
                        fields.next().is_none()
                            && (code.len() == 2 && code.bytes().all(|b| b.is_ascii_alphabetic())
                                || code.len() == 3 && code.bytes().all(|b| b.is_ascii_digit())),
                        "尚未支援包含變體或延伸欄位的語系"
                    );
                    tag.push('_');
                    tag.push_str(&code.to_ascii_uppercase());
                }
                if !script.is_empty() {
                    if region.is_none() {
                        tag.push('_');
                    }
                    tag.push_str("_#");
                    tag.push_str(&script);
                }
                self.named(LOCALE, &tag)
            }
            (LOCALE, "getISOLanguages" | "getISOCountries", "()[Ljava/lang/String;") => {
                let region = m.name == "getISOCountries";
                let codes = iso_codes()
                    .filter(|(k, _)| k.as_bytes()[0].is_ascii_uppercase() == region)
                    .map(|(k, _)| k)
                    .collect::<Vec<_>>();
                let arr = self.array("[Ljava/lang/String;", codes.len())?;
                for (i, k) in codes.into_iter().enumerate() {
                    let item = self.intern(k, None)?;
                    self.obj_mut(arr)?.items[i] = item;
                }
                Ok(arr)
            }
            (LOCALE, "getDefault", "()Ljava/util/Locale;") => self.default_locale(),
            (LIST, "getDefault" | "getAdjustedDefault", "()Landroid/os/LocaleList;") => {
                let locale = self.default_locale()?;
                self.single_locale(locale)
            }
            (LIST, "getEmptyLocaleList", "()Landroid/os/LocaleList;") => self.single_locale(0),
            (LIST, "<init>", "([Ljava/util/Locale;)V") => {
                let array = arg()?;
                if array == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "Locale[]");
                }
                let mut seen = std::collections::HashSet::new();
                let mut items = Vec::new();
                let mut tags = String::new();
                for &item in &self.obj(array)?.items {
                    if item == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "Locale");
                    }
                    let locale = self.obj(item)?;
                    ensure!(locale.ty == LOCALE, "語系物件型別不符");
                    if !seen.insert(locale.text.as_str()) {
                        continue;
                    }
                    if !tags.is_empty() {
                        tags.push(',');
                    }
                    tags.push_str(&language_tag(&locale.text));
                    ensure!(tags.len() <= 65536, "語系清單過長");
                    items.push(item);
                }
                self.charge(tags.len() + 4 * items.len())?;
                let list = self.obj_mut(id)?;
                list.items = items;
                list.text = tags;
                Ok(0)
            }
            (LIST, "get", "(I)Ljava/util/Locale;") => Ok(self
                .obj(id)?
                .items
                .get(arg()? as usize)
                .copied()
                .unwrap_or(0)),
            (LIST, "indexOf", "(Ljava/util/Locale;)I") => {
                let x = arg()?;
                Ok(self
                    .obj(id)?
                    .items
                    .iter()
                    .position(|&i| self.equal(i, x))
                    .map_or(u32::MAX, |n| n as u32))
            }
            (LIST, "size", "()I") => Ok(self.obj(id)?.items.len() as u32),
            (LIST, "isEmpty", "()Z") => Ok(self.obj(id)?.items.is_empty().into()),
            (LIST, "toLanguageTags", "()Ljava/lang/String;")
            | (LOCALE, "toString", "()Ljava/lang/String;") => {
                self.string(&self.obj(id)?.text.clone())
            }
            (LIST, "toString", "()Ljava/lang/String;") => {
                let items = self
                    .obj(id)?
                    .items
                    .iter()
                    .map(|&i| Ok(self.obj(i)?.text.as_str()))
                    .collect::<Result<Vec<_>>>()?;
                self.string(&format!("[{}]", items.join(",")))
            }
            (LOCALE, name, "()Ljava/lang/String;") => {
                let tag = &self.obj(id)?.text;
                let (language, country, script, variant, _) = parts(tag);
                let value = match name {
                    "getISO3Language" | "getISO3Country" => {
                        let code = if name == "getISO3Country" {
                            country
                        } else {
                            language
                        };
                        if code.is_empty() || name == "getISO3Language" && code.len() == 3 {
                            code.to_owned()
                        } else if let Some((_, three)) = iso_codes().find(|(two, _)| *two == code) {
                            three.to_owned()
                        } else {
                            return self.exception(
                                "Ljava/util/MissingResourceException;",
                                "語系缺少 ISO 三碼",
                            );
                        }
                    }
                    "getLanguage" => language.to_owned(),
                    "getCountry" => country.to_owned(),
                    "getScript" => script.to_owned(),
                    "getVariant" => variant.to_owned(),
                    "toLanguageTag" => language_tag(tag),
                    _ => bail!("尚未支援此語系字串"),
                };
                self.string(&value)
            }
            (_, "equals", "(Ljava/lang/Object;)Z") => Ok(self.equal(id, arg()?).into()),
            (_, "hashCode", "()I") => Ok(self
                .obj(id)?
                .text
                .encode_utf16()
                .fold(0u32, |h, c| h.wrapping_mul(31).wrapping_add(c.into()))),
            _ => bail!("尚未支援此語系操作"),
        }
    }
}

// 範圍單位是 UTF-16。隔離區段中的字元不決定外層段落方向。
pub(super) fn direction(mode: &str, units: impl Iterator<Item = u16>) -> Result<bool> {
    use unicode_bidi::{BidiClass, bidi_class};
    match mode {
        "LTR" => return Ok(false),
        "RTL" => return Ok(true),
        "FIRSTSTRONG_RTL" | "FIRSTSTRONG_LTR" | "ANYRTL_LTR" => {}
        _ => bail!("未知的文字方向規則"),
    }
    let mut depth = 0usize;
    for c in char::decode_utf16(units).flatten() {
        match bidi_class(c) {
            BidiClass::LRI | BidiClass::RLI | BidiClass::FSI => depth += 1,
            BidiClass::PDI => depth = depth.saturating_sub(1),
            BidiClass::L if depth == 0 && mode != "ANYRTL_LTR" => return Ok(false),
            BidiClass::R | BidiClass::AL if depth == 0 => return Ok(true),
            _ => {}
        }
    }
    Ok(mode == "FIRSTSTRONG_RTL")
}

impl App {
    pub(super) fn text_direction(
        &mut self,
        this: u32,
        text: u32,
        start: u32,
        count: u32,
        array: bool,
    ) -> Result<u32> {
        if text == 0 {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "缺少方向判斷所需的文字",
            );
        }
        let (start, count) = (start as usize, count as usize);
        let obj = self.obj(text)?;
        let mode = &self.obj(this)?.text;
        let len = if array {
            ensure!(obj.ty == "[C", "文字方向判斷需要字元陣列");
            obj.items.len()
        } else {
            obj.text.encode_utf16().count()
        };
        if start > len || count > len - start {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "文字方向判斷範圍越界",
            );
        }
        let rtl = if mode == "LOCALE" {
            locale_direction(&self.locale.java) != 0
        } else if array {
            direction(
                mode,
                obj.items[start..start + count].iter().map(|v| *v as u16),
            )?
        } else {
            direction(mode, obj.text.encode_utf16().skip(start).take(count))?
        };
        Ok(rtl.into())
    }
}
#[cfg(test)]
#[test]
fn direction_of_runs() -> Result<()> {
    let check = |mode, s: &str| direction(mode, s.encode_utf16());
    assert!(!check("FIRSTSTRONG_RTL", "123 中文 אב")?);
    assert!(check("FIRSTSTRONG_LTR", "123 العربية")?);
    assert!(check("FIRSTSTRONG_RTL", "123")?);
    assert!(!check("FIRSTSTRONG_LTR", "123")?);
    assert!(check("ANYRTL_LTR", "a \u{1e900}")?);
    assert!(!check(
        "ANYRTL_LTR",
        "a\u{2066}א\u{2068}ب\u{2069}\u{2069}z"
    )?);
    assert!(check("FIRSTSTRONG_LTR", "\u{2067}a\u{2069}א")?);
    assert!(check("RTL", "abc")?);
    assert!(!check("LTR", "א")?);
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_session_locale() -> Result<()> {
    let mut a = compatibility_tests::fixture()?;
    let options = [
        "--portrait".into(),
        "--locale".into(),
        "ZH-tw".into(),
        "--next-frame".into(),
    ];
    let (_, locale, rest) = display_options(&options)?;
    assert_eq!(rest[0], "--next-frame");
    a.locale = locale;
    let id = a.default_locale()?;
    assert_eq!(a.obj(id)?.text, "zh_TW");
    assert_eq!(a.default_locale()?, id);
    assert_eq!(language_tag(&a.obj(id)?.text), "zh-TW");
    for (key, value) in [("user.language", "zh"), ("user.country", "TW")] {
        let name = a.string(key)?;
        let tag = a.api(
            &Member::new(
                "Ljava/lang/System;",
                "getProperty",
                "(Ljava/lang/String;)Ljava/lang/String;",
            ),
            &[name],
        )?;
        assert_eq!(a.obj(tag)?.text, value);
    }
    assert!(display_options(&["--locale".into()]).is_err());
    assert!(Locale::parse("zh--TW").is_err());
    assert_eq!(Locale::default().java, "en_US");
    Ok(())
}
