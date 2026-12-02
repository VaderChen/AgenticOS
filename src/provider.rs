//! AI 供應商的裝置設定。查詢只讀取金鑰，使用者儲存後才取代現有設定。
use crate::{
    auth::json_body,
    claude::Claude,
    http::Http,
    responses::{Model, Responses},
};
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::{
    collections::BTreeSet,
    fs::{self, File},
    io::{self, Read, Write},
    os::unix::fs::PermissionsExt,
    path::{Path, PathBuf},
    sync::{Arc, atomic::AtomicBool},
};
use tempfile::NamedTempFile;
use url::Url;

#[derive(Clone, Copy, Default, PartialEq, Eq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    Openai,
    Claude,
    #[default]
    Custom,
}

#[derive(Deserialize, Serialize)]
pub struct Provider {
    #[serde(default)]
    pub provider: Kind,
    pub base: String,
    pub model: String,
    pub key: String,
}
pub fn path() -> PathBuf {
    std::env::var_os("AGENTICOS_PROVIDER_FILE")
        .map(PathBuf::from)
        .unwrap_or_else(|| "/etc/agenticos/provider.json".into())
}
fn valid_model(s: &str) -> bool {
    !s.is_empty() && s.len() < 256 && s.bytes().all(|b| b.is_ascii_graphic())
}
impl Provider {
    fn validate(&self, need_model: bool) -> Result<Url> {
        let url = Url::parse(&self.base).context("API 網址無效")?;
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
            Kind::Custom => None,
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
        let f = match File::open(path) {
            Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
            r => r?,
        };
        let m = f.metadata()?;
        ensure!(
            m.is_file() && m.permissions().mode() & 0o077 == 0 && m.len() <= 32768,
            "供應商設定檔權限或大小不符"
        );
        let provider: Self =
            serde_json::from_reader(f).map_err(|_| anyhow::anyhow!("供應商設定檔格式不符"))?;
        provider.validate(true)?;
        Ok(Some(provider))
    }
    pub fn into_model(self, client: Http) -> Box<dyn Model> {
        if self.provider == Kind::Claude {
            Box::new(Claude::new(client, self.base, self.key, self.model))
        } else {
            Box::new(Responses::new(client, &self.base, self.key, self.model))
        }
    }
    fn save(&self, path: &Path) -> Result<()> {
        self.validate(true)?;
        let parent = path.parent().context("缺少設定目錄")?;
        fs::create_dir_all(parent)?;
        let mut tmp = NamedTempFile::new_in(parent)?;
        serde_json::to_writer(tmp.as_file_mut(), self)?;
        tmp.as_file().sync_all()?;
        tmp.persist(path)?;
        File::open(parent)?.sync_all()?;
        Ok(())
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
/// 以匿名管線傳遞欄位，程序參數、日誌與 UI 回傳值都不包含金鑰。
pub fn setup(args: Vec<String>) -> Result<()> {
    let [action, scope] = args.as_slice() else {
        bail!("缺少供應商操作")
    };
    let path = match scope.as_str() {
        "live" => PathBuf::from("/run/agenticos-installer/provider.json"),
        "installed" => path(),
        _ => bail!("未知設定範圍"),
    };
    if action == "status" {
        if let Some(p) = Provider::load(&path)? {
            let label = match p.provider {
                Kind::Openai => "OpenAI".into(),
                Kind::Claude => "Claude".into(),
                Kind::Custom => p.validate(true)?.host_str().unwrap_or("API").to_owned(),
            };
            println!("{label} · {}", p.model);
        }
        return Ok(());
    }
    let mut data = String::new();
    io::stdin().take(8193).read_to_string(&mut data)?;
    ensure!(data.len() <= 8192, "設定太長");
    let fields: Vec<_> = data.split_terminator('\n').collect();
    let [kind, base, key, model] = fields.as_slice() else {
        bail!("供應商設定欄位不符")
    };
    let (provider, base) = match *kind {
        "openai" => (Kind::Openai, "https://api.openai.com/v1"),
        "claude" => (Kind::Claude, "https://api.anthropic.com/v1"),
        "custom" => (Kind::Custom, *base),
        _ => bail!("未知供應商"),
    };
    let p = Provider {
        provider,
        base: base.trim_end_matches('/').into(),
        key: key.to_string(),
        model: model.to_string(),
    };
    match action.as_str() {
        "save" => p.save(&path),
        "models" => p.models(
            &Http::new(Arc::new(AtomicBool::new(false)))?,
            io::stdout().lock(),
        ),
        _ => bail!("未知供應商操作"),
    }
}
