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
        serde_json::from_str(include_str!("../linux/installer/local-models.json"))
            .expect("內建本地模型目錄必須有效")
    })
}

impl LocalModel {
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
