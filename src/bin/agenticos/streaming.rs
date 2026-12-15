//! 啟動內建影音 WebView，為服務保留獨立的瀏覽資料。
use anyhow::{Context, Result, ensure};
use std::{
    env,
    fs::{self, DirBuilder, OpenOptions},
    os::fd::{AsRawFd, FromRawFd, OwnedFd},
    os::unix::{
        fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
        process::CommandExt,
    },
    path::Path,
    process::Command,
};

pub(super) fn run(service: &str) -> Result<()> {
    ensure!(matches!(service, "netflix" | "spotify"), "找不到這個影音服務");
    let uid = unsafe { libc::geteuid() };
    ensure!(uid != 0, "影音 WebView 必須以瀏覽器帳號啟動");
    let marker = Path::new(if service == "spotify" {
        "/var/lib/agenticos-dev/browser/streaming-spotify-v1"
    } else {
        "/var/lib/agenticos-dev/browser/streaming-webview-v1"
    });
    let meta = fs::symlink_metadata(marker).context("請安裝含影音 WebView 的瀏覽器套件")?;
    ensure!(
        meta.is_file()
            && meta.uid() == 0
            && meta.mode() & 0o022 == 0
            && fs::read_to_string(marker)?.trim_end() == "ecs-v1",
        "影音 WebView 套件版本無效"
    );

    let home = env::var_os("HOME").context("找不到瀏覽器家目錄")?;
    let profile = Path::new(&home).join(format!("{service}-profile"));
    match DirBuilder::new().mode(0o700).create(&profile) {
        Ok(()) => {}
        Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {}
        Err(error) => return Err(error).context("無法建立影音帳號資料夾"),
    }
    let meta = fs::symlink_metadata(&profile)?;
    ensure!(
        meta.is_dir() && meta.uid() == uid && meta.mode() & 0o077 == 0,
        "影音帳號資料夾權限無效"
    );
    let lock = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(Path::new(&home).join(format!(".profile-{service}.lock")))?;
    let meta = lock.metadata()?;
    ensure!(
        meta.is_file() && meta.uid() == uid && meta.mode() & 0o077 == 0,
        "影音工作階段鎖權限無效"
    );
    lock.try_lock().context("影音工作階段已開啟")?;
    // 保留可跨 exec 的鎖，避開啟動器用來傳送畫面、輸入及聲音的描述符。
    let fd = unsafe { libc::fcntl(lock.as_raw_fd(), libc::F_DUPFD, 10) };
    if fd < 0 {
        return Err(std::io::Error::last_os_error()).context("無法保留影音工作階段鎖");
    }
    let _inherited_lock = unsafe { OwnedFd::from_raw_fd(fd) };
    Err(Command::new("/usr/local/libexec/agenticos-chrome")
        .env("AGENTICOS_STREAMING_APP", service)
        .env("AGENTICOS_STREAMING_PROFILE", profile)
        .exec())
    .context("無法啟動影音 WebView")
}
