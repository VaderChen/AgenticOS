//! 系統服務只保存此工作階段的狀態。名稱與型別查詢共用實例。
use super::*;
pub(super) const PACKAGE_INFO: &str = "Landroid/content/pm/PackageInfo;";
pub(super) const APP_INFO: &str = "Landroid/content/pm/ApplicationInfo;";
pub(super) const USERS: &str = "Landroid/os/UserManager;";
pub(super) const HANDLE: &str = "Landroid/os/UserHandle;";
pub(super) const APP_UID: u32 = 10_000;
pub(super) const SHORTCUTS: &str = "Landroid/content/pm/ShortcutManager;";
pub(super) const BUILDER: &str = "Landroid/content/pm/ShortcutInfo$Builder;";
pub(super) const INFO: &str = "Landroid/content/pm/ShortcutInfo;";
pub(super) const ICON: &str = "Landroid/graphics/drawable/Icon;";
pub(super) const INFLATER: &str = "Landroid/view/LayoutInflater;";
pub(super) const LOCATION: &str = "Landroid/location/LocationManager;";
pub(super) const WIDGETS: &str = "Landroid/appwidget/AppWidgetManager;";
pub(super) const REQUEST: &str = "Landroid/net/NetworkRequest;";
pub(super) const NET_BUILDER: &str = "Landroid/net/NetworkRequest$Builder;";
pub(super) const CONNECTIVITY: &str = "Landroid/net/ConnectivityManager;";
pub(super) const NETWORK_CALLBACK: &str = "Landroid/net/ConnectivityManager$NetworkCallback;";
pub(super) const ACCOUNT: &str = "Landroid/accounts/Account;";
pub(super) const RESTRICTIONS: &str = "Landroid/content/RestrictionsManager;";
// 限制單一 Application 或元件的中繼資料數量，整份清單另受位元組上限保護。
const METADATA_LIMIT: usize = 1024;
pub(super) const POLICY: &str = "Landroid/app/admin/DevicePolicyManager;";
pub(super) const ACCOUNT_FUTURE: &str = "Landroid/accounts/AccountManagerFuture;";
pub(super) const ACCOUNTS: &str = "Landroid/accounts/AccountManager;";
pub(super) fn string_hash(value: &str) -> u32 {
    value
        .encode_utf16()
        .fold(0u32, |h, c| h.wrapping_mul(31).wrapping_add(c.into()))
}
pub(super) const WINDOW: &str = "Landroid/view/WindowManager;";
pub(super) const CAMERAS: &str = "Landroid/hardware/camera2/CameraManager;";
pub(super) const DISPLAYS: &str = "Landroid/hardware/display/DisplayManager;";
pub(super) const UI_MANAGER: &str = "Landroid/app/UiModeManager;";
// 桌面工作階段是一般顯示模式，夜間設定關閉。服務及組態共用同一值。
pub(super) const UI_MODE: u32 = 0x11;
pub(super) const CAPTIONS: &str = "Landroid/view/accessibility/CaptioningManager;";
pub(super) const CAPTION_STYLE: &str =
    "Landroid/view/accessibility/CaptioningManager$CaptionStyle;";
const COMPONENTS: [(u32, &str, &str, &str, &str); 4] = [
    (
        1,
        "activity",
        "getActivityInfo",
        "activities",
        "Landroid/content/pm/ActivityInfo;",
    ),
    (
        2,
        "receiver",
        "getReceiverInfo",
        "receivers",
        "Landroid/content/pm/ActivityInfo;",
    ),
    (
        4,
        "service",
        "getServiceInfo",
        "services",
        "Landroid/content/pm/ServiceInfo;",
    ),
    (
        8,
        "provider",
        "getProviderInfo",
        "providers",
        "Landroid/content/pm/ProviderInfo;",
    ),
];
struct Declaration {
    bit: u32,
    name: String,
    tag: xml::Tag,
    enabled: bool,
    filtered: bool,
    values: Vec<xml::Tag>,
}
const SERVICES: &[(&str, &str)] = &[
    ("appwidget", WIDGETS),
    ("storage", storage::MANAGER),
    ("storagestats", storage::STAT_MANAGER),
    ("uimode", UI_MANAGER),
    ("notification", notifications::MANAGER),
    ("captioning", CAPTIONS),
    ("account", ACCOUNTS),
    ("device_policy", POLICY),
    ("restrictions", RESTRICTIONS),
    ("window", WINDOW),
    ("input", input_devices::MANAGER),
    ("vibrator", "Landroid/os/Vibrator;"),
    ("display", DISPLAYS),
    ("camera", CAMERAS),
    ("alarm", pending_intent::ALARM),
    ("jobscheduler", jobs::SCHEDULER),
    ("user", USERS),
    (
        "input_method",
        "Landroid/view/inputmethod/InputMethodManager;",
    ),
    ("autofill", "Landroid/view/autofill/AutofillManager;"),
    (
        "accessibility",
        "Landroid/view/accessibility/AccessibilityManager;",
    ),
    ("activity", "Landroid/app/ActivityManager;"),
    ("phone", "Landroid/telephony/TelephonyManager;"),
    ("location", LOCATION),
    ("appops", "Landroid/app/AppOpsManager;"),
    ("connectivity", CONNECTIVITY),
    ("wifi", power::WIFI),
    ("sensor", "Landroid/hardware/SensorManager;"),
    ("keyguard", "Landroid/app/KeyguardManager;"),
    ("media_router", audio::router::ROUTER),
    ("audio", "Landroid/media/AudioManager;"),
    ("batterymanager", power::BATTERY),
    ("power", "Landroid/os/PowerManager;"),
    ("clipboard", "Landroid/content/ClipboardManager;"),
    ("shortcut", SHORTCUTS),
    ("layout_inflater", INFLATER),
];

#[derive(Clone, Copy, Default)]
struct Shortcut {
    id: u32,
    label: u32,
    icon: u32,
    intent: u32,
}

#[derive(Default)]
pub(super) struct Services {
    pub(super) providers: content_provider::Registry,
    pub(super) importance_listeners: HashMap<u32, u32>,
    pub(super) package_contexts: HashMap<u32, (String, u32)>,
    pub(super) installed: HashMap<String, installed::Entry>,
    pub(super) notifications: notifications::Notifications,
    pub(super) input_device: u32,
    pub(super) webview_suffix: u32,
    pub(super) webview_disabled: bool,
    cache: HashMap<&'static str, u32>,
    inflaters: HashMap<u32, u32>,
    pub(super) extra_resources: HashMap<u32, String>,
    pub(super) resources: HashMap<u32, u32>,
    pub(super) themes: HashMap<u32, u32>,
    pub(super) theme_overrides: HashMap<u32, u32>,
    shortcuts: HashMap<u32, Shortcut>,
    dynamic: Vec<u32>,
    proxy_id: u32,
    network_callbacks: Vec<(u32, u32, u32)>,
    network_active: Vec<u32>,
    pub(super) camera_callbacks: HashMap<u32, u32>,
    pub(super) phone_listeners: HashMap<u32, (u32, u32)>,
    backup_dirty: bool,
    local_user: u32,
    pub(super) volume: u32,
    pub(super) loopback: u32,
    display_mode: u32,
    pub(super) tokens: HashMap<u32, pending_intent::Token>,
    pub(super) token_binders: HashMap<u32, u32>,
    pub(super) device_storage: std::collections::HashSet<u32>,
    pub(super) restricted_contexts: std::collections::HashSet<u32>,
    overrides: HashMap<String, u32>,
    // 僅在修改元件時索引清單。值區分可啟動的 Activity 和其他元件。
    components: Option<HashMap<String, bool>>,
    pub(super) jobs: jobs::Jobs,
    pub(super) broadcast: broadcast::State,
}

