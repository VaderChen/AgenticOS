//! 傳統 PreferenceActivity 以 XML 定義設定列，資料與預設 SharedPreferences 共用。
use super::*;
pub(super) const ACTIVITY: &str = "Landroid/preference/PreferenceActivity;";
pub(super) const SCREEN: &str = "Landroid/preference/PreferenceScreen;";
pub(super) const PREF: &str = "Landroid/preference/Preference;";

#[derive(Clone, Copy)]
enum Kind {
    Action,
    Toggle,
    Text,
    List { labels: u32, values: u32 },
    Ringtone,
}
struct Entry {
    screen: u32,
    view: u32,
    key: String,
    title: String,
    dialog_title: String,
    dependency: Option<String>,
    listener: u32,
    enabled: bool,
    kind: Kind,
}
#[derive(Clone, Copy)]
pub(super) enum Action {
    Open(u32),
    Commit(u32, u32),
    Select(u32, u32),
    Cancel,
}
#[derive(Clone, Copy, PartialEq)]
pub(super) enum Stored {
    Text(u32),
    Set(u32),
    Boolean(u32),
    Int(u32),
    Float(u32),
    Long(u64),
}
impl Stored {
    fn ui(self) -> u32 {
        match self {
            Self::Text(v) | Self::Boolean(v) => v,
            _ => 0,
        }
    }
}

#[derive(Default)]
pub(super) struct Settings {
    groups: HashMap<String, u32>,
    edits: HashMap<u32, Vec<(String, Option<Stored>)>>,
    screens: HashMap<u32, u32>,
    rows: HashMap<u32, Entry>,
    pub(super) actions: HashMap<u32, Action>,
}

