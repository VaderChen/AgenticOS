//! 桌面帳號的主機工具子程序。
use anyhow::{Context, Result, ensure};
use std::{
    env,
    ffi::{CStr, OsStr},
    mem::MaybeUninit,
    os::unix::{ffi::OsStrExt, process::CommandExt},
    path::{Path, PathBuf},
    process::Command,
    ptr,
};

pub(crate) fn desktop_account() -> Result<(u32, u32, PathBuf)> {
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

pub(crate) fn command() -> Result<(Command, PathBuf)> {
    command_for(&env::current_exe().context("找不到 AgenticOS 程式")?)
}

pub(crate) fn command_for(program: &Path) -> Result<(Command, PathBuf)> {
    let (uid, gid, home) = desktop_account()?;
    let mut command = Command::new(program);
    command.env_clear().env("HOME", &home);
    if unsafe { libc::geteuid() } == 0 {
        // 使用一般帳號，並清除系統服務的補充群組。
        command.gid(gid).uid(uid);
    }
    Ok((command, home))
}

// 僅生圖子程序可沿用 NVIDIA 計算裝置的 video 群組。
pub(crate) fn image_command() -> Result<Command> {
    #[cfg(target_os = "linux")]
    if unsafe { libc::geteuid() } == 0 {
        use std::os::unix::fs::{FileTypeExt, MetadataExt};
        if let Ok(node) = std::fs::symlink_metadata("/dev/nvidiactl")
            && node.file_type().is_char_device()
            && node.uid() == 0
            && node.gid() != 0
            && std::fs::read_to_string("/etc/group")
                .unwrap_or_default()
                .lines()
                .any(|row| {
                    row.starts_with("video:")
                        && row.split(':').nth(2).and_then(|v| v.parse::<u32>().ok())
                            == Some(node.gid())
                })
        {
            let video = node.gid();
            let (uid, gid, home) = desktop_account()?;
            let mut cmd = Command::new(env::current_exe()?);
            cmd.env_clear().env("HOME", home);
            unsafe {
                cmd.pre_exec(move || {
                    if libc::setgroups(1, &video) != 0
                        || libc::setgid(gid) != 0
                        || libc::setuid(uid) != 0
                    {
                        return Err(std::io::Error::last_os_error());
                    }
                    Ok(())
                });
            }
            return Ok(cmd);
        }
    }
    Ok(command()?.0)
}