impl App {
    pub(super) fn enabled(&self, component: &str, default: bool) -> bool {
        let active = |name: &str, def| match self.services.overrides.get(name) {
            Some(1) => true,
            Some(_) => false,
            None => def,
        };
        active("", true) && active(component, default)
    }
    pub(super) fn activity_enabled(&self, name: &str) -> bool {
        let default = self.package.metadata["activities"]
            .as_array()
            .is_some_and(|a| a.iter().any(|s| s == name));
        (default
            || self
                .services
                .components
                .as_ref()
                .and_then(|map| map.get(name))
                == Some(&true))
            && self.enabled(name, default)
    }
    pub(super) fn enabled_setting(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (component, key, write) = match (m.name.as_str(), m.sig.as_str(), args) {
            ("getComponentEnabledSetting", "(Landroid/content/ComponentName;)I", [_, c]) => {
                (true, *c, None)
            }
            (
                "setComponentEnabledSetting",
                "(Landroid/content/ComponentName;II)V",
                [_, c, v, _],
            ) => (true, *c, Some(*v)),
            ("getApplicationEnabledSetting", "(Ljava/lang/String;)I", [_, p]) => (false, *p, None),
            ("setApplicationEnabledSetting", "(Ljava/lang/String;II)V", [_, p, v, _]) => {
                (false, *p, Some(*v))
            }
            _ => bail!("元件狀態參數無效"),
        };
        let pkg = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?
            .to_owned();
        let (target, name) = if component {
            let c = self.obj(key)?;
            ensure!(c.ty == activity::COMPONENT, "不是元件名稱");
            (self.obj(c.listener)?.text.clone(), c.text.clone())
        } else {
            (self.obj(key)?.text.clone(), String::new())
        };
        if target != pkg {
            if write.is_some() {
                return self.exception("Ljava/lang/SecurityException;", "不可修改其他套件");
            }
            if component {
                return Ok(0);
            }
            return self.exception("Ljava/lang/IllegalArgumentException;", "找不到此套件");
        }
        let Some(value) = write else {
            return Ok(self.services.overrides.get(&name).copied().unwrap_or(0));
        };
        if value > 4 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "無效的元件狀態");
        }
        if component {
            if self.services.components.is_none() {
                let bytes = package::read(
                    &mut self.package.archive,
                    "AndroidManifest.xml",
                    4 * 1024 * 1024,
                )?;
                let mut entries = HashMap::new();
                xml::walk(&bytes, |tag| {
                    if tag.depth == 3
                        && matches!(
                            tag.name.as_str(),
                            "service" | "activity" | "activity-alias" | "provider" | "receiver"
                        )
                        && let Some(class) = tag.text("name")
                    {
                        let full = if class.starts_with('.') {
                            format!("{pkg}{class}")
                        } else if !class.contains('.') {
                            format!("{pkg}.{class}")
                        } else {
                            class.to_owned()
                        };
                        entries.insert(full, tag.name == "activity");
                    }
                    Some(())
                })
                .context("無法讀取元件清單")?;
                self.charge(entries.keys().map(|s| s.len() + 96).sum())?;
                self.services.components = Some(entries);
            }
            if !self
                .services
                .components
                .as_ref()
                .unwrap()
                .contains_key(&name)
            {
                return self.exception("Ljava/lang/IllegalArgumentException;", "未宣告此元件");
            }
        }
        if value == 0 {
            self.services.overrides.remove(&name);
        } else {
            self.services.overrides.insert(name, value);
        }
        Ok(0)
    }
    // 工作階段的 /data/user/0 與 APP_UID 都屬於已解鎖的使用者 0。
    pub(super) fn user_handle(&mut self, user: u32) -> Result<u32> {
        if user == 0 && self.services.local_user != 0 {
            return Ok(self.services.local_user);
        }
        let id = self.named(HANDLE, "")?;
        self.obj_mut(id)?.scalar = user.into();
        if user == 0 {
            self.services.local_user = id
        }
        Ok(id)
    }
    pub(super) fn user_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        if m.owner == HANDLE && m.name == "myUserId" && m.sig == "()I" {
            return Ok(0);
        }
        let (&id, rest) = args.split_first().context("缺少使用者物件")?;
        let local = |who: u32| -> Result<bool> {
            let obj = self.obj(who)?;
            ensure!(obj.ty == HANDLE, "需要使用者控制代碼");
            Ok(obj.scalar == 0)
        };
        Ok(
            match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), rest) {
                (HANDLE, "describeContents", "()I", []) => 0,
                (HANDLE, "writeToParcel", "(Landroid/os/Parcel;I)V", [parcel, _]) => {
                    self.write_platform_parcelable(*parcel, id)?.into()
                }
                (
                    HANDLE,
                    "writeToParcel",
                    "(Landroid/os/UserHandle;Landroid/os/Parcel;)V",
                    [parcel],
                ) => {
                    let value = if id == 0 {
                        (-10000i32) as u32
                    } else {
                        self.obj(id)?.scalar as u32
                    };
                    self.parcel_int(*parcel, value)?;
                    0
                }
                (HANDLE, "readFromParcel", "(Landroid/os/Parcel;)Landroid/os/UserHandle;", []) => {
                    ensure!(self.obj(id)?.ty == parcel::PARCEL, "需要 Parcel");
                    let user = self.parcel_read(id, "I")? as u32;
                    if user as i32 == -10000 {
                        0
                    } else {
                        self.user_handle(user)?.into()
                    }
                }
                (HANDLE, "getUserHandleForUid", "(I)Landroid/os/UserHandle;", []) => {
                    self.user_handle(((id as i32) / 100000) as u32)?.into()
                }
                (HANDLE, "getUserId", "(I)I", []) => ((id as i32) / 100000) as u32 as u64,
                (HANDLE, "getAppId", "(I)I", []) => ((id as i32) % 100000) as u32 as u64,
                (HANDLE, "of", "(I)Landroid/os/UserHandle;", []) => self.user_handle(id)?.into(),
                (HANDLE, "equals", "(Ljava/lang/Object;)Z", [other]) => {
                    self.equal(id, *other).into()
                }
                (HANDLE, "isOwner" | "isSystem", "()Z", []) => local(id)?.into(),
                (HANDLE, "hashCode" | "getIdentifier", "()I", []) => self.obj(id)?.scalar,
                (HANDLE, "toString", "()Ljava/lang/String;", []) => self
                    .string(&format!("UserHandle{{{}}}", self.obj(id)?.scalar as i32))?
                    .into(),
                (USERS, "isSystemUser" | "isUserUnlocked" | "isAdminUser", "()Z", []) => 1,
                (USERS, "isManagedProfile" | "isGuestUser" | "isRestrictedProfile", "()Z", []) => 0,
                (USERS, "getUserCount", "()I", []) => 1,
                (USERS, "getUserProfiles", "()Ljava/util/List;", []) => {
                    let handle = self.user_handle(0)?;
                    let list = self.named("Ljava/util/ArrayList;", "")?;
                    self.obj_mut(list)?.items.push(handle);
                    list.into()
                }
                (USERS, "getUserForSerialNumber", "(J)Landroid/os/UserHandle;", [_, _]) => {
                    if api::pair(rest, 0)? == 0 {
                        self.user_handle(0)?.into()
                    } else {
                        0
                    }
                }
                (
                    USERS,
                    "isUserRunning" | "isUserRunningOrStopping" | "isUserUnlocked",
                    "(Landroid/os/UserHandle;)Z",
                    [who],
                ) => local(*who)?.into(),
                (USERS, "getSerialNumberForUser", "(Landroid/os/UserHandle;)J", [who]) => {
                    if local(*who)? { 0 } else { u64::MAX }
                }
                (USERS, "hasUserRestriction", "(Ljava/lang/String;)Z", [_]) => 0,
                (
                    USERS,
                    "getApplicationRestrictions",
                    "(Ljava/lang/String;)Landroid/os/Bundle;",
                    [package],
                ) => {
                    if *package == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
                    }
                    if Some(self.obj(*package)?.text.as_str())
                        != self.package.metadata["package"].as_str()
                    {
                        return self.exception(
                            "Ljava/lang/SecurityException;",
                            "不允許查詢其他套件的管理限制",
                        );
                    }
                    self.named(bundle::BUNDLE, "")?.into()
                }
                (USERS, "getUserRestrictions", "()Landroid/os/Bundle;", []) => {
                    self.named("Landroid/os/Bundle;", "")?.into()
                }
                _ => bail!("尚未支援此使用者管理操作"),
            },
        )
    }
    pub(super) fn backup(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("<init>", "(Landroid/content/Context;)V", [id, context]) => {
                if *context == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少備份環境");
                }
                let name = self.invoke(
                    &Member::new(
                        "Landroid/content/Context;",
                        "getPackageName",
                        "()Ljava/lang/String;",
                    ),
                    &[*context],
                    0x6e,
                )?;
                self.obj_mut(*id)?.listener = name as u32;
                Ok(0)
            }
            ("dataChanged", "()V", [id]) | ("dataChanged", "(Ljava/lang/String;)V", [id]) => {
                let package = if m.sig == "()V" {
                    self.obj(*id)?.listener
                } else {
                    *id
                };
                if package == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
                }
                if Some(self.obj(package)?.text.as_str())
                    != self.package.metadata["package"].as_str()
                {
                    return self
                        .exception("Ljava/lang/SecurityException;", "不允許其他套件的備份請求");
                }
                // 資料變更是通知，不代表備份完成。無傳輸服務時只記錄一次。
                if !self.services.backup_dirty && self.diagnostics.len() < 128 {
                    self.diagnostics
                        .push("收到套件資料變更，工作階段沒有備份傳輸服務".into());
                }
                self.services.backup_dirty = true;
                Ok(0)
            }
            ("requestRestore", "(Landroid/app/backup/RestoreObserver;)I", [_, _]) => Ok(u32::MAX),
            _ => bail!("尚未支援此備份操作"),
        }
    }
    pub(super) fn device_info(&mut self) -> Result<u32> {
        let ty = "Landroid/content/pm/ConfigurationInfo;";
        let id = self.named(ty, "")?;
        // 與預設 Configuration 相同的指標、桌面鍵盤及無方向鍵設定。
        // 繪圖目前走 CPU 畫布，不宣告任何 OpenGL ES 版本。
        self.info_fields(
            id,
            ty,
            &[
                ("reqTouchScreen", "I", 3),
                ("reqKeyboardType", "I", 2),
                ("reqNavigation", "I", 1),
                ("reqInputFeatures", "I", 1),
                ("reqGlEsVersion", "I", 0),
            ],
        )?;
        Ok(id)
    }
    pub(super) fn memory_info(&mut self, id: u32) -> Result<u32> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少記憶體資訊物件");
        }
        let ty = "Landroid/app/ActivityManager$MemoryInfo;";
        // 只報告本工作階段的配額，保留八分之一作為低記憶體警戒線。
        let total = MEMORY_MIB * 1024 * 1024;
        let free = total.saturating_sub(self.allocated as u32);
        let threshold = total / 8;
        self.info_fields(
            id,
            ty,
            &[
                ("totalMem", "J", total),
                ("availMem", "J", free),
                ("threshold", "J", threshold),
                ("lowMemory", "Z", u32::from(free < threshold)),
            ],
        )?;
        Ok(0)
    }

    pub(super) fn process_uid(&self) -> u32 {
        self.package.metadata["package"]
            .as_str()
            .and_then(|pkg| self.services.installed.get(pkg))
            .map_or(APP_UID, |e| e.uid)
    }
    // 與工作階段的套件表共用 UID。不查詢主機程序，唯讀安裝項目不算執行中。
    pub(super) fn uid_importance(&self, uid: u32) -> u32 {
        if uid == APP_UID {
            return 100;
        }
        if uid == self.process_uid()
            || self.services.providers.processes.keys().any(|pkg| {
                self.services
                    .installed
                    .get(pkg)
                    .is_some_and(|e| e.uid == uid)
            })
        {
            return 300;
        }
        1000
    }
    pub(super) fn notify_importance(&mut self, uid: u32, old: u32, new: u32) -> Result<()> {
        let mut listeners = self
            .services
            .importance_listeners
            .iter()
            .filter_map(|(&id, &limit)| ((old <= limit) != (new <= limit)).then_some(id))
            .collect::<Vec<_>>();
        listeners.sort_unstable();
        for id in listeners {
            self.enqueue_main(concurrent::Task::Importance(id, uid, new), 0, false)?;
        }
        Ok(())
    }
    pub(super) fn process_info(&mut self, id: u32) -> Result<()> {
        // 每個 APK 工作階段只有自己的應用程式程序，不列舉主機程序。
        let name = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?
            .to_owned();
        let name = self.string(&name)?;
        let packages = self.array("[Ljava/lang/String;", 1)?;
        self.obj_mut(packages)?.items[0] = name;
        self.info_fields(
            id,
            "Landroid/app/ActivityManager$RunningAppProcessInfo;",
            &[
                ("uid", "I", self.process_uid()),
                ("pid", "I", std::process::id()),
                ("importance", "I", self.uid_importance(self.process_uid())),
                ("processName", "Ljava/lang/String;", name),
                ("pkgList", "[Ljava/lang/String;", packages),
            ],
        )
    }
    fn info_fields(&mut self, id: u32, owner: &str, fields: &[(&str, &str, u32)]) -> Result<()> {
        for &(key, ty, value) in fields {
            let field = Member::new(owner, key, ty);
            if !self.obj(id)?.fields.contains_key(&field) {
                self.charge(160)?;
            }
            self.obj_mut(id)?.fields.insert(field, value.into());
        }
        Ok(())
    }
    pub(super) fn application_label(&mut self, app: u32) -> Result<u32> {
        if app == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少應用程式資訊");
        }
        let info = self.obj(app)?;
        ensure!(info.ty == APP_INFO, "需要 ApplicationInfo");
        let field = |k: &str, s: &str| {
            info.fields
                .get(&Member::new(APP_INFO, k, s))
                .copied()
                .unwrap_or(0) as u32
        };
        let label = field("nonLocalizedLabel", "Ljava/lang/CharSequence;");
        if label != 0 {
            return Ok(label);
        }
        let res = field("labelRes", "I");
        let name = field("name", "Ljava/lang/String;");
        let package = field("packageName", "Ljava/lang/String;");
        if res != 0
            && package != 0
            && self.package.metadata["package"].as_str() == Some(&self.obj(package)?.text)
        {
            let text = self.res_text(res)?;
            return self.string(text.trim());
        }
        Ok(if name != 0 { name } else { package })
    }

    fn metadata_bundle(&mut self, values: Vec<xml::Tag>) -> Result<u32> {
        let metadata = if values.is_empty() {
            0
        } else {
            self.named(bundle::BUNDLE, "")?
        };
        for item in values {
            let key = self.string(item.text("name").context("元件資料缺少名稱")?)?;
            let (method, t, value) = if let Some(id) = item.data("resource") {
                ("putInt", "I", id)
            } else {
                let a =
                    self.resolve_attr(item.attrs.get("value").context("元件資料缺少值")?.clone())?;
                match a.kind {
                    3 => (
                        "putString",
                        "Ljava/lang/String;",
                        self.string(a.text.as_deref().unwrap_or(""))?,
                    ),
                    18 => ("putBoolean", "Z", (a.data != 0) as u32),
                    4 => ("putFloat", "F", a.data),
                    16..=31 => ("putInt", "I", a.data),
                    _ => bail!("元件資料型別尚未支援"),
                }
            };
            self.bundle(
                &Member::new(bundle::BUNDLE, method, &format!("(Ljava/lang/String;{t})V")),
                &[metadata, key, value],
            )?;
        }
        Ok(metadata)
    }

    fn application_metadata(&mut self, foreign: Option<&str>) -> Result<u32> {
        let bytes = if let Some(name) = foreign {
            self.services.installed[name].manifest.clone()
        } else {
            package::read(
                &mut self.package.archive,
                "AndroidManifest.xml",
                4 * 1024 * 1024,
            )?
        };
        let mut values = Vec::new();
        let mut application = false;
        xml::walk(&bytes, |tag| {
            if tag.depth <= 2 {
                application = tag.depth == 2 && tag.name == "application";
            }
            if application && tag.depth == 3 && tag.name == "meta-data" {
                if values.len() >= METADATA_LIMIT {
                    return None;
                }
                values.push(tag);
            }
            Some(())
        })
        .context("無法讀取應用程式中繼資料")?;
        self.metadata_bundle(values)
    }

    // 此表只供 PackageManager 查詢。權限核發獨立由 platform_permission 等檢查處理。
    pub(super) fn permission_info(&mut self, name: u32) -> Result<u32> {
        const TY: &str = "Landroid/content/pm/PermissionInfo;";
        static PERMISSIONS: std::sync::LazyLock<HashMap<&str, (u32, &str)>> =
            std::sync::LazyLock::new(|| {
                include_str!("../../../../assets/android-permissions.tsv")
                    .lines()
                    .map(|row| {
                        let mut fields = row.split('\t');
                        let key = fields.next().unwrap();
                        let flags = fields.next().unwrap().parse().unwrap();
                        (key, (flags, fields.next().unwrap()))
                    })
                    .collect()
            });
        if name == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "權限名稱不可為空");
        }
        let key = self.obj(name)?.text.clone();
        let (level, group, package) = if let Some(&(level, group)) = PERMISSIONS.get(key.as_str()) {
            (level, group, "android".to_owned())
        } else if self.package.metadata["private_signature_permissions"]
            .as_array()
            .is_some_and(|list| list.iter().any(|p| p.as_str() == Some(&key)))
        {
            (2, "-", self.local_package_name(None)?)
        } else {
            return self.exception(
                "Landroid/content/pm/PackageManager$NameNotFoundException;",
                &key,
            );
        };
        let id = self.named(TY, "")?;
        let pkg = self.string(&package)?;
        let group = if group == "-" { 0 } else { self.string(group)? };
        let base = [
            ("packageName", "Ljava/lang/String;", pkg),
            ("name", "Ljava/lang/String;", name),
        ];
        self.info_fields(id, "Landroid/content/pm/PackageItemInfo;", &base)?;
        self.info_fields(id, TY, &base)?;
        self.info_fields(
            id,
            TY,
            &[
                ("protectionLevel", "I", level),
                ("group", "Ljava/lang/String;", group),
            ],
        )?;
        Ok(id)
    }
    pub(super) fn local_package_name(&mut self, name: Option<u32>) -> Result<String> {
        let pkg = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?
            .to_owned();
        if let Some(id) = name {
            if id == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
            }
            if self.obj(id)?.text != pkg {
                let target = self.obj(id)?.text.clone();
                return self.exception(
                    "Landroid/content/pm/PackageManager$NameNotFoundException;",
                    &target,
                );
            }
        }
        Ok(pkg)
    }
    pub(super) fn package_info(
        &mut self,
        kind: &str,
        name: Option<u32>,
        flags: u32,
    ) -> Result<u32> {
        let other = name.and_then(|id| self.obj(id).ok()).and_then(|o| {
            let entry = self.services.installed.get(&o.text)?;
            Some((entry.package.clone()?, entry.uid, o.text.clone()))
        });
        let (foreign, uid, pkg) = if let Some((archive, uid, name)) = other {
            (Some(archive), uid, name)
        } else {
            (None, self.process_uid(), self.local_package_name(name)?)
        };
        // 工作階段只有使用者匯入的 APK。MATCH_SYSTEM_ONLY 和 MATCH_FACTORY_ONLY
        // 均不可把一般套件當作唯讀系統映像中的原廠版本。
        if flags & (0x0010_0000 | 0x0020_0000) != 0 {
            return self.exception(
                "Landroid/content/pm/PackageManager$NameNotFoundException;",
                &pkg,
            );
        }
        // MATCH_UNINSTALLED_PACKAGES 仍會比對已匯入的套件。工作階段沒有保留解除安裝的資料。
        ensure!(flags & !0x080c_22cf == 0, "尚未支援套件資訊旗標 {flags:#x}");
        let package = self.string(&pkg)?;
        let base_path = if foreign.is_some() {
            format!("/data/app/{pkg}/base.apk")
        } else {
            self.apk_path(0)?
        };
        let source = self.string(&base_path)?;
        let data = if foreign.is_some() {
            self.string(&format!("/data/user/0/{pkg}"))?
        } else {
            let dir = self.data_dir("getDataDir")?;
            self.string(&self.obj(dir)?.text.clone())?
        };
        let protected = format!("{}/{pkg}", files::DEVICE);
        if foreign.is_none() {
            self.directory(&protected)?;
        }
        let device_data = self.string(&protected)?;
        let src = foreign.as_deref().unwrap_or(&self.package);
        let meta = &src.metadata;
        let count = src.splits.len();
        let class = meta["application"].as_str().map(str::to_owned);
        let min = meta["min_sdk"].as_u64().unwrap_or(1) as u32;
        let target = meta["target_sdk"].as_u64().map_or(min, |x| x as u32);
        let theme = meta["application_theme"].as_u64().unwrap_or(0) as u32;
        let version = meta["version_name"].as_str().map(str::to_owned);
        let code = meta["version_code"].as_u64().unwrap_or(0) as u32;
        let icon = meta["application_icon"].as_u64().unwrap_or(0) as u32;
        let label = &meta["application_label"];
        let label_res = label.as_u64().unwrap_or(0) as u32;
        let text = label.as_str().map(str::to_owned);
        let enabled = if foreign.is_some() {
            meta["application_enabled"].as_bool().unwrap_or(true)
        } else {
            self.enabled("", true)
        };
        let class = class.map_or(Ok(0), |s| self.string(&s))?;
        let app = self.named(APP_INFO, "")?;
        let metadata = if flags & 0x80 != 0 {
            self.application_metadata(foreign.as_ref().map(|_| pkg.as_str()))?
        } else {
            0
        };
        let literal = text.map_or(Ok(0), |s| self.string(&s))?;
        let base = [
            ("icon", "I", icon),
            ("labelRes", "I", label_res),
            ("nonLocalizedLabel", "Ljava/lang/CharSequence;", literal),
            ("metaData", bundle::BUNDLE, metadata),
            ("packageName", "Ljava/lang/String;", package),
            ("name", "Ljava/lang/String;", class),
        ];
        self.info_fields(app, "Landroid/content/pm/PackageItemInfo;", &base)?;
        self.info_fields(app, APP_INFO, &base)?;
        let storage_id = self.data_uuid()?;
        self.info_fields(
            app,
            APP_INFO,
            &[
                ("className", "Ljava/lang/String;", class),
                ("processName", "Ljava/lang/String;", package),
                ("storageUuid", "Ljava/util/UUID;", storage_id),
                ("sourceDir", "Ljava/lang/String;", source),
                ("publicSourceDir", "Ljava/lang/String;", source),
                ("dataDir", "Ljava/lang/String;", data),
                ("credentialProtectedDataDir", "Ljava/lang/String;", data),
                ("deviceProtectedDataDir", "Ljava/lang/String;", device_data),
                ("enabled", "Z", enabled as u32),
                ("uid", "I", uid),
                ("minSdkVersion", "I", min),
                ("targetSdkVersion", "I", target),
                ("theme", "I", theme),
            ],
        )?;
        if count != 0 {
            let splits = self.array("[Ljava/lang/String;", count)?;
            for i in 0..count {
                let path = self.string(&format!("/data/app/{pkg}/split_{}.apk", i + 1))?;
                self.obj_mut(splits)?.items[i] = path;
            }
            self.info_fields(
                app,
                APP_INFO,
                &[
                    ("splitSourceDirs", "[Ljava/lang/String;", splits),
                    ("splitPublicSourceDirs", "[Ljava/lang/String;", splits),
                ],
            )?;
        }
        if kind == "getApplicationInfo" {
            return Ok(app);
        }
        let info = self.named(PACKAGE_INFO, "")?;
        let version = version.map_or(Ok(0), |s| self.string(&s))?;
        self.package_signers(info, &pkg, flags)?;
        if flags & 15 != 0 {
            // 一次掃描所有要求的宣告，同一份結果共用 ApplicationInfo。
            let entries = self.declarations(&pkg, flags, flags & 15, None)?;
            let mut groups: [Vec<u32>; 4] = Default::default();
            for entry in entries {
                let slot = entry.bit.trailing_zeros() as usize;
                groups[slot].push(self.describe_component(entry, package, app)?);
            }
            for ((_, _, _, field, ty), values) in COMPONENTS.into_iter().zip(groups) {
                if values.is_empty() {
                    continue;
                }
                let sig = format!("[{ty}");
                let array = self.array(&sig, values.len())?;
                self.obj_mut(array)?.items = values;
                self.info_fields(info, PACKAGE_INFO, &[(field, &sig, array)])?;
            }
        }
        self.info_fields(
            info,
            PACKAGE_INFO,
            &[
                ("packageName", "Ljava/lang/String;", package),
                ("versionName", "Ljava/lang/String;", version),
                ("versionCode", "I", code),
                ("applicationInfo", APP_INFO, app),
            ],
        )?;
        Ok(info)
    }

    // 僅讀取工作階段內的套件宣告，查詢元件不會載入其類別，也不會啟動服務。
    pub(super) fn component_info(&mut self, op: &str, component: u32, flags: u32) -> Result<u32> {
        let info = self.lookup_component(op, component, flags)?;
        if info != 0 {
            return Ok(info);
        }
        self.exception(
            "Landroid/content/pm/PackageManager$NameNotFoundException;",
            &self.obj(component)?.text.clone(),
        )
    }
    pub(super) fn lookup_component(&mut self, op: &str, component: u32, flags: u32) -> Result<u32> {
        let comp = self.obj(component)?;
        let name = comp.text.clone();
        let pkg = self.obj(comp.listener)?.text.clone();
        self.find_component(op, flags, pkg, name, false)
    }
    pub(super) fn resolve_authority(&mut self, authority: u32, flags: u32) -> Result<u32> {
        if authority == 0 {
            return Ok(0);
        }
        let name = self.obj(authority)?.text.clone();
        if name.is_empty() || name.contains(';') {
            return Ok(0);
        }
        let pkg = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?
            .to_owned();
        let mut extra = self
            .services
            .installed
            .keys()
            .filter(|&n| n != &pkg)
            .cloned()
            .collect::<Vec<_>>();
        extra.sort();
        for package in std::iter::once(pkg).chain(extra) {
            let info =
                self.find_component("getProviderInfo", flags, package, name.clone(), true)?;
            if info != 0 {
                return Ok(info);
            }
        }
        Ok(0)
    }
    fn find_component(
        &mut self,
        op: &str,
        flags: u32,
        pkg: String,
        query: String,
        authority: bool,
    ) -> Result<u32> {
        let bit = COMPONENTS
            .iter()
            .find(|t| t.2 == op)
            .context("不支援的元件查詢")?
            .0;
        let Some(decl) = self
            .declarations(&pkg, flags, bit, Some((&query, authority)))?
            .into_iter()
            .next()
        else {
            return Ok(0);
        };
        let package = self.string(&pkg)?;
        let app = self.package_info("getApplicationInfo", Some(package), 0)?;
        self.describe_component(decl, package, app)
    }
    fn declarations(
        &mut self,
        pkg: &str,
        flags: u32,
        mask: u32,
        filter: Option<(&str, bool)>,
    ) -> Result<Vec<Declaration>> {
        let local = self.package.metadata["package"].as_str() == Some(pkg);
        let bytes = if local {
            package::read(
                &mut self.package.archive,
                "AndroidManifest.xml",
                4 * 1024 * 1024,
            )?
        } else if let Some(entry) = self.services.installed.get(pkg) {
            if entry
                .package
                .as_ref()
                .is_some_and(|p| p.metadata["application_enabled"] == false)
                && flags & 0x200 == 0
            {
                return Ok(vec![]);
            }
            entry.manifest.clone()
        } else {
            return Ok(vec![]);
        };
        let mut items: Vec<Declaration> = vec![];
        let mut selected = false;
        xml::walk(&bytes, |tag| {
            if tag.depth <= 3 {
                selected = false;
            }
            if tag.depth == 3
                && let Some(&(bit, _, _, _, _)) = COMPONENTS.iter().find(|(_, kind, _, _, _)| {
                    tag.name == *kind || *kind == "activity" && tag.name == "activity-alias"
                })
                && bit & mask != 0
                && let Some(class) = tag.text("name")
            {
                let name = if class.starts_with('.') {
                    format!("{pkg}{class}")
                } else if !class.contains('.') {
                    format!("{pkg}.{class}")
                } else {
                    class.to_owned()
                };
                let enabled = tag.data("enabled") != Some(0);
                let enabled = if local {
                    self.enabled(&name, enabled)
                } else {
                    enabled
                };
                let matches = match filter {
                    None => true,
                    Some((query, false)) => query == name,
                    Some((query, true)) => tag
                        .text("authorities")
                        .is_some_and(|s| s.split(';').any(|a| a == query)),
                };
                if matches && (flags & 0x200 != 0 || enabled) {
                    if items.len() >= 4096 {
                        return None;
                    }
                    items.push(Declaration {
                        bit,
                        name,
                        tag,
                        enabled,
                        filtered: false,
                        values: vec![],
                    });
                    selected = true;
                }
            } else if selected && tag.depth == 4 {
                let e = items.last_mut()?;
                if tag.name == "intent-filter" {
                    e.filtered = true;
                }
                if flags & 0x80 != 0 && tag.name == "meta-data" {
                    if e.values.len() >= METADATA_LIMIT {
                        return None;
                    }
                    e.values.push(tag);
                }
            }
            Some(())
        })
        .context("無法讀取套件元件")?;
        Ok(items)
    }
    fn describe_component(&mut self, decl: Declaration, package: u32, app: u32) -> Result<u32> {
        let Declaration {
            bit,
            name,
            tag,
            values,
            enabled,
            filtered,
        } = decl;
        let (_, kind, _, _, ty) = COMPONENTS[bit.trailing_zeros() as usize];
        let metadata = self.metadata_bundle(values)?;
        let info = self.named(ty, "")?;
        let name = self.string(&name)?;
        let process = match tag.text("process") {
            Some(s) if s.starts_with(':') => {
                self.string(&format!("{}{s}", self.obj(package)?.text))?
            }
            Some(s) => self.string(s)?,
            None => package,
        };
        for owner in [ty, "Landroid/content/pm/ComponentInfo;"] {
            self.info_fields(
                info,
                owner,
                &[
                    ("applicationInfo", APP_INFO, app),
                    ("processName", "Ljava/lang/String;", process),
                ],
            )?;
        }
        if kind == "provider" {
            for (key, attr) in [
                ("authority", "authorities"),
                ("readPermission", "readPermission"),
                ("writePermission", "writePermission"),
            ] {
                if let Some(text) = tag.text(attr) {
                    let s = self.string(text)?;
                    self.info_fields(info, ty, &[(key, "Ljava/lang/String;", s)])?;
                }
            }
        }
        for owner in [
            ty,
            "Landroid/content/pm/ComponentInfo;",
            "Landroid/content/pm/PackageItemInfo;",
        ] {
            self.info_fields(info, owner, &[("icon", "I", tag.data("icon").unwrap_or(0))])?;
        }
        let fields = [
            ("name", "Ljava/lang/String;", name),
            ("packageName", "Ljava/lang/String;", package),
            ("metaData", bundle::BUNDLE, metadata),
            ("enabled", "Z", enabled as u32),
            (
                "exported",
                "Z",
                tag.data("exported")
                    .map_or(filtered && kind != "provider", |x| x != 0) as u32,
            ),
            ("theme", "I", tag.data("theme").unwrap_or_default()),
            (
                "configChanges",
                "I",
                tag.data("configChanges").unwrap_or_default(),
            ),
            (
                "screenOrientation",
                "I",
                tag.data("screenOrientation").unwrap_or(u32::MAX),
            ),
        ];
        for (index, (key, t, value)) in fields.into_iter().enumerate() {
            for owner in [
                ty,
                "Landroid/content/pm/ComponentInfo;",
                "Landroid/content/pm/PackageItemInfo;",
            ]
            .into_iter()
            .take(if index < 3 {
                3
            } else if index < 5 {
                2
            } else {
                1
            }) {
                self.charge(160)?;
                self.obj_mut(info)?
                    .fields
                    .insert(Member::new(owner, key, t), value.into());
            }
        }
        Ok(info)
    }

    pub(super) fn network_request(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少網路條件")?;
        let name = m.name.as_str();
        let o = self.obj(id)?;
        let caps = o.scalar;
        let transports = o.id;
        let include = o.listener;
        match (name, m.sig.as_str(), tail) {
            ("<init>", "()V", []) => {
                // Android 9 預設 NOT_RESTRICTED、TRUSTED 及 NOT_VPN。
                self.obj_mut(id)?.scalar = (1 << 13) | (1 << 14) | (1 << 15);
                return Ok(0);
            }
            ("build", "()Landroid/net/NetworkRequest;", []) => {
                let req = self.named(REQUEST, "")?;
                let dst = self.obj_mut(req)?;
                dst.scalar = caps;
                dst.id = transports;
                dst.listener = include;
                return Ok(req);
            }
            (
                "addCapability" | "removeCapability",
                "(I)Landroid/net/NetworkRequest$Builder;",
                [n],
            ) => {
                if *n >= 64 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "網路能力超出範圍");
                }
                let bit = 1u64 << n;
                self.obj_mut(id)?.scalar = if name == "addCapability" {
                    caps | bit
                } else {
                    caps & !bit
                };
            }
            (
                "addTransportType" | "removeTransportType",
                "(I)Landroid/net/NetworkRequest$Builder;",
                [n],
            ) => {
                if *n >= 32 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "網路類型超出範圍");
                }
                let bit = 1u32 << n;
                self.obj_mut(id)?.id = if name == "addTransportType" {
                    transports | bit
                } else {
                    transports & !bit
                };
            }
            ("setIncludeOtherUidNetworks", "(Z)Landroid/net/NetworkRequest$Builder;", [v]) => {
                self.obj_mut(id)?.listener = *v
            }
            ("clearCapabilities", "()Landroid/net/NetworkRequest$Builder;", []) => {
                self.obj_mut(id)?.scalar = 0
            }
            ("hasTransport", "(I)Z", [n]) => {
                return Ok((*n < 32 && transports & (1u32 << n) != 0).into());
            }
            ("hasCapability", "(I)Z", [n]) => {
                return Ok((*n < 64 && caps & (1u64 << n) != 0).into());
            }
            ("getCapabilities" | "getTransportTypes", "()[I", []) => {
                let bits = if name == "getCapabilities" {
                    caps
                } else {
                    u64::from(transports)
                };
                let a = self.array("[I", bits.count_ones() as usize)?;
                self.obj_mut(a)?.items = (0..64).filter(|n| bits & (1u64 << n) != 0).collect();
                return Ok(a);
            }
            ("getNetworkSpecifier", "()Landroid/net/NetworkSpecifier;", []) => return Ok(0),
            ("hashCode", "()I", []) => {
                return Ok(caps as u32 ^ (caps >> 32) as u32 ^ transports.rotate_left(7) ^ include);
            }
            ("equals", "(Ljava/lang/Object;)Z", [other]) => {
                if *other == 0 {
                    return Ok(0);
                }
                let rhs = self.obj(*other)?;
                return Ok((rhs.ty == REQUEST
                    && rhs.scalar == caps
                    && rhs.id == transports
                    && rhs.listener == include)
                    .into());
            }
            _ => bail!("尚未支援此網路條件 {name}"),
        }
        Ok(id)
    }
    // 沒有對 APK 提供網路。可訂閱預設網路，但沒有可宣告為可用的連線。
    pub(super) fn connectivity(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (_, tail) = args.split_first().context("缺少網路管理器")?;
        if let Some(v) = self.proxy_status(&m.name, &m.sig, tail)? {
            return Ok(v);
        }
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("getActiveNetwork", "()Landroid/net/Network;", [])
            | ("getActiveNetworkInfo", "()Landroid/net/NetworkInfo;", [])
            | (
                "getNetworkCapabilities",
                "(Landroid/net/Network;)Landroid/net/NetworkCapabilities;",
                [_],
            )
            | (
                "getNetworkInfo",
                "(Landroid/net/Network;)Landroid/net/NetworkInfo;" | "(I)Landroid/net/NetworkInfo;",
                [_],
            )
            | ("getLinkProperties", "(Landroid/net/Network;)Landroid/net/LinkProperties;", [_])
            | ("isDefaultNetworkActive", "()Z", []) => Ok(0),
            ("isActiveNetworkMetered", "()Z", []) => Ok(1),
            ("getDefaultProxy", "()Landroid/net/ProxyInfo;", []) => Ok(0),
            ("getRestrictBackgroundStatus", "()I", []) => Ok(1),
            (
                "addDefaultNetworkActiveListener" | "removeDefaultNetworkActiveListener",
                "(Landroid/net/ConnectivityManager$OnNetworkActiveListener;)V",
                [listener],
            ) => {
                if *listener == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "網路監聽不可為空");
                }
                let active = &mut self.services.network_active;
                if m.name.starts_with("add") {
                    ensure!(active.len() < 100, "網路監聽超限");
                    active.push(*listener);
                } else if let Some(pos) = active.iter().position(|v| v == listener) {
                    active.remove(pos);
                } else {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "未登記網路監聽");
                }
                Ok(0)
            }
            (
                "registerNetworkCallback" | "requestNetwork",
                "(Landroid/net/NetworkRequest;Landroid/net/ConnectivityManager$NetworkCallback;)V",
                [req, cb],
            )
            | (
                "registerNetworkCallback" | "requestNetwork",
                "(Landroid/net/NetworkRequest;Landroid/net/ConnectivityManager$NetworkCallback;Landroid/os/Handler;)V",
                [req, cb, _],
            ) => {
                if *req == 0 || *cb == 0 || tail.get(2) == Some(&0) {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少網路條件或回呼");
                }
                ensure!(
                    self.is_type(*req, REQUEST)? && self.is_type(*cb, NETWORK_CALLBACK)?,
                    "網路條件或回呼型別錯誤"
                );
                ensure!(self.services.network_callbacks.len() < 100, "網路回呼超限");
                self.add_network_callback(*cb, *req, tail.get(2).copied().unwrap_or(0))
            }
            ("getAllNetworks", "()[Landroid/net/Network;", []) => {
                self.array("[Landroid/net/Network;", 0)
            }
            (
                "registerDefaultNetworkCallback",
                "(Landroid/net/ConnectivityManager$NetworkCallback;)V",
                [cb],
            )
            | (
                "registerDefaultNetworkCallback",
                "(Landroid/net/ConnectivityManager$NetworkCallback;Landroid/os/Handler;)V",
                [cb, _],
            ) => {
                if *cb == 0 || tail.get(1) == Some(&0) {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少網路回呼或處理器");
                }
                ensure!(self.is_type(*cb, NETWORK_CALLBACK)?, "需要網路回呼");
                ensure!(self.services.network_callbacks.len() < 100, "網路回呼超限");
                self.add_network_callback(*cb, 0, tail.get(1).copied().unwrap_or(0))
            }
            (
                "unregisterNetworkCallback",
                "(Landroid/net/ConnectivityManager$NetworkCallback;)V",
                [cb],
            ) => {
                let callbacks = &mut self.services.network_callbacks;
                let old = callbacks.len();
                callbacks.retain(|(v, _, _)| v != cb);
                if callbacks.len() == old {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "尚未登記網路回呼");
                }
                Ok(0)
            }
            _ => bail!("尚未支援此網路查詢"),
        }
    }
    pub(super) fn account(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少帳戶參數")?;
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), params) {
            (
                ACCOUNTS,
                "get",
                "(Landroid/content/Context;)Landroid/accounts/AccountManager;",
                [],
            ) => {
                if id == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "需要 Context");
                }
                let key = self.string("account")?;
                self.service(id, key, false)
            }
            (
                ACCOUNTS,
                "addOnAccountsUpdatedListener",
                "(Landroid/accounts/OnAccountsUpdateListener;Landroid/os/Handler;Z)V",
                [listener, handler, now],
            )
            | (
                ACCOUNTS,
                "addOnAccountsUpdatedListener",
                "(Landroid/accounts/OnAccountsUpdateListener;Landroid/os/Handler;Z[Ljava/lang/String;)V",
                [listener, handler, now, _],
            ) => {
                if *listener == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少帳戶監聽器");
                }
                if self.obj(id)?.items.contains(listener) {
                    return self.exception("Ljava/lang/IllegalStateException;", "帳戶監聽器已登記");
                }
                ensure!(self.obj(id)?.items.len() < 1024, "帳戶監聽器超限");
                self.charge(4)?;
                // 兩種查詢在無帳戶的工作階段皆為空。登記時要求的快照經指定的 Handler 派送。
                if *now != 0 {
                    let snapshot = self.array("[Landroid/accounts/Account;", 0)?;
                    self.enqueue_main(
                        concurrent::Task::Accounts(*handler, *listener, snapshot),
                        0,
                        false,
                    )?;
                }
                self.obj_mut(id)?.items.push(*listener);
                Ok(0)
            }
            (
                ACCOUNTS,
                "removeOnAccountsUpdatedListener",
                "(Landroid/accounts/OnAccountsUpdateListener;)V",
                [listener],
            ) => {
                if *listener == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少帳戶監聽器");
                }
                self.obj_mut(id)?.items.retain(|i| i != listener);
                Ok(0)
            }
            (
                ACCOUNTS,
                "getAccountsByTypeAndFeatures",
                "(Ljava/lang/String;[Ljava/lang/String;Landroid/accounts/AccountManagerCallback;Landroid/os/Handler;)Landroid/accounts/AccountManagerFuture;",
                [ty, _, cb, handler],
            ) => {
                if *ty == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少帳戶類型");
                }
                // 工作階段沒有登入帳戶，結果可立即取得，回呼仍透過 Handler 派送。
                let result = self.array("[Landroid/accounts/Account;", 0)?;
                let future = self.named(ACCOUNT_FUTURE, "")?;
                self.obj_mut(future)?.listener = result;
                if *cb != 0 {
                    self.enqueue_main(
                        concurrent::Task::AccountResult(*handler, *cb, future),
                        0,
                        false,
                    )?;
                }
                Ok(future)
            }
            (ACCOUNT_FUTURE, "isDone", "()Z", []) => Ok(1),
            (ACCOUNT_FUTURE, "isCancelled", "()Z", [])
            | (ACCOUNT_FUTURE, "cancel", "(Z)Z", [_]) => Ok(0),
            (ACCOUNT_FUTURE, "getResult", "()Ljava/lang/Object;", [])
            | (
                ACCOUNT_FUTURE,
                "getResult",
                "(JLjava/util/concurrent/TimeUnit;)Ljava/lang/Object;",
                [_, _, _],
            ) => Ok(self.obj(id)?.listener),
            // 工作階段沒有已登入帳戶。單純建立 Account 值不會將其加入帳戶服務。
            (
                ACCOUNTS,
                "getAccountsAndVisibilityForPackage",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/util/Map;",
                [pkg, _],
            ) => {
                if *pkg == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少查詢套件");
                }
                self.named("Ljava/util/HashMap;", "")
            }
            (
                ACCOUNTS,
                "getPackagesAndVisibilityForAccount",
                "(Landroid/accounts/Account;)Ljava/util/Map;",
                [account],
            ) => {
                if *account == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少查詢帳戶");
                }
                self.named("Ljava/util/HashMap;", "")
            }
            (
                ACCOUNTS,
                "getAccountVisibility",
                "(Landroid/accounts/Account;Ljava/lang/String;)I",
                [account, pkg],
            ) => {
                if *account == 0 || *pkg == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少查詢帳戶或套件");
                }
                Ok(0)
            }
            (
                ACCOUNTS,
                "getAccountsByTypeForPackage",
                "(Ljava/lang/String;Ljava/lang/String;)[Landroid/accounts/Account;",
                [_, _],
            )
            | (ACCOUNTS, "getAccounts", "()[Landroid/accounts/Account;", [])
            | (
                ACCOUNTS,
                "getAccountsByType",
                "(Ljava/lang/String;)[Landroid/accounts/Account;",
                [_],
            ) => self.array("[Landroid/accounts/Account;", 0),
            (ACCOUNT, "<init>", "(Ljava/lang/String;Ljava/lang/String;)V", [name, kind]) => {
                for (key, v) in [("name", *name), ("type", *kind)] {
                    if v == 0 || self.obj(v)?.text.is_empty() {
                        return self.exception("Ljava/lang/IllegalArgumentException;", key);
                    }
                    self.put_instance_field(
                        id,
                        &Member::new(ACCOUNT, key, "Ljava/lang/String;"),
                        v.into(),
                    )?;
                }
                self.obj_mut(id)?.items = vec![*name, *kind];
                Ok(0)
            }
            (ACCOUNT, "equals", "(Ljava/lang/Object;)Z", [other]) => {
                Ok(self.equal(id, *other).into())
            }
            (ACCOUNT, "hashCode", "()I", [])
            | (ACCOUNT, "toString", "()Ljava/lang/String;", []) => {
                let [name, kind] = self.obj(id)?.items.as_slice() else {
                    bail!("未建立 Account")
                };
                let (a, b) = (&self.obj(*name)?.text, &self.obj(*kind)?.text);
                if m.name == "hashCode" {
                    return Ok((17u32 * 31)
                        .wrapping_add(string_hash(a))
                        .wrapping_mul(31)
                        .wrapping_add(string_hash(b)));
                }
                self.string(&format!("Account {{name={a}, type={b}}}"))
            }
            _ => bail!("尚未支援此帳戶操作"),
        }
    }
    pub(super) fn default_screen(&mut self) -> Result<u32> {
        if self.screen == 0 {
            self.screen = self.named("Landroid/view/Display;", "")?;
        }
        Ok(self.screen)
    }
    pub(super) fn screen_mode(&mut self) -> Result<u32> {
        if self.services.display_mode == 0 {
            self.services.display_mode = self.named("Landroid/view/Display$Mode;", "")?;
        }
        Ok(self.services.display_mode)
    }
    pub(super) fn service(&mut self, context: u32, key: u32, lookup_name: bool) -> Result<u32> {
        if key == 0 {
            return Ok(0);
        }
        let by_class = self.obj(key)?.ty == "Ljava/lang/Class;";
        let key = &self.obj(key)?.text;
        // Context 對未登記服務回傳 null，交給應用程式決定是否有替代途徑。
        let Some(&(name, ty)) = SERVICES
            .iter()
            .find(|&&(name, ty)| key == if by_class { ty } else { name })
        else {
            if by_class && !lookup_name && self.diagnostics.len() < 128 {
                let entry = format!("未提供系統服務 {:.128}", key.escape_debug());
                if !self.diagnostics.contains(&entry) {
                    self.diagnostics.push(entry);
                }
            }
            return Ok(0);
        };
        if lookup_name {
            return self.string(name);
        }
        if ty == INFLATER {
            return self.layout_inflater(context);
        }
        if let Some(&id) = self.services.cache.get(ty) {
            return Ok(id);
        }
        let id = if name == "audio" {
            self.audio_manager()?
        } else {
            self.named(ty, "")?
        };
        self.services.cache.insert(ty, id);
        Ok(id)
    }

    pub(super) fn layout_inflater(&mut self, context: u32) -> Result<u32> {
        self.obj(context)?;
        if let Some(&inflater) = self.services.inflaters.get(&context) {
            return Ok(inflater);
        }
        let inflater = self.named(INFLATER, "")?;
        self.obj_mut(inflater)?.listener = context;
        self.services.inflaters.insert(context, inflater);
        Ok(inflater)
    }
    pub(super) fn factory_view(
        &mut self,
        inflater: u32,
        parent: u32,
        name: &str,
        attrs: u32,
    ) -> Result<u32> {
        let record = self.obj(inflater)?;
        let context = record.listener;
        let factories: Vec<_> = record
            .click
            .iter()
            .map(|(f, method)| (*f, method == "setFactory2"))
            .chain(record.items.chunks_exact(2).map(|v| (v[0], v[1] != 0)))
            .collect();
        if factories.is_empty() {
            return Ok(0);
        }
        let name = self.string(name)?;
        for (factory, two) in factories {
            let view = if two {
                let member = Member::new(
                    "Landroid/view/LayoutInflater$Factory2;",
                    "onCreateView",
                    "(Landroid/view/View;Ljava/lang/String;Landroid/content/Context;Landroid/util/AttributeSet;)Landroid/view/View;",
                );
                self.invoke(&member, &[factory, parent, name, context, attrs], 0x72)?
            } else {
                let member = Member::new(
                    "Landroid/view/LayoutInflater$Factory;",
                    "onCreateView",
                    "(Ljava/lang/String;Landroid/content/Context;Landroid/util/AttributeSet;)Landroid/view/View;",
                );
                self.invoke(&member, &[factory, name, context, attrs], 0x72)?
            } as u32;
            ensure!(
                view == 0 || self.is_type(view, "Landroid/view/View;")?,
                "Factory 傳回非 View 物件"
            );
            if view != 0 {
                return Ok(view);
            }
        }
        Ok(0)
    }

    pub(super) fn shortcut_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&obj, params) = args.split_first().context("缺少捷徑參數")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        ensure!(
            types::methods(&m.owner).any(|(n, s, _)| n == name && s == sig),
            "未知捷徑簽章"
        );
        match (m.owner.as_str(), name, params) {
            (ICON, "createWithResource", [res])
                if sig.starts_with("(Landroid/content/Context;") =>
            {
                self.obj(obj)?;
                self.resource(*res)?;
                let icon = self.named(ICON, "")?;
                self.view_mut(icon)?.image = *res;
                Ok(icon)
            }
            (ICON, "getResId", []) => Ok(self.obj(obj)?.image),
            (BUILDER, "<init>", [_, id]) => {
                if self.obj(*id)?.text.is_empty() {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "捷徑識別碼為空");
                }
                self.services.shortcuts.insert(
                    obj,
                    Shortcut {
                        id: *id,
                        ..Default::default()
                    },
                );
                Ok(0)
            }
            (BUILDER, "setShortLabel" | "setIcon" | "setIntent", [value]) => {
                let v = self.obj(*value)?;
                match name {
                    "setShortLabel" if v.text.is_empty() => {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "捷徑標題為空");
                    }
                    "setIcon" => ensure!(v.ty == ICON, "捷徑圖示無效"),
                    "setIntent" => {
                        let get =
                            Member::new(activity::INTENT, "getAction", "()Ljava/lang/String;");
                        if self.intent_api(&get, &[*value])? == 0 {
                            return self
                                .exception("Ljava/lang/IllegalArgumentException;", "捷徑缺少動作");
                        }
                    }
                    _ => (),
                }
                let b = self
                    .services
                    .shortcuts
                    .get_mut(&obj)
                    .context("捷徑未初始化")?;
                match name {
                    "setShortLabel" => b.label = *value,
                    "setIcon" => b.icon = *value,
                    _ => b.intent = *value,
                }
                Ok(obj)
            }
            (BUILDER, "build", []) => {
                let mut info = *self.services.shortcuts.get(&obj).context("捷徑未初始化")?;
                info.intent = self.copy_intent(info.intent)?;
                let id = self.named(INFO, "")?;
                self.services.shortcuts.insert(id, info);
                Ok(id)
            }
            (INFO, "getIntent" | "getId" | "getShortLabel" | "isDynamic", []) => {
                let info = *self.services.shortcuts.get(&obj).context("捷徑不存在")?;
                match name {
                    "getId" => Ok(info.id),
                    "getShortLabel" => Ok(info.label),
                    "isDynamic" => Ok(self.services.dynamic.contains(&obj).into()),
                    _ => self.copy_intent(info.intent),
                }
            }
            (SHORTCUTS, "getDynamicShortcuts", []) => {
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.charge(self.services.dynamic.len() * 4)?;
                self.obj_mut(list)?.items = self.services.dynamic.clone();
                Ok(list)
            }
            (SHORTCUTS, "setDynamicShortcuts", [list]) => {
                let size = self.invoke(
                    &Member::new("Ljava/util/List;", "size", "()I"),
                    &[*list],
                    0x72,
                )?;
                if size > 5 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "動態捷徑過多");
                }
                let mut shortcuts = Vec::new();
                let mut keys = std::collections::HashSet::new();
                for i in 0..size as u32 {
                    let id = self.invoke(
                        &Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;"),
                        &[*list, i],
                        0x72,
                    )? as u32;
                    let info = self.services.shortcuts.get(&id).context("捷徑不存在")?;
                    if self.obj(id)?.ty != INFO
                        || info.label == 0
                        || info.intent == 0
                        || !keys.insert(self.obj(info.id)?.text.clone())
                    {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "捷徑缺少標題、動作或識別碼重複",
                        );
                    }
                    shortcuts.push(id);
                }
                self.services.dynamic = shortcuts;
                Ok(1)
            }
            (SHORTCUTS, "getMaxShortcutCountPerActivity", []) => Ok(5),
            (SHORTCUTS, "removeAllDynamicShortcuts", []) => {
                self.services.dynamic.clear();
                Ok(0)
            }
            _ => bail!("尚未支援此捷徑 API"),
        }
    }
}

