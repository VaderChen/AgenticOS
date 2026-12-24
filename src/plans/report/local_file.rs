use super::{Plan, render};
use crate::tool_result::FileOutput;
use anyhow::{Context, Result, ensure};
use rustix::fs::{CWD, RenameFlags, renameat_with};
use std::{
    collections::BTreeSet,
    env,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::{ffi::OsStrExt, fs::{DirBuilderExt, OpenOptionsExt, PermissionsExt}},
    path::{Path, PathBuf},
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};
use uuid::Uuid;

pub(crate) const REPORT_LIMIT: usize = 16 * 1024 * 1024;
const GUEST_FILE_LIMIT: usize = 4096;
const REPORT_TIMEOUT: Duration = Duration::from_secs(8);
const OUTPUT_FOLDER_TIMEOUT: Duration = Duration::from_secs(24);

#[derive(Clone, Copy)]
pub(crate) enum LocalReport {
    Plan,
    Conversation,
    ToolResult,
    ToolAudit,
}

impl LocalReport {
    fn name(self) -> &'static str {
        match self {
            Self::Plan => "Plan",
            Self::Conversation => "Conversation",
            Self::ToolResult => "Tool Result",
            Self::ToolAudit => "Tool Audit",
        }
    }
    fn option(self) -> &'static str {
        match self {
            Self::Plan => "--plan-report-save",
            Self::Conversation => "--conversation-export-save",
            Self::ToolResult => "--tool-result-export-save",
            Self::ToolAudit => "--tool-audit-export-save",
        }
    }
    fn identifier(self, id: &str) -> Result<String> {
        match self {
            Self::Plan => Ok(Uuid::parse_str(id)?.simple().to_string()),
            Self::Conversation | Self::ToolResult | Self::ToolAudit => {
                ensure!(
                    !id.is_empty()
                        && id.len() <= 23
                        && id
                            .bytes()
                            .all(|c| c.is_ascii_alphanumeric() || b"_.-".contains(&c)),
                    "對話識別碼無效"
                );
                Ok(id.into())
            }
        }
    }
    fn extension(self) -> &'static str {
        match self {
            Self::Plan | Self::Conversation => "md",
            Self::ToolResult | Self::ToolAudit => "json",
        }
    }
}

fn private_directory(path: &Path) -> Result<()> {
    match fs::DirBuilder::new().mode(0o700).create(path) {
        Ok(()) => Ok(()),
        Err(err) if err.kind() == io::ErrorKind::AlreadyExists => {
            ensure!(fs::symlink_metadata(path)?.is_dir(), "報告目錄無法使用");
            Ok(())
        }
        Err(err) => Err(err.into()),
    }
}

fn report_path(home: &Path, name: &str) -> Result<PathBuf> {
    ensure!(home.is_absolute(), "個人資料夾須為絕對路徑");
    let documents = home.join("Documents");
    let folder = documents.join("AgenticOS Reports");
    let path = folder.join(name);
    ensure!(
        path.to_str()
            .is_some_and(|text| text.len() < 4096 && !text.chars().any(char::is_control)),
        "報告路徑無法顯示"
    );
    private_directory(&documents)?;
    private_directory(&folder)?;
    Ok(path)
}

fn publish_file(home: &Path, name: &str, mut input: impl Read, sizes: std::ops::RangeInclusive<u64>) -> Result<PathBuf> {
    let path = report_path(home, name)?;
    let folder = path.parent().context("找不到報告目錄")?;
    let mut temporary = tempfile::Builder::new()
        .prefix(".report-")
        .tempfile_in(folder)?;
    let size = io::copy(
        &mut input.by_ref().take(sizes.end() + 1),
        temporary.as_file_mut(),
    )?;
    ensure!(sizes.contains(&size), "檔案大小無效");
    temporary.as_file().sync_all()?;
    temporary.persist_noclobber(&path)?;
    File::open(folder)?.sync_all()?;
    Ok(path)
}

fn save_named(home: &Path, label: &str, extension: &str, input: impl Read) -> Result<PathBuf> {
    let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S");
    let unique = Uuid::new_v4().simple();
    let name = format!("{label}_{stamp}_{unique}.{extension}");
    publish_file(home, &name, input, 1..=REPORT_LIMIT as u64)
}