impl App {
    pub(super) fn preference_key(&mut self, context: u32, id: u32) -> Result<String> {
        if context == 0 || id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少設定來源或名稱");
        }
        let name = self.text(id)?;
        if name.contains(['\0', '/']) {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "設定名稱含有路徑或空字元",
            );
        }
        Ok(if self.device_storage(context)? {
            format!("\0de/{name}")
        } else {
            name
        })
    }
    pub(super) fn relocate_preferences(
        &mut self,
        to: u32,
        from: Option<u32>,
        name: u32,
    ) -> Result<u32> {
        let dest = self.preference_key(to, name)?;
        if let Some(context) = from {
            let src = self.preference_key(context, name)?;
            if src == dest || !self.preferences.contains_key(&src) {
                return Ok(1);
            }
            self.charge(dest.len() + 64)?;
            let values = self.preferences.remove(&src).unwrap();
            self.preferences.insert(dest.clone(), values);
            self.preference_ui.groups.remove(&src);
        } else {
            self.preferences.remove(&dest);
        }
        self.preference_ui.groups.remove(&dest);
        Ok(1)
    }
    pub(super) fn preference_group(&mut self, group: &str) -> Result<u32> {
        if let Some(&id) = self.preference_ui.groups.get(group) {
            return Ok(id);
        }
        self.charge(group.len() + 64)?;
        let id = self.named("Landroid/content/SharedPreferences;", group)?;
        self.preference_ui.groups.insert(group.to_owned(), id);
        Ok(id)
    }
    fn notify_preferences(&mut self, group: &str, keys: Vec<String>) -> Result<()> {
        let Some(&id) = self.preference_ui.groups.get(group) else {
            return Ok(());
        };
        let listeners = self.obj(id)?.items.clone();
        if listeners.is_empty() || keys.is_empty() {
            return Ok(());
        }
        ensure!(
            keys.len().saturating_mul(listeners.len()) <= 4096,
            "設定通知過多"
        );
        let main = self.current_thread()? == self.main_thread()?;
        for name in keys {
            let key = self.string(&name)?;
            for &listener in &listeners {
                let task = concurrent::Task::Preference(listener, id, key);
                if main {
                    self.run_task(task)?
                } else {
                    self.enqueue_main(task, 0, false)?;
                }
            }
        }
        Ok(())
    }
    fn same_preference(&self, a: Option<Stored>, b: Option<Stored>) -> Result<bool> {
        Ok(match (a, b) {
            (Some(Stored::Text(x)), Some(Stored::Text(y))) => self.equal(x, y),
            (Some(Stored::Set(x)), Some(Stored::Set(y))) => {
                let l = &self.obj(x)?.items;
                let r = &self.obj(y)?.items;
                if l.len() != r.len() {
                    return Ok(false);
                }
                let keys = r
                    .iter()
                    .map(|i| self.obj(*i).map(|o| o.text.as_str()))
                    .collect::<Result<std::collections::HashSet<_>>>()?;
                l.iter()
                    .all(|i| self.obj(*i).is_ok_and(|o| keys.contains(o.text.as_str())))
            }
            (Some(Stored::Float(x)), Some(Stored::Float(y))) => {
                x == y || (f32::from_bits(x).is_nan() && f32::from_bits(y).is_nan())
            }
            _ => a == b,
        })
    }
    pub(super) fn stored_map(&mut self, id: u32) -> Result<u32> {
        let data = self
            .preferences
            .get(&self.obj(id)?.text)
            .cloned()
            .unwrap_or_default();
        self.charge(data.len() * 8)?;
        let mut pairs = Vec::with_capacity(data.len() * 2);
        for (key, stored) in data {
            pairs.push(self.string(&key)?);
            pairs.push(match stored {
                Stored::Text(v) | Stored::Set(v) => v,
                Stored::Int(v) => self.box_result("I", v.into())?,
                Stored::Boolean(v) => self.box_result("Z", v.into())?,
                Stored::Float(v) => self.box_result("F", v.into())?,
                Stored::Long(v) => self.box_result("J", v)?,
            });
        }
        let map = self.named("Ljava/util/HashMap;", "")?;
        self.obj_mut(map)?.items = pairs;
        Ok(map)
    }
    pub(super) fn stored_value(&mut self, op: &str, args: &[u32]) -> Result<u64> {
        let [id, key, rest @ ..] = args else {
            bail!("缺少設定索引")
        };
        let group = &self.obj(*id)?.text;
        let key = &self.obj(*key)?.text;
        let value = self
            .preferences
            .get(group)
            .and_then(|m| m.get(key))
            .copied();
        if op == "contains" {
            return Ok(u64::from(value.is_some()));
        }
        match (op, value) {
            ("getLong", None) => api::pair(rest, 0),
            (_, None) => Ok(u64::from(*rest.first().context("缺少設定預設值")?)),
            ("getString", Some(Stored::Text(v)))
            | ("getStringSet", Some(Stored::Set(v)))
            | ("getInt", Some(Stored::Int(v)))
            | ("getFloat", Some(Stored::Float(v)))
            | ("getBoolean", Some(Stored::Boolean(v))) => Ok(v.into()),
            ("getLong", Some(Stored::Long(v))) => Ok(v),
            _ => self.exception("Ljava/lang/ClassCastException;", "偏好設定型別不符"),
        }
    }
    pub(super) fn editor(&mut self, op: &str, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少設定編輯器")?;
        if op == "clear" {
            self.obj_mut(id)?.scalar = 1;
            return Ok(id);
        }
        if matches!(op, "apply" | "commit") {
            let group = self.obj(id)?.text.clone();
            let clear = std::mem::take(&mut self.obj_mut(id)?.scalar) != 0;
            if clear {
                self.preferences.entry(group.clone()).or_default().clear();
            }
            // 只提交每個鍵的最後一筆值。回呼開始前須完成整批異動。
            let mut seen = std::collections::HashSet::new();
            let mut changed = Vec::new();
            for (key, value) in self
                .preference_ui
                .edits
                .remove(&id)
                .unwrap_or_default()
                .into_iter()
                .rev()
            {
                if !seen.insert(key.clone()) {
                    continue;
                }
                let old = self
                    .preferences
                    .get(&group)
                    .and_then(|d| d.get(&key))
                    .copied();
                if self.same_preference(old, value)? {
                    continue;
                }
                let data = self.preferences.entry(group.clone()).or_default();
                if let Some(v) = value {
                    data.insert(key.clone(), v);
                } else {
                    data.remove(&key);
                }
                changed.push(key);
            }
            self.notify_preferences(&group, changed)?;
            return Ok((op == "commit").into());
        }
        let name = self.obj(*args.get(1).context("缺少索引鍵")?)?.text.clone();
        let value = if op == "remove" {
            0
        } else {
            *args.get(2).context("缺少設定值")?
        };
        let change = match op {
            "remove" => None,
            "putString" | "putStringSet" if value == 0 => None,
            "putString" => Some(Stored::Text(value)),
            "putStringSet" => {
                let ty = "Ljava/util/HashSet;";
                let copy = self.named(ty, "")?;
                self.api(
                    &Member::new(ty, "<init>", "(Ljava/util/Collection;)V"),
                    &[copy, value],
                )?;
                Some(Stored::Set(copy))
            }
            "putLong" => Some(Stored::Long(api::pair(args, 2)?)),
            "putBoolean" => Some(Stored::Boolean(value)),
            "putFloat" => Some(Stored::Float(value)),
            "putInt" => Some(Stored::Int(value)),
            _ => bail!("尚未支援此偏好設定編輯操作"),
        };
        self.charge(name.len() + 64)?;
        self.preference_ui
            .edits
            .entry(id)
            .or_default()
            .push((name, change));
        Ok(id)
    }
    fn pref_text(&mut self, tag: &xml::Tag, key: &str) -> Result<Option<String>> {
        let Some(attr) = tag.attrs.get(key) else {
            return Ok(None);
        };
        let v = self.resolve_attr(attr.clone())?;
        Ok(Some(match v.kind {
            16 | 17 => (v.data as i32).to_string(),
            18 => (v.data != 0).to_string(),
            _ => v.text.context("偏好設定文字格式不符")?,
        }))
    }
    fn load_preferences(&mut self, owner: u32, res: u32) -> Result<()> {
        ensure!(
            !self.preference_ui.screens.contains_key(&owner),
            "尚未支援合併設定畫面"
        );
        let path = self.res_text(res)?;
        let xml = self.file(&path)?;
        let mut tags = Vec::new();
        xml::walk(&xml, |t| {
            if tags.len() >= 256 || t.depth > 16 {
                return None;
            }
            tags.push(t);
            Some(())
        })
        .context("設定 XML 資料無效")?;
        ensure!(
            tags.first().is_some_and(|t| t.name == "PreferenceScreen"),
            "缺少 PreferenceScreen"
        );
        let screen = self.named(SCREEN, "")?;
        let root = self.named("Landroid/widget/LinearLayout;", "")?;
        self.preference_ui.screens.insert(owner, screen);
        let mut groups = vec![true];
        for tag in tags.into_iter().skip(1) {
            groups.truncate(tag.depth - 1);
            let enabled = *groups.last().context("設定層級無效")? && tag.data("enabled") != Some(0);
            let title = self.pref_text(&tag, "title")?.unwrap_or_default();
            if tag.name == "PreferenceCategory" {
                groups.push(enabled);
                let heading = self.named("Landroid/widget/TextView;", &title)?;
                self.view_mut(heading)?.background = Some(0xff304667);
                self.view_mut(root)?.children.push(heading);
                continue;
            }
            let kind = match tag.name.as_str() {
                "Preference" => Kind::Action,
                "CheckBoxPreference" | "SwitchPreference" => Kind::Toggle,
                "EditTextPreference" => Kind::Text,
                "RingtonePreference" => Kind::Ringtone,
                "ListPreference" => {
                    let labels = self.string_array(tag.data("entries").context("缺少清單選項")?)?;
                    let values =
                        self.string_array(tag.data("entryValues").context("缺少清單值")?)?;
                    let n = self.obj(labels)?.items.len();
                    ensure!(
                        (1..=128).contains(&n) && n == self.obj(values)?.items.len(),
                        "清單選項和值不符"
                    );
                    Kind::List { labels, values }
                }
                _ => bail!("尚未支援偏好設定元件 {}", tag.name),
            };
            let key = self.pref_text(&tag, "key")?.unwrap_or_default();
            let dependency = self.pref_text(&tag, "dependency")?;
            let dialog_title = self
                .pref_text(&tag, "dialogTitle")?
                .unwrap_or_else(|| title.clone());
            self.charge(
                key.len() * 2
                    + title.len()
                    + dialog_title.len()
                    + dependency.as_ref().map_or(0, String::len)
                    + 192,
            )?;
            if !key.is_empty()
                && !self
                    .preferences
                    .get("")
                    .is_some_and(|p| p.contains_key(&key))
                && let Some(value) = self.pref_text(&tag, "defaultValue")?
            {
                let value = if matches!(kind, Kind::Toggle) {
                    Stored::Boolean(u32::from(value == "true" || value == "1"))
                } else {
                    Stored::Text(self.string(&value)?)
                };
                self.preferences
                    .entry(String::new())
                    .or_default()
                    .insert(key.clone(), value);
            }
            let id = self.named(&format!("Landroid/preference/{};", tag.name), &key)?;
            let view = self.named(
                if matches!(kind, Kind::Toggle) {
                    "Landroid/widget/CheckBox;"
                } else {
                    "Landroid/widget/TextView;"
                },
                "",
            )?;
            self.view_mut(root)?.children.push(view);
            self.obj_mut(screen)?.items.push(id);
            let enabled = enabled && tag.data("selectable") != Some(0);
            self.preference_ui.rows.insert(
                id,
                Entry {
                    screen,
                    view,
                    key,
                    title,
                    kind,
                    dialog_title,
                    dependency,
                    enabled,
                    listener: 0,
                },
            );
        }
        self.root = root;
        self.refresh_preferences(screen)
    }
    fn pref_value(&self, key: &str) -> u32 {
        self.preferences
            .get("")
            .and_then(|m| m.get(key))
            .copied()
            .map_or(0, Stored::ui)
    }
    fn refresh_preferences(&mut self, screen: u32) -> Result<()> {
        for id in self.obj(screen)?.items.clone() {
            let entry = &self.preference_ui.rows[&id];
            let view = entry.view;
            let value = self.pref_value(&entry.key);
            let enabled = entry.enabled
                && entry
                    .dependency
                    .as_ref()
                    .is_none_or(|key| self.pref_value(key) != 0);
            let current = match entry.kind {
                Kind::List { labels, values } if value != 0 => {
                    let values = &self.obj(values)?.items;
                    values
                        .iter()
                        .position(|&v| self.equal(v, value))
                        .map_or(0, |i| self.objects[labels as usize].items[i])
                }
                Kind::Text => value,
                _ => 0,
            };
            let mut title = entry.title.clone();
            if current != 0 {
                title.push_str("    ");
                title.push_str(&self.obj(current)?.text);
            }
            ensure!(title.len() <= 65536, "設定文字過長");
            self.charge(title.len().saturating_sub(self.obj(view)?.text.len()))?;
            self.obj_mut(view)?.text = title;
            let checked = value != 0 && self.obj(view)?.is_toggle();
            let obj = self.view_mut(view)?;
            obj.checked = checked;
            obj.color = (!enabled).then_some(0xff949aa5);
            obj.disabled = !enabled;
            if enabled {
                self.preference_ui.actions.insert(view, Action::Open(id));
            } else {
                self.preference_ui.actions.remove(&view);
            }
        }
        Ok(())
    }
    pub(super) fn preferences_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少偏好設定物件")?;
        let screen = if m.owner == ACTIVITY {
            self.preference_ui.screens.get(&id).copied().unwrap_or(0)
        } else {
            id
        };
        match (m.name.as_str(), m.sig.as_str(), params) {
            ("addPreferencesFromResource", "(I)V", [res]) => self.load_preferences(id, *res)?,
            ("getPreferenceScreen", "()Landroid/preference/PreferenceScreen;", []) => {
                return Ok(screen);
            }
            (
                "findPreference",
                "(Ljava/lang/CharSequence;)Landroid/preference/Preference;",
                [key],
            ) => {
                if screen == 0 {
                    return Ok(0);
                }
                let key = &self.obj(*key)?.text;
                return Ok(self
                    .obj(screen)?
                    .items
                    .iter()
                    .copied()
                    .find(|id| {
                        self.preference_ui
                            .rows
                            .get(id)
                            .is_some_and(|e| &e.key == key)
                    })
                    .unwrap_or(0));
            }
            ("getKey", "()Ljava/lang/String;", []) => {
                return self.string(&self.obj(id)?.text.clone());
            }
            (
                "setOnPreferenceClickListener",
                "(Landroid/preference/Preference$OnPreferenceClickListener;)V",
                [listener],
            ) => {
                self.preference_ui
                    .rows
                    .get_mut(&id)
                    .context("無效偏好設定")?
                    .listener = *listener;
            }
            _ => bail!("尚未支援此偏好設定操作"),
        }
        Ok(0)
    }
    fn preference_button(&mut self, root: u32, title: &str, action: Action) -> Result<()> {
        let view = self.named("Landroid/widget/Button;", title)?;
        self.preference_ui.actions.insert(view, action);
        self.view_mut(root)?.children.push(view);
        Ok(())
    }
    fn save_preference(&mut self, id: u32, value: u32) -> Result<()> {
        let entry = self.preference_ui.rows.get(&id).context("無效的偏好設定")?;
        let (screen, key) = (entry.screen, entry.key.clone());
        let value = if matches!(entry.kind, Kind::Toggle) {
            Stored::Boolean(value)
        } else {
            Stored::Text(value)
        };
        ensure!(!key.is_empty(), "偏好設定缺少索引鍵");
        self.charge(key.len())?;
        let old = self
            .preferences
            .entry(String::new())
            .or_default()
            .insert(key.clone(), value);
        if !self.same_preference(old, Some(value))? {
            self.notify_preferences("", vec![key])?;
        }
        self.refresh_preferences(screen)
    }
    pub(super) fn click_preference(&mut self, action: Action) -> Result<bool> {
        let id = match action {
            Action::Open(id) => id,
            other => {
                let dialog = self.dialogs.last().context("找不到設定對話框")?.0;
                self.dismiss(dialog)?;
                match other {
                    Action::Commit(id, editor) => {
                        let value = self.string(&self.obj(editor)?.text.clone())?;
                        self.save_preference(id, value)?;
                    }
                    Action::Select(id, value) => self.save_preference(id, value)?,
                    Action::Cancel => (),
                    Action::Open(_) => unreachable!(),
                }
                return Ok(true);
            }
        };
        let entry = self.preference_ui.rows.get(&id).context("找不到偏好設定")?;
        let value = self.pref_value(&entry.key);
        let (kind, listener, title) = (entry.kind, entry.listener, entry.dialog_title.clone());
        match kind {
            Kind::Toggle => self.save_preference(id, (value == 0).into())?,
            Kind::Action => (),
            Kind::Ringtone => {
                return self.exception(
                    "Landroid/content/ActivityNotFoundException;",
                    "沒有可處理鈴聲選取的 Activity",
                );
            }
            Kind::Text | Kind::List { .. } => {
                ensure!(self.dialogs.len() < 16, "對話框過多");
                let dialog = self.named("Landroid/app/AlertDialog;", "")?;
                let root = self.named("Landroid/widget/LinearLayout;", "")?;
                let heading = self.named("Landroid/widget/TextView;", &title)?;
                self.view_mut(root)?.children.push(heading);
                if let Kind::List { labels, values } = kind {
                    for (i, key) in self.obj(values)?.items.clone().into_iter().enumerate() {
                        let name = self.obj(self.obj(labels)?.items[i])?.text.clone();
                        let prefix = if self.equal(key, value) { "✓ " } else { "" };
                        self.preference_button(
                            root,
                            &format!("{prefix}{name}"),
                            Action::Select(id, key),
                        )?;
                    }
                } else {
                    let text = if value == 0 {
                        String::new()
                    } else {
                        self.obj(value)?.text.clone()
                    };
                    let field = self.named("Landroid/widget/EditText;", &text)?;
                    self.view_mut(root)?.children.push(field);
                    self.focus = field;
                    self.preference_button(root, "OK", Action::Commit(id, field))?;
                }
                self.preference_button(root, "Cancel", Action::Cancel)?;
                self.dialogs.push((dialog, self.root, Some(0)));
                self.root = root;
            }
        }
        if listener != 0 {
            self.invoke(
                &Member::new(
                    "Landroid/preference/Preference$OnPreferenceClickListener;",
                    "onPreferenceClick",
                    "(Landroid/preference/Preference;)Z",
                ),
                &[listener, id],
                0x72,
            )?;
        }
        Ok(true)
    }
}

