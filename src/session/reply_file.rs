//! 只由呼叫端指定檔名。鎖定目錄後，相對該目錄發布完整回覆。
use anyhow::{Context, Result, bail, ensure};
use rustix::fs::{self, AtFlags, Mode, OFlags, RenameFlags};
use std::{
    ffi::OsString,
    fs::File,
    io::Write,
    os::unix::{ffi::OsStrExt, fs::OpenOptionsExt},
    path::Path,
};

pub struct ReplyFile {
    parent: File,
    name: OsString,
}

impl ReplyFile {
    pub fn prepare(path: &Path) -> Result<Self> {
        let name = path.file_name().context("請提供回覆檔名")?;
        ensure!(
            path.as_os_str().as_bytes().rsplit(|&b| b == b'/').next() == Some(name.as_bytes()),
            "請指定檔名而非資料夾"
        );
        let folder = path
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or(Path::new("."));
        let parent = File::options()
            .read(true)
            .custom_flags(libc::O_DIRECTORY)
            .open(folder)
            .context("無法開啟回覆輸出資料夾")?;
        match fs::statat(&parent, name, AtFlags::SYMLINK_NOFOLLOW) {
            Err(rustix::io::Errno::NOENT) => (),
            Ok(_) => bail!("輸出位置已存在，請選擇新檔名"),
            Err(error) => return Err(error).context("無法檢查回覆輸出位置"),
        }
        Ok(Self {
            parent,
            name: name.to_owned(),
        })
    }

    pub(super) fn publish(self, bytes: &[u8]) -> Result<()> {
        // 等待期間不保留暫存檔。寫完後才發布，避免追蹤逾時或驗證失敗留下半份資料。
        let stage = format!(".agenticos-reply-{}", uuid::Uuid::new_v4().simple());
        let flags = OFlags::WRONLY | OFlags::CLOEXEC | OFlags::CREATE | OFlags::EXCL;
        let mut file = File::from(
            fs::openat(&self.parent, stage.as_str(), flags, Mode::RUSR | Mode::WUSR)
                .context("無法建立回覆暫存檔")?,
        );
        let result = (|| -> Result<()> {
            file.write_all(bytes)?;
            file.sync_all()?;
            fs::renameat_with(
                &self.parent,
                stage.as_str(),
                &self.parent,
                self.name.as_os_str(),
                RenameFlags::NOREPLACE,
            )
            .context("無法發布回覆，請檢查目的位置與檔名是否仍可用")?;
            Ok(())
        })();
        if result.is_err() {
            let _ = fs::unlinkat(&self.parent, stage.as_str(), AtFlags::empty());
        }
        result
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        fs,
        os::unix::fs::{PermissionsExt, symlink},
    };

    #[test]
    fn destination_keeps_original_directory_and_never_replaces_file() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let old = dir.path().join("old");
        let moved = dir.path().join("moved");
        fs::create_dir(&old)?;
        let path = old.join("answer");
        let dest = ReplyFile::prepare(&path)?;
        fs::rename(&old, &moved)?;
        fs::create_dir(&old)?;
        dest.publish(b"text")?;
        assert!(!path.exists());
        assert_eq!(fs::read(moved.join("answer"))?, b"text");
        assert_eq!(
            fs::metadata(moved.join("answer"))?.permissions().mode() & 0o077,
            0
        );
        let dest = ReplyFile::prepare(&path)?;
        fs::write(&path, b"keep")?;
        assert!(dest.publish(b"new").is_err());
        assert_eq!(fs::read(&path)?, b"keep");
        assert_eq!(fs::read_dir(&old)?.count(), 1);
        assert!(ReplyFile::prepare(&path).is_err());
        symlink(old.join("missing"), old.join("link"))?;
        for bad in ["link", "new/", "new/.", "bad/name"] {
            assert!(ReplyFile::prepare(&old.join(bad)).is_err());
        }
        Ok(())
    }
}
