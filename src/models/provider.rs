//! AI 供應商的裝置設定。查詢只讀取金鑰，使用者儲存後才取代現有設定。
pub(crate) mod images;
#[cfg(target_os = "linux")]
mod image_jobs;
mod model_removal;
#[cfg(any(target_os = "linux", test))]
#[cfg_attr(not(target_os = "linux"), allow(dead_code))]
mod agents;
use crate::{
    models::auth::json_body,
    models::claude::Claude,
    http::Http,
    models::local_ai,
    models::responses::{Model, Responses},
};
use crate::models::online_agents::account::Client;
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::{
    collections::{BTreeMap, BTreeSet},
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::{OpenOptionsExt, PermissionsExt},
    path::{Path, PathBuf},
    sync::{Arc, atomic::AtomicBool},
    time::{Duration, Instant},
};
use tempfile::NamedTempFile;
use url::Url;

pub(crate) const LOCAL_BASE: &str = "http://127.0.0.1:17865/v1";
const LOCAL_PENDING: &str = "local-ai.pending.json";

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    Codex,
    ClaudeCode,
    Antigravity,
    Openai,
    Claude,
    Local,
    #[default]
    Custom,
}

impl Kind {
    fn account(self) -> Option<Client> {
        match self {
            Self::Codex => Some(Client::Codex),
            Self::ClaudeCode => Some(Client::Claude),
            Self::Antigravity => Some(Client::Antigravity),
            _ => None,
        }
    }
    fn account_profile(self) -> Result<Provider> {
        let client = self.account().context("不是帳號供應商")?;
        Ok(Provider {
            provider: self, base: format!("agenticos://{}", client.command()),
            model: client.label().to_owned(), key: String::new(), cache_routing: false,
        })
    }
    fn parse(value: &str) -> Result<Self> {
        match value {
            "codex" => Ok(Self::Codex),
            "claudecode" => Ok(Self::ClaudeCode),
            "antigravity" => Ok(Self::Antigravity),
            "openai" => Ok(Self::Openai),
            "claude" => Ok(Self::Claude),
            "custom" => Ok(Self::Custom),
            "local" => Ok(Self::Local),
            _ => bail!("未知供應商"),
        }
    }

    pub(crate) fn id(self) -> &'static str {
        match self {
            Self::Codex => "codex",
            Self::ClaudeCode => "claudecode",
            Self::Antigravity => "antigravity",
            Self::Openai => "openai",
            Self::Claude => "claude",
            Self::Custom => "custom",
            Self::Local => "local",
        }
    }
}

#[derive(Deserialize, Serialize)]
pub struct Provider {
    #[serde(default)]
    pub provider: Kind,
    pub base: String,
    pub model: String,
    pub key: String,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub cache_routing: bool,
}
/// 每次讀取完整設定快照。只有桌面服務建立對話模型，其他用戶端只取得公開欄位。
pub struct ProviderManager {
    active: Option<Provider>,
}

pub(crate) struct Connection {
    pub kind: Kind,
    pub model: String,
    pub host: String,
    pub backend: Box<dyn Model>,
}

impl ProviderManager {
    pub fn current() -> Result<Self> {
        Ok(Self { active: Provider::load(&path())? })
    }

    pub(crate) fn revision(&self) -> [u8;32] {
        use sha2::{Digest,Sha256};
        let mut digest=Sha256::new();
        if let Some(p)=&self.active {
            for field in [p.provider.id(), &p.base, &p.model, &p.key] {
                digest.update(field.as_bytes());
                digest.update([0]);
            }
            digest.update([u8::from(p.cache_routing)]);
        }
        digest.finalize().into()
    }

    pub(crate) fn connect(self, http: Http) -> Result<Option<Connection>> {
        let Some(p)=self.active else {return Ok(None)};
        let host=p.validate(true)?.host_str().unwrap_or("API").to_owned();
        Ok(Some(Connection {kind:p.provider, model:p.model.clone(), host, backend:p.into_model(http)?}))
    }

    // 僅允許列出的查詢和固定生圖動作，不代理任意 CLI 或執行檔。
    #[cfg(target_os = "linux")]
    pub(crate) fn desktop_query(name: &str, args: &BTreeMap<String, String>) -> Result<Value> {
        use crate::monitor::gpu_devices;
        let result = match name {
            "provider_profile" if args.is_empty() => Self::current()?.profile(),
            "local_ai_tokens" | "tokens_result" | "tokens_cancel"
            | "local_image_generate" | "image_result" | "image_cancel"
            | "local_ai_benchmark" | "benchmark_result" | "benchmark_cancel" => image_jobs::dispatch(name, args)?,
            "gpu_activity" if args.len() == 1 => {
                gpu_devices::activity(args.get("cursor").context("缺少 GPU 分頁位置")?.parse()?, None, None)?
            }
            "gpu_status" if args.len() == 1 => {
                let cursor = args.get("cursor").context("缺少 GPU 分頁位置")?.parse::<usize>()?;
                serde_json::to_value(gpu_devices::read(cursor)?)?
            }
            "gpu_adapter_status" if args.len() == 1 => {
                let device = gpu_devices::read_adapter(args.get("adapter").context("缺少 GPU 裝置 ID")?)?;
                serde_json::json!({"stdout":serde_json::to_string(&device)?,"exit_code":0})
            }
            _ => bail!("不支援的供應商查詢或參數"),
        };
        ensure!(result.to_string().len() <= 8000, "公開查詢結果過長");
        Ok(result)
    }

