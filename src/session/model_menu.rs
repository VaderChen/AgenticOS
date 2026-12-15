//! 桌面只傳模型名稱。啟用時重新核對站台上的安裝目錄。
use super::{CONVERSATION_EDIT, Session};
use anyhow::{Context, Result, ensure};
use std::{
    fs,
    path::Path,
    process::{Command, Stdio},
};

const EDIT: &str = "qwen-image-edit-2511-uncensored";
const IMAGES: &[(&str, &str)] = &[
    ("qwen-image-2.1-turbo", "image"),
    ("z-image-turbo", "z-image"),
    (EDIT, "qwen-edit"),
    ("uncanny-chroma-v1.3-flash", "chroma"),
    ("ernie-image-turbo-unfiltered-q8", "ernie"),
];
#[cfg(any(target_os = "linux", test))]
pub(super) fn image_slot(name: &str) -> Result<&'static str> {
    IMAGES
        .iter()
        .find(|(id, _)| *id == name)
        .map(|(_, slot)| *slot)
        .context("圖片模型不在目錄內")
}
fn image_name(folder: &Path) -> Option<&'static str> {
    if !folder.join("ready").is_file() {
        return None;
    }
    let path = folder.join("images.json");
    if fs::metadata(&path).ok()?.len() > 65536 {
        return None;
    }
    let cfg: serde_json::Value = serde_json::from_slice(&fs::read(path).ok()?).ok()?;
    let id = cfg["model_name"].as_str().unwrap_or(IMAGES[0].0);
    let &(name, _) = IMAGES.iter().find(|(name, _)| *name == id)?;
    for field in ["exe", "diffusion_model", "llm", "vae", "vision"] {
        if field == "vision" && name != EDIT {
            continue;
        }
        let meta = fs::metadata(cfg[field].as_str()?).ok()?;
        if !meta.is_file() || meta.len() == 0 {
            return None;
        }
    }
    Some(name)
}
fn image_frame(root: &Path) -> String {
    let current = image_name(&root.join("current"));
    let mut out = format!("desktop-images\t{}", current.unwrap_or_default());
    for &(name, slot) in IMAGES {
        if image_name(&root.join(slot)) == Some(name) {
            out.push('\t');
            out.push_str(name);
            if name == EDIT {
                let edit = root.join("edit");
                let automatic = edit.join("ready").is_file()
                    && edit.canonicalize().is_ok_and(|dir| {
                        root.join(slot).canonicalize().as_ref().ok() == Some(&dir)
                    });
                out.push_str(if automatic { ",edit-auto" } else { ",edit" });
            }
        }
    }
    out
}
fn chat_frame(profile: &serde_json::Value) -> String {
    let mut frame = String::from("desktop-models");
    for model in profile["models"].as_array().into_iter().flatten() {
        if let Some(alias) = model["name"].as_str() {
            frame.push('\t');
            frame.push_str(alias);
            for key in model["efforts"]
                .as_array()
                .into_iter()
                .flatten()
                .filter_map(|v| v.as_str())
            {
                frame.push(',');
                frame.push_str(key);
            }
        }
    }
    frame
}
impl Session {
    pub(super) fn publish_installed_models(&mut self) -> Result<()> {
        if !self.native_provider {
            return Ok(());
        }
        let profile = crate::provider::reply_profile().unwrap_or_default();
        self.wire.send(CONVERSATION_EDIT, &chat_frame(&profile))?;
        self.wire.send(
            CONVERSATION_EDIT,
            &image_frame(Path::new("/opt/agenticos/local-ai/image")),
        )
    }
    pub(super) fn activate_desktop_model(&mut self, name: &str) -> Result<()> {
        ensure!(self.native_provider && !name.is_empty(), "本機模型未啟用");
        let profile = crate::provider::reply_profile()?;
        let id = profile["models"]
            .as_array()
            .into_iter()
            .flatten()
            .find(|m| m["name"] == name)
            .and_then(|m| m["id"].as_str())
            .context("所選模型未安裝")?;
        if profile["model"] != name {
            let status = Command::new("/usr/local/libexec/agenticos-local-ai")
                .args(["installed", "--existing", id])
                .stdin(Stdio::null())
                .stdout(Stdio::null())
                .status()?;
            ensure!(status.success(), "切換模型失敗");
        }
        if profile["model"] != name || self.provider_model != name {
            self.load_linux_provider()?;
        }
        ensure!(self.provider_model == name, "模型已變更");
        Ok(())
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn desktop_model_catalog() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        let slot = root.join(image_slot(EDIT)?);
        fs::create_dir(&slot)?;
        let file = slot.join("asset");
        fs::write(&file, "ok")?;
        let mut cfg = serde_json::json!({"model_name":EDIT,"exe":file,"llm":file,"vae":file,"diffusion_model":file});
        fs::write(slot.join("images.json"), cfg.to_string())?;
        fs::write(slot.join("ready"), "")?;
        assert_eq!(image_frame(root), "desktop-images\t");
        cfg["vision"] = serde_json::json!(file);
        fs::write(slot.join("images.json"), cfg.to_string())?;
        std::os::unix::fs::symlink(&slot, root.join("current"))?;
        assert_eq!(
            image_frame(root),
            format!("desktop-images\t{EDIT}\t{EDIT},edit")
        );
        std::os::unix::fs::symlink(&slot, root.join("edit"))?;
        assert_eq!(
            image_frame(root),
            format!("desktop-images\t{EDIT}\t{EDIT},edit-auto")
        );
        fs::write(file, "")?;
        assert_eq!(image_frame(root), "desktop-images\t");
        assert!(image_slot("../bad").is_err());
        assert_eq!(
            chat_frame(
                &serde_json::json!({"models":[{"name":"Q","efforts":["low","high"]},{"name":"Z"}]})
            ),
            "desktop-models\tQ,low,high\tZ"
        );
        Ok(())
    }
}