fn save_guest_file(home: &Path, basename: &str, input: impl Read) -> Result<PathBuf> {
    ensure!(
        !basename.is_empty() && basename.len() <= 94 && !matches!(basename, "." | "..")
            && !basename.contains(['/', '\\']) && !basename.chars().any(|c|
                c.is_control() || matches!(c, '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}')),
        "成果檔名無效"
    );
    let unique = Uuid::new_v4().simple();
    publish_file(home, &format!("Output_{unique}_{basename}"), input, 0..=GUEST_FILE_LIMIT as u64)
}

pub(crate) fn guest_folder_data(files: impl Iterator<Item = FileOutput>) -> Result<Vec<u8>> {
    let mut data = vec![b'['];
    for file in files {
        if data.len() > 1 {
            data.push(b',');
        }
        serde_json::to_writer(&mut data, &file)?;
        ensure!(data.len() < REPORT_LIMIT, "成果資料夾超過 16 MiB 的匯出上限");
    }
    ensure!(data.len() > 1, "沒有已確認的產出檔案");
    data.push(b']');
    Ok(data)
}

fn save_guest_folder(home: &Path, input: impl Read) -> Result<PathBuf> {
    let mut data = Vec::new();
    input.take((REPORT_LIMIT + 1) as u64).read_to_end(&mut data)?;
    ensure!(data.len() <= REPORT_LIMIT, "成果資料夾超過 16 MiB 的匯出上限");
    let files: Vec<FileOutput> = serde_json::from_slice(&data)?;
    ensure!(!files.is_empty(), "沒有已確認的產出檔案");
    drop(data);

    let name = format!("Output_Files_{}", Uuid::new_v4().simple());
    let path = report_path(home, &name)?;
    let folder = path.parent().context("找不到報告目錄")?;
    let permissions = fs::Permissions::from_mode(0o700);
    let stage = tempfile::Builder::new()
        .prefix(".output-")
        .permissions(permissions.clone())
        .tempdir_in(folder)?;
    // 清除上層目錄可能繼承的 setgid，子目錄沿用私人權限。
    fs::set_permissions(stage.path(), permissions)?;
    let mut directories = BTreeSet::new();
    directories.insert(stage.path().to_owned());
    for file in files {
        let relative = file.relative_path().context("成果檔案路徑或內容無效")?;
        let target = stage.path().join(relative);
        let parent = target.parent().context("找不到成果檔案目錄")?;
        fs::DirBuilder::new().mode(0o700).recursive(true).create(parent)?;
        for dir in parent.ancestors().take_while(|dir| *dir != stage.path()) {
            directories.insert(dir.to_owned());
        }
        let mut output = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(&target)
            .with_context(|| format!("無法建立成果檔案 {relative}"))?;
        output.write_all(file.content.as_bytes())?;
        output.sync_all()?;
    }
    for dir in directories.iter().rev() {
        File::open(dir)?.sync_all()?;
    }
    // 整組檔案都寫入後才發佈。兩次匯出也不會互相覆蓋。
    renameat_with(CWD, stage.path(), CWD, &path, RenameFlags::NOREPLACE)?;
    let _ = stage.keep();
    File::open(folder)?.sync_all()?;
    Ok(path)
}

fn save(home: &Path, kind: LocalReport, id: &str, input: impl Read) -> Result<PathBuf> {
    let id = kind.identifier(id)?;
    save_named(home, &format!("{}_{}", kind.name(), &id[..id.len().min(8)]), kind.extension(), input)
}

pub fn save_hardware_report(data: &[u8]) -> Result<PathBuf> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    save_named(&home, "Hardware", "md", data)
}

pub fn save_from_stdin(id: &str) -> Result<()> {
    save_report_from_stdin(LocalReport::Plan, id)
}

pub fn save_conversation_from_stdin(id: &str) -> Result<()> {
    save_report_from_stdin(LocalReport::Conversation, id)
}
pub fn save_tool_result_from_stdin(id: &str) -> Result<()> {
    save_report_from_stdin(LocalReport::ToolResult, id)
}
pub fn save_tool_audit_from_stdin(id: &str) -> Result<()> {
    save_report_from_stdin(LocalReport::ToolAudit, id)
}

