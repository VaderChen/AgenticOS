//! 在同一個 DEX 工作階段切換全螢幕 Activity。等目前的回呼返回後才派送切換。
use super::*;
use std::mem::swap;

pub(super) const INTENT: &str = "Landroid/content/Intent;";
pub(super) const COMPARISON: &str = "Landroid/content/Intent$FilterComparison;";
pub(super) const COMPONENT: &str = "Landroid/content/ComponentName;";
pub(super) const TASK_DESCRIPTION: &str = "Landroid/app/ActivityManager$TaskDescription;";
const ACTIVITY: &str = "Landroid/app/Activity;";
const BUNDLE: &str = bundle::BUNDLE;

#[derive(Clone, Copy, Default)]
pub(super) struct Intent {
    pub(super) action: u32,
    pub(super) mime: u32,
    pub(super) uri: u32,
    pub(super) categories: u32,
    pub(super) clip: u32,
    pub(super) selector: u32,
    pub(super) identifier: u32,
    pub(super) component: u32,
    pub(super) extras: u32,
    pub(super) package: u32,
    pub(super) flags: u32,
}

#[derive(Default)]
struct Record {
    parent: Option<u32>,
    task_root: bool,
    task_description: u32,
    requested_orientation: u32,
    caller: u32,
    component: u32,
    intent: u32,
    request: Option<u32>,
    result: (u32, u32),
    finishing: bool,
    destroyed: bool,
    started: bool,
    resumed: bool,
    fully_drawn_at: Option<usize>,
}

struct Launch {
    parent: u32,
    ty: String,
    intent: u32,
    request: Option<u32>,
}

#[derive(Default)]
pub(super) struct Navigation {
    base_intent: u32,
    records: HashMap<u32, Record>,
    pub(super) intents: HashMap<u32, Intent>,
    stack: Vec<Screen>,
    launch: Option<Launch>,
    pub(super) finished: bool,
}

// 工作階段共用物件、靜態欄位、執行緒與資源。每個視窗有自己的控制項樹和焦點。
#[derive(Default)]
struct Screen {
    activity: u32,
    root: u32,
    decor: u32,
    window: u32,
    window_token: u32,
    window_handler: u32,
    window_focused: bool,
    theme: u32,
    insets: u32,
    insets_controller: u32,
    focus: u32,
    attached_views: Vec<u32>,
    dialogs: Vec<(u32, u32, Option<u32>)>,
    observers: observer::Observers,
    fragments: fragment::Fragments,
    permissions: Vec<(u32, u32, u32)>,
}

impl Screen {
    fn exchange(&mut self, app: &mut App) {
        macro_rules! fields { ($($f:ident),*)=>{$(swap(&mut self.$f,&mut app.$f);)*} }
        fields!(
            activity,
            root,
            decor,
            window,
            window_token,
            window_handler,
            window_focused,
            theme,
            insets,
            insets_controller,
            focus,
            attached_views,
            dialogs,
            observers,
            fragments,
            permissions
        );
        app.down = None;
        app.layout_dirty = true;
    }
}

impl App {
    pub(super) fn ensure_decor(&mut self) -> Result<u32> {
        if self.decor == 0 {
            let id = self.named("Landroid/widget/FrameLayout;", "")?;
            self.obj_mut(id)?.id = 0x01020002;
            let content = self.activity_content();
            if content != 0 && content != id {
                self.view_mut(id)?.children = vec![content];
            }
            self.decor = id;
        }
        Ok(self.decor)
    }

    pub(super) fn fully_drawn_at(&self) -> Option<usize> {
        self.navigation.records.get(&self.activity)?.fully_drawn_at
    }

