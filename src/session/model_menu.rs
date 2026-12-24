//! 桌面只傳模型名稱。啟用時重新核對站台上的安裝目錄。
use super::{CONVERSATION_EDIT, Session};
use anyhow::{Context, Result, ensure};
use std::process::{Command, Stdio};

fn image_frame(profile: &serde_json::Value) -> String {
    let mut out = String::from("desktop-images\t");
    if profile["local_images_enabled"] == false {
        return out;
    }
    out.push_str(profile["image_model"].as_str().unwrap_or_default());
    for name in profile["image_models"]
        .as_array()
        .into_iter()
        .flatten()
        .filter_map(|v| v.as_str())
    {
        out.push('\t');
        out.push_str(name);
        if profile["image_edit_model"] == name {
            out.push_str(if profile["automatic_edit_model"] == name {
                ",edit-auto"
            } else {
                ",edit"
            });
        }
    }
    out
}
fn chat_frame(profile: &serde_json::Value) -> String {
    let mut frame = String::from("desktop-models");
    if profile["local_chat_enabled"] == false {
        return frame;
    }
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
        let profile = crate::models::provider::reply_profile().unwrap_or_default();
        self.wire.send(CONVERSATION_EDIT, &chat_frame(&profile))?;
        self.wire.send(CONVERSATION_EDIT, &image_frame(&profile))
    }
    pub(super) fn activate_desktop_model(&mut self, name: &str) -> Result<()> {
        ensure!(self.native_provider && !name.is_empty(), "本機模型未啟用");
        let profile = crate::models::provider::reply_profile()?;
        ensure!(profile["local_chat_enabled"] != false, "本地對話已關閉");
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
    use crate::models::provider::images::image_slot;
    use std::{fs, path::Path};
    const EDIT: &str = "qwen-image-edit-2511-uncensored";
    fn fixture(root: &Path) -> serde_json::Value {
        let mut profile = crate::models::provider::ProviderManager::default_for_test(root);
        profile["local_images_enabled"] = serde_json::Value::Bool(true);
        profile
    }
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
        assert_eq!(image_frame(&fixture(root)), "desktop-images\t");
        cfg["vision"] = serde_json::json!(file);
        fs::write(slot.join("images.json"), cfg.to_string())?;
        std::os::unix::fs::symlink(&slot, root.join("current"))?;
        assert_eq!(
            image_frame(&fixture(root)),
            format!("desktop-images\t{EDIT}\t{EDIT},edit")
        );
        std::os::unix::fs::symlink(&slot, root.join("edit"))?;
        assert_eq!(
            image_frame(&fixture(root)),
            format!("desktop-images\t{EDIT}\t{EDIT},edit-auto")
        );
        let mut profile = fixture(root);
        assert_eq!(profile["image_models"], serde_json::json!([EDIT]));
        assert_eq!(profile["configured"], false);
        assert!(!profile.to_string().contains("asset"));
        profile["local_images_enabled"] = serde_json::Value::Bool(false);
        assert_eq!(image_frame(&profile), "desktop-images\t");
        fs::write(file, "")?;
        assert_eq!(image_frame(&fixture(root)), "desktop-images\t");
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