    pub fn profile(&self) -> Value {
        self.profile_at(Path::new("/opt/agenticos/local-ai/image"))
    }

    #[cfg(test)]
    pub(crate) fn default_for_test(root: &Path) -> Value {
        Self { active: None }.profile_at(root)
    }

    fn profile_at(&self, root: &Path) -> Value {
        let mut profile = self.chat_profile();
        profile["harness"] = Value::from(harness_mode(&path()));
        profile["local_chat_installed"] = Value::Bool(local_ai::installed_alias().is_some());
        profile["local_chat_enabled"] = Value::Bool(local_ai::Feature::Chat.enabled());
        profile["local_images_enabled"] = Value::Bool(local_ai::Feature::Images.enabled());
        images::append(&mut profile, root);
        profile
    }

    fn chat_profile(&self) -> Value {
        let Some(p)=&self.active else {
            return serde_json::json!({"configured":false,"efforts":[],"models":[]});
        };
        let (group,agent)=match p.provider {
            Kind::Openai=>("key","OpenAI"),
            Kind::Claude=>("key","Claude"),
            Kind::Custom=>("key","Responses API"),
            Kind::Local=>("local","AgenticOS"),
            _=>("account",p.model.as_str()),
        };
        let efforts: Vec<String> = match p.provider {
            Kind::Local => local_ai::profile(&p.model).map(|p| p.efforts.into_keys().collect()).unwrap_or_default(),
            Kind::Codex | Kind::ClaudeCode | Kind::Antigravity | Kind::Claude => vec![],
            _ => ["none","low","medium","high"].map(String::from).to_vec(),
        };
        let mut models = Vec::new();
        if p.provider == Kind::Local {
            for model in local_ai::catalog() {
                if model.installed(std::path::Path::new("/var/lib/agenticos-local-ai"))
                    && let Some(profile) = local_ai::profile(&model.alias)
                {
                    models.push(serde_json::json!({"id":model.id, "name":model.alias,
                        "efforts":profile.efforts.into_keys().collect::<Vec<_>>()}));
                }
            }
        }
        serde_json::json!({"configured":true,"provider":p.provider.id(),"group":group,"agent":agent,
            "model":p.model, "efforts":efforts, "models":models})
    }
}

pub fn reply_profile() -> Result<Value> {
    Ok(ProviderManager::current()?.profile())
}

pub fn path() -> PathBuf {
    std::env::var_os("AGENTICOS_PROVIDER_FILE")
        .map(PathBuf::from)
        .unwrap_or_else(|| "/etc/agenticos/provider.json".into())
}
fn harness_mode(path: &Path) -> &'static str {
    match fs::read(path.with_extension("harness.json")) {
        Ok(data) if matches!(serde_json::from_slice::<String>(&data).as_deref(), Ok("free-hand")) => "free-hand",
        _ => "standard",
    }
}

pub(crate) fn free_hand() -> bool {
    harness_mode(&path()) == "free-hand"
}

fn valid_model(s: &str) -> bool {
    !s.is_empty() && s.len() < 256 && s.bytes().all(|b| b.is_ascii_graphic())
}
impl Provider {
    fn validate(&self, need_model: bool) -> Result<Url> {
        let url = Url::parse(&self.base).context("API 網址無效")?;
        if self.provider.account().is_some() {
            let expected = self.provider.account_profile()?;
            ensure!(self.key.is_empty() && self.base == expected.base && self.model == expected.model
                && !self.cache_routing, "帳號供應商不接受 API 設定");
            return Ok(url);
        }
        if self.provider == Kind::Local {
            ensure!(
                self.base == LOCAL_BASE
                    && local_ai::catalog().iter().any(|m| m.alias == self.model)
                    && self.key.len() == 64
                    && self.key.bytes().all(|b| b.is_ascii_hexdigit()),
                "本機 AI 設定格式不符"
            );
            return Ok(url);
        }
        ensure!(
            self.base.len() < 2048
                && url.scheme() == "https"
                && url.has_host()
                && url.username().is_empty()
                && url.password().is_none()
                && url.query().is_none()
                && url.fragment().is_none(),
            "請輸入 HTTPS API 基底網址"
        );
        let canonical = match self.provider {
            Kind::Openai => Some("https://api.openai.com/v1"),
            Kind::Claude => Some("https://api.anthropic.com/v1"),
            Kind::Custom | Kind::Local | Kind::Codex | Kind::ClaudeCode | Kind::Antigravity => None,
        };
        ensure!(
            canonical.is_none_or(|base| base == self.base.trim_end_matches('/')),
            "供應商網址不符"
        );
        ensure!(
            !self.key.is_empty()
                && self.key.len() <= 4096
                && self.key.bytes().all(|b| b.is_ascii_graphic()),
            "請檢查 API 金鑰"
        );
        ensure!(!need_model || valid_model(&self.model), "請選擇預設模型");
        Ok(url)
    }
    pub fn load(path: &Path) -> Result<Option<Self>> {
        Ok(Profiles::load(path)?.map(|profiles| {
            let mut active = profiles.active;
            if active.provider == Kind::Local && path == self::path()
                && let Some(alias) = local_ai::installed_alias() {
                active.model = alias.to_owned();
            }
            active
        }))
    }