// 這是提供工作階段限定 HTTPS 的代理連線，沒有實體網卡或預設閘道。
// 不宣告 VALIDATED、NOT_RESTRICTED 或 NOT_METERED。
pub(super) const NET: &str = "Landroid/net/Network;";
pub(super) const NET_INFO: &str = "Landroid/net/NetworkInfo;";
pub(super) const CAPS: &str = "Landroid/net/NetworkCapabilities;";
pub(super) const LINK_PROPERTIES: &str = "Landroid/net/LinkProperties;";
pub(super) const NET_HANDLE: u64 = (1u64 << 32) | 0xcafed00d;
const PROXY: u32 = 16;
const NET_BITS: u64 = (1 << 12) | (1 << 14) | (1 << 15) | (1 << 18) | (1 << 19) | (1 << 21);
impl App {
    fn proxy_id(&mut self) -> Result<u32> {
        if self.services.proxy_id == 0 {
            self.services.proxy_id = self.named(NET, "1")?
        }
        Ok(self.services.proxy_id)
    }
    fn proxy_status(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<Option<u32>> {
        if !self.web.connected {
            return Ok(None);
        }
        let net = self.proxy_id()?;
        Ok(Some(match (name, args) {
            ("getActiveNetwork", []) => net,
            ("isDefaultNetworkActive", []) => 1,
            ("getAllNetworks", []) => {
                let arr = self.array("[Landroid/net/Network;", 1)?;
                self.obj_mut(arr)?.items[0] = net;
                arr
            }
            ("getActiveNetworkInfo", []) => self.named(NET_INFO, "PROXY")?,
            ("getNetworkInfo", [v]) if *v == if sig.starts_with("(I)") { PROXY } else { net } => {
                self.named(NET_INFO, "PROXY")?
            }
            ("getNetworkCapabilities", [v]) if *v == net => self.named(CAPS, "")?,
            ("getLinkProperties", [v]) if *v == net => self.named(LINK_PROPERTIES, "")?,
            _ => return Ok(None),
        }))
    }
    pub(super) fn proxy_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (ty, name) = (m.owner.as_str(), m.name.as_str());
        match (ty, name, args) {
            (NET_INFO, "getType", [_]) => Ok(PROXY),
            (NET_INFO, "getTypeName", [_]) => self.string("PROXY"),
            (NET_INFO, "getSubtype" | "isRoaming" | "isFailover", [_]) => Ok(0),
            (NET_INFO, "getSubtypeName", [_]) => self.string(""),
            (NET_INFO, "isConnected" | "isConnectedOrConnecting" | "isAvailable", [_]) => {
                Ok(self.web.connected.into())
            }
            (NET_INFO, "getState" | "getDetailedState", [_]) => {
                let state = if name == "getState" {
                    "Landroid/net/NetworkInfo$State;"
                } else {
                    "Landroid/net/NetworkInfo$DetailedState;"
                };
                Ok(self.static_field(&Member::new(
                    state,
                    if self.web.connected {
                        "CONNECTED"
                    } else {
                        "DISCONNECTED"
                    },
                    state,
                ))? as u32)
            }
            (CAPS, "hasCapability", [_, n]) => Ok((*n < 64 && (1u64 << n) & NET_BITS != 0).into()),
            (CAPS, "hasTransport", [_, _]) => Ok(0),
            (
                CAPS,
                "getLinkDownstreamBandwidthKbps"
                | "getLinkUpstreamBandwidthKbps"
                | "getTransportInfo",
                [_],
            ) => Ok(0),
            (CAPS, "toString", [_]) => self.string(
                "[ Capabilities: INTERNET&TRUSTED&NOT_VPN&NOT_ROAMING&FOREGROUND&NOT_SUSPENDED ]",
            ),
            (NET, "openConnection", [_, url]) => self.web_open(*url),
            (NET, "fromNetworkHandle", [_, _]) => {
                if self.web.connected && api::pair(args, 0)? == NET_HANDLE {
                    self.proxy_id()
                } else {
                    self.exception("Ljava/lang/IllegalArgumentException;", "無效的網路編號")
                }
            }
            (NET, "toString", [_]) => self.string("1"),
            (LINK_PROPERTIES, "getDnsServers" | "getLinkAddresses" | "getRoutes", [_]) => {
                self.named("Ljava/util/ArrayList;", "")
            }
            (
                LINK_PROPERTIES,
                "getInterfaceName"
                | "getDomains"
                | "getPrivateDnsServerName"
                | "isPrivateDnsActive",
                [_],
            ) => Ok(0),
            _ => bail!("尚未支援此代理網路操作 {name}"),
        }
    }
}

