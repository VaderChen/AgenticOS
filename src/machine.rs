#[cfg(target_os = "linux")]
mod console;
use anyhow::{Context, Result, bail, ensure};
use std::{
    env, fs,
    io::{self, Write},
    os::{
        fd::AsRawFd,
        unix::{net::UnixStream, process::CommandExt},
    },
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    str::FromStr,
};
use tempfile::NamedTempFile;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Arch {
    X64,
    Arm64,
}
impl Arch {
    pub const BOTH: [Self; 2] = [Self::X64, Self::Arm64];
    pub fn name(self) -> &'static str {
        match self {
            Self::X64 => "X64",
            Self::Arm64 => "ARM64",
        }
    }
    pub fn native() -> Self {
        if cfg!(target_arch = "aarch64") {
            Self::Arm64
        } else {
            Self::X64
        }
    }
    pub fn other(self) -> Self {
        match self {
            Self::X64 => Self::Arm64,
            Self::Arm64 => Self::X64,
        }
    }
}
impl FromStr for Arch {
    type Err = anyhow::Error;
    fn from_str(s: &str) -> Result<Self> {
        match s {
            "X64" => Ok(Self::X64),
            "ARM64" => Ok(Self::Arm64),
            _ => bail!("支援的目標為 X64、ARM64"),
        }
    }
}

pub fn executable(name: &str) -> Option<PathBuf> {
    let p = Path::new(name);
    if p.components().count() > 1 {
        return p.is_file().then(|| p.into());
    }
    env::split_paths(&env::var_os("PATH")?)
        .map(|d| d.join(name))
        .find(|p| p.is_file())
}
fn firmware(arch: Arch, bin: &Path) -> Result<(PathBuf, PathBuf)> {
    let real = bin.canonicalize()?;
    let dir = real
        .parent()
        .and_then(Path::parent)
        .context("無法取得 QEMU 安裝目錄")?
        .join("share/qemu");
    let stem = format!("AGENTICOS_{}", arch.name());
    let options = if let Some(code) = env::var_os(format!("{stem}_UEFI")) {
        vec![(
            code.into(),
            env::var_os(format!("{stem}_VARS"))
                .context("請提供對應的 UEFI 變數映像")?
                .into(),
        )]
    } else {
        match arch {
            Arch::X64 => vec![
                (
                    dir.join("edk2-x86_64-code.fd"),
                    dir.join("edk2-i386-vars.fd"),
                ),
                (
                    "/usr/share/OVMF/OVMF_CODE_4M.fd".into(),
                    "/usr/share/OVMF/OVMF_VARS_4M.fd".into(),
                ),
                (
                    "/usr/share/OVMF/OVMF_CODE.fd".into(),
                    "/usr/share/OVMF/OVMF_VARS.fd".into(),
                ),
            ],
            Arch::Arm64 => vec![
                (
                    dir.join("edk2-aarch64-code.fd"),
                    dir.join("edk2-arm-vars.fd"),
                ),
                (
                    "/usr/share/AAVMF/AAVMF_CODE.fd".into(),
                    "/usr/share/AAVMF/AAVMF_VARS.fd".into(),
                ),
            ],
        }
    };
    options
        .into_iter()
        .find(|(a, b)| a.is_file() && b.is_file())
        .with_context(|| format!("找不到 {} UEFI 韌體和變數映像", arch.name()))
}
pub fn data_volume(dir: &Path) -> Result<PathBuf> {
    let path = dir.join("system-volume.img");
    if path.try_exists()? {
        ensure!(path.is_file(), "資料卷路徑無效");
        return Ok(path);
    }
    let mut tmp = NamedTempFile::new_in(dir)?;
    tmp.write_all(b"AgenticFS-v1\0")?;
    tmp.as_file().set_len(2 << 20)?;
    tmp.as_file().sync_all()?;
    match tmp.persist_noclobber(&path) {
        Ok(_) => fs::File::open(dir)?.sync_all()?,
        Err(e) if e.error.kind() == io::ErrorKind::AlreadyExists => {}
        Err(e) => return Err(e.into()),
    }
    Ok(path)
}
fn qemu_path(p: &Path) -> Result<String> {
    Ok(p.to_str()
        .context("QEMU 路徑必須為 UTF-8")?
        .replace(',', ",,"))
}
pub struct Guest {
    pub child: Child,
    #[cfg(target_os = "linux")]
    _console: Option<console::Console>,
}
impl Guest {
    pub fn linux_desktop(root: &Path, state: &Path) -> Result<(Self, UnixStream)> {
        let (host, display) = UnixStream::pair()?;
        let input: std::os::fd::OwnedFd = display.try_clone()?.into();
        let output: std::os::fd::OwnedFd = display.into();
        #[cfg(target_os = "linux")]
        let console = console::Console::acquire().context("無法接管圖形桌面的虛擬終端")?;
        let child = Command::new(root.join("agenticos-desktop"))
            .arg(data_volume(state)?)
            .env("AGENTICOS_CONVERSATION_DRAFT_DIR", state.join("conversation-drafts"))
            .stdin(Stdio::from(input))
            .stdout(Stdio::from(output))
            .spawn()
            .context("無法啟動 Linux 原生桌面")?;
        Ok((
            Self {
                child,
                #[cfg(target_os = "linux")]
                _console: console,
            },
            host,
        ))
    }