    fn caption(&self) -> Result<String> {
        let label = match self.provider {
            Kind::Codex | Kind::ClaudeCode | Kind::Antigravity => return Ok(self.model.clone()),
            Kind::Openai => "OpenAI".into(),
            Kind::Claude => "Claude".into(),
            Kind::Local => "Local AI".into(),
            Kind::Custom => self.validate(true)?.host_str().unwrap_or("API").to_owned(),
        };
        Ok(format!("{label} · {}", self.model))
    }

    fn endpoint_id(&self) -> String {
        use sha2::{Digest, Sha256};
        format!("{:x}", Sha256::digest(self.base.trim_end_matches('/')))
    }

    pub fn into_model(self, client: Http) -> Result<Box<dyn Model>> {
        Ok(match self.provider {
            Kind::Codex | Kind::ClaudeCode | Kind::Antigravity => self.provider.account().unwrap().model(),
            Kind::Claude => Box::new(Claude::new(client, self.base, self.key, self.model)),
            Kind::Local => Box::new(Responses::local(
                client.loopback()?,
                &self.base,
                self.key,
                self.model,
            )),
            Kind::Custom => Box::new(
                Responses::new(client, &self.base, self.key, self.model)
                    .with_custom_cache_routing(self.cache_routing),
            ),
            Kind::Openai => Box::new(Responses::new(client, &self.base, self.key, self.model)),
        })
    }

    fn save(&self, path: &Path) -> Result<()> {
        self.validate(true)?;
        save_private(path, self)
    }
    fn models(&self, http: &Http, mut out: impl Write) -> Result<()> {
        self.validate(false)?;
        let url = format!("{}/models", self.base.trim_end_matches('/'));
        let mut cursor = String::new();
        let mut ids = BTreeSet::new();
        for _ in 0..64 {
            let r = http
                .send(|c| {
                    let q = c.get(&url);
                    if self.provider == Kind::Claude {
                        let mut q = q
                            .header("x-api-key", &self.key)
                            .header("anthropic-version", "2023-06-01")
                            .query(&[("limit", "100")]);
                        if !cursor.is_empty() {
                            q = q.query(&[("after_id", &cursor)]);
                        }
                        q
                    } else {
                        q.bearer_auth(&self.key)
                    }
                })
                .map_err(|_| anyhow::anyhow!("無法連到供應商"))?;
            match r.status().as_u16() {
                401 | 403 => {
                    writeln!(out, "!auth")?;
                    return Ok(());
                }
                404 | 405 if self.provider == Kind::Custom => {
                    writeln!(out, "!manual")?;
                    return Ok(());
                }
                200 => {}
                _ => bail!("無法取得可用模型"),
            }
            let page: Value = json_body(r, 2 << 20)?;
            for row in page["data"].as_array().context("模型清單格式不符")? {
                if let Some(id) = row["id"].as_str().filter(|id| valid_model(id)) {
                    if ids.insert(id.to_owned()) {
                        writeln!(out, "+{id}")?;
                    }
                }
            }
            if self.provider != Kind::Claude || page["has_more"] != true {
                if ids.is_empty() && self.provider == Kind::Custom {
                    writeln!(out, "!manual")?;
                } else {
                    ensure!(!ids.is_empty(), "此金鑰沒有可用模型");
                }
                return Ok(());
            }
            let next = page["last_id"]
                .as_str()
                .filter(|s| valid_model(s) && *s != cursor)
                .context("模型清單分頁無效")?;
            cursor = next.into();
        }
        bail!("模型清單超出限制")
    }
}

#[derive(Deserialize, Serialize)]
struct Profiles {
    #[serde(flatten)]
    active: Provider,
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    retained: BTreeMap<Kind, Provider>,
}