pub fn save_memory_backup_from_stdin() -> Result<()> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    let path = save_named(&home, "Memory", "json", io::stdin().lock())?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub(crate) fn export_memory_backup(data: &[u8], stop: &AtomicBool) -> Result<String> {
    export_local("--memory-backup-save", None, data, stop, REPORT_TIMEOUT)
}

pub fn save_guest_file_from_stdin(basename: &str) -> Result<()> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    let path = save_guest_file(&home, basename, io::stdin().lock())?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub fn save_guest_folder_from_stdin() -> Result<()> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    let path = save_guest_folder(&home, io::stdin().lock())?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

fn save_report_from_stdin(kind: LocalReport, id: &str) -> Result<()> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    let path = save(&home, kind, id, io::stdin().lock())?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub(crate) fn export(plan: &Plan, language: &str, brief: bool, stop: &AtomicBool) -> Result<String> {
    let data = if brief { super::handoff(plan, language)? } else { render(plan, language)? };
    export_report(LocalReport::Plan, &plan.id, data.as_bytes(), stop)
}

pub(crate) fn export_report(
    kind: LocalReport,
    id: &str,
    data: &[u8],
    stop: &AtomicBool,
) -> Result<String> {
    ensure!(data.len() <= REPORT_LIMIT, "報告大小無效");
    let path = export_local(kind.option(), Some(id), data, stop, REPORT_TIMEOUT)?;
    ensure!(Path::new(&path).extension().is_some_and(|ext| ext == kind.extension()), "報告路徑無效");
    Ok(path)
}

pub(crate) fn export_guest_file(basename: &str, data: &[u8], stop: &AtomicBool) -> Result<String> {
    ensure!(data.len() <= GUEST_FILE_LIMIT, "成果檔案大小無效");
    let path = export_local("--guest-file-export-save", Some(basename), data, stop, REPORT_TIMEOUT)?;
    let suffix = format!("_{basename}");
    ensure!(Path::new(&path).file_name().and_then(|name| name.to_str())
        .is_some_and(|name| name.starts_with("Output_") && name.ends_with(&suffix)), "成果路徑無效");
    Ok(path)
}

pub(crate) fn export_guest_folder(data: &[u8], stop: &AtomicBool) -> Result<String> {
    ensure!(data.len() <= REPORT_LIMIT, "成果資料夾超過 16 MiB 的匯出上限");
    let path = export_local("--guest-output-folder-save", None, data, stop, OUTPUT_FOLDER_TIMEOUT)?;
    ensure!(
        Path::new(&path).file_name().and_then(|name| name.to_str())
            .and_then(|name| name.strip_prefix("Output_Files_"))
            .is_some_and(|id| id.len() == 32 && Uuid::parse_str(id).is_ok()),
        "成果資料夾路徑無效"
    );
    Ok(path)
}