    pub fn start(
        root: &Path,
        arch: Arch,
        state: &Path,
        headless: bool,
    ) -> Result<(Self, UnixStream)> {
        let name = match arch {
            Arch::X64 => "qemu-system-x86_64",
            Arch::Arm64 => "qemu-system-aarch64",
        };
        let bin = executable(name).with_context(|| format!("找不到 {name}"))?;
        let (code, vars) = firmware(arch, &bin)?;
        let image = qemu_path(&root.join(format!("dist/AgenticOS-{}.img", arch.name())))?;
        let volume = qemu_path(&data_volume(state)?)?;
        let mut cmd = Command::new(bin);
        match arch {
            Arch::X64 => cmd.args([
                "-machine",
                "q35",
                "-cpu",
                "max",
                "-device",
                "VGA",
                "-drive",
                &format!("if=ide,format=raw,snapshot=on,file={image}"),
            ]),
            Arch::Arm64 => cmd.args([
                "-machine",
                "virt,gic-version=2,highmem=off",
                "-cpu",
                "cortex-a72",
                "-device",
                "ramfb",
                "-global",
                "virtio-mmio.force-legacy=false",
                "-drive",
                &format!("if=none,id=os,format=raw,snapshot=on,file={image}"),
                "-device",
                "virtio-blk-device,drive=os",
                "-device",
                "virtio-keyboard-device",
                "-device",
                "virtio-mouse-device",
            ]),
        };
        cmd.args([
            "-drive",
            &format!("if=none,id=data,format=raw,file={volume}"),
            "-device",
            "nvme,drive=data,serial=AGENTICOS-DATA",
            "-nodefaults",
            "-accel",
            "tcg",
            "-m",
            "256M",
            "-drive",
            &format!(
                "if=pflash,format=raw,readonly=on,file={}",
                qemu_path(&code)?
            ),
            "-drive",
            &format!(
                "if=pflash,format=raw,snapshot=on,file={}",
                qemu_path(&vars)?
            ),
            "-chardev",
            "socket,id=agent,fd=3",
            "-serial",
            "chardev:agent",
            "-nic",
            "none",
            "-no-reboot",
        ]);
        if headless {
            cmd.args(["-display", "none", "-qmp", "stdio"])
                .stdin(Stdio::piped())
                .stdout(Stdio::piped());
        }
        let (host, guest) = UnixStream::pair()?;
        let fd = guest.as_raw_fd();
        // fork 之後只呼叫不配置記憶體的系統介面，fd 3 專供 QEMU 串列通道。
        unsafe {
            cmd.pre_exec(move || {
                if fd != 3 && libc::dup2(fd, 3) < 0 {
                    return Err(io::Error::last_os_error());
                }
                if libc::fcntl(3, libc::F_SETFD, 0) < 0 {
                    return Err(io::Error::last_os_error());
                }
                Ok(())
            });
        }
        Ok((
            Self {
                child: cmd.spawn().context("啟動 QEMU 失敗")?,
                #[cfg(target_os = "linux")]
                _console: None,
            },
            host,
        ))
    }
}
impl Drop for Guest {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}