impl Profiles {
    fn local(&self) -> Option<&Provider> {
        if self.active.provider == Kind::Local {
            Some(&self.active)
        } else {
            self.retained.get(&Kind::Local)
        }
    }

    fn load(path: &Path) -> Result<Option<Self>> {
        let f = match File::open(path) {
            Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
            r => r?,
        };
        let m = f.metadata()?;
        ensure!(
            m.is_file() && m.permissions().mode() & 0o077 == 0 && m.len() <= 32768,
            "供應商設定檔權限或大小不符"
        );
        let profiles: Self =
            serde_json::from_reader(f).map_err(|_| anyhow::anyhow!("供應商設定檔格式不符"))?;
        profiles.active.validate(true)?;
        for (kind, provider) in &profiles.retained {
            ensure!(
                *kind != profiles.active.provider && *kind == provider.provider,
                "供應商分類不符"
            );
            provider.validate(true)?;
        }
        Ok(Some(profiles))
    }
}

fn save_private(path: &Path, value: &impl Serialize) -> Result<()> {
    let parent = path.parent().context("缺少設定目錄")?;
    fs::create_dir_all(parent)?;
    let mut tmp = NamedTempFile::new_in(parent)?;
    serde_json::to_writer(tmp.as_file_mut(), value)?;
    tmp.as_file().sync_all()?;
    tmp.persist(path)?;
    File::open(parent)?.sync_all()?;
    Ok(())
}

#[derive(Default)]
struct Switch {
    expected: Option<Option<Kind>>,
    remove: bool,
}

impl Switch {
    fn parse(expected: &str, action: &str) -> Result<Self> {
        let expected = if expected.is_empty() {
            None
        } else {
            Some(Kind::parse(expected)?)
        };
        ensure!(
            matches!(action, "keep" | "remove") && (action != "remove" || expected.is_some()),
            "供應商切換選項不符"
        );
        Ok(Self {
            expected: Some(expected),
            remove: action == "remove",
        })
    }

    fn lock(path: &Path) -> Result<File> {
        let parent = path.parent().context("缺少設定目錄")?;
        fs::create_dir_all(parent)?;
        let lock = OpenOptions::new()
            .create(true)
            .write(true)
            .truncate(false)
            .mode(0o600)
            .open(path.with_extension("lock"))?;
        lock.lock()?;
        Ok(lock)
    }

    fn apply(self, path: &Path, target: Kind, mut replacement: Option<Provider>) -> Result<()> {
        let _lock = Self::lock(path)?;
        let old = Profiles::load(path)?;
        let active = old.as_ref().map(|profiles| profiles.active.provider);
        ensure!(
            self.expected.is_none_or(|expected| expected == active),
            "使用中的供應商已變更"
        );
        ensure!(!self.remove || active != Some(target), "請選擇另一個供應商");
        let (prior, mut retained) = old.map_or_else(
            || (None, BTreeMap::new()),
            |profiles| (Some(profiles.active), profiles.retained),
        );
        let saved = retained.remove(&target);
        if let Some(new) = replacement.as_mut().filter(|p| p.provider == Kind::Custom) {
            let previous = prior
                .as_ref()
                .filter(|p| p.provider == target)
                .or(saved.as_ref());
            new.cache_routing = previous.is_some_and(|p| {
                p.cache_routing && p.base.trim_end_matches('/') == new.base.trim_end_matches('/')
            });
        }
        let active = replacement.or(saved).context("找不到已保留的供應商設定")?;
        ensure!(active.provider == target, "供應商分類不符");
        active.validate(true)?;
        if let Some(prior) = prior.filter(|prior| !self.remove && prior.provider != target) {
            retained.insert(prior.provider, prior);
        }
        save_private(path, &Profiles { active, retained })
    }
}

fn set_cache_routing(path: &Path, enabled: bool, endpoint: Option<&str>) -> Result<()> {
    let _lock = Switch::lock(path)?;
    let mut profiles = Profiles::load(path)?.context("尚未設定供應商")?;
    ensure!(
        profiles.active.provider == Kind::Custom,
        "請先選擇自訂供應商"
    );
    ensure!(
        endpoint.is_none_or(|id| id == profiles.active.endpoint_id()),
        "使用中的端點已變更"
    );
    profiles.active.cache_routing = enabled;
    save_private(path, &profiles)
}
fn new_local() -> Provider {
    use std::fmt::Write as _;
    let mut key = String::with_capacity(64);
    for byte in rand::random::<[u8; 32]>() {
        let _ = write!(key, "{byte:02x}");
    }
    Provider {
        provider: Kind::Local,
        cache_routing: false,
        base: LOCAL_BASE.into(),
        model: local_ai::DEFAULT_ALIAS.into(),
        key,
    }
}

