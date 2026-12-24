//! 桌面、網頁與本機工具共用的圖片模型清單。只對外提供已驗證的模型識別碼。
#[cfg(any(target_os = "linux", test))]
use anyhow::{Context, Result};
use std::{fs, path::Path};

const EDIT: &str = "qwen-image-edit-2511-uncensored";
pub(super) const IMAGES: &[(&str, &str)] = &[
    ("qwen-image-2.1-turbo", "image"),
    ("z-image-turbo", "z-image"),
    (EDIT, "qwen-edit"),
    ("uncanny-chroma-v1.3-flash", "chroma"),
    ("ernie-image-turbo-unfiltered-q8", "ernie"),
];
#[cfg(any(target_os = "linux", test))]
pub(crate) fn image_slot(name: &str) -> Result<&'static str> {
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
    let meta = fs::metadata(&path).ok()?;
    if !meta.is_file() || meta.len() > 65536 {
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

pub(super) fn append(profile: &mut serde_json::Value, root: &Path) {
    let current = image_name(&root.join("current"));
    let mut names = Vec::new();
    let mut automatic = None;
    for &(name, slot) in IMAGES {
        let dir = root.join(slot);
        if image_name(&dir) != Some(name) {
            continue;
        }
        names.push(name);
        if name == EDIT
            && root
                .join("edit")
                .canonicalize()
                .is_ok_and(|path| dir.canonicalize().ok().as_ref() == Some(&path))
        {
            automatic = Some(name);
        }
    }
    // 舊版安裝可能只有 current，沒有具名目錄。
    if let Some(active) = current
        && !names.contains(&active)
    {
        names.push(active);
    }
    profile["local_images_installed"] = serde_json::Value::Bool(!names.is_empty());
    profile["image_models"] = serde_json::json!(names);
    profile["image_model"] = serde_json::json!(current.unwrap_or_default());
    profile["image_edit_model"] = serde_json::json!(EDIT);
    profile["automatic_edit_model"] = serde_json::json!(automatic);
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn installed_choices_and_legacy_current() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path();
        let mut profile = json!({});
        append(&mut profile, root);
        assert_eq!(profile["local_images_installed"], false);
        for (index, &(id, slot)) in IMAGES.iter().enumerate() {
            let dir = root.join(slot);
            fs::create_dir(&dir)?;
            let file = dir.join("ready");
            fs::write(&file, "ok")?;
            let cfg = json!({"model_name":id, "exe":file, "diffusion_model":file, "vae":file,"llm":file,"vision":file});
            fs::write(dir.join("images.json"), cfg.to_string())?;
            append(&mut profile, root);
            assert_eq!(profile["image_models"][index], id);
        }
        let current = root.join("current");
        std::os::unix::fs::symlink(root.join("ernie"), &current)?;
        append(&mut profile, root);
        assert_eq!(profile["image_model"], IMAGES.last().unwrap().0);
        assert_eq!(
            profile["image_models"].as_array().unwrap().len(),
            IMAGES.len()
        );
        fs::remove_file(current)?;
        fs::rename(root.join("image"), root.join("current"))?;
        let dir = root.join("current");
        let file = dir.join("ready");
        let cfg = json!({"exe":file,"diffusion_model":file,"vae":file,"llm":file});
        fs::write(dir.join("images.json"), cfg.to_string())?;
        append(&mut profile, root);
        assert_eq!(profile["image_model"], IMAGES[0].0);
        assert_eq!(
            profile["image_models"].as_array().unwrap().len(),
            IMAGES.len()
        );
        fs::write(dir.join("images.json"), "{")?;
        append(&mut profile, root);
        assert_eq!(profile["image_model"], "");
        assert_eq!(
            profile["image_models"].as_array().unwrap().len(),
            IMAGES.len() - 1
        );
        Ok(())
    }
}
