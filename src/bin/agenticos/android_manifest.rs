//! 依 Android ResourceTypes.h 讀取二進位 XML 的套件資訊，不解析資源參照。
//! 清單與畫面共用同一個有界的二進位 XML 走訪器。
use serde_json::{Value, json};

fn word(data: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_le_bytes(data.get(at..at + 2)?.try_into().ok()?))
}
fn number(data: &[u8], at: usize) -> Option<usize> {
    Some(u32::from_le_bytes(data.get(at..at + 4)?.try_into().ok()?) as usize)
}
fn length(data: &mut &[u8], utf8: bool) -> Option<usize> {
    let mut unit = || {
        let n = if utf8 {
            *data.first()? as usize
        } else {
            word(data, 0)? as usize
        };
        *data = data.get(if utf8 { 1 } else { 2 }..)?;
        Some(n)
    };
    let bits = if utf8 { 8 } else { 16 };
    let flag = 1 << (bits - 1);
    let n = unit()?;
    Some(if n & flag == 0 {
        n
    } else {
        ((n - flag) << bits) | unit()?
    })
}
pub(super) fn string(pool: &[u8], index: usize) -> Option<String> {
    bounded_string(pool, index, 512)
}
pub(super) fn resource_string(pool: &[u8], index: usize) -> Option<String> {
    bounded_string(pool, index, 16384)
}
fn bounded_string(pool: &[u8], index: usize, limit: usize) -> Option<String> {
    let header = word(pool, 2)? as usize;
    let count = number(pool, 8)?;
    let start = number(pool, 20)?;
    if header < 28
        || index >= count
        || count > pool.len() / 4
        || start < header + count * 4
        || start >= pool.len()
    {
        return None;
    }
    let offset = number(pool, header + index * 4)?;
    let mut data = pool.get(start.checked_add(offset)?..)?;
    let utf8 = number(pool, 16)? & 0x100 != 0;
    let n = length(&mut data, utf8)?;
    if n > limit {
        return None;
    }
    if utf8 {
        let bytes = length(&mut data, true)?;
        if bytes > limit * 3 || *data.get(bytes)? != 0 {
            return None;
        }
        let text = std::str::from_utf8(data.get(..bytes)?).ok()?;
        (text.encode_utf16().count() == n).then(|| text.to_owned())
    } else {
        if word(data, n * 2)? != 0 {
            return None;
        }
        let units = data
            .get(..n * 2)?
            .chunks_exact(2)
            .map(|b| u16::from_le_bytes([b[0], b[1]]))
            .collect::<Vec<_>>();
        String::from_utf16(&units).ok()
    }
}

#[derive(Default, Clone)]
pub(super) struct Attr {
    pub kind: u8,
    pub data: u32,
    pub text: Option<String>,
}

#[derive(Default)]
pub(super) struct Tag {
    pub depth: usize,
    pub attributes: Option<Cursor>,
    pub name: String,
    pub attrs: std::collections::HashMap<String, Attr>,
    pub by_id: std::collections::HashMap<u32, Attr>,
}
impl Tag {
    pub fn text(&self, key: &str) -> Option<&str> {
        self.attrs.get(key)?.text.as_deref()
    }
    pub fn data(&self, key: &str) -> Option<u32> {
        Some(self.attrs.get(key)?.data)
    }
}

pub(super) fn walk(xml: &[u8], visit: impl FnMut(Tag) -> Option<()>) -> Option<()> {
    walk_xml(xml, false, visit)
}
pub(super) fn walk_layout(xml: &[u8], visit: impl FnMut(Tag) -> Option<()>) -> Option<()> {
    walk_xml(xml, true, visit)
}
// 保存目前節點的偏移量。呼叫端持有原始 XML，同一份資料不需複製成節點樹。
pub(super) const DOCUMENT: u32 = 0;
pub(super) const DONE: u32 = 1;
pub(super) const START: u32 = 2;
pub(super) const END: u32 = 3;
pub(super) const TEXT: u32 = 4;
const NONE: usize = u32::MAX as usize;

#[derive(Clone, Default)]
pub(super) struct Cursor {
    pos: usize,
    pool: std::ops::Range<usize>,
    ids: std::ops::Range<usize>,
    stack: Vec<(usize, usize)>,
    left: usize,
    start: usize,
    stride: usize,
    ns: usize,
    name: usize,
    pub count: usize,
    pub event: u32,
    pub depth: usize,
    pub line: u32,
}