fn export_local(
    option: &str, label: Option<&str>, data: &[u8], stop: &AtomicBool, timeout: Duration,
) -> Result<String> {
    let (mut cmd, home) = crate::desktop::desktop_account::command()?;
    cmd.arg(option).args(label);
    let (status, path) = crate::process::bounded_output(
        &mut cmd,
        data,
        Some(stop),
        4096,
        Some(Instant::now() + timeout),
    )?;
    ensure!(status.success(), "無法儲存報告");
    let path = String::from_utf8(path)?;
    ensure!(
        Path::new(&path).parent() == Some(home.join("Documents/AgenticOS Reports").as_path())
            && !path.chars().any(char::is_control),
        "報告路徑無效"
    );
    Ok(path)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    #[test]
    fn publishes_complete_private_output_folders() -> Result<()> {
        let home = tempfile::tempdir()?;
        let assemble = |files: &[(&str, &str)]| {
            guest_folder_data(files.iter().map(|(path, content)| FileOutput {
                path: (*path).into(),
                content: (*content).into(),
            }))
        };
        let body = "原始內容\t\r\n結尾";
        let data = assemble(&[("/報告/index.md", body), ("/報告/附件/空.txt", ""), ("/空.txt", "不同檔案")])?;
        let folder = save_guest_folder(home.path(), data.as_slice())?;
        assert_eq!(fs::metadata(&folder)?.permissions().mode() & 0o7777, 0o700);
        assert_eq!(fs::read(folder.join("報告/index.md"))?, body.as_bytes());
        assert!(fs::read(folder.join("報告/附件/空.txt"))?.is_empty());
        assert_eq!(fs::read_to_string(folder.join("空.txt"))?, "不同檔案");
        assert_eq!(fs::metadata(folder.join("報告/附件"))?.permissions().mode() & 0o777, 0o700);
        assert_eq!(fs::metadata(folder.join("空.txt"))?.permissions().mode() & 0o777, 0o600);
        for invalid in ["/../test", "/檔/../test", "/檔/sub", "/檔"] {
            let data = assemble(&[("/檔", body), (invalid, body)])?;
            assert!(save_guest_folder(home.path(), data.as_slice()).is_err());
        }
        assert_eq!(fs::read_dir(folder.parent().unwrap())?.count(), 1);
        assert_ne!(save_guest_folder(home.path(), data.as_slice())?, folder);
        Ok(())
    }

    #[test]
    fn writes_guest_files_without_changing_the_payload_or_overwriting_existing_files() -> Result<()> {
        let home = tempfile::tempdir()?;
        let body = "原文\t\n沒有尾端換行".as_bytes();
        let first = save_guest_file(home.path(), "測試.md", body)?;
        let second = save_guest_file(home.path(), "測試.md", &[][..])?;
        assert_ne!(first, second);
        assert!(first.file_name().unwrap().to_str().unwrap().ends_with("_測試.md"));
        assert_eq!(fs::read(&first)?, body);
        assert_eq!(fs::metadata(&first)?.permissions().mode() & 0o777, 0o600);
        assert_eq!(fs::metadata(&second)?.len(), 0);
        for name in ["../test", "/home/test", "..", "evil\\test", "測試\u{202e}dm"] {
            assert!(save_guest_file(home.path(), name, body).is_err());
        }
        let too_large = io::repeat(b'x').take(GUEST_FILE_LIMIT as u64 + 1);
        assert!(save_guest_file(home.path(), "too-big.txt", too_large).is_err());
        assert_eq!(fs::read_dir(first.parent().unwrap())?.count(), 2);
        Ok(())
    }

    #[test]
    fn publishes_distinct_private_reports_and_rejects_incomplete_exports() -> Result<()> {
        let home = tempfile::tempdir()?;
        let id = Uuid::new_v4().to_string();
        let export = |body: &[u8]| save(home.path(), LocalReport::Plan, &id, body);
        let body = "證據資料\n".repeat(1_100);
        let first = export(body.as_bytes())?;
        let second = export(body.as_bytes())?;
        assert_ne!(first, second);
        assert_eq!(fs::read(&first)?, body.as_bytes());
        assert_eq!(fs::metadata(&first)?.permissions().mode() & 0o777, 0o600);
        let folder = first.parent().unwrap();
        assert_eq!(fs::metadata(folder)?.permissions().mode() & 0o777, 0o700);
        assert!(export(b"").is_err());
        assert!(
            save(
                home.path(),
                LocalReport::Plan,
                &id,
                io::repeat(b'x').take(REPORT_LIMIT as u64 + 1)
            )
            .is_err()
        );
        assert_eq!(fs::read_dir(folder)?.count(), 2);

        let redirected_home = tempfile::tempdir()?;
        symlink(
            home.path().join("Documents"),
            redirected_home.path().join("Documents"),
        )?;
        assert!(
            save(
                redirected_home.path(),
                LocalReport::Plan,
                &id,
                body.as_bytes()
            )
            .is_err()
        );
        assert_eq!(fs::read_dir(folder)?.count(), 2);
        let conversation = save(
            home.path(),
            LocalReport::Conversation,
            "0123456789abcdef123456",
            body.as_bytes(),
        )?;
        assert!(
            conversation
                .file_name()
                .unwrap()
                .to_string_lossy()
                .starts_with("Conversation_01234567_")
        );
        assert_eq!(fs::read(&conversation)?, body.as_bytes());
        Ok(())
    }
}