impl App {
    fn add_network_callback(&mut self, cb: u32, req: u32, handler: u32) -> Result<u32> {
        self.services.network_callbacks.push((cb, req, handler));
        if self.web.connected
            && (req == 0 || (self.obj(req)?.id == 0 && self.obj(req)?.scalar & !NET_BITS == 0))
        {
            self.enqueue_main(concurrent::Task::Network(handler, cb, req), 0, false)?;
        }
        Ok(0)
    }
    pub(super) fn network_available(&mut self, handler: u32, cb: u32, req: u32) -> Result<()> {
        let valid = |app: &Self| app.services.network_callbacks.contains(&(cb, req, handler));
        if !valid(self) {
            return Ok(());
        }
        let net = self.proxy_id()?;
        self.invoke(
            &Member::new(NETWORK_CALLBACK, "onAvailable", "(Landroid/net/Network;)V"),
            &[cb, net],
            0x6e,
        )?;
        for (method, ty) in [
            ("onCapabilitiesChanged", CAPS),
            ("onLinkPropertiesChanged", LINK_PROPERTIES),
        ] {
            if !valid(self) {
                break;
            }
            let obj = self.named(ty, "")?;
            self.invoke(
                &Member::new(NETWORK_CALLBACK, method, &format!("({NET}{ty})V")),
                &[cb, net, obj],
                0x6e,
            )?;
        }
        Ok(())
    }
}
