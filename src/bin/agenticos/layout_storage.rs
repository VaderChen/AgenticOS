use anyhow::{Context, Result, ensure};
use std::{
    env,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};

pub(super) fn location(name: &str) -> Result<PathBuf> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    ensure!(home.is_absolute(), "個人資料夾路徑無效");
    Ok(home.join(".local/state/agenticos").join(name))
}

pub(super) fn load(path: &Path, limit: usize) -> Result<Option<Vec<u8>>> {
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
    {
        Ok(file) => file,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error.into()),
    };
    let meta = file.metadata()?;
    ensure!(
        meta.is_file() && meta.uid() == unsafe { libc::geteuid() } && meta.mode() & 0o077 == 0,
        "配置的檔案權限不符"
    );
    let mut body = Vec::new();
    file.take((limit + 1) as u64).read_to_end(&mut body)?;
    ensure!(body.len() <= limit, "配置超出大小限制");
    Ok(Some(body))
}

pub(super) fn save(path: &Path, body: &[u8]) -> Result<()> {
    let directory = path.parent().context("找不到配置資料夾")?;
    fs::create_dir_all(directory)?;
    let mut temporary = tempfile::NamedTempFile::new_in(directory)?;
    temporary.write_all(body)?;
    temporary.as_file().sync_all()?;
    temporary.persist(path)?;
    File::open(directory)?.sync_all()?;
    Ok(())
}
