//! 只安裝內建清單中固定版本的官方 Agent。登入資料由各 Agent 自行管理。
use super::{Client, Kind, Profiles, Switch};
use anyhow::{Result, bail, ensure};
use flate2::read::GzDecoder;
use sha2::{Digest, Sha256, Sha512};
use std::{
    fs::{self, Permissions},
    io::{self, Read, Seek, Write},
    os::unix::fs::{MetadataExt, PermissionsExt},
    path::Path,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    time::Duration,
};
use tempfile::NamedTempFile;

const BIN: &str = "/usr/local/bin";
const LIMIT: u64 = 1024 * 1024 * 1024;
struct Package<'a> {
    member: &'static str,
    digest: &'a str,
    url: &'static str,
}
fn components(client: Client) -> &'static [&'static str] {
    match client {
        Client::Codex => &["codex-code-mode-host"],
        _ => &[],
    }
}
fn package(arch: &str, name: &str) -> Result<Package<'static>> {
    for row in include_str!("agents.tsv").lines() {
        let fields: Vec<_> = row.split('\t').collect();
        if let [cpu, command, member, digest, url] = fields.as_slice()
            && *cpu == arch
            && *command == name
        {
            return Ok(Package {
                member,
                digest,
                url,
            });
        }
    }
    bail!("這個架構尚無官方安裝檔")
}

fn stage(
    mut source: impl Read,
    size: Option<u64>,
    package: &Package<'_>,
    dir: &Path,
    stopped: &AtomicBool,
) -> Result<NamedTempFile> {
    ensure!(size.is_none_or(|n| n > 0 && n <= LIMIT), "安裝檔大小無效");
    let mut payload = tempfile::tempfile_in(dir)?;
    let mut sha256 = Sha256::new();
    let mut sha512 = Sha512::new();
    let mut bytes = 0u64;
    let mut last = None;
    let mut buf = vec![0; 128 * 1024];
    loop {
        ensure!(!stopped.load(Ordering::Relaxed), "已取消下載");
        let n = source.read(&mut buf)?;
        if n == 0 {
            break;
        }
        bytes += n as u64;
        ensure!(bytes <= LIMIT, "安裝檔過大");
        if package.digest.len() == 64 {
            sha256.update(&buf[..n]);
        } else {
            sha512.update(&buf[..n]);
        }
        payload.write_all(&buf[..n])?;
        if let Some(total) = size {
            let percent = (bytes * 100 / total).min(99);
            if last != Some(percent) {
                writeln!(io::stdout().lock(), "download\t{percent}")?;
                last = Some(percent);
            }
        }
    }
    ensure!(size.is_none_or(|n| n == bytes) && bytes > 0, "下載不完整");
    let digest = if package.digest.len() == 64 {
        format!("{:x}", sha256.finalize())
    } else {
        format!("{:x}", sha512.finalize())
    };
    ensure!(package.digest == digest, "官方安裝檔驗證失敗");
    payload.rewind()?;
    let mut staged = NamedTempFile::new_in(dir)?;
    if package.member == "-" {
        io::copy(&mut payload, &mut staged)?;
    } else {
        let mut archive = tar::Archive::new(GzDecoder::new(payload).take(LIMIT * 2));
        for item in archive.entries()? {
            let mut item = item?;
            if item.path()?.as_ref() != Path::new(package.member) {
                continue;
            }
            ensure!(
                item.header().entry_type().is_file() && item.size() <= LIMIT,
                "壓縮檔內容無效"
            );
            ensure!(
                io::copy(&mut item, &mut staged)? == item.size(),
                "解壓縮失敗"
            );
            break;
        }
    }
    ensure!(staged.as_file().metadata()?.len() > 0, "找不到官方執行檔");
    staged
        .as_file()
        .set_permissions(Permissions::from_mode(0o755))?;
    staged.as_file().sync_all()?;
    Ok(staged)
}

// 僅允許移除由此安裝器管理且仍為同一個檔案的命令，保留自行安裝或更新的版本。
fn owned(dir: &Path, name: &str) -> bool {
    let info = |p| {
        fs::symlink_metadata(p)
            .ok()
            .filter(|m| m.is_file())
            .map(|m| (m.dev(), m.ino()))
    };
    info(dir.join(name)).is_some_and(|id| Some(id) == info(dir.join(format!(".agenticos-{name}"))))
}
pub(super) fn managed(client: Client) -> bool {
    let dir = Path::new(BIN);
    owned(dir, client.command())
        && client.program().as_deref() == Some(dir.join(client.command()).as_path())
}

fn publish(
    dir: &Path,
    name: &str,
    staged: NamedTempFile,
    verify: impl FnOnce() -> bool,
) -> Result<()> {
    let target = dir.join(name);
    let receipt = dir.join(format!(".agenticos-{name}"));
    ensure!(
        !target.try_exists()? && !target.is_symlink(),
        "已有同名程式"
    );
    // 暫存路徑由 TempPath 負責清理，先關閉可寫入的描述元，避免 Linux ETXTBSY。
    let path = staged.into_temp_path();
    fs::hard_link(&path, &receipt)?;
    if let Err(e) = fs::hard_link(&path, &target) {
        fs::remove_file(&receipt)?;
        return Err(e.into());
    }
    if !verify() {
        if owned(dir, name) {
            fs::remove_file(target)?;
        }
        fs::remove_file(receipt)?;
        bail!("Agent 啟動檢查失敗");
    }
    Ok(())
}

