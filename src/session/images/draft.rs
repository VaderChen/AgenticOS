//! 僅把本次對話的原圖交給降權後的生圖程序，草稿目錄維持私有。
use anyhow::{Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use std::{fmt::Write, fs::File, os::unix::fs::MetadataExt, path::Path};

pub(super) const INPUT: &str = "AGENTICOS_IMAGE_INPUT_FD";

fn private(file: &File) -> Result<std::fs::Metadata> {
    let m = file.metadata()?;
    ensure!(
        m.uid() == unsafe { libc::geteuid() } && m.mode() & 0o077 == 0,
        "草稿權限不符"
    );
    Ok(m)
}

pub(super) fn open(state: &Path, thread: &str, path: Option<&Path>) -> Result<Option<File>> {
    let Some(path) = path else { return Ok(None) };
    let root = state.join("conversation-drafts");
    if !path.starts_with(&root) {
        return Ok(None);
    }
    ensure!(
        super::super::conversation_search::valid_id(thread),
        "對話識別碼無效"
    );
    let mut folder = String::from("images-");
    for b in thread.bytes() {
        write!(folder, "{b:02x}")?;
    }
    ensure!(
        path.parent() == Some(root.join(&folder).as_path()),
        "原圖不屬於目前對話"
    );
    let name = path
        .file_name()
        .and_then(|s| s.to_str())
        .unwrap_or_default();
    let valid = name.split_at_checked(16).is_some_and(|(token, suffix)| {
        token
            .bytes()
            .all(|b| b.is_ascii_digit() || matches!(b, b'a'..=b'f'))
            && (suffix == ".png"
                || suffix.strip_prefix('-').is_some_and(|label| {
                    (1..=230).contains(&label.len()) && !label.contains(['\\', '\r', '\n', '\t'])
                }))
    });
    ensure!(valid, "草稿原圖檔名無效");
    let flags = OFlags::RDONLY | OFlags::CLOEXEC | OFlags::NOFOLLOW;
    let dirs = flags | OFlags::DIRECTORY;
    let base = File::from(rustix::fs::open(root, dirs, Mode::empty())?);
    private(&base)?;
    let dir = File::from(openat(&base, folder.as_str(), dirs, Mode::empty())?);
    private(&dir)?;
    let file = File::from(openat(&dir, name, flags | OFlags::NONBLOCK, Mode::empty())?);
    let m = private(&file)?;
    ensure!(
        m.is_file() && m.nlink() == 1 && (1..=32 << 20).contains(&m.len()),
        "草稿原圖無效"
    );
    Ok(Some(file))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        fs,
        os::unix::fs::{PermissionsExt, symlink},
    };
    const CHILD: &str = "AOS_TEST_DRAFT_PATH";

    #[test]
    fn private_source() -> Result<()> {
        if let Some(path) = std::env::var_os(CHILD) {
            assert_ne!(unsafe { libc::geteuid() }, 0);
            assert!(File::open(&path).is_err());
            let image = super::super::prepare_source(
                Path::new(&path),
                super::super::ImageSize::Fixed(768, 432),
            )?;
            assert_eq!(image.to_rgb8().get_pixel(0, 0).0, [20, 45, 62]);
            return Ok(());
        }
        let temp = tempfile::tempdir()?;
        let root = temp.path().join("conversation-drafts");
        let dir = root.join("images-61");
        fs::create_dir_all(&dir)?;
        for d in [&root, &dir] {
            fs::set_permissions(d, fs::Permissions::from_mode(0o700))?;
        }
        let path = dir.join("0123456789abcdef.png");
        image::RgbImage::from_pixel(768, 432, image::Rgb([20, 45, 62])).save(&path)?;
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600))?;
        let read = |p: &Path| open(temp.path(), "a", Some(p));
        assert!(read(Path::new("/tmp/ordinary.png"))?.is_none());
        assert!(open(temp.path(), "b", Some(&path)).is_err());
        let link = dir.join("fedcba9876543210-測試.png");
        symlink(&path, &link)?;
        assert!(read(&link).is_err());
        fs::remove_file(&link)?;
        fs::hard_link(&path, &link)?;
        assert!(read(&path).is_err());
        fs::remove_file(&link)?;
        let file = read(&path)?.unwrap();
        if unsafe { libc::geteuid() } == 0 && std::env::var_os("AOS_TEST_DRAFT_DROP_UID").is_some()
        {
            let (mut cmd, _) =
                crate::desktop::desktop_account::command_for(&std::env::current_exe()?)?;
            cmd.args([
                "--exact",
                "session::images::draft::tests::private_source",
                "--nocapture",
            ])
            .env(CHILD, &path);
            super::super::worker_io::pass(&mut cmd, INPUT, file);
            assert!(cmd.status()?.success());
        }
        Ok(())
    }
}
