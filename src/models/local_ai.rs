//! 內建模型目錄由安裝程式、服務啟動器與供應商設定共用。
use serde::Deserialize;
use std::{
    io::{self, Write},
    sync::OnceLock,
};

#[cfg(target_os = "linux")]
pub(crate) mod benchmark;
#[cfg(target_os = "linux")]
pub(crate) mod status;
pub mod performance;

/// 桌面及遠端共用的功能開關，不停止兩者共用的推論服務。
pub(crate) enum Feature { Chat, Images }
impl Feature {
    pub(crate) fn enabled(self) -> bool {
        let marker = match self {
            Self::Chat => "/etc/agenticos-local-chat.disabled",
            Self::Images => "/etc/agenticos-local-images.disabled",
        };
        matches!(std::fs::symlink_metadata(marker), Err(e) if e.kind() == std::io::ErrorKind::NotFound)
    }
}

/// 長上下文站台可以放寬本地生成時限，與遠端供應商的連線設定分開。
pub(crate) fn generation_timeout(default: std::time::Duration) -> std::time::Duration {
    #[cfg(target_os = "linux")]
    {
        let Some(model) = std::fs::read_to_string("/var/lib/agenticos-local-ai/model-id")
            .ok()
            .and_then(|id| catalog().iter().find(|model| model.id == id.trim()))
        else {
            return default;
        };
        let config = std::path::Path::new("/etc/agenticos-local-ai");
        if std::fs::read_to_string(config.join("engines").join(&model.id))
            .is_ok_and(|engine| engine.trim() == "strata")
            && let Some(seconds) = std::fs::read_to_string(config.join("timeouts").join(&model.id))
                .ok()
                .and_then(|value| value.trim().parse::<u32>().ok())
        {
            return default.max(std::time::Duration::from_secs(u64::from(seconds)));
        }
    }
    default
}

pub const DEFAULT_ID: &str = "qwen3-0.6b";
pub const DEFAULT_ALIAS: &str = "Qwen3-0.6B";

#[derive(Deserialize)]
pub struct LocalModel {
    pub id: String,
    pub alias: String,
    efforts: std::collections::BTreeMap<String, String>,
    direct_answer_reasoning_effort: Option<String>,
    revision_reasoning_effort: Option<String>,
    runtime: String,
    repo: String,
    revision: String,
    ram_mib: u32,
    context: u32,
    batch: u32,
    ubatch: u32,
    #[serde(default)]
    lazy_tensors: bool,
    #[serde(default)]
    host_ops_cpu: bool,
    files: Vec<ModelFile>,
}

#[derive(Deserialize)]
struct ModelFile {
    path: String,
    bytes: u64,
    sha256: String,
}

pub fn catalog() -> &'static [LocalModel] {
    static CATALOG: OnceLock<Vec<LocalModel>> = OnceLock::new();
    CATALOG.get_or_init(|| {
        serde_json::from_str(include_str!("../../linux/installer/local-models.json"))
            .expect("內建本地模型目錄必須有效")
    })
}

pub(crate) fn reply_fields(alias: &str, revised: bool) -> serde_json::Map<String, serde_json::Value> {
    if revised && let Some(effort) = catalog().iter().find(|m| m.alias == alias)
        .and_then(|m| m.revision_reasoning_effort.as_deref())
    {
        return serde_json::Map::from_iter([
            ("reasoning".into(), serde_json::json!({"effort":effort})),
            ("chat_template_kwargs".into(), serde_json::json!({"enable_thinking":true,"reasoning_effort":effort})),
        ]);
    }
    direct_answer_fields(alias)
}

