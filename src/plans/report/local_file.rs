use super::{Plan, render};
use anyhow::{Context, Result, ensure};
use std::{
    env,
    fs::{self, File},
    io::{self, Read, Write},
    os::unix::{ffi::OsStrExt, fs::DirBuilderExt},
    path::{Path, PathBuf},
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};
use uuid::Uuid;

pub(crate) const REPORT_LIMIT: usize = 16 * 1024 * 1024;

#[derive(Clone, Copy)]
pub(crate) enum LocalReport {
    Plan,
    Conversation,
}

impl LocalReport {
    fn name(self) -> &'static str {
        match self {
            Self::Plan => "Plan",
            Self::Conversation => "Conversation",
        }
    }
    fn option(self) -> &'static str {
        match self {
            Self::Plan => "--plan-report-save",
            Self::Conversation => "--conversation-export-save",
        }
    }
    fn identifier(self, id: &str) -> Result<String> {
        match self {
            Self::Plan => Ok(Uuid::parse_str(id)?.simple().to_string()),
            Self::Conversation => {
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

fn save_named(home: &Path, label: &str, mut input: impl Read) -> Result<PathBuf> {
    ensure!(home.is_absolute(), "個人資料夾須為絕對路徑");
    let documents = home.join("Documents");
    let folder = documents.join("AgenticOS Reports");
    let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S");
    let unique = Uuid::new_v4().simple().to_string();
    let path = folder.join(format!("{label}_{stamp}_{unique}.md"));
    ensure!(
        path.to_str()
            .is_some_and(|text| text.len() < 4096 && !text.chars().any(char::is_control)),
        "報告路徑無法顯示"
    );
    private_directory(&documents)?;
    private_directory(&folder)?;
    let mut temporary = tempfile::Builder::new()
        .prefix(".report-")
        .tempfile_in(&folder)?;
    let size = io::copy(
        &mut input.by_ref().take(REPORT_LIMIT as u64 + 1),
        temporary.as_file_mut(),
    )?;
    ensure!((1..=REPORT_LIMIT as u64).contains(&size), "報告大小無效");
    temporary.as_file().sync_all()?;
    temporary.persist_noclobber(&path)?;
    File::open(&folder)?.sync_all()?;
    Ok(path)
}

fn save(home: &Path, kind: LocalReport, id: &str, input: impl Read) -> Result<PathBuf> {
    let id = kind.identifier(id)?;
    save_named(home, &format!("{}_{}", kind.name(), &id[..id.len().min(8)]), input)
}

pub fn save_hardware_report(data: &[u8]) -> Result<PathBuf> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    save_named(&home, "Hardware", data)
}

pub fn save_from_stdin(id: &str) -> Result<()> {
    save_report_from_stdin(LocalReport::Plan, id)
}

pub fn save_conversation_from_stdin(id: &str) -> Result<()> {
    save_report_from_stdin(LocalReport::Conversation, id)
}

fn save_report_from_stdin(kind: LocalReport, id: &str) -> Result<()> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    let path = save(&home, kind, id, io::stdin().lock())?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

pub(crate) fn export(plan: &Plan, language: &str, stop: &AtomicBool) -> Result<String> {
    let data = render(plan, language)?;
    export_markdown(LocalReport::Plan, &plan.id, data.as_bytes(), stop)
}

pub(crate) fn export_markdown(
    kind: LocalReport,
    id: &str,
    data: &[u8],
    stop: &AtomicBool,
) -> Result<String> {
    ensure!(data.len() <= REPORT_LIMIT, "報告大小無效");
    let (mut cmd, home) = crate::desktop_account::command()?;
    cmd.arg(kind.option()).arg(id);
    let (status, path) = crate::process::bounded_output(
        &mut cmd,
        data,
        Some(stop),
        4096,
        Some(Instant::now() + Duration::from_secs(8)),
    )?;
    ensure!(status.success(), "無法儲存計畫報告");
    let path = String::from_utf8(path)?;
    ensure!(
        Path::new(&path).starts_with(home.join("Documents/AgenticOS Reports"))
            && Path::new(&path).extension().is_some_and(|ext| ext == "md")
            && !path.chars().any(char::is_control),
        "報告路徑無效"
    );
    Ok(path)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::{PermissionsExt, symlink};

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
