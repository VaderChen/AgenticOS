//! 只接受內建目錄的識別碼。與安裝程式共用檔案鎖，保留其他模型與使用者作品。
use super::{Kind, Profiles, Switch, images, local_ai, save_private};
use anyhow::{Context, Result, bail, ensure};
use std::{
    collections::BTreeSet,
    fs::{self, File},
    path::{Path, PathBuf},
};

fn exclusive(file: &File) -> Result<()> {
    match file.try_lock() {
        Ok(()) => Ok(()),
        Err(std::fs::TryLockError::WouldBlock) => {
            println!("busy");
            bail!("模型正在安裝或使用中")
        }
        Err(std::fs::TryLockError::Error(e)) => Err(e.into()),
    }
}

fn lock(root: &Path) -> Result<File> {
    let lock = File::options()
        .create(true)
        .write(true)
        .truncate(false)
        .open(root.join("install.lock"))?;
    exclusive(&lock)?;
    Ok(lock)
}

pub(super) fn remove(options: &[String]) -> Result<()> {
    let [kind, id] = options else {
        bail!("請指定模型類型與識別碼")
    };
    let chat = Path::new("/var/lib/agenticos-local-ai");
    match kind.as_str() {
        "chat" => remove_chat(chat, Path::new("/etc/agenticos/provider.json"), id),
        "image" => {
            let _chat = chat.exists().then(|| lock(chat)).transpose()?;
            remove_image(Path::new("/opt/agenticos/local-ai/image"), id)
        }
        _ => bail!("不支援的模型類型"),
    }
}

fn remove_chat(root: &Path, config: &Path, id: &str) -> Result<()> {
    let model = local_ai::catalog()
        .iter()
        .find(|m| m.id == id)
        .context("未知對話模型")?;
    let _install = lock(root)?;
    let _provider = Switch::lock(config)?;
    let current = match fs::read_to_string(root.join("model-id")) {
        Ok(id) => id,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
        Err(e) => return Err(e.into()),
    };
    let mut profiles = Profiles::load(config)?;
    if current.trim() == id
        || profiles
            .as_ref()
            .is_some_and(|p| p.active.provider == Kind::Local && p.active.model == model.alias)
    {
        println!("in-use");
        bail!("請先切換推論模型");
    }
    ensure!(model.installed(root), "模型已變更");
    let stage = tempfile::tempdir_in(root)?;
    let mut moved = Vec::new();
    let result = (|| -> Result<()> {
        for (file, _) in model.files_at(root) {
            ensure!(
                !file.parent().unwrap().is_symlink()
                    && file
                        .parent()
                        .unwrap()
                        .canonicalize()?
                        .starts_with(root.canonicalize()?),
                "模型目錄錯誤"
            );
            let dest = stage.path().join(file.file_name().unwrap());
            fs::rename(&file, &dest)?;
            moved.push((file, dest));
        }
        if let Some(p) = profiles.as_mut()
            && p.local().is_some_and(|local| local.model == model.alias)
        {
            p.retained.remove(&Kind::Local);
            save_private(config, p)?;
        }
        Ok(())
    })();
    if let Err(error) = result {
        let preserved = stage.keep();
        for (file, dest) in moved {
            fs::rename(dest, file)?;
        }
        fs::remove_dir(preserved)?;
        return Err(error);
    }
    stage.close()?;
    let profiles = root.join("profiles");
    if !profiles.is_symlink() {
        let _ = fs::remove_file(profiles.join(format!("{id}.json")));
    }
    Ok(())
}

fn weights(cfg: &serde_json::Value) -> BTreeSet<PathBuf> {
    ["diffusion_model", "llm", "vae", "vision"]
        .iter()
        .filter_map(|k| cfg[*k].as_str().map(PathBuf::from))
        .collect()
}

