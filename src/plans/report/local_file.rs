use super::{Plan, render};
use anyhow::{Context, Result, ensure};
use std::{
    env,
    ffi::{CStr, OsStr},
    fs::{self, File},
    io::{self, Read, Write},
    mem::MaybeUninit,
    os::unix::{ffi::OsStrExt, fs::DirBuilderExt, process::CommandExt},
    path::{Path, PathBuf},
    process::Command,
    ptr,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};
use uuid::Uuid;

const REPORT_LIMIT: usize = 16 * 1024 * 1024;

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

fn save(home: &Path, plan: Uuid, mut input: impl Read) -> Result<PathBuf> {
    ensure!(home.is_absolute(), "個人資料夾須為絕對路徑");
    let documents = home.join("Documents");
    let folder = documents.join("AgenticOS Reports");
    let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S");
    let unique = Uuid::new_v4().simple().to_string();
    let id = plan.simple().to_string();
    let path = folder.join(format!("Plan_{}_{stamp}_{unique}.md", &id[..8]));
    ensure!(
        path.to_str()
            .is_some_and(|text| text.len() < 4096 && !text.chars().any(char::is_control)),
        "報告路徑無法顯示"
    );
    private_directory(&documents)?;
    private_directory(&folder)?;
    let mut temporary = tempfile::Builder::new()
        .prefix(".plan-")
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

pub fn save_from_stdin(id: &str) -> Result<()> {
    let id = Uuid::parse_str(id)?;
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    let path = save(&home, id, io::stdin().lock())?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}

fn desktop_account() -> Result<(u32, u32, PathBuf)> {
    let uid = unsafe { libc::geteuid() };
    let mut account = MaybeUninit::<libc::passwd>::uninit();
    let mut result = ptr::null_mut();
    let mut data = [0u8; 8192];
    let status = unsafe {
        if uid == 0 {
            libc::getpwnam_r(
                c"agenticos".as_ptr(),
                account.as_mut_ptr(),
                data.as_mut_ptr().cast(),
                data.len(),
                &mut result,
            )
        } else {
            libc::getpwuid_r(
                uid,
                account.as_mut_ptr(),
                data.as_mut_ptr().cast(),
                data.len(),
                &mut result,
            )
        }
    };
    ensure!(status == 0 && !result.is_null(), "找不到桌面帳號");
    let account = unsafe { &*result };
    ensure!(
        account.pw_uid != 0 && !account.pw_dir.is_null(),
        "桌面帳號無效"
    );
    let home = PathBuf::from(OsStr::from_bytes(
        unsafe { CStr::from_ptr(account.pw_dir) }.to_bytes(),
    ));
    ensure!(home.is_absolute(), "桌面帳號的個人資料夾無效");
    Ok((account.pw_uid, account.pw_gid, home))
}

pub(crate) fn export(plan: &Plan, language: &str, stop: &AtomicBool) -> Result<String> {
    let data = render(plan, language)?;
    ensure!(data.len() <= REPORT_LIMIT, "報告大小無效");
    let (uid, gid, home) = desktop_account()?;
    let mut cmd = Command::new(env::current_exe()?);
    cmd.arg("--plan-report-save")
        .arg(&plan.id)
        .env_clear()
        .env("HOME", &home);
    if unsafe { libc::geteuid() } == 0 {
        // 以檔案管理器的帳號寫入。Command::uid 會清除繼承的補充群組。
        cmd.gid(gid).uid(uid);
    }
    let (status, path) = crate::process::bounded_output(
        &mut cmd,
        data.as_bytes(),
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
        let id = Uuid::new_v4();
        let body = "證據資料\n".repeat(1_100);
        let first = save(home.path(), id, body.as_bytes())?;
        let second = save(home.path(), id, body.as_bytes())?;
        assert_ne!(first, second);
        assert_eq!(fs::read(&first)?, body.as_bytes());
        assert_eq!(fs::metadata(&first)?.permissions().mode() & 0o777, 0o600);
        let folder = first.parent().unwrap();
        assert_eq!(fs::metadata(folder)?.permissions().mode() & 0o777, 0o700);
        assert!(save(home.path(), id, io::empty()).is_err());
        assert!(
            save(
                home.path(),
                id,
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
        assert!(save(redirected_home.path(), id, body.as_bytes()).is_err());
        assert_eq!(fs::read_dir(folder)?.count(), 2);
        Ok(())
    }
}