fn local_pending(path: &Path) -> Result<Provider> {
    Provider::load(&path.with_file_name(LOCAL_PENDING))?
        .filter(|p| p.provider == Kind::Local)
        .context("找不到要安裝的本地 AI 設定")
}

fn read_local_id(options: &[String]) -> Result<&'static local_ai::LocalModel> {
    let id = match options {
        [] => local_ai::DEFAULT_ID,
        [id] => id,
        _ => bail!("本地模型操作參數不符"),
    };
    local_ai::catalog()
        .iter()
        .find(|m| m.id == id)
        .context("未知本地模型")
}

#[cfg(target_os = "linux")]
pub fn local_status_cli(options: &[String]) -> Result<()> {
    local_ai::status::cli(options)
}

#[cfg(target_os = "linux")]
pub fn local_benchmark_cli(options: &[String]) -> Result<()> {
    local_ai::benchmark::cli(options)
}

#[cfg(target_os = "linux")]
pub(crate) fn load_local() -> Result<Provider> {
    let mut profiles = Profiles::load(&path())?.context("尚未設定本地 AI")?;
    if profiles.active.provider == Kind::Local {
        Ok(profiles.active)
    } else {
        profiles.retained.remove(&Kind::Local).context("尚未設定本地 AI")
    }
}