pub(super) struct Attribute<'a> {
    pool: &'a [u8],
    ns: usize,
    key: usize,
    raw: usize,
    pub id: u32,
    pub kind: u8,
    pub data: u32,
}
fn namespace(pool: &[u8], index: usize) -> Option<String> {
    if index == NONE {
        Some(String::new())
    } else {
        string(pool, index)
    }
}
impl Attribute<'_> {
    pub fn name(&self) -> Option<String> {
        string(self.pool, self.key)
    }
    pub fn namespace(&self) -> Option<String> {
        namespace(self.pool, self.ns)
    }
    pub fn raw(&self) -> Option<String> {
        resource_string(self.pool, self.raw)
    }
    pub fn value(&self, long: bool) -> Option<Attr> {
        let text = if self.kind != 3 {
            None
        } else if long {
            Some(resource_string(self.pool, self.data as usize)?)
        } else {
            string(self.pool, self.data as usize)
        };
        Some(Attr {
            kind: self.kind,
            data: self.data,
            text,
        })
    }
}
impl Cursor {
    pub fn new(bytes: &[u8]) -> Option<Self> {
        if bytes.get(..4)? != [3, 0, 8, 0] || number(bytes, 4)? != bytes.len() {
            return None;
        }
        Some(Self {
            pos: 8,
            left: 131072,
            event: DOCUMENT,
            ..Self::default()
        })
    }
    pub fn name(&self, bytes: &[u8]) -> Option<String> {
        if !matches!(self.event, START | END) {
            return None;
        }
        string(bytes.get(self.pool.clone())?, self.name)
    }
    pub fn namespace(&self, bytes: &[u8]) -> Option<String> {
        if !matches!(self.event, START | END) {
            return Some(String::new());
        }
        namespace(bytes.get(self.pool.clone())?, self.ns)
    }
    pub fn text(&self, bytes: &[u8]) -> Option<String> {
        if self.event != TEXT {
            return None;
        }
        resource_string(bytes.get(self.pool.clone())?, self.name)
    }
    pub fn attribute<'a>(&self, bytes: &'a [u8], index: usize) -> Option<Attribute<'a>> {
        if index >= self.count {
            return None;
        }
        let start = self.start.checked_add(index.checked_mul(self.stride)?)?;
        let a = bytes.get(start..start.checked_add(20)?)?;
        let key = number(a, 4)?;
        let id = number(bytes.get(self.ids.clone())?, key.checked_mul(4)?).unwrap_or(0) as u32;
        Some(Attribute {
            pool: bytes.get(self.pool.clone())?,
            ns: number(a, 0)?,
            key,
            raw: number(a, 8)?,
            id,
            kind: a[15],
            data: number(a, 16)? as u32,
        })
    }
    pub fn advance(&mut self, bytes: &[u8]) -> Option<u32> {
        self.count = 0;
        if self.event == DONE || (self.event == END && self.stack.is_empty()) {
            self.depth = 0;
            self.event = DONE;
            return Some(DONE);
        }
        loop {
            let pos = self.pos;
            let rest = bytes.get(pos..)?;
            let header = word(rest, 2)? as usize;
            let size = number(rest, 4)?;
            if header < 8 || size < header {
                return None;
            }
            let chunk = rest.get(..size)?;
            self.pos = pos.checked_add(size)?;
            let kind = word(chunk, 0)?;
            match kind {
                1 if self.stack.is_empty() && self.pool.is_empty() => self.pool = pos..self.pos,
                0x180 if self.stack.is_empty() && self.ids.is_empty() => {
                    if (size - header) % 4 != 0 {
                        return None;
                    }
                    self.ids = pos + header..self.pos;
                }
                0x102..=0x104 => {
                    if header < 16 || self.pool.is_empty() {
                        return None;
                    }
                    let ext = chunk.get(header..)?;
                    self.line = number(chunk, 8)? as u32;
                    self.left = self.left.checked_sub(1)?;
                    if kind == 0x104 {
                        if self.stack.is_empty() || ext.len() < 12 {
                            return None;
                        }
                        self.name = number(ext, 0)?;
                        self.depth = self.stack.len();
                        self.event = TEXT;
                        return Some(TEXT);
                    }
                    self.ns = number(ext, 0)?;
                    self.name = number(ext, 4)?;
                    if kind == 0x103 {
                        self.depth = self.stack.len();
                        if self.stack.pop()? != (self.ns, self.name) {
                            return None;
                        }
                        self.event = END;
                        return Some(END);
                    }
                    let start = word(ext, 8)? as usize;
                    let stride = word(ext, 10)? as usize;
                    let count = word(ext, 12)? as usize;
                    if start < 20 || stride < 20 || self.stack.len() >= 128 || count > 512 {
                        return None;
                    }
                    ext.get(start..)?.get(..stride.checked_mul(count)?)?;
                    self.left = self.left.checked_sub(count)?;
                    self.stack.push((self.ns, self.name));
                    self.depth = self.stack.len();
                    self.start = pos + header + start;
                    self.stride = stride;
                    self.count = count;
                    self.event = START;
                    return Some(START);
                }
                _ => (),
            }
        }
    }
}