    pub(super) fn activity_content(&self) -> u32 {
        self.dialogs.first().map_or(self.root, |entry| entry.1)
    }
    fn new_component(&mut self, ty: &str) -> Result<u32> {
        let name = ty
            .strip_prefix('L')
            .and_then(|s| s.strip_suffix(';'))
            .context("無效的 Activity 型別")?
            .replace('/', ".");
        let component = self.named(COMPONENT, &name)?;
        let pkg = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?
            .to_owned();
        self.obj_mut(component)?.listener = self.string(&pkg)?;
        Ok(component)
    }
    pub(super) fn intent(&self, id: u32) -> Result<Intent> {
        self.navigation
            .intents
            .get(&id)
            .copied()
            .context("Intent 尚未初始化")
    }
    pub(super) fn copy_bundle(&mut self, source: u32) -> Result<u32> {
        if source == 0 {
            return Ok(0);
        }
        let copy = self.named(BUNDLE, "")?;
        self.bundle(
            &Member::new(BUNDLE, "<init>", "(Landroid/os/Bundle;)V"),
            &[copy, source],
        )?;
        Ok(copy)
    }
    pub(super) fn same_filter(&self, left: u32, right: u32) -> Result<bool> {
        if left == 0 || right == 0 {
            return Ok(false);
        }
        let l = self.intent(left)?;
        let r = self.intent(right)?;
        // 非法 DEX 不得將比較物件本身用作篩選欄位，避免循環比較。
        let same = |a, b| {
            a == b
                || (self.obj(a).is_ok_and(|v| {
                    matches!(
                        v.ty.as_str(),
                        "Ljava/lang/String;" | COMPONENT | settings::URI
                    )
                }) && self.equal(a, b))
        };
        if ![
            (l.action, r.action),
            (l.mime, r.mime),
            (l.uri, r.uri),
            (l.package, r.package),
            (l.component, r.component),
            (l.identifier, r.identifier),
        ]
        .into_iter()
        .all(|(a, b)| same(a, b))
        {
            return Ok(false);
        }
        if l.categories == 0 || r.categories == 0 {
            return Ok(l.categories == r.categories);
        }
        let a = &self.obj(l.categories)?.items;
        let b = &self.obj(r.categories)?.items;
        Ok(a.len() == b.len() && a.iter().all(|&x| b.iter().any(|&y| same(x, y))))
    }
    fn filter_hash(&self, id: u32) -> Result<u32> {
        let d = self.intent(id)?;
        let mut sum = 0u32;
        for v in [
            d.action,
            d.mime,
            d.uri,
            d.identifier,
            d.package,
            d.component,
        ] {
            if v != 0 {
                sum = sum.wrapping_add(services::string_hash(&self.obj(v)?.text));
            }
        }
        if d.component != 0 {
            let pkg = self.obj(d.component)?.listener;
            sum = sum.wrapping_add(services::string_hash(&self.obj(pkg)?.text));
        }
        if d.categories != 0 {
            for &item in &self.obj(d.categories)?.items {
                sum = sum.wrapping_add(services::string_hash(&self.obj(item)?.text));
            }
        }
        Ok(sum)
    }
    fn duplicate_data(&mut self, source: u32, filter: bool) -> Result<Intent> {
        let mut data = self.intent(source)?;
        if filter {
            data.extras = 0;
            data.clip = 0;
            data.selector = 0;
            data.flags = 0;
        } else {
            data.extras = self.copy_bundle(data.extras)?;
        }
        if data.categories != 0 {
            let values = self.obj(data.categories)?.items.clone();
            self.charge(values.len() * 4)?;
            data.categories = self.named("Ljava/util/HashSet;", "")?;
            self.obj_mut(data.categories)?.items = values;
        }
        Ok(data)
    }
    pub(super) fn copy_intent(&mut self, source: u32) -> Result<u32> {
        if source == 0 {
            return Ok(0);
        }
        let data = self.duplicate_data(source, false)?;
        let id = self.named(INTENT, "")?;
        self.navigation.intents.insert(id, data);
        Ok(id)
    }
    pub(super) fn intent_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 Intent 參數")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        if m.owner == COMPARISON {
            return match (name, sig, params) {
                ("<init>", "(Landroid/content/Intent;)V", [intent]) => {
                    if *intent == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少 Intent");
                    }
                    let hash = self.filter_hash(*intent)?;
                    let o = self.obj_mut(id)?;
                    o.listener = *intent;
                    o.scalar = hash as u64;
                    Ok(0)
                }
                ("getIntent", "()Landroid/content/Intent;", []) => Ok(self.obj(id)?.listener),
                ("equals", "(Ljava/lang/Object;)Z", [other]) => Ok(self.equal(id, *other).into()),
                ("hashCode", "()I", []) => Ok(self.obj(id)?.scalar as u32),
                _ => bail!("未支援的 Intent 比較操作"),
            };
        }
        if m.owner == COMPONENT {
            if name == "unflattenFromString"
                && sig == "(Ljava/lang/String;)Landroid/content/ComponentName;"
            {
                let text = &self.obj(id)?.text;
                let Some((pkg, cls)) = text.split_once('/').filter(|(_, c)| !c.is_empty()) else {
                    return Ok(0);
                };
                let cls = if cls.starts_with('.') {
                    format!("{pkg}{cls}")
                } else {
                    cls.to_owned()
                };
                let pkg = pkg.to_owned();
                let result = self.named(COMPONENT, &cls)?;
                self.obj_mut(result)?.listener = self.string(&pkg)?;
                return Ok(result);
            }
            if name == "equals" && sig == "(Ljava/lang/Object;)Z" {
                return Ok(self
                    .equal(id, *params.first().context("缺少比較物件")?)
                    .into());
            }
            if params.is_empty() {
                let obj = self.obj(id)?;
                let pkg = &self.obj(obj.listener)?.text;
                let cls = &obj.text;
                if name == "hashCode" && sig == "()I" {
                    use services::string_hash as hash;
                    return Ok(hash(pkg).wrapping_add(hash(cls)));
                }
                if sig == "()Ljava/lang/String;" {
                    let short = cls
                        .strip_prefix(pkg)
                        .filter(|s| s.starts_with('.'))
                        .unwrap_or(cls);
                    let s = match name {
                        "getShortClassName" => short.to_owned(),
                        "flattenToShortString" => format!("{pkg}/{short}"),
                        "flattenToString" => format!("{pkg}/{cls}"),
                        "toShortString" => format!("{{{pkg}/{cls}}}"),
                        "toString" => format!("ComponentInfo{{{pkg}/{cls}}}"),
                        "getPackageName" => return Ok(obj.listener),
                        "getClassName" => cls.clone(),
                        _ => bail!("不支援 ComponentName.{name}{sig}"),
                    };
                    return self.string(&s);
                }
            }
            let (pkg, cls) = match (name, sig, params) {
                ("<init>", "(Landroid/content/Context;Ljava/lang/String;)V", [_, cls]) => {
                    let pkg = self.package.metadata["package"]
                        .as_str()
                        .context("缺少套件名稱")?
                        .to_owned();
                    (self.string(&pkg)?, self.obj(*cls)?.text.clone())
                }
                ("<init>", "(Ljava/lang/String;Ljava/lang/String;)V", [pkg, cls]) => {
                    (*pkg, self.obj(*cls)?.text.clone())
                }
                ("<init>", "(Landroid/content/Context;Ljava/lang/Class;)V", [_, class]) => {
                    let ty = self.obj(*class)?.text.clone();
                    let c = self.new_component(&ty)?;
                    (self.obj(c)?.listener, self.obj(c)?.text.clone())
                }
                _ => bail!("不支援的 ComponentName 操作"),
            };
            self.charge(cls.len())?;
            let c = self.obj_mut(id)?;
            c.listener = pkg;
            c.text = cls;
            return Ok(0);
        }
        match (name, sig, params) {
            ("cloneFilter", "()Landroid/content/Intent;", []) => {
                let data = self.duplicate_data(id, true)?;
                let clone = self.named(INTENT, "")?;
                self.navigation.intents.insert(clone, data);
                return Ok(clone);
            }
            ("clone", "()Ljava/lang/Object;", []) => return self.copy_intent(id),
            ("filterHashCode", "()I", []) => return self.filter_hash(id),
            ("filterEquals", "(Landroid/content/Intent;)Z", [other]) => {
                return Ok(self.same_filter(id, *other)?.into());
            }
            _ => (),
        }
        let mut data = if name == "<init>" {
            Intent::default()
        } else {
            self.intent(id)?
        };
        let mut result = id;
        match (name, sig, params) {
            ("toString", "()Ljava/lang/String;", []) => {
                let mut parts = vec![];
                if data.action != 0 {
                    parts.push(format!("act={}", self.obj(data.action)?.text));
                }
                if data.categories != 0 {
                    let labels = self
                        .obj(data.categories)?
                        .items
                        .iter()
                        .map(|&x| self.obj(x).map(|o| o.text.as_str()))
                        .collect::<Result<Vec<_>>>()?;
                    if !labels.is_empty() {
                        parts.push(format!("cat=[{}]", labels.join(",")));
                    }
                }
                // 不將網址的查詢資料、剪貼內容或 Bundle 內容帶進日誌。
                if data.uri != 0 {
                    let uri = &self.obj(data.uri)?.text;
                    parts.push(match uri.split_once(':') {
                        Some((scheme, _)) => format!("dat={scheme}:..."),
                        None => "dat=...".into(),
                    });
                }
                if data.mime != 0 {
                    parts.push(format!("typ={}", self.obj(data.mime)?.text));
                }
                if data.identifier != 0 {
                    parts.push(format!("id={}", self.obj(data.identifier)?.text));
                }
                if data.flags != 0 {
                    parts.push(format!("flg={:#x}", data.flags));
                }
                if data.package != 0 {
                    parts.push(format!("pkg={}", self.obj(data.package)?.text));
                }
                if data.component != 0 {
                    let flat = self.intent_api(
                        &Member::new(COMPONENT, "flattenToShortString", "()Ljava/lang/String;"),
                        &[data.component],
                    )?;
                    parts.push(format!("cmp={}", self.obj(flat)?.text));
                }
                if data.clip != 0 {
                    parts.push("clip={...}".into());
                }
                if data.extras != 0 {
                    parts.push("(has extras)".into());
                }
                if data.selector != 0 {
                    parts.push("sel={...}".into());
                }
                return self.string(&format!("Intent {{ {} }}", parts.join(" ")));
            }
            ("<init>", "()V", []) => (),
            ("<init>", "(Landroid/content/Intent;)V", [src]) => {
                data = self.duplicate_data(*src, false)?;
            }
            ("<init>", "(Ljava/lang/String;)V", [action])
            | ("setAction", "(Ljava/lang/String;)Landroid/content/Intent;", [action]) => {
                data.action = *action
            }
            ("<init>", "(Landroid/content/Context;Ljava/lang/Class;)V", [_, class])
            | (
                "setClass",
                "(Landroid/content/Context;Ljava/lang/Class;)Landroid/content/Intent;",
                [_, class],
            ) => {
                let ty = self.obj(*class)?.text.clone();
                data.component = self.new_component(&ty)?;
            }
            (
                "setClassName",
                "(Landroid/content/Context;Ljava/lang/String;)Landroid/content/Intent;"
                | "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;",
                [pkg, cls],
            ) => {
                if *pkg == 0 || *cls == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少元件名稱");
                }
                let component = self.named(COMPONENT, "")?;
                let params = sig.strip_suffix(INTENT).context("元件簽章錯誤")?;
                self.intent_api(
                    &Member::new(COMPONENT, "<init>", &format!("{params}V")),
                    &[component, *pkg, *cls],
                )?;
                data.component = component;
            }
            ("setIdentifier", "(Ljava/lang/String;)Landroid/content/Intent;", [value]) => {
                data.identifier = *value
            }
            ("getIdentifier", "()Ljava/lang/String;", []) => return Ok(data.identifier),
            ("setComponent", "(Landroid/content/ComponentName;)Landroid/content/Intent;", [c]) => {
                data.component = *c
            }
            ("setPackage", "(Ljava/lang/String;)Landroid/content/Intent;", [pkg]) => {
                if *pkg != 0 && data.selector != 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "套件與選擇器衝突");
                }
                data.package = *pkg
            }
            ("<init>", "(Ljava/lang/String;Landroid/net/Uri;)V", [action, uri]) => {
                data.action = *action;
                data.uri = *uri;
            }
            ("setType", "(Ljava/lang/String;)Landroid/content/Intent;", [t]) => {
                data.mime = *t;
                data.uri = 0;
            }
            ("setData", "(Landroid/net/Uri;)Landroid/content/Intent;", [uri]) => {
                data.uri = *uri;
                data.mime = 0;
            }
            (
                "setDataAndType",
                "(Landroid/net/Uri;Ljava/lang/String;)Landroid/content/Intent;",
                [uri, t],
            ) => {
                data.uri = *uri;
                data.mime = *t;
            }
            ("getData", "()Landroid/net/Uri;", []) => return Ok(data.uri),
            ("getDataString" | "getScheme", "()Ljava/lang/String;", []) => {
                if data.uri == 0 {
                    return Ok(0);
                }
                if name == "getDataString" {
                    return self.string(&self.obj(data.uri)?.text.clone());
                }
                return self.uri_api(&Member::new(settings::URI, name, sig), &[data.uri]);
            }
            ("setClipData", "(Landroid/content/ClipData;)V", [c]) => {
                data.clip = *c;
                result = 0;
            }
            ("getClipData", "()Landroid/content/ClipData;", []) => return Ok(data.clip),
            ("setSelector", "(Landroid/content/Intent;)V", [s]) => {
                if *s == id || *s != 0 && data.package != 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "選擇器與 Intent 衝突",
                    );
                }
                data.selector = *s;
                result = 0;
            }
            ("getSelector", "()Landroid/content/Intent;", []) => return Ok(data.selector),
            ("getCategories", "()Ljava/util/Set;", []) => return Ok(data.categories),
            ("addCategory", "(Ljava/lang/String;)Landroid/content/Intent;", [c])
            | ("removeCategory", "(Ljava/lang/String;)V", [c])
            | ("hasCategory", "(Ljava/lang/String;)Z", [c]) => {
                let at = if data.categories == 0 {
                    None
                } else {
                    self.obj(data.categories)?
                        .items
                        .iter()
                        .position(|&item| self.equal(item, *c))
                };
                match name {
                    "hasCategory" => return Ok(at.is_some().into()),
                    "removeCategory" => {
                        if let Some(i) = at {
                            let items = &mut self.obj_mut(data.categories)?.items;
                            items.remove(i);
                            if items.is_empty() {
                                data.categories = 0;
                            }
                        }
                        result = 0;
                    }
                    _ if at.is_none() => {
                        if data.categories == 0 {
                            data.categories = self.named("Ljava/util/HashSet;", "")?;
                        }
                        self.charge(4)?;
                        self.obj_mut(data.categories)?.items.push(*c);
                    }
                    _ => (),
                }
            }
            ("setFlags", "(I)Landroid/content/Intent;", [bits]) => data.flags = *bits,
            ("addFlags", "(I)Landroid/content/Intent;", [bits]) => data.flags |= *bits,
            ("getFlags", "()I", []) => return Ok(data.flags),
            ("getType", "()Ljava/lang/String;", []) => return Ok(data.mime),
            ("getAction", "()Ljava/lang/String;", []) => return Ok(data.action),
            (
                "resolveActivity",
                "(Landroid/content/pm/PackageManager;)Landroid/content/ComponentName;",
                [pm],
            ) => {
                if data.component != 0 {
                    return Ok(data.component);
                }
                if *pm == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少 PackageManager");
                }
                return self.query_intent("resolveActivityComponent", id, 0x10000);
            }
            (
                "resolveActivityInfo",
                "(Landroid/content/pm/PackageManager;I)Landroid/content/pm/ActivityInfo;",
                [pm, flags],
            ) => {
                if *pm == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少 PackageManager");
                }
                let flags = if data.component == 0 {
                    *flags | 0x10000
                } else {
                    *flags
                };
                return self.query_intent("resolveActivityInfo", id, flags);
            }
            ("getComponent", "()Landroid/content/ComponentName;", []) => return Ok(data.component),
            ("getPackage", "()Ljava/lang/String;", []) => return Ok(data.package),
            ("setExtrasClassLoader", "(Ljava/lang/ClassLoader;)V", [loader]) => {
                if data.extras != 0 {
                    return self.bundle(
                        &Member::new(BUNDLE, "setClassLoader", sig),
                        &[data.extras, *loader],
                    );
                }
                return Ok(0);
            }
            ("replaceExtras", "(Landroid/os/Bundle;)Landroid/content/Intent;", [bundle]) => {
                data.extras = self.copy_bundle(*bundle)?;
            }
            ("replaceExtras", "(Landroid/content/Intent;)Landroid/content/Intent;", [src]) => {
                if *src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少來源 Intent");
                }
                let from = self.intent(*src)?.extras;
                data.extras = self.copy_bundle(from)?;
            }
            ("getExtras", "()Landroid/os/Bundle;", []) => return self.copy_bundle(data.extras),
            ("hasExtra", "(Ljava/lang/String;)Z", [key]) => {
                if data.extras == 0 {
                    return Ok(0);
                }
                return self.bundle(
                    &Member::new(BUNDLE, "containsKey", sig),
                    &[data.extras, *key],
                );
            }
            (
                "putExtras",
                "(Landroid/os/Bundle;)Landroid/content/Intent;"
                | "(Landroid/content/Intent;)Landroid/content/Intent;",
                [src],
            ) => {
                if *src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少額外資料來源");
                }
                let from = if sig.starts_with("(Landroid/content/Intent;") {
                    self.intent(*src)?.extras
                } else {
                    *src
                };
                if from != 0 && from != data.extras {
                    if data.extras == 0 {
                        data.extras = self.copy_bundle(from)?;
                    } else {
                        self.bundle(
                            &Member::new(BUNDLE, "putAll", "(Landroid/os/Bundle;)V"),
                            &[data.extras, from],
                        )?;
                    }
                }
            }
            (
                "putExtra",
                "(Ljava/lang/String;J)Landroid/content/Intent;"
                | "(Ljava/lang/String;D)Landroid/content/Intent;",
                [key, lo, hi],
            ) => {
                if data.extras == 0 {
                    data.extras = self.named(BUNDLE, "")?;
                }
                let (method, signature) = if sig.starts_with("(Ljava/lang/String;J") {
                    ("putLong", "(Ljava/lang/String;J)V")
                } else {
                    ("putDouble", "(Ljava/lang/String;D)V")
                };
                self.wide_bundle(
                    &Member::new(BUNDLE, method, signature),
                    &[data.extras, *key, *lo, *hi],
                )?;
            }
            ("putExtra", _, [key, value]) => {
                let kind = sig
                    .strip_prefix("(Ljava/lang/String;")
                    .and_then(|s| s.strip_suffix(")Landroid/content/Intent;"))
                    .context("Intent 額外資料簽章錯誤")?;
                let op = match kind {
                    "I" => "putInt",
                    "B" => "putByte",
                    "C" => "putChar",
                    "S" => "putShort",
                    "Z" => "putBoolean",
                    "F" => "putFloat",
                    "Ljava/lang/String;" => "putString",
                    "Ljava/lang/CharSequence;" => "putCharSequence",
                    "[I" => "putIntArray",
                    "[B" => "putByteArray",
                    "[S" => "putShortArray",
                    "[C" => "putCharArray",
                    "[Z" => "putBooleanArray",
                    "[F" => "putFloatArray",
                    "[D" => "putDoubleArray",
                    "[J" => "putLongArray",
                    "[Ljava/lang/CharSequence;" => "putCharSequenceArray",
                    "[Landroid/os/Parcelable;" => "putParcelableArray",
                    "Ljava/io/Serializable;" => "putSerializable",
                    "[Ljava/lang/String;" => "putStringArray",
                    BUNDLE => "putBundle",
                    "Landroid/os/Parcelable;" => "putParcelable",
                    _ => bail!("尚未支援此 Intent 額外資料型別"),
                };
                if data.extras == 0 {
                    data.extras = self.named(BUNDLE, "")?;
                }
                self.bundle(
                    &Member::new(BUNDLE, op, &format!("(Ljava/lang/String;{kind})V")),
                    &[data.extras, *key, *value],
                )?;
            }
            (
                "putParcelableArrayListExtra"
                | "putIntegerArrayListExtra"
                | "putStringArrayListExtra"
                | "putCharSequenceArrayListExtra",
                "(Ljava/lang/String;Ljava/util/ArrayList;)Landroid/content/Intent;",
                [key, value],
            ) => {
                if data.extras == 0 {
                    data.extras = self.named(BUNDLE, "")?;
                }
                self.bundle(
                    &Member::new(
                        BUNDLE,
                        name.trim_end_matches("Extra"),
                        "(Ljava/lang/String;Ljava/util/ArrayList;)V",
                    ),
                    &[data.extras, *key, *value],
                )?;
            }
            ("removeExtra", "(Ljava/lang/String;)V", [key]) => {
                if data.extras == 0 {
                    return Ok(0);
                }
                return self.bundle(&Member::new(BUNDLE, "remove", sig), &[data.extras, *key]);
            }
            (_, _, [_, ..]) if name.starts_with("get") && name.ends_with("Extra") => {
                if data.extras == 0 {
                    return Ok(params.get(1).copied().unwrap_or(0));
                }
                let mut a = args.to_vec();
                a[0] = data.extras;
                return self.bundle(
                    &Member::new(BUNDLE, name.strip_suffix("Extra").unwrap(), sig),
                    &a,
                );
            }
            _ => bail!("尚未支援此 Intent 操作"),
        }
        if name == "<init>" {
            result = 0;
        }
        self.navigation.intents.insert(id, data);
        Ok(result)
    }
    pub(super) fn query_intent(&mut self, name: &str, id: u32, flags: u32) -> Result<u32> {
        const RESOLVE: &str = "Landroid/content/pm/ResolveInfo;";
        let service = name.contains("Service");
        let single = name.starts_with("resolve");
        let list = if single {
            0
        } else {
            self.named("Ljava/util/ArrayList;", "")?
        };
        let mut data = self.intent(id)?;
        if data.component == 0 && data.selector != 0 {
            data = self.intent(data.selector)?;
        }
        let pkg = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?
            .to_owned();
        let requested = if data.component != 0 {
            self.obj(data.component)?.listener
        } else {
            data.package
        };
        let pkg = if requested == 0 {
            pkg
        } else {
            let target = &self.obj(requested)?.text;
            if (data.package != 0 && self.obj(data.package)?.text != *target)
                || (*target != pkg && (!service || !self.services.installed.contains_key(target)))
            {
                return Ok(list);
            }
            target.clone()
        };
        let (kind, op, field, ty) = if service {
            (
                "service",
                "getServiceInfo",
                "serviceInfo",
                "Landroid/content/pm/ServiceInfo;",
            )
        } else if name == "queryBroadcastReceivers" {
            (
                "receiver",
                "getReceiverInfo",
                "activityInfo",
                "Landroid/content/pm/ActivityInfo;",
            )
        } else if name == "queryIntentContentProviders" {
            (
                "provider",
                "getProviderInfo",
                "providerInfo",
                "Landroid/content/pm/ProviderInfo;",
            )
        } else {
            (
                "activity",
                "getActivityInfo",
                "activityInfo",
                "Landroid/content/pm/ActivityInfo;",
            )
        };
        let mut components = Vec::new();
        if data.component != 0 {
            components.push(data.component)
        } else {
            // 只查詢目前已安裝的套件，不使用主機的網址或檔案關聯。
            let text = |id| -> Result<Option<&str>> {
                if id == 0 {
                    Ok(None)
                } else {
                    Ok(Some(&self.obj(id)?.text))
                }
            };
            let query = uri::QueryData::new(text(data.uri)?, text(data.mime)?);
            let action = if data.action == 0 {
                None
            } else {
                Some(self.obj(data.action)?.text.clone())
            };
            let mut categories = Vec::new();
            if data.categories != 0 {
                for &key in &self.obj(data.categories)?.items {
                    categories.push(self.obj(key)?.text.clone())
                }
            }
            if flags & 0x10000 != 0 {
                categories.push("android.intent.category.DEFAULT".into())
            }
            let bytes = if self.package.metadata["package"].as_str() == Some(&pkg) {
                package::read(
                    &mut self.package.archive,
                    "AndroidManifest.xml",
                    4 * 1024 * 1024,
                )?
            } else {
                self.services.installed[&pkg].manifest.clone()
            };
            let mut current = None;
            let mut matches = Vec::new();
            let mut filters = Vec::<(
                String,
                bool,
                uri::DataFilter,
                std::collections::HashSet<String>,
            )>::new();
            let mut filter = false;
            xml::walk(&bytes, |tag| {
                if tag.depth <= 3 {
                    current = None;
                    filter = false;
                    // 由 lookup_component 統一套用 Manifest 預設及執行期間的啟用設定。
                    if tag.depth == 3 && tag.name == kind {
                        current = tag.text("name").map(str::to_owned);
                    }
                } else if tag.depth == 4 {
                    filter = current.is_some() && tag.name == "intent-filter";
                    if filter {
                        if filters.len() >= 4096 {
                            return None;
                        }
                        filters.push((
                            current.clone()?,
                            action.is_none(),
                            uri::DataFilter::default(),
                            Default::default(),
                        ));
                    }
                } else if filter && tag.depth == 5 {
                    let (_, ok, data, allowed) = filters.last_mut()?;
                    match tag.name.as_str() {
                        "action" => *ok |= tag.text("name") == action.as_deref(),
                        "category" => {
                            if let Some(key) = tag.text("name") {
                                allowed.insert(key.to_owned());
                            }
                        }
                        "data" => data.read(&tag),
                        _ => (),
                    }
                }
                Some(())
            })
            .context("無法讀取元件篩選器")?;
            for (class, ok, data, allowed) in filters {
                if ok
                    && data.matches(&query)
                    && categories.iter().all(|c| allowed.contains(c))
                    && !matches.contains(&class)
                {
                    ensure!(matches.len() < 64, "元件查詢結果過多");
                    matches.push(class);
                }
            }
            for class in matches {
                let full = if class.starts_with('.') {
                    format!("{pkg}{class}")
                } else if !class.contains('.') {
                    format!("{pkg}.{class}")
                } else {
                    class
                };
                let c = self.named(COMPONENT, &full)?;
                self.obj_mut(c)?.listener = self.string(&pkg)?;
                components.push(c)
            }
        }
        for c in components {
            let info = self.lookup_component(op, c, flags)?;
            if info == 0 {
                continue;
            }
            match name {
                "resolveActivityComponent" => return Ok(c),
                "resolveActivityInfo" => return Ok(info),
                _ => (),
            }
            let found = self.named(RESOLVE, "")?;
            self.put_instance_field(found, &Member::new(RESOLVE, field, ty), info.into())?;
            if single {
                return Ok(found);
            }
            self.obj_mut(list)?.items.push(found)
        }
        Ok(list)
    }
    fn schedule_activity(&mut self, id: u32, intent: u32, request: Option<u32>) -> Result<u32> {
        ensure!(id == self.activity, "尚未支援從非前景 Activity 啟動");
        let data = self.intent(intent)?;
        let pkg = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?;
        if data.component == 0 {
            let action = self.obj(data.action).map_or("", |v| v.text.as_str());
            let mime = self.obj(data.mime).map_or("", |v| v.text.as_str());
            return self.exception(
                "Landroid/content/ActivityNotFoundException;",
                &format!("沒有可處理 {action:.180} {mime:.80} 的 Activity"),
            );
        }
        let comp = self.obj(data.component)?;
        let name = &comp.text;
        let allowed = comp.ty == COMPONENT
            && self.activity_enabled(name)
            && self.obj(comp.listener)?.text == pkg
            && (data.package == 0 || self.obj(data.package)?.text == pkg);
        if !allowed {
            return self.exception(
                "Landroid/content/ActivityNotFoundException;",
                "找不到套件內已啟用的 Activity",
            );
        }
        ensure!(data.flags == 0, "尚未支援含啟動旗標的 Activity");
        ensure!(
            self.navigation.stack.len() < 16 && self.navigation.launch.is_none(),
            "Activity 堆疊過深或已有待切換的頁面"
        );
        let ty = descriptor(name);
        ensure!(
            !Self::platform(&ty) && self.subtype(ty.clone(), ACTIVITY)?,
            "目標不是套件內 Activity"
        );
        let intent = self.copy_intent(intent)?;
        self.navigation.launch = Some(Launch {
            parent: id,
            ty,
            intent,
            request,
        });
        self.invalidate_frame();
        Ok(0)
    }

    pub(super) fn activity_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 Activity")?;
        let key = (m.name.as_str(), m.sig.as_str(), params);
        match key {
            ("onActivityResult", "(IILandroid/content/Intent;)V", [_, _, _])
            | ("onRestart", "()V", []) => return Ok(0),
            ("startActivity", "(Landroid/content/Intent;)V", [intent])
            | ("startActivity", "(Landroid/content/Intent;Landroid/os/Bundle;)V", [intent, 0]) => {
                return self.schedule_activity(id, *intent, None);
            }
            ("startActivityForResult", "(Landroid/content/Intent;I)V", [intent, req])
            | (
                "startActivityForResult",
                "(Landroid/content/Intent;ILandroid/os/Bundle;)V",
                [intent, req, 0],
            ) => return self.schedule_activity(id, *intent, ((*req as i32) >= 0).then_some(*req)),
            _ => (),
        }
        let rec = self
            .navigation
            .records
            .get_mut(&id)
            .context("找不到 Activity 狀態")?;
        match key {
            ("setTaskDescription", "(Landroid/app/ActivityManager$TaskDescription;)V", [desc]) => {
                if *desc == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少工作說明");
                }
                rec.task_description = *desc;
            }
            ("getRequestedOrientation", "()I", []) => return Ok(rec.requested_orientation),
            ("setRequestedOrientation", "(I)V", [mode]) => {
                // 桌面視窗大小由宿主決定，依 Activity 保存要求，不合成感應器事件。
                rec.requested_orientation = *mode;
                return Ok(0);
            }
            ("getComponentName", "()Landroid/content/ComponentName;", []) => {
                return Ok(rec.component);
            }
            ("getIntent", "()Landroid/content/Intent;", []) => return Ok(rec.intent),
            ("setIntent", "(Landroid/content/Intent;)V", [intent]) => rec.intent = *intent,
            ("setResult", "(I)V", [code]) => rec.result = (*code, 0),
            ("setResult", "(ILandroid/content/Intent;)V", [code, data]) => {
                rec.result = (*code, *data)
            }
            ("reportFullyDrawn", "()V", []) => {
                // 僅記錄此 Activity 的首次通報。畫格仍以 render 實際繪製為準。
                rec.fully_drawn_at.get_or_insert(self.total_work);
            }
            ("isTaskRoot", "()Z", []) => return Ok((rec.task_root && !rec.destroyed).into()),
            ("getTaskId", "()I", []) => return Ok(if rec.destroyed { u32::MAX } else { 1 }),
            ("getCallingActivity", "()Landroid/content/ComponentName;", []) => {
                return Ok(rec.caller);
            }
            ("getReferrer", "()Landroid/net/Uri;", []) => {
                let child = rec.parent.is_some();
                let intent = rec.intent;
                // 來源可由 Intent 提供，只是顯示資料，不能用來判斷權限或 UID。
                if intent != 0 {
                    let extras = self.intent(intent)?.extras;
                    if extras != 0 {
                        for (key, ty) in [
                            ("android.intent.extra.REFERRER", settings::URI),
                            ("android.intent.extra.REFERRER_NAME", "Ljava/lang/String;"),
                        ] {
                            let value = self
                                .obj(extras)?
                                .fields
                                .iter()
                                .find(|(k, _)| k.name == key && k.sig.starts_with('L'))
                                .map_or(0, |(_, &v)| v as u32);
                            if value != 0 && self.is_type(value, ty)? {
                                if ty == settings::URI {
                                    return Ok(value);
                                }
                                return self.named(settings::URI, &self.obj(value)?.text.clone());
                            }
                        }
                    }
                }
                if child {
                    let pkg = self.package.metadata["package"]
                        .as_str()
                        .context("缺少來源套件")?;
                    return self.named(settings::URI, &format!("android-app://{pkg}"));
                }
                return Ok(0);
            }
            ("getCallingPackage", "()Ljava/lang/String;", []) => {
                let caller = rec.caller;
                return Ok(if caller == 0 {
                    0
                } else {
                    self.obj(caller)?.listener
                });
            }
            ("isChild" | "isInMultiWindowMode" | "isInPictureInPictureMode", "()Z", [])
            | ("getParent", "()Landroid/app/Activity;", []) => return Ok(0),
            ("isFinishing", "()Z", []) => return Ok(rec.finishing.into()),
            ("isDestroyed", "()Z", []) => return Ok(rec.destroyed.into()),
            ("finishAffinity", "()V", []) => {
                if rec.result != (0, 0) {
                    return self.exception(
                        "Ljava/lang/IllegalStateException;",
                        "已設定結果，無法結束整組頁面",
                    );
                }
                if !rec.destroyed {
                    self.finish_affinity(id)?
                }
            }
            ("finish" | "finishAfterTransition" | "onBackPressed", "()V", []) => {
                rec.finishing = true;
                self.invalidate_frame();
            }
            _ => bail!("尚未支援此 Activity 操作"),
        }
        Ok(0)
    }

    fn finish_affinity(&mut self, id: u32) -> Result<()> {
        let mut chain = vec![id];
        let mut cursor = id;
        while let Some(parent) = self.navigation.records[&cursor].parent {
            ensure!(chain.len() <= 16, "頁面堆疊過深");
            chain.push(parent);
            cursor = parent;
        }
        if chain.len() > 1 {
            let pkg = self.package.metadata["package"]
                .as_str()
                .context("缺少套件名稱")?;
            let mut default = pkg.to_owned();
            let mut custom = HashMap::new();
            let bytes = package::read(
                &mut self.package.archive,
                "AndroidManifest.xml",
                4 * 1024 * 1024,
            )?;
            xml::walk(&bytes, |tag| {
                if let Some(value) = tag.text("taskAffinity") {
                    if tag.depth == 2 && tag.name == "application" {
                        default = value.to_owned()
                    }
                    if tag.depth == 3
                        && tag.name == "activity"
                        && let Some(name) = tag.text("name")
                    {
                        let name = if name.starts_with('.') {
                            format!("{pkg}{name}")
                        } else if name.contains('.') {
                            name.to_owned()
                        } else {
                            format!("{pkg}.{name}")
                        };
                        custom.insert(format!("L{};", name.replace('.', "/")), value.to_owned());
                    }
                }
                Some(())
            })
            .context("無法讀取頁面群組")?;
            let affinity = |obj: u32| {
                custom
                    .get(&self.objects[obj as usize].ty)
                    .unwrap_or(&default)
            };
            let first = affinity(id);
            let count = chain
                .iter()
                .take_while(|&&obj| affinity(obj) == first)
                .count();
            chain.truncate(count);
        }
        for activity in chain {
            self.navigation
                .records
                .get_mut(&activity)
                .context("缺少頁面紀錄")?
                .finishing = true;
        }
        self.invalidate_frame();
        Ok(())
    }
    pub(super) fn launch_main(&mut self, ty: &str) -> Result<()> {
        let main = self.named(INTENT, "")?;
        let categories = self.named("Ljava/util/HashSet;", "")?;
        let launcher = self.string("android.intent.category.LAUNCHER")?;
        self.obj_mut(categories)?.items.push(launcher);
        let data = Intent {
            categories,
            action: self.string("android.intent.action.MAIN")?,
            component: self.new_component(ty)?,
            ..Default::default()
        };
        self.navigation.intents.insert(main, data);
        // 啟動器已建立工作才會啟動 Application。服務或提供者單獨啟動時沒有工作。
        self.navigation.base_intent = self.copy_intent(main)?;
        self.start_application()?;
        self.create_screen(ty, main, None, None)
    }
    pub(super) fn task_description(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少工作說明")?;
        if m.name == "<init>" {
            // 分別保留標題、點陣圖、圖示資源編號和主色。
            let data = match (m.sig.as_str(), rest) {
                ("()V", []) => [0; 4],
                ("(Landroid/app/ActivityManager$TaskDescription;)V", [src]) => {
                    if *src == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "缺少來源工作說明");
                    }
                    self.obj(*src)?.items[..]
                        .try_into()
                        .context("工作說明未初始化")?
                }
                ("(Ljava/lang/String;)V", [s]) => [*s, 0, 0, 0],
                ("(Ljava/lang/String;I)V", [s, res]) => [*s, 0, *res, 0],
                ("(Ljava/lang/String;II)V", [s, res, color]) => [*s, 0, *res, *color],
                ("(Ljava/lang/String;Landroid/graphics/Bitmap;)V", [s, image]) => {
                    [*s, *image, 0, 0]
                }
                ("(Ljava/lang/String;Landroid/graphics/Bitmap;I)V", [s, image, color]) => {
                    [*s, *image, 0, *color]
                }
                _ => bail!("不支援工作說明建構子 {}", m.sig),
            };
            if data[3] != 0 && data[3] >> 24 != 255 {
                return self
                    .exception("Ljava/lang/IllegalArgumentException;", "工作主色必須不透明");
            }
            self.charge(16)?;
            self.obj_mut(id)?.items = data.to_vec();
            return Ok(0);
        }
        let [label, icon, _, color] = self.obj(id)?.items[..] else {
            bail!("工作說明未初始化")
        };
        match (m.name.as_str(), m.sig.as_str()) {
            ("getLabel", "()Ljava/lang/String;") => Ok(label),
            ("getIcon", "()Landroid/graphics/Bitmap;") => Ok(icon),
            ("getPrimaryColor", "()I") => Ok(color),
            ("describeContents", "()I") => Ok(0),
            _ => bail!("尚未支援工作說明操作 {}{}", m.name, m.sig),
        }
    }
    pub(super) fn app_tasks(&mut self) -> Result<u32> {
        let list = self.named("Ljava/util/ArrayList;", "")?;
        if self.navigation.base_intent != 0 && !self.navigation.finished {
            self.charge(4)?;
            let task = self.named("Landroid/app/ActivityManager$AppTask;", "")?;
            self.obj_mut(list)?.items.push(task);
        }
        Ok(list)
    }
    pub(super) fn recent_task(&mut self) -> Result<u32> {
        if self.navigation.base_intent == 0 || self.navigation.finished {
            return self.exception("Ljava/lang/IllegalArgumentException;", "工作已結束");
        }
        let base = self.copy_intent(self.navigation.base_intent)?;
        let first = self.intent(base)?.component;
        let top = self
            .navigation
            .records
            .get(&self.activity)
            .map_or(first, |r| r.component);
        let count = self
            .navigation
            .records
            .values()
            .filter(|r| !r.destroyed)
            .count()
            .max(1);
        let desc = self
            .navigation
            .records
            .get(&self.activity)
            .map_or(0, |r| r.task_description);
        let ty = "Landroid/app/ActivityManager$RecentTaskInfo;";
        let info = self.named(ty, "")?;
        for (field, sig, value) in [
            ("id", "I", 1),
            ("persistentId", "I", 1),
            ("taskDescription", TASK_DESCRIPTION, desc),
            ("numActivities", "I", count as u32),
            ("baseIntent", INTENT, base),
            ("baseActivity", COMPONENT, first),
            ("topActivity", COMPONENT, top),
            ("origActivity", COMPONENT, 0),
        ] {
            self.put_instance_field(info, &Member::new(ty, field, sig), value.into())?;
        }
        Ok(info)
    }

    fn create_screen(
        &mut self,
        ty: &str,
        intent: u32,
        request: Option<u32>,
        parent: Option<u32>,
    ) -> Result<()> {
        // onCreate 在父畫面放回堆疊前執行，此時不能只看堆疊深度。
        let caller = parent
            .filter(|_| request.is_some())
            .and_then(|p| self.navigation.records.get(&p))
            .map_or(0, |r| r.component);
        let id = self.instance(ty)?;
        self.activity = id;
        self.navigation.records.insert(
            id,
            Record {
                parent,
                task_root: parent.is_none(),
                requested_orientation: self.package.metadata["activity_orientations"][ty
                    .trim_start_matches('L')
                    .trim_end_matches(';')
                    .replace('/', ".")]
                .as_i64()
                .unwrap_or(-1) as u32,
                caller,
                component: self.intent(intent)?.component,
                intent,
                request,
                ..Default::default()
            },
        );
        self.lifecycle(id, "<init>", "()V", &[id])?;
        self.attach_context(id)?;
        self.notify_activity("onActivityPreCreated")?;
        self.fragment_stage(1)?;
        self.lifecycle(id, "onCreate", "(Landroid/os/Bundle;)V", &[id, 0])?;
        self.notify_activity("onActivityCreated")?;
        self.fragment_stage(2)?;
        self.notify_activity("onActivityPostCreated")?;
        self.start_screen(None, false)
    }

    fn start_screen(&mut self, result: Option<(u32, u32, u32)>, restart: bool) -> Result<()> {
        let id = self.activity;
        if self.navigation.records[&id].finishing {
            return Ok(());
        }
        if restart {
            self.lifecycle(id, "onRestart", "()V", &[id])?;
        }
        self.notify_activity("onActivityPreStarted")?;
        self.lifecycle(id, "onStart", "()V", &[id])?;
        self.navigation.records.get_mut(&id).unwrap().started = true;
        self.notify_activity("onActivityStarted")?;
        self.fragment_stage(3)?;
        self.notify_activity("onActivityPostStarted")?;
        if !restart && !self.navigation.records[&id].finishing {
            self.lifecycle(id, "onPostCreate", "(Landroid/os/Bundle;)V", &[id, 0])?;
        }
        if let Some((request, code, data)) = result {
            self.lifecycle(
                id,
                "onActivityResult",
                "(IILandroid/content/Intent;)V",
                &[id, request, code, data],
            )?;
        }
        if self.navigation.records[&id].finishing {
            return Ok(());
        }
        self.notify_activity("onActivityPreResumed")?;
        self.lifecycle(id, "onResume", "()V", &[id])?;
        self.navigation.records.get_mut(&id).unwrap().resumed = true;
        self.notify_activity("onActivityResumed")?;
        self.fragment_stage(4)?;
        self.lifecycle(id, "onPostResume", "()V", &[id])?;
        self.notify_activity("onActivityPostResumed")?;
        Ok(())
    }

    fn pause_screen(&mut self) -> Result<()> {
        let id = self.activity;
        self.window_focus(false)?;
        if self.navigation.records[&id].resumed {
            self.notify_activity("onActivityPrePaused")?;
            self.fragment_stage(3)?;
            self.lifecycle(id, "onPause", "()V", &[id])?;
            self.notify_activity("onActivityPaused")?;
            self.notify_activity("onActivityPostPaused")?;

            self.navigation.records.get_mut(&id).unwrap().resumed = false;
        }
        Ok(())
    }
    fn stop_screen(&mut self, destroy: bool) -> Result<()> {
        let id = self.activity;
        if self.navigation.records[&id].started {
            self.notify_activity("onActivityPreStopped")?;
            self.fragment_stage(2)?;
            self.lifecycle(id, "onStop", "()V", &[id])?;
            self.notify_activity("onActivityStopped")?;
            self.notify_activity("onActivityPostStopped")?;

            self.navigation.records.get_mut(&id).unwrap().started = false;
        }
        if destroy {
            self.notify_activity("onActivityPreDestroyed")?;
            self.fragment_stage(0)?;
            self.navigation.records.get_mut(&id).unwrap().destroyed = true;
            self.lifecycle(id, "onDestroy", "()V", &[id])?;
            self.notify_activity("onActivityDestroyed")?;
            self.notify_activity("onActivityPostDestroyed")?;

            for view in std::mem::take(&mut self.attached_views).into_iter().rev() {
                self.notify_attached(view, false)?;
            }
            self.activity_callbacks.remove(&id);
        }
        Ok(())
    }
    pub(super) fn change_screen(&mut self) -> Result<bool> {
        let mut changed = false;
        for _ in 0..32 {
            let id = self.activity;
            if let Some(next) = self.navigation.launch.take() {
                ensure!(id == next.parent, "啟動 Activity 時前景頁面已改變");
                self.pause_screen()?;
                let mut parent = Screen::default();
                parent.exchange(self);
                self.create_screen(&next.ty, next.intent, next.request, Some(next.parent))?;
                // 新的 Activity 已進入前景，這時才送出原視窗的 onStop。
                parent.exchange(self);
                self.stop_screen(false)
                    .with_context(|| format!("切換至 {} 時停止原畫面", next.ty))?;
                parent.exchange(self);
                self.navigation.stack.push(parent);
            } else if self
                .navigation
                .records
                .get(&id)
                .is_some_and(|r| r.finishing)
            {
                self.pause_screen()?;
                let rec = &self.navigation.records[&id];
                let result = rec.request.map(|r| (r, rec.result.0, rec.result.1));
                if let Some(mut parent) = self.navigation.stack.pop() {
                    let result = match result {
                        Some((req, code, data)) => Some((req, code, self.copy_intent(data)?)),
                        None => None,
                    };
                    parent.exchange(self);
                    self.start_screen(result, true)?;
                    parent.exchange(self);
                    self.stop_screen(true)?;
                    parent.exchange(self);
                } else {
                    self.stop_screen(true).context("結束最後一個畫面")?;
                    self.navigation.finished = true;
                    return Ok(true);
                }
            } else {
                return Ok(changed);
            }
            changed = true;
        }
        bail!("Activity 連續切換次數過多")
    }
}