pub(super) fn install(client: Client) -> Result<()> {
    let dir = Path::new(BIN);
    fs::create_dir_all(dir)?;
    let _lock = Switch::lock(&dir.join(".agenticos-agents"))?;
    ensure!(client.program().is_none(), "已有同名程式");
    let stop = Arc::new(AtomicBool::new(false));
    signal_hook::flag::register(signal_hook::consts::SIGTERM, stop.clone())?;
    let http = reqwest::blocking::Client::builder()
        .https_only(true)
        .connect_timeout(Duration::from_secs(15))
        .timeout(Duration::from_secs(1200))
        .build()?;
    let download = |name| -> Result<NamedTempFile> {
        let pkg = package(std::env::consts::ARCH, name)?;
        let source = http
            .get(pkg.url)
            .header("User-Agent", "AgenticOS")
            .send()?
            .error_for_status()?;
        let size = source.content_length();
        stage(source, size, &pkg, dir, &stop)
    };
    // 所有元件通過雜湊核對後才發布，主程式最後上線。
    let mut files = Vec::new();
    for &name in components(client).iter().chain([client.command()].iter()) {
        files.push((name, download(name)?));
    }
    ensure!(!stop.load(Ordering::Relaxed), "已取消下載");
    let mut installed = Vec::new();
    for (name, file) in files {
        if let Err(error) = publish(dir, name, file, || {
            (name != client.command() || client.runnable()) && !stop.load(Ordering::Relaxed)
        }) {
            for part in installed {
                remove_owned(dir, part)?;
            }
            return Err(error);
        }
        installed.push(name);
    }
    Ok(())
}

fn remove_owned(dir: &Path, name: &str) -> Result<()> {
    if owned(dir, name) {
        fs::remove_file(dir.join(name))?;
        fs::remove_file(dir.join(format!(".agenticos-{name}")))?;
    }
    Ok(())
}

pub(super) fn remove(path: &Path, target: Kind, client: Client) -> Result<()> {
    let dir = Path::new(BIN);
    let _package = Switch::lock(&dir.join(".agenticos-agents"))?;
    let _profile = Switch::lock(path)?;
    ensure!(
        Profiles::load(path)?.is_none_or(|p| p.active.provider != target),
        "請先切換供應商"
    );
    ensure!(managed(client), "此程式由外部安裝");
    remove_owned(dir, client.command())?;
    for &part in components(client) {
        remove_owned(dir, part)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pinned_clients() -> Result<()> {
        for arch in ["x86_64", "aarch64"] {
            for client in [Client::Codex, Client::Claude, Client::Antigravity] {
                let p = package(arch, client.command())?;
                for &part in components(client) {
                    let helper = package(arch, part)?;
                    assert_eq!(
                        p.url.rsplit_once('/').unwrap().0,
                        helper.url.rsplit_once('/').unwrap().0
                    );
                    assert_eq!(helper.digest.len(), 64);
                }
                assert!(p.url.starts_with("https://"));
                assert!(matches!(p.digest.len(), 64 | 128));
                assert!(p.digest.bytes().all(|b| b.is_ascii_hexdigit()));
                assert!(!p.member.is_empty());
            }
        }
        assert!(package("unknown", "codex").is_err());
        Ok(())
    }

    #[test]
    fn verified_package_and_ownership() -> Result<()> {
        let root = tempfile::tempdir()?;
        let dir = root.path();
        let data = b"test";
        let pkg = Package {
            member: "-",
            digest: "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
            url: "",
        };
        let stop = AtomicBool::new(false);
        assert!(stage(&b"fake"[..], None, &pkg, dir, &stop).is_err());
        assert!(stage(&data[..], Some(9), &pkg, dir, &stop).is_err());
        assert!(stage(&data[..], None, &pkg, dir, &AtomicBool::new(true)).is_err());
        let prepare = || stage(&data[..], None, &pkg, dir, &stop);
        assert!(publish(dir, "test", prepare()?, || false).is_err());
        assert_eq!(fs::read_dir(dir)?.count(), 0);
        publish(dir, "test", prepare()?, || true)?;
        assert!(owned(dir, "test"));
        assert!(publish(dir, "test", prepare()?, || true).is_err());
        fs::remove_file(dir.join("test"))?;
        fs::write(dir.join("test"), b"other")?;
        assert!(!owned(dir, "test"));
        Ok(())
    }

    #[test]
    fn extract_only_requested_client() -> Result<()> {
        let gzip = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::fast());
        let mut tar = tar::Builder::new(gzip);
        for name in ["other", "client"] {
            let mut header = tar::Header::new_gnu();
            header.set_size(name.len() as u64);
            header.set_mode(0o755);
            tar.append_data(&mut header, name, name.as_bytes())?;
        }
        let bytes = tar.into_inner()?.finish()?;
        let pkg = Package {
            member: "client",
            digest: &format!("{:x}", Sha512::digest(&bytes)),
            url: "",
        };
        let root = tempfile::tempdir()?;
        let file = stage(
            bytes.as_slice(),
            None,
            &pkg,
            root.path(),
            &AtomicBool::new(false),
        )?;
        assert_eq!(fs::read(file.path())?, b"client");
        assert!(!root.path().join("other").exists());
        Ok(())
    }
}