// 主機端只接受使用者明確指定的路徑，應用程式提供的群組名和鍵均當作資料。
// 偏好檔不保存主機權限、登入帳戶、執行中物件或原生指標。
#[derive(serde::Serialize, serde::Deserialize)]
enum SavedValue {
    Text(String),
    Set(Vec<Option<String>>),
    Boolean(bool),
    Int(u32),
    Float(u32),
    Long(u64),
}
#[derive(serde::Serialize, serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct SavedPreferences {
    version: u32,
    owner: String,
    values: HashMap<String, HashMap<String, SavedValue>>,
}
const PROFILE_BYTES: u64 = 8 * 1024 * 1024;
pub(super) struct Profile<'a> {
    path: &'a Path,
    owner: String,
    _lock: std::fs::File,
}
impl<'a> Profile<'a> {
    pub(super) fn open(app: &mut App, path: &'a Path) -> Result<Self> {
        use std::io::Read;
        use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
        let owner = app.settings_owner()?;
        let mut lock_name = path.as_os_str().to_owned();
        lock_name.push(".lock");
        let lock = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(lock_name)?;
        let meta = lock.metadata()?;
        ensure!(
            meta.is_file() && meta.uid() == unsafe { libc::geteuid() } && meta.mode() & 0o077 == 0,
            "偏好設定鎖檔需為本人專用的一般檔案"
        );
        lock.try_lock()
            .context("這份偏好設定正由其他工作階段使用")?;
        let profile = Self {
            path,
            owner,
            _lock: lock,
        };
        let file = match std::fs::OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(path)
        {
            Ok(f) => f,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(profile),
            Err(e) => return Err(e.into()),
        };
        let meta = file.metadata()?;
        ensure!(
            meta.is_file()
                && meta.uid() == unsafe { libc::geteuid() }
                && meta.mode() & 0o077 == 0
                && meta.len() <= PROFILE_BYTES,
            "偏好檔需為本人專用的一般檔案，且不超過 8 MiB"
        );
        let mut buf = Vec::new();
        file.take(PROFILE_BYTES + 1).read_to_end(&mut buf)?;
        ensure!(buf.len() as u64 <= PROFILE_BYTES, "偏好檔過大");
        let saved: SavedPreferences =
            serde_json::from_slice(&buf).map_err(|_| anyhow::anyhow!("無效的偏好設定資料"))?;
        ensure!(
            saved.version == 1 && saved.owner == profile.owner,
            "偏好檔版本、套件或簽署者不符"
        );
        app.restore_preferences(saved.values)?;
        Ok(profile)
    }
    pub(super) fn save(self, app: &App) -> Result<()> {
        let saved = SavedPreferences {
            version: 1,
            owner: self.owner,
            values: app.export_preferences()?,
        };
        let dir = self
            .path
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or(Path::new("."));
        let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
        serde_json::to_writer(&mut tmp, &saved)?;
        ensure!(
            tmp.as_file().metadata()?.len() <= PROFILE_BYTES,
            "偏好設定過大，保留先前版本"
        );
        tmp.as_file().sync_all()?;
        tmp.persist(self.path)?;
        Ok(())
    }
}
type Groups = HashMap<String, HashMap<String, SavedValue>>;
impl App {
    fn export_preferences(&self) -> Result<Groups> {
        let mut out = HashMap::new();
        let mut count = 0;
        for (group, pairs) in &self.preferences {
            count += 1 + pairs.len();
            ensure!(count <= 65536, "偏好項目過多");
            let mut values = HashMap::new();
            for (key, &value) in pairs {
                let data = match value {
                    Stored::Text(id) => SavedValue::Text(self.obj(id)?.text.clone()),
                    Stored::Boolean(v) => SavedValue::Boolean(v != 0),
                    Stored::Int(v) => SavedValue::Int(v),
                    Stored::Long(v) => SavedValue::Long(v),
                    Stored::Float(v) => SavedValue::Float(v),
                    Stored::Set(id) => {
                        count += self.obj(id)?.items.len();
                        ensure!(count <= 65536, "偏好集合過大");
                        let mut set = vec![];
                        for &item in &self.obj(id)?.items {
                            set.push(if item == 0 {
                                None
                            } else {
                                Some(self.obj(item)?.text.clone())
                            });
                        }
                        SavedValue::Set(set)
                    }
                };
                values.insert(key.clone(), data);
            }
            out.insert(group.clone(), values);
        }
        Ok(out)
    }
    fn restore_preferences(&mut self, input: Groups) -> Result<()> {
        let mut count = 0;
        for (group, pairs) in input {
            count += 1 + pairs.len();
            ensure!(count <= 65536, "偏好項目過多");
            self.charge(group.len() + 64)?;
            let mut values = HashMap::new();
            for (key, data) in pairs {
                self.charge(key.len() + 64)?;
                let value = match data {
                    SavedValue::Text(s) => Stored::Text(self.string(&s)?),
                    SavedValue::Boolean(v) => Stored::Boolean(v.into()),
                    SavedValue::Int(v) => Stored::Int(v),
                    SavedValue::Long(v) => Stored::Long(v),
                    SavedValue::Float(v) => Stored::Float(v),
                    SavedValue::Set(items) => {
                        count += items.len();
                        ensure!(count <= 65536, "偏好集合過大");
                        self.charge(items.len() * 4)?;
                        let id = self.named("Ljava/util/HashSet;", "")?;
                        for s in items {
                            let v = if let Some(s) = s { self.string(&s)? } else { 0 };
                            self.obj_mut(id)?.items.push(v);
                        }
                        Stored::Set(id)
                    }
                };
                values.insert(key, value);
            }
            self.preferences.insert(group, values);
        }
        Ok(())
    }
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_saved_preferences() -> Result<()> {
    let mut a = compatibility_tests::fixture()?;
    let mut b = compatibility_tests::fixture()?;
    assert!(a.settings_owner().is_err());
    let word = a.string("測試")?;
    let set = a.named("Ljava/util/HashSet;", "")?;
    a.obj_mut(set)?.items = vec![0, word];
    let group = String::from("\0de/sample");
    a.preferences.insert(
        group.clone(),
        HashMap::from([
            ("文字".to_string(), Stored::Text(word)),
            ("集合".to_string(), Stored::Set(set)),
            ("布林".to_string(), Stored::Boolean(1)),
            ("浮點".to_string(), Stored::Float(f32::NAN.to_bits())),
            ("長整數".to_string(), Stored::Long(u64::MAX)),
            ("整數".to_string(), Stored::Int(u32::MAX)),
        ]),
    );
    let snapshot = serde_json::to_value(a.export_preferences()?)?;
    b.string("保留不同物件編號")?;
    b.restore_preferences(serde_json::from_value(snapshot.clone())?)?;
    assert_eq!(serde_json::to_value(b.export_preferences()?)?, snapshot);
    assert_ne!(
        a.preferences[&group]["文字"].ui(),
        b.preferences[&group]["文字"].ui()
    );
    Ok(())
}
