//! Uri 保留輸入原文。先區分各部分再解碼，路徑中的 %2F 不會產生新區段。
use super::*;
pub(super) fn encode(text: &str, allow: &str) -> String {
    use std::fmt::Write;
    let mut out = String::new();
    for c in text.chars() {
        if c.is_ascii_alphanumeric() || "_-!.~'()*".contains(c) || allow.contains(c) {
            out.push(c);
        } else {
            for b in c.encode_utf8(&mut [0; 4]).bytes() {
                write!(out, "%{b:02X}").unwrap();
            }
        }
    }
    out
}
fn decode(text: &str, plus: bool) -> String {
    let mut out = Vec::with_capacity(text.len());
    let mut bytes = text.bytes();
    while let Some(b) = bytes.next() {
        if b == b'%' {
            match (
                bytes.next().and_then(|v| (v as char).to_digit(16)),
                bytes.next().and_then(|v| (v as char).to_digit(16)),
            ) {
                (Some(a), Some(b)) => out.push((a * 16 + b) as u8),
                _ => out.extend_from_slice("�".as_bytes()),
            }
        } else {
            out.push(if plus && b == b'+' { b' ' } else { b });
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}
fn split(text: &str, delimiter: char) -> (&str, Option<&str>) {
    text.split_once(delimiter)
        .map_or((text, None), |(a, b)| (a, Some(b)))
}
#[derive(Debug)]
struct Parts<'a> {
    scheme: Option<&'a str>,
    specific: &'a str,
    authority: Option<&'a str>,
    user: Option<&'a str>,
    host: Option<&'a str>,
    port: Option<i32>,
    path: Option<&'a str>,
    query: Option<&'a str>,
    fragment: Option<&'a str>,
}
impl<'a> Parts<'a> {
    fn parse(text: &'a str) -> Self {
        let (base, fragment) = split(text, '#');
        let (scheme, specific) = base
            .split_once(':')
            .filter(|(s, _)| !s.contains(['/', '?']))
            .map_or((None, base), |(s, p)| (Some(s), p));
        let (prefix, query) = split(specific, '?');
        let (authority, path) = if let Some(rest) = prefix.strip_prefix("//") {
            let end = rest.find(['/', '\\']).unwrap_or(rest.len());
            (Some(&rest[..end]), Some(&rest[end..]))
        } else if scheme.is_none() || prefix.starts_with('/') {
            (None, Some(prefix))
        } else {
            (None, None)
        };
        let (mut host, mut user, mut port) = (None, None, None);
        if let Some(a) = authority {
            let h = if let Some((u, h)) = a.rsplit_once('@') {
                user = Some(u);
                h
            } else {
                a
            };
            host = Some(
                if let Some((name, value)) = h.rsplit_once(':')
                    && (!h.starts_with('[') || name.ends_with(']'))
                {
                    port = decode(value, false).parse().ok();
                    name
                } else {
                    h
                },
            );
        }
        Self {
            scheme,
            specific,
            authority,
            user,
            host,
            port,
            path,
            query,
            fragment,
        }
    }
}
// 顯式元件不經過篩選。隱式查詢在同一 intent-filter 內合併所有 data 標籤。
pub(super) struct QueryData {
    present: bool,
    pub(super) scheme: String,
    host: Option<String>,
    port: Option<i32>,
    path: Option<String>,
    specific: String,
    mime: Option<String>,
}
impl QueryData {
    pub(super) fn new(uri: Option<&str>, mime: Option<&str>) -> Self {
        let p = Parts::parse(uri.unwrap_or_default());
        Self {
            present: uri.is_some(),
            scheme: p.scheme.unwrap_or("").into(),
            host: p.host.map(|s| decode(s, false).to_ascii_lowercase()),
            port: p.port,
            path: p.path.map(|s| decode(s, false)),
            specific: decode(p.specific, false),
            mime: mime.map(str::to_owned),
        }
    }
}
#[derive(Default)]
pub(super) struct DataFilter {
    types: Vec<String>,
    schemes: Vec<String>,
    authorities: Vec<(String, Option<i32>)>,
    paths: Vec<PathSpec>,
    specific: Vec<PathSpec>,
    unresolved: bool,
}
pub(super) enum PathSpec {
    Exact(String),
    Prefix(String),
    Pattern(String),
}
impl PathSpec {
    pub(super) fn from_pattern(value: String, kind: u32) -> Result<Self> {
        Ok(match kind {
            0 => Self::Exact(value),
            1 => Self::Prefix(value),
            2 => Self::Pattern(value),
            _ => bail!("未支援此路徑樣式"),
        })
    }
    pub(super) fn matches(&self, s: &str) -> bool {
        match self {
            Self::Exact(value) => s == value,
            Self::Prefix(value) => s.starts_with(value),
            Self::Pattern(pattern) => {
                // Android 的簡單樣式只有「任意字元」、「重複前一字元」與跳脫。
                if pattern.len() > 4096 {
                    return false;
                }
                let mut expr = String::from(r"\A");
                let mut chars = pattern.chars().peekable();
                while let Some(c) = chars.next() {
                    if c == '.' {
                        expr.push('.')
                    } else {
                        let literal = if c == '\\' {
                            chars.next().unwrap_or(c)
                        } else {
                            c
                        };
                        expr.push_str(&regex::escape(&literal.to_string()));
                    }
                    if chars.next_if_eq(&'*').is_some() {
                        expr.push('*')
                    }
                }
                expr.push_str(r"\z");
                regex::RegexBuilder::new(&expr)
                    .size_limit(128 * 1024)
                    .build()
                    .is_ok_and(|re| re.is_match(s))
            }
        }
    }
}
impl DataFilter {
    pub(super) fn read(&mut self, tag: &xml::Tag) {
        for (key, attr) in &tag.attrs {
            if attr.text.is_none() && key != "port" {
                self.unresolved = true;
            }
        }
        if let Some(s) = tag.text("mimeType") {
            self.types.push(s.into());
        }
        if let Some(s) = tag.text("scheme") {
            self.schemes.push(s.into());
        }
        if let Some(s) = tag.text("host") {
            let port = tag
                .text("port")
                .and_then(|v| v.parse::<i32>().ok())
                .or_else(|| {
                    tag.attrs
                        .get("port")
                        .filter(|v| matches!(v.kind, 16 | 17))
                        .map(|v| v.data as i32)
                });
            if tag.attrs.contains_key("port") && port.is_none() {
                self.unresolved = true;
            }
            self.authorities.push((s.to_ascii_lowercase(), port));
        }
        for (prefix, values) in [("path", &mut self.paths), ("ssp", &mut self.specific)] {
            if let Some(s) = tag.text(prefix) {
                values.push(PathSpec::Exact(s.into()));
            }
            if let Some(s) = tag.text(&format!("{prefix}Prefix")) {
                values.push(PathSpec::Prefix(s.into()));
            }
            if let Some(s) = tag.text(&format!("{prefix}Pattern")) {
                values.push(PathSpec::Pattern(s.into()));
            }
        }
        if tag.attrs.contains_key("pathAdvancedPattern") {
            self.unresolved = true;
        }
    }

    pub(super) fn matches(&self, q: &QueryData) -> bool {
        self.score(q) >= 0
    }
    pub(super) fn score(&self, q: &QueryData) -> i32 {
        let score = self.data_category(q);
        if score < 0 {
            return score;
        }
        if self.types.is_empty() {
            return if q.mime.is_none() { score + 0x8000 } else { -1 };
        }
        if let Some((kind, sub)) = q.mime.as_ref().and_then(|s| s.split_once('/'))
            && self.types.iter().any(|v| {
                v.split_once('/').is_some_and(|(a, b)| {
                    (a == "*" || kind == "*" || a == kind) && (b == "*" || sub == "*" || b == sub)
                })
            })
        {
            return 0x608000;
        }
        -1
    }
    pub(super) fn mime(&mut self, value: String) {
        self.types.push(value)
    }
    pub(super) fn scheme(&mut self, value: String) {
        self.schemes.push(value)
    }
    pub(super) fn authority(&mut self, value: &str, port: i32) {
        self.authorities
            .push((value.to_ascii_lowercase(), (port >= 0).then_some(port)))
    }
    pub(super) fn add_pattern(&mut self, item: PathSpec, specific: bool) {
        if specific {
            self.specific.push(item)
        } else {
            self.paths.push(item)
        }
    }
    fn data_category(&self, q: &QueryData) -> i32 {
        if self.unresolved {
            return -2;
        }
        if self.schemes.is_empty() {
            if self.types.is_empty() {
                return if !q.present && q.mime.is_none() {
                    0x100000
                } else {
                    -2
                };
            }
            return if matches!(q.scheme.as_str(), "" | "content" | "file") {
                0x100000
            } else {
                -2
            };
        }
        if !self.schemes.contains(&q.scheme) {
            return -2;
        }
        if self.specific.iter().any(|s| s.matches(&q.specific)) {
            return 0x580000;
        }
        if self.authorities.is_empty() {
            return if self.specific.is_empty() {
                0x200000
            } else {
                -2
            };
        }
        let Some(host) = &q.host else { return -2 };
        let Some((_, port)) = self.authorities.iter().find(|(v, p)| {
            (p.is_none() || *p == q.port)
                && v.strip_prefix('*')
                    .map_or(host == v, |suffix| host.ends_with(suffix))
        }) else {
            return -2;
        };
        if self.paths.is_empty() {
            return if port.is_some() { 0x400000 } else { 0x300000 };
        }
        if q.path
            .as_ref()
            .is_some_and(|s| self.paths.iter().any(|p| p.matches(s)))
        {
            0x500000
        } else {
            -2
        }
    }
}

// 內容通知以解碼後的路徑區段配對，保留編碼斜線，忽略查詢及片段。
pub(super) fn content_path(value: &str) -> Option<Vec<String>> {
    let parts = Parts::parse(value);
    let authority = parts.authority?;
    if parts.scheme != Some("content") || authority.is_empty() {
        return None;
    }
    let mut out = vec![decode(authority, false)];
    for segment in parts.path?.split('/').filter(|s| !s.is_empty()) {
        if out.len() > 256 {
            return None;
        }
        out.push(decode(segment, false))
    }
    Some(out)
}
pub(super) const BUILDER: &str = "Landroid/net/Uri$Builder;";
const SCHEME: usize = 0;
const AUTH: usize = 1;
const PATH: usize = 2;
const QUERY: usize = 3;
const FRAGMENT: usize = 4;
const OPAQUE: usize = 5;
impl App {
    fn init_uri_builder(&mut self, id: u32, values: [Option<&str>; 6]) -> Result<()> {
        self.charge(24)?;
        let mut parts = vec![0; 6];
        for (slot, part) in parts.iter_mut().zip(values) {
            if let Some(text) = part {
                *slot = self.string(text)?;
            }
        }
        self.obj_mut(id)?.items = parts;
        Ok(())
    }
    fn assemble_uri(&mut self, id: u32) -> Result<String> {
        let parts = &self.obj(id)?.items;
        ensure!(parts.len() == 6, "URI 建構子未初始化");
        let mut out = String::new();
        if parts[SCHEME] != 0 {
            out.push_str(&self.obj(parts[SCHEME])?.text);
            out.push(':');
        }
        if parts[OPAQUE] != 0 {
            if parts[SCHEME] == 0 {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "非階層 URI 需要協定",
                );
            }
            out.push_str(&self.obj(parts[OPAQUE])?.text);
        } else {
            if parts[AUTH] != 0 {
                out.push_str("//");
                out.push_str(&self.obj(parts[AUTH])?.text);
            }
            if parts[PATH] != 0 {
                let path = &self.obj(parts[PATH])?.text;
                if !path.is_empty()
                    && !path.starts_with('/')
                    && (parts[AUTH] != 0 || parts[SCHEME] != 0)
                {
                    out.push('/');
                }
                out.push_str(path);
            }
            if parts[QUERY] != 0 {
                out.push('?');
                out.push_str(&self.obj(parts[QUERY])?.text);
            }
        }
        if parts[FRAGMENT] != 0 {
            out.push('#');
            out.push_str(&self.obj(parts[FRAGMENT])?.text);
        }
        Ok(out)
    }
    pub(super) fn uri_builder(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        let id = *args.first().context("缺少 URI 建構器")?;
        if (op, sig) == ("<init>", "()V") {
            self.init_uri_builder(id, [None; 6])?;
            return Ok(0);
        }
        let parts = &self.obj(id)?.items;
        ensure!(parts.len() == 6, "URI 建構子未初始化");
        let text = |key: u32| -> Result<&str> {
            if key == 0 {
                Ok("null")
            } else {
                Ok(&self.obj(key)?.text)
            }
        };
        let (part, value) = match (op, sig, args) {
            ("build", "()Landroid/net/Uri;", [_]) => {
                let out = self.assemble_uri(id)?;
                return self.named(settings::URI, &out);
            }
            ("toString", "()Ljava/lang/String;", [_]) => {
                let out = self.assemble_uri(id)?;
                return self.string(&out);
            }
            ("clearQuery", "()Landroid/net/Uri$Builder;", [_]) => (QUERY, 0),
            (
                "appendQueryParameter",
                "(Ljava/lang/String;Ljava/lang/String;)Landroid/net/Uri$Builder;",
                [_, k, v],
            ) => {
                let mut query = if parts[QUERY] == 0 {
                    String::new()
                } else {
                    text(parts[QUERY])?.to_owned()
                };
                if !query.is_empty() {
                    query.push('&');
                }
                query.push_str(&encode(text(*k)?, ""));
                query.push('=');
                query.push_str(&encode(text(*v)?, ""));
                (QUERY, self.string(&query)?)
            }
            (
                "appendPath" | "appendEncodedPath",
                "(Ljava/lang/String;)Landroid/net/Uri$Builder;",
                [_, segment],
            ) => {
                let mut path = if parts[PATH] == 0 {
                    String::new()
                } else {
                    text(parts[PATH])?.to_owned()
                };
                if !path.ends_with('/') {
                    path.push('/');
                }
                let s = text(*segment)?;
                if op == "appendPath" {
                    path.push_str(&encode(s, ""));
                } else {
                    path.push_str(s);
                }
                (PATH, self.string(&path)?)
            }
            (_, "(Ljava/lang/String;)Landroid/net/Uri$Builder;", [_, value]) => {
                let slot = match op {
                    "scheme" => SCHEME,
                    "authority" | "encodedAuthority" => AUTH,
                    "path" | "encodedPath" => PATH,
                    "query" | "encodedQuery" => QUERY,
                    "fragment" | "encodedFragment" => FRAGMENT,
                    "opaquePart" | "encodedOpaquePart" => OPAQUE,
                    _ => bail!("未支援此 URI 組件"),
                };
                let arg = if *value == 0 || slot == SCHEME || op.starts_with("encoded") {
                    *value
                } else {
                    self.string(&encode(text(*value)?, if slot == PATH { "/" } else { "" }))?
                };
                (slot, arg)
            }
            _ => bail!("未支援此 URI 建構操作"),
        };
        let parts = &mut self.obj_mut(id)?.items;
        if matches!(part, AUTH | PATH | QUERY) {
            parts[OPAQUE] = 0;
        }
        parts[part] = value;
        Ok(id)
    }
    // UriMatcher 每一層依登記順序採第一個相符分支，井號只接受 ASCII 數字。
    pub(super) fn uri_matcher(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        const TYPE: &str = "Landroid/content/UriMatcher;";
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("<init>", "(I)V", [id, code]) => {
                self.obj_mut(*id)?.id = *code;
                Ok(0)
            }
            ("addURI", "(Ljava/lang/String;Ljava/lang/String;I)V", [id, authority, path, code]) => {
                if (*code as i32) < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "比對代碼不可為負數");
                }
                if *authority == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少提供者名稱");
                }
                let name = self.text(*authority)?;
                let path = if *path == 0 {
                    None
                } else {
                    Some(self.text(*path)?)
                };
                let mut tokens = vec![name.as_str()];
                if let Some(s) = path.as_deref() {
                    let start = if s.len() > 1 {
                        s.strip_prefix('/').unwrap_or(s)
                    } else {
                        s
                    };
                    let trimmed = start.trim_end_matches('/');
                    if !trimmed.is_empty() || start.is_empty() {
                        tokens.extend(trimmed.split('/'));
                    }
                }
                ensure!(tokens.len() <= 1024, "URI 路徑過深");
                let mut node = *id;
                for token in tokens {
                    if let Some(&child) = self
                        .obj(node)?
                        .items
                        .iter()
                        .find(|&&v| self.objects[v as usize].text == token)
                    {
                        node = child;
                    } else {
                        self.charge(4)?;
                        let child = self.named(TYPE, token)?;
                        self.obj_mut(child)?.id = u32::MAX;
                        self.obj_mut(node)?.items.push(child);
                        node = child;
                    }
                }
                self.obj_mut(node)?.id = *code;
                Ok(0)
            }
            ("match", "(Landroid/net/Uri;)I", [id, value]) => {
                if *value == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 URI");
                }
                let parts = Parts::parse(&self.obj(*value)?.text);
                let mut node = *id;
                let path = parts
                    .path
                    .unwrap_or("")
                    .split('/')
                    .filter(|s| !s.is_empty());
                if parts.authority.is_none() {
                    return Ok(if path.count() == 0 {
                        self.obj(node)?.id
                    } else {
                        u32::MAX
                    });
                }
                for token in parts.authority.into_iter().chain(path) {
                    let value = decode(token, false);
                    let Some(&child) = self.obj(node)?.items.iter().find(|&&v| {
                        match self.objects[v as usize].text.as_str() {
                            "*" => true,
                            "#" => value.bytes().all(|v| v.is_ascii_digit()),
                            literal => literal == value,
                        }
                    }) else {
                        return Ok(u32::MAX);
                    };
                    node = child;
                }
                Ok(self.obj(node)?.id)
            }
            _ => bail!("不支援這個 URI 比對方法"),
        }
    }
    pub(super) fn uri_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        let id = *args.first().context("缺少 URI")?;
        if (op, sig)
            == (
                "fromParts",
                "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Landroid/net/Uri;",
            )
        {
            let [scheme, specific, fragment] = args else {
                bail!("URI 參數個數無效");
            };
            if *scheme == 0 || *specific == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少 URI 協定或內容");
            }
            let mut out = format!(
                "{}:{}",
                self.obj(*scheme)?.text,
                encode(&self.obj(*specific)?.text, "")
            );
            if *fragment != 0 && !self.obj(*fragment)?.text.is_empty() {
                out.push('#');
                out.push_str(&encode(&self.obj(*fragment)?.text, ""));
            }
            return self.named(settings::URI, &out);
        }
        if (op, sig)
            == (
                "withAppendedPath",
                "(Landroid/net/Uri;Ljava/lang/String;)Landroid/net/Uri;",
            )
        {
            if id == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少原始 URI");
            }
            let segment = *args.get(1).context("缺少 URI 路徑")?;
            let builder = self.uri_api(
                &Member::new(settings::URI, "buildUpon", "()Landroid/net/Uri$Builder;"),
                &[id],
            )?;
            self.uri_builder(
                &Member::new(
                    BUILDER,
                    "appendEncodedPath",
                    "(Ljava/lang/String;)Landroid/net/Uri$Builder;",
                ),
                &[builder, segment],
            )?;
            return self.uri_builder(
                &Member::new(BUILDER, "build", "()Landroid/net/Uri;"),
                &[builder],
            );
        }
        if (op, sig) == ("fromFile", "(Ljava/io/File;)Landroid/net/Uri;") {
            if id == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少檔案");
            }
            let path = self.file_api("getAbsolutePath", &[id])?;
            let out = format!("file://{}", encode(&self.obj(path)?.text, "/"));
            return self.named(settings::URI, &out);
        }
        if matches!(
            (op, sig),
            (
                "decode" | "encode",
                "(Ljava/lang/String;)Ljava/lang/String;"
            ) | (
                "encode",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"
            )
        ) {
            if id == 0 {
                return Ok(0);
            }
            let allow = match args.get(1) {
                None | Some(0) => "",
                Some(v) => &self.obj(*v)?.text,
            };
            let value = &self.obj(id)?.text;
            let out = if op == "decode" {
                decode(value, false)
            } else {
                encode(value, allow)
            };
            return self.string(&out);
        }
        let text = self.obj(id)?.text.clone();
        let p = Parts::parse(&text);
        let field = match (op, sig) {
            ("buildUpon", "()Landroid/net/Uri$Builder;") => {
                let builder = self.named(BUILDER, "")?;
                let opaque = p.path.is_none().then_some(p.specific);
                self.init_uri_builder(
                    builder,
                    [p.scheme, p.authority, p.path, p.query, p.fragment, opaque],
                )?;
                return Ok(builder);
            }
            ("hashCode", "()I") => {
                return Ok(text
                    .encode_utf16()
                    .fold(0u32, |v, c| v.wrapping_mul(31).wrapping_add(c.into())));
            }
            ("getPort", "()I") => return Ok(p.port.unwrap_or(-1) as u32),
            ("isHierarchical", "()Z") => return Ok(p.path.is_some().into()),
            ("isOpaque", "()Z") => return Ok(p.path.is_none().into()),
            ("isRelative", "()Z") => return Ok(p.scheme.is_none().into()),
            ("isAbsolute", "()Z") => return Ok(p.scheme.is_some().into()),
            ("normalizeScheme", "()Landroid/net/Uri;") => {
                let Some(scheme) = p.scheme else {
                    return Ok(id);
                };
                let lower = scheme.to_ascii_lowercase();
                if lower == scheme {
                    return Ok(id);
                }
                return self.named(settings::URI, &format!("{lower}{}", &text[scheme.len()..]));
            }
            ("getPathSegments", "()Ljava/util/List;")
            | ("getQueryParameterNames", "()Ljava/util/Set;")
            | ("getQueryParameters", "(Ljava/lang/String;)Ljava/util/List;") => {
                let set = op == "getQueryParameterNames";
                let mut values = Vec::new();
                if op == "getPathSegments" {
                    values.extend(
                        p.path
                            .unwrap_or("")
                            .split('/')
                            .filter(|s| !s.is_empty())
                            .map(|s| decode(s, false)),
                    );
                } else {
                    if p.path.is_none() {
                        return self.exception(
                            "Ljava/lang/UnsupportedOperationException;",
                            "不是階層式 URI",
                        );
                    }
                    let mut key = String::new();
                    if !set {
                        let raw = *args.get(1).context("缺少查詢鍵")?;
                        if raw == 0 {
                            return self.exception("Ljava/lang/NullPointerException;", "查詢鍵");
                        }
                        // Android 9 多值查詢以表單格式編碼鍵，解碼值時保留加號。
                        use std::fmt::Write;
                        for b in self.obj(raw)?.text.bytes() {
                            match b {
                                b' ' => key.push('+'),
                                _ if b.is_ascii_alphanumeric() || b".-*_".contains(&b) => {
                                    key.push(char::from(b))
                                }
                                _ => write!(key, "%{b:02X}")?,
                            }
                        }
                    }
                    let mut names = std::collections::HashSet::new();
                    if let Some(query) = p.query {
                        for item in query.split('&') {
                            let (k, v) = split(item, '=');
                            if set {
                                let name = decode(k, false);
                                if names.insert(name.clone()) {
                                    values.push(name)
                                }
                            } else if k == key {
                                values.push(decode(v.unwrap_or(""), false))
                            }
                        }
                    }
                }
                self.charge(values.len() * 4)?;
                let collection = self.named(
                    if set {
                        "Ljava/util/LinkedHashSet;"
                    } else {
                        "Ljava/util/ArrayList;"
                    },
                    "",
                )?;
                for v in values {
                    let item = self.string(&v)?;
                    self.obj_mut(collection)?.items.push(item)
                }
                let readonly = self.named(
                    if set {
                        "Ljava/util/Collections$UnmodifiableSet;"
                    } else {
                        "Ljava/util/Collections$UnmodifiableList;"
                    },
                    "",
                )?;
                self.obj_mut(readonly)?.listener = collection;
                return Ok(readonly);
            }
            ("getQueryParameter", "(Ljava/lang/String;)Ljava/lang/String;")
            | ("getBooleanQueryParameter", "(Ljava/lang/String;Z)Z") => {
                if p.path.is_none() {
                    return self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "URI 沒有階層結構",
                    );
                }
                let key = *args.get(1).context("缺少參數名稱")?;
                if key == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少參數名稱");
                }
                let key = encode(&self.obj(key)?.text, "");
                let value = p
                    .query
                    .and_then(|q| {
                        q.split('&')
                            .map(|pair| split(pair, '='))
                            .find(|(k, _)| *k == key)
                    })
                    .map(|(_, s)| decode(s.unwrap_or(""), true));
                if op == "getBooleanQueryParameter" {
                    return Ok(match value {
                        Some(v) => (v != "0" && !v.eq_ignore_ascii_case("false")).into(),
                        None => *args.get(2).context("缺少預設值")?,
                    });
                }
                return value.map_or(Ok(0), |v| self.string(&v));
            }
            ("getScheme", "()Ljava/lang/String;") => p.scheme,
            ("getEncodedSchemeSpecificPart" | "getSchemeSpecificPart", "()Ljava/lang/String;") => {
                Some(p.specific)
            }
            ("getEncodedUserInfo" | "getUserInfo", "()Ljava/lang/String;") => p.user,
            ("getHost", "()Ljava/lang/String;") => p.host,
            ("getEncodedAuthority" | "getAuthority", "()Ljava/lang/String;") => p.authority,
            ("getEncodedPath" | "getPath", "()Ljava/lang/String;") => p.path,
            ("getLastPathSegment", "()Ljava/lang/String;") => {
                p.path.and_then(|s| s.rsplit('/').find(|v| !v.is_empty()))
            }
            ("getEncodedQuery" | "getQuery", "()Ljava/lang/String;") => p.query,
            ("getEncodedFragment" | "getFragment", "()Ljava/lang/String;") => p.fragment,
            _ => bail!("尚未支援此 URI 操作"),
        };
        let Some(value) = field else {
            return Ok(0);
        };
        if op.starts_with("getEncoded") || op == "getScheme" {
            self.string(value)
        } else {
            self.string(&decode(value, false))
        }
    }
}

