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