pub(crate) fn direct_answer_fields(alias: &str) -> serde_json::Map<String, serde_json::Value> {
    let mut fields = serde_json::Map::new();
    let mut kwargs = serde_json::json!({"enable_thinking": false});
    if let Some(effort) = catalog()
        .iter()
        .find(|model| model.alias == alias)
        .and_then(|model| model.direct_answer_reasoning_effort.as_deref())
    {
        // llama.cpp 的嵌入模板與 Strata 的 Responses 入口各讀取一種欄位。
        kwargs["reasoning_effort"] = serde_json::json!(effort);
        fields.insert("reasoning".into(), serde_json::json!({"effort": effort}));
    }
    fields.insert("chat_template_kwargs".into(), kwargs);
    fields
}

#[derive(Deserialize, serde::Serialize)]
pub(crate) struct Profile {
    id: String,
    revision: String,
    pub efforts: std::collections::BTreeMap<String, String>,
}

pub(crate) fn installed_alias() -> Option<&'static str> {
    let id = std::fs::read_to_string("/var/lib/agenticos-local-ai/model-id").ok()?;
    catalog().iter().find(|m| m.id == id.trim()).map(|m| m.alias.as_str())
}

pub(crate) fn profile(alias: &str) -> Option<Profile> {
    let model = catalog().iter().find(|model| model.alias == alias)?;
    Some(model.profile_at(std::path::Path::new("/var/lib/agenticos-local-ai/profiles")))
}

impl LocalModel {
    pub(crate) fn profile(&self) -> Profile {
        Profile { id: self.id.clone(), revision: self.revision.clone(), efforts: self.efforts.clone() }
    }

    // 舊安裝、換版及損壞的設定都回到對應權重的內建能力。
    fn profile_at(&self, dir: &std::path::Path) -> Profile {
        std::fs::read(dir.join(format!("{}.json", self.id))).ok()
            .and_then(|data| serde_json::from_slice::<Profile>(&data).ok())
            .filter(|p| p.id == self.id && p.revision == self.revision && !p.efforts.is_empty()
                && p.efforts.iter().all(|(k,v)| self.efforts.get(k) == Some(v)))
            .unwrap_or_else(|| self.profile())
    }

    pub(crate) fn files_at(&self, root: &std::path::Path) -> impl Iterator<Item = (std::path::PathBuf, u64)> {
        let dir = if self.id == DEFAULT_ID { root.to_owned() } else { root.join(&self.id) };
        self.files.iter().map(move |f| (dir.join(f.path.rsplit('/').next().unwrap()), f.bytes))
    }

    pub(crate) fn installed(&self, root: &std::path::Path) -> bool {
        !self.files.is_empty() && self.files_at(root).all(|(path, bytes)| {
            path.metadata().is_ok_and(|m| m.is_file() && m.len() > 0 &&
                (m.len() == bytes || path.is_symlink()))
        })
    }

    pub fn list_entry(&self, mut out: impl Write) -> io::Result<()> {
        let bytes: u64 = self.files.iter().map(|file| file.bytes).sum();
        writeln!(
            out,
            "local-model\t{}\t{}\t{}\t{}",
            self.id, self.alias, bytes, self.ram_mib
        )
    }