/// 以匿名管線傳遞 UI 欄位，不把金鑰放在程序參數或日誌。
pub fn setup(args: Vec<String>) -> Result<()> {
    let [action, scope, options @ ..] = args.as_slice() else {
        bail!("缺少供應商操作")
    };
    #[cfg(target_os="linux")]
    if matches!(action.as_str(), "account-login" | "account-run")
        && scope == "installed" && options.len() == 1
    {
        let client = Kind::parse(&options[0])?.account().context("未知帳號供應商")?;
        return client.interactive(action == "account-login");
    }
    ensure!(
        options.is_empty()
            || action == "cache-routing"
            || (scope == "installed"
                && matches!(
                    action.as_str(),
                    "harness" | "activate-local" | "prepare-local" | "local-model" | "local-profile" | "remove-model"
                )),
        "供應商操作參數不符"
    );
    let path = match scope.as_str() {
        "live" => PathBuf::from("/run/agenticos-installer/provider.json"),
        "installed" => path(),
        _ => bail!("未知設定範圍"),
    };
    if action == "harness" && scope == "installed" {
        match options {
            [] => println!("{}", harness_mode(&path)),
            [mode] if matches!(mode.as_str(), "standard" | "free-hand") => {
                save_private(&path.with_extension("harness.json"), mode)?;
            }
            _ => bail!("請指定 standard 或 free-hand"),
        }
        return Ok(());
    }
    if action == "status" {
        if let Some(p) = Provider::load(&path)? {
            println!("{}", p.caption()?);
        }
        return Ok(());
    }
    if action == "cache-routing" {
        let (mode, endpoint) = match options {
            [mode] => (mode, None),
            [mode, endpoint] => (mode, Some(endpoint.as_str())),
            _ => bail!("請指定 on 或 off"),
        };
        ensure!(matches!(mode.as_str(), "on" | "off"), "請指定 on 或 off");
        return set_cache_routing(&path, mode == "on", endpoint);
    }
    if action == "inventory" {
        if scope == "installed" { println!("harness\t{}", harness_mode(&path)); }
        if let Some(profiles) = Profiles::load(&path)? {
            if let Some(local) = profiles.local() {
                if let Some(model) = local_ai::catalog().iter().find(|m| m.alias == local.model) {
                    println!("local-selected\t{}", model.id);
                }
            }
            let active = profiles.active;
            println!("active\t{}\t{}", active.provider.id(), active.caption()?);
            if active.provider == Kind::Custom {
                println!(
                    "cache-routing\t{}\t{}",
                    u8::from(active.cache_routing),
                    active.endpoint_id()
                );
            }
            for kind in profiles.retained.keys() {
                println!("retained\t{}", kind.id());
            }
        }
        if scope == "installed" {
            let mut out = io::stdout().lock();
            #[cfg(target_os = "linux")]
            local_ai::status::read().write_ui(&mut out)?;
            for model in local_ai::catalog() {
                model.list_entry(&mut out)?;
                // 沿用對話模型選單的檔案判定，舊版桌面可忽略此附加記錄。
                if model.installed(std::path::Path::new("/var/lib/agenticos-local-ai")) {
                    writeln!(out, "local-installed\t{}", model.id)?;
                }
            }
        }
        return Ok(());
    }
    match (action.as_str(), scope.as_str()) {
        #[cfg(target_os = "linux")]
        ("local-runtime-status", "installed") => {
            local_ai::status::read().write_ui(io::stdout().lock())?;
            return Ok(());
        }
        ("local-profile", "installed") => {
            println!("{}", serde_json::to_string(&read_local_id(options)?.profile())?);
            return Ok(());
        }
        ("remove-model", "installed") => return model_removal::remove(options),
        ("local-model", "installed") => {
            read_local_id(options)?.manifest(io::stdout().lock())?;
            return Ok(());
        }
        ("prepare-local", "installed") => {
            let model = read_local_id(options)?;
            let pending = path.with_file_name(LOCAL_PENDING);
            if let Ok(prior) = local_pending(&path) {
                if prior.model == model.alias {
                    return Ok(());
                }
            }
            let mut local = new_local();
            if let Some(profiles) = Profiles::load(&path)? {
                if let Some(saved) = profiles.local() {
                    local.key.clone_from(&saved.key);
                }
            }
            local.model.clone_from(&model.alias);
            local.save(&pending)?;
            return Ok(());
        }
        ("write-local-key", "installed") => {
            // 只供安裝助手透過權限受控的檔案重導向使用。
            writeln!(io::stdout().lock(), "{}", local_pending(&path)?.key)?;
            return Ok(());
        }
        ("check-local", "installed") => {
            let pending = local_pending(&path)?;
            let mut http = Http::new(Arc::new(AtomicBool::new(false)))?.loopback()?;
            http.deadline = Some(Instant::now() + Duration::from_secs(5));
            let mut models = Vec::new();
            pending.models(&http, &mut models)?;
            let listed = String::from_utf8(models)?;
            ensure!(
                listed
                    .lines()
                    .any(|line| line.strip_prefix('+') == Some(&pending.model)),
                "本地服務尚未提供選定的模型"
            );
            return Ok(());
        }
        ("activate-local", "installed") => {
            let switch = match options {
                [] => Switch::default(),
                [expected, action] => Switch::parse(expected, action)?,
                _ => bail!("供應商切換選項不符"),
            };
            return switch.apply(&path, Kind::Local, Some(local_pending(&path)?));
        }
        _ => {}
    }
    let mut data = String::new();
    io::stdin().take(8193).read_to_string(&mut data)?;
    ensure!(data.len() <= 8192, "設定太長");
    let fields: Vec<_> = data.split_terminator('\n').collect();
    let (kind, base, key, model, switch) = match (action.as_str(), fields.as_slice()) {
        ("account-list", []) if scope == "installed" => {
            std::thread::scope(|s| {
                for target in [Kind::Codex, Kind::ClaudeCode, Kind::Antigravity] {
                    s.spawn(move || {
                        let client=target.account().unwrap();
                        #[cfg(target_os="linux")]
                        let managed=agents::managed(client);
                        #[cfg(not(target_os="linux"))]
                        let managed=false;
                        println!("client\t{}\t{}\t{}",target.id(),client.desktop_login(),u8::from(managed));
                    });
                }
            });
            return Ok(());
        }
        #[cfg(target_os="linux")]
        ("account-install" | "account-remove", [kind]) if scope=="installed" => {
            let target=Kind::parse(kind)?;
            let client=target.account().context("未知帳號供應商")?;
            return if action=="account-install" { agents::install(client) }
                else { agents::remove(&path,target,client) };
        }
        ("account-status", [kind]) if scope == "installed" => {
            let client = Kind::parse(kind)?.account().context("未知帳號供應商")?;
            println!("account\t{}",client.desktop_login());
            return Ok(());
        }
        ("activate", [kind, expected, choice]) => {
            let target = Kind::parse(kind)?;
            if let Some(client) = target.account() {
                ensure!(scope == "installed", "請先完成系統安裝");
                #[cfg(target_os="linux")]
                let _package=if unsafe {libc::geteuid()}==0 {
                    Some(Switch::lock(Path::new("/usr/local/bin/.agenticos-agents"))?)
                } else { None };
                let login=client.desktop_login();
                ensure!(login=="signed-in" || (login=="signed-out" && *choice=="keep"),
                        "請先安裝官方 Agent，未登入時須保留原設定");
                ensure!(client.desktop_runnable(),"Agent 無法啟動");
                return Switch::parse(expected, choice)?.apply(&path, target, Some(target.account_profile()?));
            }
            let switch = Switch::parse(expected, choice)?;
            if target == Kind::Local {
                ensure!(scope == "installed" && local_ai::Feature::Chat.enabled(), "請先啟用本地對話");
                let alias = local_ai::installed_alias().context("請先安裝本地對話模型")?;
                // 使用者切至線上時可能曾移除本地設定。只允許系統設定檔沿用現有引擎憑證。
                #[cfg(target_os = "linux")]
                if path == Path::new("/etc/agenticos/provider.json") {
                    let key = crate::models::local_ai_api::engine_key()?;
                    let local = Provider {
                        provider: Kind::Local,
                        base: LOCAL_BASE.into(),
                        model: alias.into(),
                        key: key.to_string(),
                        cache_routing: false,
                    };
                    return switch.apply(&path, target, Some(local));
                }
                #[cfg(not(target_os = "linux"))]
                let _ = alias;
            }
            return switch.apply(&path, target, None);
        }
        ("save-switch", [kind, base, key, model, expected, choice]) => {
            (*kind, *base, *key, *model, Switch::parse(expected, choice)?)
        }
        ("save" | "models", [kind, base, key, model]) => {
            (*kind, *base, *key, *model, Switch::default())
        }
        _ => bail!("供應商設定欄位不符"),
    };
    let provider = Kind::parse(kind)?;
    let base = match provider {
        Kind::Openai => "https://api.openai.com/v1",
        Kind::Claude => "https://api.anthropic.com/v1",
        Kind::Custom => base,
        Kind::Codex | Kind::ClaudeCode | Kind::Antigravity => bail!("請在官方 App 登入"),
        Kind::Local => bail!("請使用本地 AI 安裝程序"),
    };
    let p = Provider {
        provider,
        cache_routing: false,
        base: base.trim_end_matches('/').into(),
        key: key.to_string(),
        model: model.to_string(),
    };
    match action.as_str() {
        "save" | "save-switch" => switch.apply(&path, p.provider, Some(p)),
        "models" => p.models(
            &Http::new(Arc::new(AtomicBool::new(false)))?,
            io::stdout().lock(),
        ),
        _ => bail!("未知供應商操作"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture(provider: Kind) -> Provider {
        let base = match provider {
            Kind::Openai => "https://api.openai.com/v1",
            Kind::Claude => "https://api.anthropic.com/v1",
            Kind::Custom => "https://example.invalid/v1",
            Kind::Codex | Kind::ClaudeCode | Kind::Antigravity => return provider.account_profile().unwrap(),
            Kind::Local => return new_local(),
        };
        Provider {
            provider,
            cache_routing: false,
            base: base.into(),
            model: "fixture-model".into(),
            key: format!("test-key-{}", provider.id()),
        }
    }

    #[test]
    fn manager_routes_and_redacts() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("provider.json");
        let mut previous = None;
        for (kind, group) in [(Kind::Openai,"key"),(Kind::Codex,"account"),
            (Kind::ClaudeCode,"account"),(Kind::Antigravity,"account"),
            (Kind::Claude,"key"),(Kind::Custom,"key"),(Kind::Local,"local")] {
            Switch::default().apply(&path, kind, Some(fixture(kind)))?;
            let manager = ProviderManager { active: Provider::load(&path)? };
            let output = manager.profile();
            assert_eq!(output["group"],group);
            assert_eq!(output["provider"],kind.id());
            assert!(output.get("key").is_none() && output.get("base").is_none());
            assert!(!output.to_string().contains("test-key-"));
            assert_ne!(Some(manager.revision()),previous);
            previous = Some(manager.revision());
            let backend = manager.connect(Http::new(Arc::new(AtomicBool::new(false)))?)?.unwrap();
            assert_eq!(backend.kind,kind);
            assert_eq!(backend.model,output["model"]);
        }
        let mut mixed=fixture(Kind::ClaudeCode);
        mixed.key="unexpected".into();
        assert!(mixed.validate(true).is_err());
        assert_eq!(Profiles::load(&path)?.unwrap().retained[&Kind::Openai].key,"test-key-openai");
        Ok(())
    }

    #[test]
    fn cache_routing_stays_with_the_saved_endpoint() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("provider.json");
        fixture(Kind::Custom).save(&path)?;
        let original = Provider::load(&path)?.unwrap();
        assert!(!original.cache_routing);
        assert!(!fs::read_to_string(&path)?.contains("cache_routing"));
        set_cache_routing(&path, true, Some(&original.endpoint_id()))?;
        Switch::parse("custom", "keep")?.apply(&path, Kind::Claude, Some(fixture(Kind::Claude)))?;
        assert!(set_cache_routing(&path, false, None).is_err());
        Switch::parse("claude", "keep")?.apply(&path, Kind::Custom, None)?;
        let mut edited = fixture(Kind::Custom);
        edited.base.push('/');
        edited.model = "other-model".into();
        Switch::default().apply(&path, Kind::Custom, Some(edited))?;
        assert!(Provider::load(&path)?.unwrap().cache_routing);
        let mut other = fixture(Kind::Custom);
        other.base = "https://other.invalid/v1".into();
        Switch::default().apply(&path, Kind::Custom, Some(other))?;
        assert!(set_cache_routing(&path, true, Some(&original.endpoint_id())).is_err());
        let profiles = Profiles::load(&path)?.unwrap();
        assert!(!profiles.active.cache_routing);
        assert_eq!(profiles.active.key, original.key);
        assert_eq!(profiles.retained[&Kind::Claude].key, "test-key-claude");
        Ok(())
    }

    #[test]
    fn custom_cache_key_over_http_is_scoped_to_endpoint_and_chat() -> Result<()> {
        let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
        let url = format!("http://{}", server.server_addr());
        let captures = std::thread::spawn(move || {
            let mut keys = Vec::new();
            for _ in 0..8 {
                let mut req = server
                    .recv_timeout(Duration::from_secs(5))
                    .unwrap()
                    .unwrap();
                let body: Value = serde_json::from_reader(req.as_reader()).unwrap();
                keys.push(body.get("prompt_cache_key").cloned());
                req.respond(tiny_http::Response::from_string(
                    "data: {\"type\":\"response.completed\",\"response\":{\"output\":[]}}\n\n",
                ))
                .unwrap();
            }
            keys
        });
        for (enabled, endpoint, threads) in [
            (false, "v1", vec![Some("one")]),
            (
                true,
                "v1",
                vec![Some("one"), Some("two"), None, Some("one")],
            ),
            (true, "v2", vec![Some("one")]),
        ] {
            let mut provider = fixture(Kind::Custom);
            provider.base = format!("{url}/{endpoint}");
            provider.cache_routing = enabled;
            let mut model =
                provider.into_model(Http::new(Arc::new(AtomicBool::new(false)))?.loopback()?)?;
            for thread in threads {
                model.set_cache_scope(thread);
                model.round(&[], &[], "zh-TW", &mut |_| Ok(()))?;
            }
            if enabled {
                model
                    .background()
                    .unwrap()
                    .round(&[], &[], "zh-TW", &mut |_| Ok(()))?;
            }
        }
        let keys = captures.join().unwrap();
        for i in [0, 3, 5, 7] {
            assert_eq!(keys[i], None);
        }
        let key = keys[1].as_ref().and_then(Value::as_str).unwrap();
        assert!(key.len() == 64 && key.bytes().all(|b| b.is_ascii_hexdigit()));
        assert_eq!(keys[1], keys[4]);
        for i in [2, 6] {
            assert!(keys[i].is_some() && keys[i] != keys[1]);
        }
        Ok(())
    }

    #[test]
    fn switches_between_saved_and_removed_provider_profiles() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("provider.json");
        fixture(Kind::Openai).save(&path)?;
        Switch::parse("openai", "keep")?.apply(&path, Kind::Claude, Some(fixture(Kind::Claude)))?;
        let profiles = Profiles::load(&path)?.unwrap();
        assert!(profiles.active.provider == Kind::Claude);
        assert_eq!(profiles.retained[&Kind::Openai].key, "test-key-openai");
        assert_eq!(fs::metadata(&path)?.permissions().mode() & 0o777, 0o600);

        let before = fs::read(&path)?;
        assert!(
            Switch::parse("openai", "remove")?
                .apply(&path, Kind::Local, Some(new_local()))
                .is_err()
        );
        assert!(
            Switch::parse("claude", "remove")?
                .apply(&path, Kind::Local, None)
                .is_err()
        );
        assert!(
            Switch::parse("claude", "remove")?
                .apply(&path, Kind::Custom, Some(fixture(Kind::Openai)))
                .is_err()
        );
        assert_eq!(fs::read(&path)?, before);

        Switch::parse("claude", "remove")?.apply(&path, Kind::Openai, None)?;
        let profiles = Profiles::load(&path)?.unwrap();
        assert!(profiles.active.provider == Kind::Openai);
        assert_eq!(profiles.active.key, "test-key-openai");
        assert!(profiles.retained.is_empty());
        assert!(!fs::read_to_string(&path)?.contains("test-key-claude"));
        assert!(
            Switch::parse("openai", "keep")?
                .apply(&path, Kind::Claude, None)
                .is_err()
        );
        Switch::parse("openai", "keep")?.apply(&path, Kind::Local, Some(new_local()))?;
        Switch::parse("local", "keep")?.apply(&path, Kind::Openai, None)?;
        Switch::parse("openai", "keep")?.apply(&path, Kind::Local, None)?;
        assert!(Provider::load(&path)?.unwrap().provider == Kind::Local);
        Ok(())
    }

    #[test]
    fn local_provider_requires_the_exact_loopback_service() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("provider.json");
        let mut local = new_local();
        local.save(&path)?;
        let loaded = Provider::load(&path)?.unwrap();
        assert!(loaded.provider == Kind::Local);
        assert_eq!(loaded.model, local_ai::DEFAULT_ALIAS);
        for bad in [
            "http://[::1]:17865/v1",
            "http://192.0.2.1:17865/v1",
            "http://127.0.0.1:17865/v1?x=1",
        ] {
            local.base = bad.into();
            assert!(local.validate(true).is_err());
        }
        local.base = LOCAL_BASE.into();
        local.provider = Kind::Custom;
        assert!(local.validate(true).is_err());
        Ok(())
    }
}
