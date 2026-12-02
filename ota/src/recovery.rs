use crate::package::{MAX_IMAGE, Package, persist, regular, save};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File, OpenOptions},
    io::{self, Read, Seek, Write},
    os::unix::fs::{DirBuilderExt, FileTypeExt, MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};
use tempfile::{Builder, NamedTempFile};

pub const CONFIG: &str = "/agenticos";
#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Profile {
    pub board: String,
    #[serde(default)]
    arch: Option<String>,
    pub android_device: String,
    pub fastboot_product: String,
    pub boot_device: PathBuf,
    pub boot_bytes: u64,
    state_mount: PathBuf,
    #[serde(default)]
    state_device: Option<PathBuf>,
}
impl Profile {
    pub fn trusted(path: &Path) -> Result<Self> {
        Ok(serde_json::from_slice(&regular(path, 2048)?)?)
    }
}
#[derive(Serialize, Deserialize)]
struct Backup {
    version: u64,
    digest: String,
}
#[derive(Serialize, Deserialize, PartialEq, Debug)]
enum Phase {
    Writing,
    Trial,
    Restoring,
}
#[derive(Serialize, Deserialize)]
struct Pending {
    version: u64,
    digest: String,
    phase: Phase,
}
#[derive(Serialize, Deserialize, Default)]
pub struct State {
    current: u64,
    current_digest: Option<String>,
    highest_seen: u64,
    previous: Option<Backup>,
    pending: Option<Pending>,
}
pub struct Recovery {
    pub profile: Profile,
    pub key: Vec<u8>,
    dir: PathBuf,
    target: File,
    _lock: File,
    pub state: State,
}
fn private_dir(path: &Path) -> Result<()> {
    match fs::DirBuilder::new().mode(0o700).create(path) {
        Ok(_) => Ok(()),
        Err(e)
            if e.kind() == io::ErrorKind::AlreadyExists && fs::symlink_metadata(path)?.is_dir() =>
        {
            Ok(())
        }
        Err(e) => Err(e.into()),
    }
}
pub fn storage_id(board: &str, cid: &str) -> Result<String> {
    let cid = cid.trim();
    ensure!(
        cid.len() == 32 && cid.bytes().all(|c| c.is_ascii_hexdigit()),
        "eMMC 識別碼格式不符"
    );
    Ok(crate::package::sha(
        format!("AgenticOS eMMC v1\0{board}\0{}", cid.to_ascii_lowercase()).as_bytes(),
    ))
}
fn partition(path: &Path) -> Result<PathBuf> {
    let name = path.file_name().context("缺少分割區標籤")?;
    if path.try_exists()? {
        return Ok(path.canonicalize()?);
    }
    Ok(Path::new("/dev/disk/by-partlabel")
        .join(name)
        .canonicalize()?)
}
fn sys_partition(path: &Path) -> Result<PathBuf> {
    let name = path.file_name().context("缺少區塊裝置名稱")?;
    Ok(Path::new("/sys/class/block").join(name).canonicalize()?)
}
fn identify(config: &Path, profile: &Profile, boot: &Path, cache: &Path) -> Result<()> {
    let boot = sys_partition(boot)?;
    let cache = sys_partition(cache)?;
    let storage = boot.parent().context("無法辨識儲存裝置")?;
    ensure!(
        cache.parent() == Some(storage),
        "boot 與備份分割區位於不同裝置"
    );
    let label = profile
        .state_device
        .as_deref()
        .and_then(Path::file_name)
        .and_then(|n| n.to_str())
        .context("缺少備份分割區標籤")?;
    let info = fs::read_to_string(cache.join("uevent"))?;
    ensure!(
        info.lines()
            .any(|line| line.strip_prefix("PARTNAME=") == Some(label)),
        "核心回報的備份分割區標籤不符"
    );
    let binding = config.join("storage.id");
    if binding.try_exists()? {
        let expected = String::from_utf8(regular(&binding, 80)?)?;
        let cid = fs::read_to_string(storage.join("device/cid"))?;
        ensure!(
            storage_id(&profile.board, &cid)? == expected.trim(),
            "實體 eMMC 與救援環境的配對不符"
        );
        return Ok(());
    }
    let device = ["/sbin/getprop", "/system/bin/getprop", "/bin/getprop"]
        .iter()
        .filter_map(|cmd| {
            std::process::Command::new(cmd)
                .args(["ro.product.device"])
                .output()
                .ok()
        })
        .filter(|out| out.status.success())
        .map(|out| String::from_utf8_lossy(&out.stdout).trim().to_owned())
        .find(|s| !s.is_empty())
        .context("缺少實機配對或 recovery 板型識別")?;
    ensure!(
        device.eq_ignore_ascii_case(&profile.android_device),
        "裝置代碼 {device} 與板型不符"
    );
    Ok(())
}
fn open_target(path: &Path, capacity: u64, sandbox: bool) -> Result<File> {
    let f = OpenOptions::new()
        .read(true)
        .write(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    let m = f.metadata()?;
    if sandbox {
        ensure!(
            m.is_file() && m.nlink() == 1 && m.len() == capacity,
            "測試目標必須是獨立的普通檔案"
        );
    } else {
        ensure!(m.file_type().is_block_device(), "目標必須為 boot 區塊裝置");
        #[cfg(any(target_os = "linux", target_os = "android"))]
        {
            use std::os::fd::AsRawFd;
            let mut size = 0u64;
            // Linux BLKGETSIZE64，受支援的更新環境皆為 64 位元。
            ensure!(
                unsafe { libc::ioctl(f.as_raw_fd(), 0x80081272u32 as _, &mut size) } == 0
                    && size == capacity,
                "boot 實際容量與設定不符"
            );
            use std::os::unix::ffi::OsStrExt;
            let name = path.file_name().context("缺少裝置名稱")?;
            ensure!(
                name.as_bytes().iter().all(u8::is_ascii_alphanumeric),
                "無效的區塊裝置名稱"
            );
            let info = fs::read_to_string(Path::new("/sys/class/block").join(name).join("uevent"))?;
            ensure!(
                info.lines().any(|s| s == "PARTNAME=boot"),
                "核心回報的分割區名稱不是 boot"
            );
        }
        #[cfg(not(any(target_os = "linux", target_os = "android")))]
        anyhow::bail!("原生分割區更新需在裝置的 recovery 執行");
    }
    Ok(f)
}
pub fn sandbox_init(dir: &Path, board: &str, public: &Path, base: &Path) -> Result<()> {
    let key = regular(public, 32)?;
    ensure!(key.len() == 32, "公鑰長度不符");
    let image = regular(base, MAX_IMAGE)?;
    crate::package::android_boot(&image)?;
    fs::DirBuilder::new().mode(0o700).create(dir)?;
    save(&dir.join("release.pub"), &key, false)?;
    save(&dir.join("boot.test"), &image, false)?;
    let profile = Profile {
        board: board.into(),
        arch: None,
        android_device: String::new(),
        fastboot_product: String::new(),
        boot_device: "boot.test".into(),
        boot_bytes: image.len() as u64,
        state_mount: ".".into(),
        state_device: None,
    };
    save(
        &dir.join("board.json"),
        &serde_json::to_vec(&profile)?,
        false,
    )?;
    let state_dir = dir.join("state");
    private_dir(&state_dir)?;
    let state = State {
        current_digest: Some(crate::package::sha(&image)),
        ..State::default()
    };
    save(
        &state_dir.join("state.json"),
        &serde_json::to_vec(&state)?,
        false,
    )
}
impl Recovery {
    pub fn open(sandbox: Option<&Path>) -> Result<Self> {
        let config = sandbox.unwrap_or(Path::new(CONFIG));
        let profile = Profile::trusted(&config.join("board.json"))?;
        ensure!(
            (2048..=MAX_IMAGE).contains(&profile.boot_bytes),
            "無效的 boot 容量"
        );
        let key = regular(&config.join("release.pub"), 32)?;
        ensure!(key.len() == 32, "公鑰長度不符");
        let (dir, path) = if sandbox.is_some() {
            (config.join("state"), config.join("boot.test"))
        } else {
            let arch = match std::env::consts::ARCH {
                "aarch64" => "ARM64",
                "x86_64" => "X64",
                _ => anyhow::bail!("不支援此處理器架構"),
            };
            ensure!(
                profile.arch.as_deref().is_none_or(|a| a == arch),
                "更新器與板型架構不符"
            );
            ensure!(
                profile.boot_device.file_name().is_some_and(|s| s == "boot")
                    && profile.state_mount.is_absolute(),
                "無效的 recovery 板型設定"
            );
            let boot = partition(&profile.boot_device)?;
            let cache = partition(
                profile
                    .state_device
                    .as_ref()
                    .context("缺少備份分割區裝置設定")?,
            )?;
            identify(config, &profile, &boot, &cache)?;
            let expected = fs::metadata(&cache)?;
            ensure!(
                expected.file_type().is_block_device()
                    && expected.rdev() == fs::metadata(&profile.state_mount)?.dev(),
                "掛載點未使用指定的備份分割區"
            );
            let mounts = fs::read_to_string("/proc/mounts")?;
            let active = mounts.lines().any(|s| {
                let mut cols = s.split_whitespace();
                let source = cols.next().unwrap_or("");
                cols.next() == profile.state_mount.to_str()
                    && matches!(cols.next(), Some("ext4" | "f2fs"))
                    && cols.next().is_some_and(|s| s.split(',').any(|o| o == "rw"))
                    && source.starts_with("/dev/")
            });
            ensure!(active, "持久化備份分割區尚未掛載");
            // 取得 vendor 建立的 by-name 連結後，以核心分割區名稱與實際容量再次核對。
            (profile.state_mount.join("agenticos-ota"), boot)
        };
        private_dir(&dir)?;
        let lock = OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(false)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW)
            .open(dir.join("lock"))?;
        lock.try_lock().context("已有其他更新程序")?;
        let statefile = dir.join("state.json");
        let state = if statefile.try_exists()? {
            serde_json::from_slice(&regular(&statefile, 4096)?)?
        } else {
            State::default()
        };
        let target = open_target(&path, profile.boot_bytes, sandbox.is_some())?;
        let recovery = Self {
            profile,
            key,
            dir,
            target,
            _lock: lock,
            state,
        };
        recovery.prune(false)?;
        Ok(recovery)
    }
    fn record(&self) -> Result<()> {
        save(
            &self.dir.join("state.json"),
            &serde_json::to_vec(&self.state)?,
            true,
        )
    }
    fn backup_path(&self, digest: &str) -> Result<PathBuf> {
        ensure!(
            digest.len() == 64 && digest.bytes().all(|b| b.is_ascii_hexdigit()),
            "備份雜湊無效"
        );
        Ok(self.dir.join(format!("backup-{digest}.img")))
    }
    fn prune(&self, remove_unused_backups: bool) -> Result<()> {
        let keep = self
            .state
            .previous
            .as_ref()
            .map(|b| self.backup_path(&b.digest))
            .transpose()?;
        for entry in fs::read_dir(&self.dir)? {
            let entry = entry?;
            let name = entry.file_name();
            let Some(name) = name.to_str() else { continue };
            if (remove_unused_backups && name.starts_with("backup-") && name.ends_with(".img")
                || name.starts_with(".staging-"))
                && Some(&entry.path()) != keep.as_ref()
                && entry.file_type()?.is_file()
            {
                fs::remove_file(entry.path())?;
            }
        }
        Ok(())
    }
    fn snapshot(&mut self) -> Result<Backup> {
        self.target.rewind()?;
        let mut tmp = Builder::new().prefix(".staging-").tempfile_in(&self.dir)?;
        let digest = copy_hash(&mut self.target, &mut tmp, self.profile.boot_bytes)?;
        ensure!(
            self.state.current_digest.as_ref() == Some(&digest),
            "實際 boot 與已確認版本不符，請先以已驗證可開機的簽章套件執行 adopt"
        );
        let path = self.backup_path(&digest)?;
        // 新檔完整落盤且重新讀回後，才改動任何 boot 位元組。
        persist(tmp, &path, true)?;
        ensure!(
            copy_hash(
                &mut File::open(&path)?,
                &mut io::sink(),
                self.profile.boot_bytes
            )? == digest,
            "備份讀回失敗"
        );
        Ok(Backup {
            version: self.state.current,
            digest,
        })
    }
    fn check_target(&mut self, digest: &str) -> Result<()> {
        self.target.rewind()?;
        ensure!(
            copy_hash(&mut self.target, &mut io::sink(), self.profile.boot_bytes)? == digest,
            "boot 讀回驗證失敗"
        );
        Ok(())
    }
    pub fn apply(&mut self, pkg: Package, mut progress: impl FnMut(u64, u64)) -> Result<()> {
        ensure!(
            self.state
                .pending
                .as_ref()
                .is_none_or(|p| p.phase == Phase::Trial),
            "須先從上次中斷處回復"
        );
        ensure!(
            pkg.manifest.version > self.state.highest_seen,
            "版本已使用或低於目前版本"
        );
        let missing = self
            .profile
            .boot_bytes
            .checked_sub(pkg.manifest.length)
            .context("映像過大")?;
        let digest = pkg.partition_digest(self.profile.boot_bytes)?;
        if self.state.pending.is_none() {
            ensure!(
                self.state.current_digest.is_some(),
                "首次更新前須先以已知可開機的簽章套件執行 adopt"
            );
            self.state.previous = Some(self.snapshot()?);
        } else {
            // 以更高版本取代未確認的候選版本時，保留最後確認的備份。
            let trial = self
                .state
                .pending
                .as_ref()
                .context("缺少試用紀錄")?
                .digest
                .clone();
            self.check_target(&trial)
                .context("試用中的 boot 已變更，請先核對並執行 adopt 或 rollback")?;
            let b = self.state.previous.as_ref().context("缺少可回復版本")?;
            ensure!(
                copy_hash(
                    &mut File::open(self.backup_path(&b.digest)?)?,
                    &mut io::sink(),
                    self.profile.boot_bytes
                )? == b.digest,
                "備份讀回失敗"
            );
        }
        self.state.highest_seen = pkg.manifest.version;
        self.state.pending = Some(Pending {
            version: pkg.manifest.version,
            digest: digest.clone(),
            phase: Phase::Writing,
        });
        self.record()?;
        let result = (|| -> Result<()> {
            self.target.rewind()?;
            let mut written = 0u64;
            let total = self.profile.boot_bytes;
            let mut image = pkg.image.as_slice().chain(io::repeat(0).take(missing));
            let mut buffer = [0u8; 65536];
            while written < total {
                let n = ((total - written) as usize).min(buffer.len());
                image.read_exact(&mut buffer[..n])?;
                self.target.write_all(&buffer[..n])?;
                written += n as u64;
                if written.is_multiple_of(1024 * 1024) {
                    progress(written, total + 1);
                }
            }
            self.target.sync_all()?;
            self.check_target(&digest)?;
            progress(total + 1, total + 1);
            Ok::<(), anyhow::Error>(())
        })();
        if let Err(failure) = result {
            self.rollback()
                .with_context(|| format!("更新失敗：{failure}；獨立 recovery 仍須重試回復"))?;
            return Err(failure.context("更新失敗，已還原上一版"));
        }
        self.state.pending.as_mut().context("更新紀錄遺失")?.phase = Phase::Trial;
        self.record()?;
        self.prune(true)
    }
    pub fn confirm(&mut self, version: u64) -> Result<()> {
        let p = self.state.pending.as_ref().context("沒有待確認的更新")?;
        ensure!(
            p.phase == Phase::Trial && p.version == version,
            "版本或試用狀態不符"
        );
        let digest = p.digest.clone();
        self.check_target(&digest)?;
        self.state.current = version;
        self.state.current_digest = Some(digest);
        self.state.pending = None;
        self.record()
    }
    pub fn adopt(&mut self, pkg: Package) -> Result<()> {
        let version = pkg.manifest.version;
        let digest = pkg.partition_digest(self.profile.boot_bytes)?;
        self.check_target(&digest)
            .context("簽章套件與目前 boot 的完整內容不相符")?;
        if self
            .state
            .pending
            .as_ref()
            .is_some_and(|p| p.phase == Phase::Trial && p.version == version && p.digest == digest)
        {
            return self.confirm(version);
        }
        if self.state.pending.is_none()
            && self.state.current == version
            && self.state.current_digest.as_ref() == Some(&digest)
        {
            return Ok(());
        }
        self.state.current = version;
        self.state.current_digest = Some(digest);
        self.state.highest_seen = self.state.highest_seen.max(version);
        self.state.pending = None;
        self.state.previous = None;
        self.record()?;
        self.prune(true)
    }
    pub fn rollback(&mut self) -> Result<()> {
        let b = self.state.previous.as_ref().context("沒有可用的備份")?;
        let expected = b.digest.clone();
        let version = b.version;
        let mut f = File::open(self.backup_path(&expected)?)?;
        ensure!(
            f.metadata()?.len() == self.profile.boot_bytes
                && copy_hash(&mut f, &mut io::sink(), self.profile.boot_bytes)? == expected,
            "備份損壞，已停止寫入"
        );
        self.state.pending = Some(Pending {
            version,
            digest: expected.clone(),
            phase: Phase::Restoring,
        });
        self.record()?;
        f.rewind()?;
        self.target.rewind()?;
        ensure!(
            copy_hash(&mut f, &mut self.target, self.profile.boot_bytes)? == expected,
            "回復來源與備份雜湊不符"
        );
        self.target.sync_all()?;
        self.check_target(&expected)?;
        self.state.pending = None;
        self.state.previous = None;
        self.state.current = version;
        self.state.current_digest = Some(expected);
        self.record()?;
        self.prune(true)
    }
    pub fn recover(&mut self) -> Result<()> {
        if self
            .state
            .pending
            .as_ref()
            .is_some_and(|p| p.phase != Phase::Trial)
        {
            self.rollback()?;
        }
        Ok(())
    }
    pub fn export(&mut self, path: &Path) -> Result<()> {
        ensure!(self.state.pending.is_none(), "更新進行中");
        let mut tmp = NamedTempFile::new_in(crate::package::directory(path))?;
        self.target.rewind()?;
        copy_hash(&mut self.target, &mut tmp, self.profile.boot_bytes)?;
        persist(tmp, path, false)
    }
}
fn copy_hash(src: &mut impl Read, dst: &mut impl Write, size: u64) -> Result<String> {
    let mut sha = Sha256::new();
    let mut buf = [0; 32768];
    let mut left = size;
    while left > 0 {
        let n = left.min(buf.len() as u64) as usize;
        src.read_exact(&mut buf[..n])?;
        dst.write_all(&buf[..n])?;
        sha.update(&buf[..n]);
        left -= n as u64;
    }
    Ok(format!("{:x}", sha.finalize()))
}