    pub fn manifest(&self, mut out: impl Write) -> io::Result<()> {
        let directory = if self.id == DEFAULT_ID { "." } else { &self.id };
        writeln!(
            out,
            "{} {} {} {} {} {} {} {}",
            self.alias,
            self.runtime,
            directory,
            self.context,
            self.batch,
            self.ubatch,
            u8::from(self.lazy_tensors),
            u8::from(self.host_ops_cpu)
        )?;
        for file in &self.files {
            let name = file.path.rsplit('/').next().expect("內建模型檔名");
            writeln!(
                out,
                "{} {} {} https://huggingface.co/{}/resolve/{}/{}",
                file.bytes, file.sha256, name, self.repo, self.revision, file.path
            )?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeSet;

    #[test]
    fn web_conversation_profiles_follow_model_and_revision() {
        let dir = tempfile::tempdir().unwrap();
        for model in catalog() {
            let path = dir.path().join(format!("{}.json",model.id));
            let mut p = model.profile();
            assert!(!p.efforts.is_empty());
            p.efforts.retain(|k,_| k == "none");
            std::fs::write(&path,serde_json::to_vec(&p).unwrap()).unwrap();
            assert_eq!(model.profile_at(dir.path()).efforts.len(),1);
            p.revision.clear();
            std::fs::write(path,serde_json::to_vec(&p).unwrap()).unwrap();
            assert_eq!(model.profile_at(dir.path()).efforts,model.efforts);
        }
        assert!(!profile("Qwen4-35B-A3B").unwrap().efforts.contains_key("medium"));
        assert!(profile("Inkling-2-Mini").unwrap().efforts.contains_key("medium"));
    }

    #[test]
    fn revised_requests_use_only_catalogued_effort() {
        let alias = "Qwen4-35B-A3B";
        let fields = reply_fields(alias, true);
        assert_eq!(fields["reasoning"]["effort"], "low");
        assert_eq!(fields["chat_template_kwargs"], serde_json::json!({"enable_thinking":true,"reasoning_effort":"low"}));
        assert_eq!(reply_fields(alias, false), direct_answer_fields(alias));
        for other in ["Other-Qwen4-35B-A3B", "Inkling-2-Mini"] {
            assert_eq!(reply_fields(other, true), direct_answer_fields(other));
        }
    }

    #[test]
    fn direct_answer_uses_the_registered_model_template() {
        assert_eq!(
            serde_json::Value::Object(direct_answer_fields("Inkling-2-Mini")),
            serde_json::json!({
                "reasoning": {"effort": "none"},
                "chat_template_kwargs": {"enable_thinking": false, "reasoning_effort": "none"}
            })
        );
        for alias in ["Qwen4-35B-A3B", "Other-Inkling-2-Mini"] {
            assert_eq!(
                serde_json::Value::Object(direct_answer_fields(alias)),
                serde_json::json!({"chat_template_kwargs": {"enable_thinking": false}})
            );
        }
    }

    #[test]
    fn local_model_catalog_has_pinned_complete_manifests() {
        let mut ids = BTreeSet::new();
        let mut aliases = BTreeSet::new();
        for model in catalog() {
            assert!(ids.insert(model.id.as_str()));
            assert!(aliases.insert(model.alias.as_str()));
            assert!(matches!(model.runtime.as_str(), "alpine" | "modern"));
            assert!(model.ubatch <= model.batch && model.batch <= model.context);
            assert_eq!(model.revision.len(), 40);
            assert!(model.revision.bytes().all(|byte| byte.is_ascii_hexdigit()));
            let mut manifest = Vec::new();
            model.manifest(&mut manifest).unwrap();
            let manifest = String::from_utf8(manifest).unwrap();
            let mut lines = manifest.lines();
            assert_eq!(lines.next().unwrap().split(' ').count(), 8);
            assert!(!model.files.is_empty());
            for (line, file) in lines.zip(&model.files) {
                assert_eq!(line.split(' ').count(), 4);
                assert_eq!(file.sha256.len(), 64);
                assert!(file.sha256.bytes().all(|byte| byte.is_ascii_hexdigit()));
                assert!(file.bytes > 0);
            }
        }
        assert!(ids.contains(DEFAULT_ID));
        assert!(aliases.contains(DEFAULT_ALIAS));
        assert_eq!(
            catalog()
                .iter()
                .find(|m| m.id == "qwen4-35b-a3b")
                .unwrap()
                .files
                .len(),
            2
        );
        let inkling = catalog()
            .iter()
            .find(|model| model.id == "inkling-2-mini")
            .expect("安裝精靈須提供 Inkling 2 Mini");
        assert_eq!(inkling.runtime, "modern");
        assert!(inkling.host_ops_cpu);
        assert_eq!(
            (inkling.context, inkling.batch, inkling.ubatch),
            (8192, 128, 64)
        );
        assert_eq!(inkling.files.len(), 1);
        assert_eq!(inkling.files[0].path, "Inkling-2-Mini-IQ4_NL.gguf");
    }
}