fn remove_image(root: &Path, slot: &str) -> Result<()> {
    let &(name, _) = images::IMAGES
        .iter()
        .find(|(_, s)| *s == slot)
        .context("未知圖片模型")?;
    let _install = lock(root)?;
    let root = root.canonicalize()?;
    let alias = root.join(slot);
    let target = if alias.exists() {
        alias.canonicalize()?
    } else {
        root.join("current").canonicalize()?
    };
    ensure!(
        target.parent() == Some(&root)
            && target
                .file_name()
                .unwrap()
                .to_str()
                .is_some_and(|n| n.starts_with("bundle.") || n == slot),
        "非系統管理的模型目錄"
    );
    let file = File::open(target.join("images.json"))?;
    exclusive(&file)?;
    let cfg: serde_json::Value = serde_json::from_reader(&file)?;
    ensure!(
        cfg["model_name"].as_str().unwrap_or(images::IMAGES[0].0) == name
            && target.join("ready").is_file(),
        "圖片模型已變更"
    );
    let mut unused = weights(&cfg);
    let mut links = vec![];
    for key in images::IMAGES
        .iter()
        .map(|v| v.1)
        .chain(["current", "edit"])
    {
        let path = root.join(key);
        if !path.try_exists()? {
            continue;
        }
        if path.canonicalize()? == target {
            ensure!(
                key == slot || key == "current" || key == "edit",
                "模型仍由其他項目使用"
            );
            if path.is_symlink() {
                links.push(path);
            }
        } else {
            let other = serde_json::from_slice(&fs::read(path.join("images.json"))?)?;
            for shared in weights(&other) {
                unused.remove(&shared);
            }
        }
    }
    // 同一檔案系統內先移走別名，最後才移動實體目錄。任一步失敗即還原。
    let stage = tempfile::tempdir_in(&root)?;
    let mut moved = Vec::new();
    for path in links.into_iter().chain([target]) {
        let dest = stage.path().join(moved.len().to_string());
        if let Err(e) = fs::rename(&path, &dest) {
            let preserved = stage.keep();
            for (from, to) in moved.into_iter().rev() {
                fs::rename(to, from)?;
            }
            fs::remove_dir(preserved)?;
            return Err(e.into());
        }
        moved.push((path, dest));
    }
    stage.close()?;
    // 僅回收安裝器建立的雜湊目錄內、已無其他具名模型引用的檔案。
    let store = root.join("weights");
    for file in unused {
        let Some(dir) = file.parent() else { continue };
        if dir.parent() == Some(&store)
            && !store.is_symlink()
            && !dir.is_symlink()
            && dir
                .file_name()
                .and_then(|s| s.to_str())
                .is_some_and(|s| s.len() == 64 && s.bytes().all(|b| b.is_ascii_hexdigit()))
        {
            if let Err(e) = fs::remove_file(file.as_path())
                && e.kind() != std::io::ErrorKind::NotFound
            {
                return Err(e.into());
            }
            let _ = fs::remove_dir(dir);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    fn bundle(root: &Path, slot: &str, tag: &str, shared: &Path) -> Result<PathBuf> {
        let name = images::IMAGES.iter().find(|(_, s)| *s == slot).unwrap().0;
        let dir = root.join(format!("bundle.{slot}"));
        fs::create_dir(&dir)?;
        let bucket = root.join("weights").join(tag.repeat(64));
        fs::create_dir_all(&bucket)?;
        let weight = bucket.join("model.gguf");
        fs::write(&weight, "fixture")?;
        let cfg = serde_json::json!({"model_name":name, "diffusion_model":weight, "llm":shared,
                                   "vae":root.join("unmanaged")});
        fs::write(dir.join("images.json"), serde_json::to_vec(&cfg)?)?;
        fs::write(dir.join("ready"), "ok")?;
        symlink(dir, root.join(slot))?;
        Ok(weight)
    }

    #[test]
    fn image_removal_respects_locks_aliases_and_shared_weights() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path().canonicalize()?;
        let shared = root.join("weights").join("a".repeat(64)).join("encoder");
        fs::create_dir_all(shared.parent().unwrap())?;
        fs::write(&shared, "shared")?;
        fs::write(root.join("unmanaged"), "keep")?;
        let a = bundle(&root, "image", "b", &shared)?;
        let b = bundle(&root, "qwen-edit", "c", &shared)?;
        symlink("image", root.join("current"))?;
        symlink("qwen-edit", root.join("edit"))?;
        let render = File::open(root.join("image/images.json"))?;
        render.lock_shared()?;
        assert!(remove_image(&root, "image").is_err());
        assert!(root.join("current/ready").is_file() && a.exists());
        drop(render);
        assert!(remove_image(&root, "../image").is_err());
        assert!(remove_image(&root, "ernie").is_err());
        remove_image(&root, "image")?;
        assert!(!root.join("current").is_symlink() && !root.join("image").is_symlink());
        assert!(!a.exists() && b.exists() && shared.exists() && root.join("edit/ready").is_file());
        remove_image(&root, "qwen-edit")?;
        assert!(!shared.exists() && !b.exists() && !root.join("edit").is_symlink());
        assert!(root.join("unmanaged").is_file());
        Ok(())
    }
    #[test]
    fn chat_removal_preserves_active_and_external_files() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path().canonicalize()?;
        let config = root.join("provider.json");
        let model = &local_ai::catalog()[0];
        let external = root.join("external");
        fs::write(&external, "test")?;
        for (f, _) in model.files_at(&root) {
            fs::create_dir_all(f.parent().unwrap())?;
            symlink(&external, f)?;
        }
        let install = lock(&root)?;
        assert!(remove_chat(&root, &config, &model.id).is_err());
        drop(install);
        fs::write(root.join("model-id"), &model.id)?;
        assert!(remove_chat(&root, &config, &model.id).is_err());
        fs::write(root.join("model-id"), "another")?;
        assert!(remove_chat(&root, &config, "../other").is_err());
        assert!(model.installed(&root));
        remove_chat(&root, &config, &model.id)?;
        assert!(!model.installed(&root) && external.is_file());
        assert_eq!(fs::read_to_string(root.join("model-id"))?, "another");
        Ok(())
    }

    #[test]
    fn foreign_image_directory_is_untouched() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let other = tempfile::tempdir()?;
        bundle(other.path(), "image", "c", &other.path().join("text"))?;
        symlink(other.path().join("image"), temp.path().join("image"))?;
        assert!(remove_image(temp.path(), "image").is_err());
        assert!(other.path().join("image/ready").exists());
        Ok(())
    }
}
