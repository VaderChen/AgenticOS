//! 降權生圖程序的單次檔案傳遞與顯存調度，不傳遞模型服務憑證。
use anyhow::{Result, ensure};
use std::{
    fs::File,
    io::{Read, Write},
    os::unix::{
        io::{AsRawFd, FromRawFd},
        process::CommandExt,
    },
    process::{Command, ExitStatus},
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

const PERMIT: &str = "AGENTICOS_IMAGE_PERMIT_FD";
// JSON 不會以此控制字元開頭。只有父程序提供回覆管線時才使用。
const READY: u8 = 0x1e;

pub(super) fn pass(cmd: &mut Command, name: &str, file: impl AsRawFd + Send + Sync + 'static) {
    cmd.env(name, file.as_raw_fd().to_string());
    // 僅在 fork 後的子程序解除 CLOEXEC，閉包持有描述符直到 spawn 結束。
    unsafe {
        cmd.pre_exec(move || {
            if libc::fcntl(file.as_raw_fd(), libc::F_SETFD, 0) < 0 {
                return Err(std::io::Error::last_os_error());
            }
            Ok(())
        });
    }
}

pub(super) fn inherited(name: &str) -> Result<Option<File>> {
    let Some(value) = std::env::var_os(name) else {
        return Ok(None);
    };
    let fd = value.to_string_lossy().parse::<i32>()?;
    ensure!(fd >= 3, "生圖程序描述符無效");
    // 不將檔案或管線傳給後續引擎。只接管 fcntl 新建的描述符。
    unsafe {
        if libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC) < 0 {
            return Err(std::io::Error::last_os_error().into());
        }
        let copy = libc::fcntl(fd, libc::F_DUPFD_CLOEXEC, 3);
        if copy < 0 {
            return Err(std::io::Error::last_os_error().into());
        }
        Ok(Some(File::from_raw_fd(copy)))
    }
}

pub(super) fn permit() -> Result<Option<File>> {
    inherited(PERMIT)
}

// 在取得生圖鎖、驗證原圖並排除模型池之後才通知父程序。
pub(super) fn cuda_ready(mut permit: File) -> Result<()> {
    let mut stdout = std::io::stdout().lock();
    stdout.write_all(&[READY])?;
    stdout.flush()?;
    let mut ack = [0];
    permit.read_exact(&mut ack)?;
    ensure!(ack == [1], "未取得生圖資源調度確認");
    Ok(())
}

pub(super) fn run(
    cmd: &mut Command,
    input: &[u8],
    stop: Option<&AtomicBool>,
    deadline: Instant,
    release: impl FnOnce() -> Result<()>,
) -> Result<(ExitStatus, Vec<u8>)> {
    let (reader, mut writer) = std::io::pipe()?;
    pass(cmd, PERMIT, reader);
    let mut out = Vec::new();
    let mut release = Some(release);
    let status =
        crate::process::observe_output(cmd, input, stop, 128 << 10, Some(deadline), |chunk| {
            if out.is_empty() && chunk == [READY] {
                let release = release
                    .take()
                    .ok_or_else(|| anyhow::anyhow!("生圖程序重複要求調度"))?;
                let active = || !stop.is_some_and(|s| s.load(Ordering::Acquire));
                if active()
                    && deadline.saturating_duration_since(Instant::now()) > Duration::from_secs(10)
                {
                    release()?;
                }
                ensure!(active(), crate::fault("interrupted"));
                ensure!(Instant::now() < deadline, "工具執行逾時");
                writer.write_all(&[1])?;
            } else {
                out.extend_from_slice(chunk);
            }
            Ok(())
        })?;
    Ok((status, out))
}

#[cfg(test)]
mod tests {
    use super::*;

    // 與正式工作程序相同，先讀完要求，再通知，收到許可才產生結果。
    const SCRIPT: &str = r#"
        cat >/dev/null
        printf '\036'
        dd if=/proc/self/fd/$AGENTICOS_IMAGE_PERMIT_FD bs=1 count=1 2>/dev/null
        printf '{}'
    "#;

    #[test]
    fn permit_only_after_ready() -> Result<()> {
        for (script, seconds, expected, bytes) in [
            ("cat >/dev/null; printf '{}'", 30, 0, &b"{}"[..]),
            (SCRIPT, 30, 1, &b"\x01{}"[..]),
            (SCRIPT, 5, 0, &b"\x01{}"[..]),
        ] {
            let mut calls = 0;
            let (status, data) = run(
                Command::new("/bin/sh").args(["-ec", script]),
                b"{}",
                None,
                Instant::now() + Duration::from_secs(seconds),
                || {
                    calls += 1;
                    Ok(())
                },
            )?;
            assert!(status.success());
            assert_eq!(calls, expected);
            assert_eq!(data, bytes);
        }
        Ok(())
    }

    #[test]
    fn denied_or_cancelled_stops_worker() {
        for cancel in [true, false] {
            let stop = AtomicBool::new(false);
            let error = run(
                Command::new("/bin/sh").args(["-ec", SCRIPT]),
                b"{}",
                Some(&stop),
                Instant::now() + Duration::from_secs(30),
                || {
                    if !cancel {
                        return Err(crate::fault("out_of_memory"));
                    }
                    stop.store(true, Ordering::Release);
                    Ok(())
                },
            )
            .unwrap_err();
            assert_eq!(
                crate::status_code(&error),
                if cancel {
                    "interrupted"
                } else {
                    "out_of_memory"
                }
            );
        }
    }
}
