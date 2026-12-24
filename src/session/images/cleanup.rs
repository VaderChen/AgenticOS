//! 對話提交刪除後才清理本機生圖。只處理具備工作程序縮圖的輸出。
use super::{Message, Path, fs, image_id, saved_path};
use anyhow::{Result, ensure};
use std::{collections::BTreeSet, path::PathBuf};

pub(crate) fn owned(messages: &[Message], previews: &Path) -> Vec<PathBuf> {
    messages
        .iter()
        .filter_map(|msg| {
            let path = saved_path(msg)?;
            let id = image_id(path)?;
            if path.file_name()?.to_str()? != format!("agenticos-{id}.png") {
                return None;
            }
            let preview = previews.join(format!("preview-{id}.rgb"));
            let meta = fs::symlink_metadata(preview).ok()?;
            (meta.is_file() && meta.len() == u64::from(super::SIDE * super::SIDE * 3))
                .then(|| path.to_owned())
        })
        .collect()
}

pub(crate) fn remove(
    paths: Vec<PathBuf>,
    previews: &Path,
    remaining: &[crate::store::Thread],
) -> Result<()> {
    if paths.is_empty() {
        return Ok(());
    }
    let (mut command, home) = crate::desktop::desktop_account::command_for(Path::new("/bin/rm"))?;
    let folder = home.join("Pictures/AgenticOS");
    let mut unique: BTreeSet<_> = paths
        .into_iter()
        .filter(|path| path.parent() == Some(folder.as_path()))
        .collect();
    for message in remaining.iter().flat_map(|thread| &thread.messages) {
        if unique.is_empty() {
            return Ok(());
        }
        if message.content.contains("agenticos-") {
            unique.retain(|path| {
                !message
                    .content
                    .contains(path.file_name().unwrap().to_str().unwrap())
            });
        }
    }
    if unique.is_empty() {
        return Ok(());
    }
    // 即使父目錄是使用者自訂的符號連結，也不使用系統服務的權限刪除原圖。
    ensure!(
        command.arg("-f").args(&unique).status()?.success(),
        "無法移除生成圖片"
    );
    for path in unique {
        if let Some(id) = image_id(&path) {
            match fs::remove_file(previews.join(format!("preview-{id}.rgb"))) {
                Err(e) if e.kind() != std::io::ErrorKind::NotFound => return Err(e.into()),
                _ => {}
            }
        }
    }
    Ok(())
}

#[test]
fn session_image_cleanup_requires_generated_preview() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let id = uuid::Uuid::new_v4();
    let path = dir.path().join(format!("agenticos-{id}.png"));
    let mut messages = [Message {
        role: "assistant".into(),
        content: format!("圖\n`{}`", path.display()),
    }];
    assert!(owned(&messages, dir.path()).is_empty());
    fs::write(
        dir.path().join(format!("preview-{id}.rgb")),
        vec![0; (super::SIDE * super::SIDE * 3) as usize],
    )?;
    assert_eq!(owned(&messages, dir.path()), [path]);
    messages[0].role = "user".into();
    assert!(owned(&messages, dir.path()).is_empty());
    Ok(())
}