// java.net.URI 的原文與解碼內容分開處理。檔案 URI 永遠只交給工作階段的檔案表。
pub(super) const JAVA: &str = "Ljava/net/URI;";
pub(super) const URL: &str = "Ljava/net/URL;";
pub(super) fn private_file_uri(text: &str) -> Option<String> {
    let p = Parts::parse(text);
    if !p.scheme?.eq_ignore_ascii_case("file")
        || !p.authority.unwrap_or("").is_empty()
        || p.fragment.is_some()
        || p.query.is_some()
        || !p.path?.starts_with('/')
    {
        return None;
    }
    Some(decode(p.path?, false))
}
fn well_formed(text: &str) -> bool {
    let p = Parts::parse(text);
    if let Some(scheme) = p.scheme
        && (!scheme.starts_with(|c: char| c.is_ascii_alphabetic())
            || !scheme
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || b"+.-".contains(&c))
            || p.specific.is_empty())
    {
        return false;
    }
    if text
        .chars()
        .any(|c| c.is_control() || c.is_whitespace() || "<>\"{}|\\^\u{60}".contains(c))
        || p.fragment.is_some_and(|f| f.contains('#'))
    {
        return false;
    }
    let mut it = text.bytes();
    while let Some(c) = it.next() {
        if c == b'%'
            && !(it.next().is_some_and(|v| v.is_ascii_hexdigit())
                && it.next().is_some_and(|v| v.is_ascii_hexdigit()))
        {
            return false;
        }
    }
    true
}
impl App {
    pub(super) fn java_uri(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少 URI 參數")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let url = m.owner == URL;
        if url && self.obj(id)?.listener != 0 {
            return self.resource_url(id, name, sig);
        }
        if name == "<init>" || name == "create" {
            let arg = if name == "create" { args } else { tail };
            let err = if url {
                "Ljava/net/MalformedURLException;"
            } else if name == "create" {
                "Ljava/lang/IllegalArgumentException;"
            } else {
                "Ljava/net/URISyntaxException;"
            };
            let s = match arg {
                [0] => return self.exception("Ljava/lang/NullPointerException;", "缺少 URI"),
                [v] => self.obj(*v)?.text.clone(),
                [base, value] if url => {
                    let v = &self.obj(*value)?.text;
                    if *base == 0 {
                        v.clone()
                    } else {
                        let Ok(resolved) =
                            url::Url::parse(&self.obj(*base)?.text).and_then(|u| u.join(v))
                        else {
                            return self.exception(err, "無效的相對網址");
                        };
                        resolved.to_string()
                    }
                }
                [scheme, host, middle @ .., file]
                    if url
                        && matches!(
                            sig,
                            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V"
                                | "(Ljava/lang/String;Ljava/lang/String;ILjava/lang/String;)V"
                        ) =>
                {
                    let port = middle.first().copied().unwrap_or(u32::MAX) as i32;
                    if *scheme == 0 || port < -1 {
                        return self.exception(err, "通訊協定或連接埠無效");
                    }
                    if *file == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少 URL 路徑");
                    }
                    let mut address = self.obj(*scheme)?.text.to_ascii_lowercase();
                    address.push(':');
                    if *host != 0 {
                        let name = &self.obj(*host)?.text;
                        address.push_str("//");
                        if name.contains(':') && !name.starts_with('[') {
                            address.push('[');
                            address.push_str(name);
                            address.push(']');
                        } else {
                            address.push_str(name);
                        }
                        if port != -1 {
                            address.push_str(&format!(":{port}"));
                        }
                    }
                    address + &self.obj(*file)?.text
                }
                _ => bail!("尚未支援此 URI 建構子 {sig}"),
            };
            if s.len() > 65536
                || if url {
                    url::Url::parse(&s).is_err()
                } else {
                    !well_formed(&s)
                }
            {
                return self.exception(err, "無效的 URI 格式");
            }
            if name == "create" {
                return self.named(JAVA, &s);
            }
            self.charge(s.len())?;
            self.obj_mut(id)?.text = s;
            return Ok(0);
        }
        let text = self.obj(id)?.text.clone();
        let p = Parts::parse(&text);
        let value = match (name, sig) {
            ("isOpaque", "()Z") => return Ok(p.path.is_none().into()),
            ("isAbsolute", "()Z") => return Ok(p.scheme.is_some().into()),
            ("getPort", "()I") => return Ok(p.port.unwrap_or(-1) as u32),
            ("getDefaultPort", "()I") => {
                return Ok(match p.scheme {
                    Some("https") => 443,
                    Some("http") => 80,
                    _ => u32::MAX,
                });
            }
            ("toString" | "toExternalForm", "()Ljava/lang/String;") => return self.string(&text),
            ("toURL", "()Ljava/net/URL;") => {
                if p.scheme.is_none() {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "URI 必須是絕對路徑");
                }
                return self.named(URL, &text);
            }
            ("toURI", "()Ljava/net/URI;") => {
                if !well_formed(&text) {
                    return self.exception("Ljava/net/URISyntaxException;", "無效的 URI");
                }
                return self.named(JAVA, &text);
            }
            ("resolve", "(Ljava/lang/String;)Ljava/net/URI;") => {
                let v = &self.obj(tail[0])?.text;
                let Ok(resolved) = url::Url::parse(&text).and_then(|u| u.join(v)) else {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的相對路徑");
                };
                return self.named(JAVA, resolved.as_str());
            }
            ("getScheme" | "getProtocol", _) => p.scheme,
            ("getHost", _) => p.host.filter(|s| url || !s.is_empty()),
            ("getUserInfo" | "getRawUserInfo", _) => p.user,
            ("getPath" | "getRawPath", _) => p.path,
            ("getQuery" | "getRawQuery", _) => p.path.and(p.query),
            ("getAuthority" | "getRawAuthority", _) => p.authority.filter(|s| url || !s.is_empty()),
            ("getFragment" | "getRawFragment" | "getRef", _) => p.fragment,
            ("openConnection", "()Ljava/net/URLConnection;") if url => return self.web_open(id),
            ("openConnection", "(Ljava/net/Proxy;)Ljava/net/URLConnection;") if url => {
                return self.exception("Ljava/net/ProtocolException;", "不支援指定代理");
            }
            ("openStream", "()Ljava/io/InputStream;") if url => {
                let conn = self.web_open(id)?;
                return self.connection_api(
                    &Member::new(web::BASE, "getInputStream", "()Ljava/io/InputStream;"),
                    &[conn],
                );
            }
            ("getFile", _) => {
                let mut file = p.path.unwrap_or("").to_owned();
                if let Some(q) = p.query {
                    file.push('?');
                    file += q
                }
                return self.string(&file);
            }
            ("hashCode", "()I") => {
                return Ok(text
                    .encode_utf16()
                    .fold(0u32, |a, c| a.wrapping_mul(31).wrapping_add(c.into())));
            }
            ("equals", "(Ljava/lang/Object;)Z") => {
                return Ok((tail[0] != 0
                    && self.obj(tail[0])?.ty == m.owner
                    && self.obj(tail[0])?.text == text)
                    .into());
            }
            _ => bail!("尚未支援此 URI 操作 {name}{sig}"),
        };
        let Some(s) = value else { return Ok(0) };
        if url || name.starts_with("getRaw") {
            self.string(s)
        } else {
            self.string(&decode(s, false))
        }
    }
}