fn walk_xml(xml: &[u8], indexed: bool, mut visit: impl FnMut(Tag) -> Option<()>) -> Option<()> {
    let mut cursor = Cursor::new(xml)?;
    loop {
        match cursor.advance(xml)? {
            DONE => return Some(()),
            START => (),
            _ => continue,
        }
        let mut tag = Tag {
            depth: cursor.depth,
            attributes: indexed.then(|| {
                let mut position = cursor.clone();
                position.stack = Vec::new();
                position
            }),
            name: cursor.name(xml)?,
            ..Tag::default()
        };
        for index in 0..cursor.count {
            let a = cursor.attribute(xml, index)?;
            let key = a.name()?;
            if indexed && a.id != 0 {
                let v = a.value(false)?;
                cursor.left = cursor
                    .left
                    .checked_sub(v.text.as_ref().map_or(0, |s| s.len() / 16))?;
                tag.by_id.insert(a.id, v);
            }
            // 清單與版面只辨識 Android 名稱空間及少數規定為無前綴的屬性。
            if a.ns == NONE {
                if !matches!(
                    key.as_str(),
                    "package" | "split" | "layout" | "class" | "style"
                ) {
                    continue;
                }
            } else if matches!(key.as_str(), "package" | "split")
                || a.namespace().as_deref() != Some("http://schemas.android.com/apk/res/android")
            {
                continue;
            }
            let path = tag.name == "path" && key == "pathData";
            let v = a.value(path)?;
            if path {
                cursor.left = cursor
                    .left
                    .checked_sub(v.text.as_ref().map_or(0, |s| s.len() / 8))?;
            }
            tag.attrs.insert(key, v);
        }
        visit(tag)?;
    }
}
pub(super) fn metadata(xml: &[u8]) -> Option<Value> {
    let mut result = json!({});
    let (mut application, mut main, mut launcher) = (false, false, false);
    let mut activity = None;
    let mut activities = Vec::new();
    let mut permissions = std::collections::BTreeSet::new();
    let mut signatures = std::collections::BTreeSet::new();
    let mut libraries = std::collections::BTreeSet::new();
    let mut filter = false;
    let mut entry = None;
    let mut activity_theme = None;
    let label = |tag: &Tag| -> Option<Value> {
        let attr = tag.attrs.get("label")?;
        match attr.kind {
            1 => Some(json!(attr.data)),
            3 => attr.text.as_ref().map(|s| json!(s)),
            _ => None,
        }
    };
    walk(xml, |tag| {
        let enabled = !tag
            .attrs
            .get("enabled")
            .is_some_and(|a| a.kind == 18 && a.data == 0);
        match (tag.depth, tag.name.as_str()) {
            (1, "manifest") | (2, "uses-sdk") => {
                for (key, a) in tag.attrs {
                    let field = match (tag.depth, key.as_str()) {
                        (1, "package") => "package",
                        (1, "split") => "split",
                        (1, "versionName") => "version_name",
                        (1, "versionCode") => "version_code",
                        (2, "minSdkVersion") => "min_sdk",
                        (2, "targetSdkVersion") => "target_sdk",
                        _ => continue,
                    };
                    if let Some(s) = a.text {
                        if s.len() <= 256 && !s.chars().any(char::is_control) {
                            result[field] = json!(s)
                        }
                    } else if field != "package" && matches!(a.kind, 16 | 17) {
                        result[field] = json!(a.data)
                    }
                }
            }
            (1, _) => return None,
            (2, name) => {
                if matches!(
                    name,
                    "uses-permission" | "uses-permission-sdk-23" | "uses-permission-sdk-m"
                ) && tag.data("maxSdkVersion").is_none_or(|sdk| sdk >= 28)
                    && let Some(p) = tag.text("name")
                    && !p.is_empty()
                    && p.len() <= 256
                    && !p.chars().any(char::is_control)
                {
                    permissions.insert(p.to_owned());
                    if permissions.len() > 4096 {
                        return None;
                    }
                }
                // 僅承認目前套件命名空間中，明確宣告為 signature 的私有權限。
                if name == "permission"
                    && tag
                        .attrs
                        .get("protectionLevel")
                        .is_some_and(|a| matches!(a.kind, 16 | 17) && a.data == 2)
                    && let Some(p) = tag.text("name")
                    && p.len() <= 256
                    && !p.chars().any(char::is_control)
                    && !p.starts_with("android.")
                    && let Some(pkg) = result["package"].as_str()
                    && p.strip_prefix(pkg)
                        .is_some_and(|s| s.starts_with('.') && s.len() > 1)
                {
                    signatures.insert(p.to_owned());
                    if signatures.len() > 4096 {
                        return None;
                    }
                }
                if name == "application" && !enabled {
                    result["application_enabled"] = json!(false);
                }
                application = name == "application" && enabled;
                if application && let Some(icon) = tag.data("icon") {
                    result["application_icon"] = json!(icon);
                }
                if application && let Some(theme) = tag.data("theme") {
                    result["application_theme"] = json!(theme);
                    result["theme"] = json!(theme)
                }
                if application && let Some(s) = label(&tag) {
                    result["application_label"] = s;
                }
                if application && let Some(s) = tag.text("name") {
                    result["application"] = json!(s)
                }
            }
            (3, name) => {
                if application
                    && name == "uses-library"
                    && let Some(library) = tag.text("name")
                {
                    libraries.insert(library.to_owned());
                    if libraries.len() > 4096 {
                        return None;
                    }
                }
                activity_theme = tag.data("theme");
                if application
                    && enabled
                    && name == "activity"
                    && let Some(s) = tag.text("name")
                {
                    if activities.len() >= 4096 {
                        return None;
                    }
                    activities.push((
                        s.to_owned(),
                        activity_theme,
                        label(&tag),
                        tag.data("screenOrientation"),
                    ));
                }
                activity = if application && enabled {
                    match name {
                        "activity" => tag.text("name"),
                        "activity-alias" => tag.text("targetActivity"),
                        _ => None,
                    }
                    .map(str::to_owned)
                } else {
                    None
                };
            }
            (4, name) => {
                filter = name == "intent-filter";
                main = false;
                launcher = false;
            }
            (5, name) if filter && entry.is_none() => {
                main |= name == "action" && tag.text("name") == Some("android.intent.action.MAIN");
                launcher |= name == "category"
                    && tag.text("name") == Some("android.intent.category.LAUNCHER");
                if main && launcher {
                    if activity.is_some()
                        && let Some(theme) = activity_theme
                    {
                        result["theme"] = json!(theme)
                    }
                    entry = activity.clone()
                }
            }
            _ => (),
        }
        Some(())
    })?;
    let pkg = result["package"].as_str()?.to_owned();
    if let Some(s) = entry {
        result["launcher_activity"] = json!(s)
    }
    let normalize = |s: &str| -> Option<String> {
        let full = if s.starts_with('.') {
            format!("{pkg}{s}")
        } else if !s.contains('.') {
            format!("{pkg}.{s}")
        } else {
            s.to_owned()
        };
        if full.chars().any(char::is_control) || full.contains(['/', ';', '[']) {
            return None;
        }
        Some(full)
    };
    if !libraries.is_empty() {
        result["uses_libraries"] = json!(libraries);
    }
    signatures.retain(|p| permissions.contains(p));
    if !signatures.is_empty() {
        result["private_signature_permissions"] = json!(signatures);
    }
    if !permissions.is_empty() {
        result["requested_permissions"] = json!(permissions);
    }
    result["activities"] = json!(
        activities
            .iter()
            .filter_map(|(s, _, _, _)| normalize(s))
            .collect::<Vec<_>>()
    );
    for (class, theme, label, orientation) in activities {
        if let (Some(name), Some(value)) = (normalize(&class), orientation) {
            result["activity_orientations"][name] = json!(value as i32);
        }
        if let (Some(name), Some(value)) = (normalize(&class), label) {
            result["activity_labels"][name] = value;
        }
        if let (Some(name), Some(theme)) = (normalize(&class), theme) {
            result["activity_themes"][name] = json!(theme);
        }
    }
    for key in ["launcher_activity", "application"] {
        if let Some(s) = result[key].as_str() {
            result[key] = json!(normalize(s)?);
        }
    }
    Some(result)
}
