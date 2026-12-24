//! 兩個 Office 引擎共用的另存與原檔儲存。編碼期間持有檔案鎖及父目錄描述元。
use crate::{
    documents::document_write::{lock_original, persist_update},
    files::file_checksum::revision_token,
};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    fs::{File, OpenOptions},
    io::ErrorKind,
    os::unix::{fs::OpenOptionsExt, io::AsRawFd},
    path::Path,
};
use tempfile::NamedTempFile;

#[derive(Clone, Copy)]
pub(crate) enum OfficeWrite<'a> {
    SaveAs(&'a Path),
    Pdf(&'a Path),
    Update,
}

pub(crate) struct OfficeOutput<'a> {
    path: &'a Path,
    parent: File,
    original: Option<(File, &'a str)>,
}

impl<'a> OfficeWrite<'a> {
    pub(crate) fn path(self, source: &'a Path) -> &'a Path {
        match self {
            Self::SaveAs(target) | Self::Pdf(target) => target,
            Self::Update => source,
        }
    }

    pub(crate) fn prepare(
        self,
        source: &'a Path,
        revision: Option<&'a str>,
    ) -> Result<OfficeOutput<'a>> {
        let path = self.path(source);
        ensure!(
            path.is_absolute() && path.file_name().is_some(),
            "請指定辦公文件的絕對路徑"
        );
        if matches!(self, Self::Pdf(_)) {
            ensure!(
                path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("pdf")),
                "請指定副檔名為 .pdf 的新檔案"
            );
        }
        let parent = OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_DIRECTORY | libc::O_NOFOLLOW)
            .open(path.parent().context("缺少輸出資料夾")?)?;
        let original = match self {
            Self::Update => {
                let expected = revision.context("儲存回原檔時請提供讀取的版本")?;
                let file = lock_original(path, expected).map_err(|error| match error.kind() {
                    ErrorKind::StaleNetworkFileHandle => {
                        anyhow::anyhow!("檔案版本已變更，請重新開啟")
                    }
                    ErrorKind::WouldBlock => anyhow::anyhow!("另一個編輯器正在儲存此檔案"),
                    _ => error.into(),
                })?;
                Some((file, expected))
            }
            Self::SaveAs(_) | Self::Pdf(_) => {
                match path.symlink_metadata() {
                    Err(error) if error.kind() == ErrorKind::NotFound => (),
                    Err(error) => return Err(error.into()),
                    Ok(_) => anyhow::bail!("輸出檔案已存在"),
                }
                None
            }
        };
        Ok(OfficeOutput {
            path,
            parent,
            original,
        })
    }
}

impl OfficeOutput<'_> {
    fn result(&self, file: &File, synced: bool) -> Result<Value> {
        Ok(
            json!({"saved":true, "name":self.path.file_name().context("缺少輸出檔名")?.to_string_lossy(),
                 "revision":revision_token(&file.metadata()?), "directory_synced":synced}),
        )
    }

    /// 未編輯且來源版本相同時保留原檔全部位元，避免重新匯出高階物件。
    pub(crate) fn unchanged(&self) -> Result<Option<Value>> {
        self.original
            .as_ref()
            .map(|(file, _)| self.result(file, true))
            .transpose()
    }

    pub(crate) fn publish(self, serialize: impl FnOnce(&mut File) -> Result<()>) -> Result<Value> {
        let directory = format!("/proc/self/fd/{}", self.parent.as_raw_fd());
        let mut pending = NamedTempFile::new_in(&directory)?;
        serialize(pending.as_file_mut())?;
        let saved = if let Some((file, expected)) = &self.original {
            persist_update(self.path, &self.parent, file, expected, pending)?
        } else {
            let target = Path::new(&directory).join(self.path.file_name().context("缺少輸出檔名")?);
            pending.as_file().sync_all()?;
            pending.persist_noclobber(target).map_err(|err| err.error)?
        };
        self.result(&saved, self.parent.sync_all().is_ok())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, io::Write, os::unix::fs::PermissionsExt};

    #[test]
    fn original_save_only_publishes_a_complete_edit_to_the_expected_revision() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("報告.docx");
        fs::write(&path, b"original")?;
        fs::set_permissions(&path, fs::Permissions::from_mode(0o640))?;
        let old = revision_token(&path.metadata()?);
        let lock = || OfficeWrite::Update.prepare(&path, Some(&old));

        let first = lock()?;
        assert!(lock().is_err());
        assert!(
            first
                .publish(|output| {
                    output.write_all(b"incomplete")?;
                    anyhow::bail!("模擬編碼失敗")
                })
                .is_err()
        );
        assert_eq!(fs::read(&path)?, b"original");

        let first = lock()?;
        fs::write(&path, b"edited by another writer")?;
        assert!(
            first
                .publish(|output| Ok(output.write_all(b"stale")?))
                .is_err()
        );
        assert_eq!(fs::read(&path)?, b"edited by another writer");
        assert!(lock().is_err());

        let current = revision_token(&path.metadata()?);
        let output = OfficeWrite::Update.prepare(&path, Some(&current))?;
        let saved = output.publish(|output| Ok(output.write_all(b"saved")?))?;
        assert_eq!(fs::read(&path)?, b"saved");
        assert_eq!(saved["revision"], revision_token(&path.metadata()?));
        assert_eq!(path.metadata()?.permissions().mode() & 0o777, 0o640);
        assert_eq!(dir.path().read_dir()?.count(), 1);
        Ok(())
    }
}
