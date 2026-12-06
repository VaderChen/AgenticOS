use crate::fault;
use anyhow::{Context, Result, ensure};
use std::{
    io::{self, Read, Write},
    os::{
        fd::AsRawFd,
        unix::{fs::PermissionsExt, process::CommandExt},
    },
    path::PathBuf,
    process::{Child, Command, ExitStatus, Stdio},
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

pub(crate) fn executable(name: &str) -> Option<PathBuf> {
    ["/usr/local/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin"]
        .iter()
        .map(|dir| PathBuf::from(dir).join(name))
        .find(|p| {
            p.metadata()
                .is_ok_and(|m| m.is_file() && m.permissions().mode() & 0o111 != 0)
        })
}

#[cfg(target_os = "linux")]
pub(crate) fn stop_with_parent(command: &mut Command) {
    let parent = std::process::id() as libc::pid_t;
    // 同時處理父程序在 fork 和設定死亡訊號之間退出的情況。
    unsafe {
        command.pre_exec(move || {
            if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL) < 0 {
                return Err(io::Error::last_os_error());
            }
            if libc::getppid() != parent {
                return Err(io::Error::from(io::ErrorKind::Interrupted));
            }
            Ok(())
        });
    }
}

struct Wait<'a> {
    stop: Option<&'a AtomicBool>,
    deadline: Option<Instant>,
}

impl Wait<'_> {
    fn remaining(&self) -> Result<Option<Duration>> {
        if self.stop.is_some_and(|s| s.load(Ordering::Acquire)) {
            return Err(fault("interrupted"));
        }
        let remaining = self
            .deadline
            .map(|end| end.saturating_duration_since(Instant::now()));
        ensure!(!remaining.is_some_and(|t| t.is_zero()), "工具執行逾時");
        Ok(remaining)
    }

    fn poll(&self, fds: &mut [libc::pollfd], mut interval: Option<Duration>) -> Result<()> {
        // 只有真正的取消旗標需要定時檢查；一般指令直接等管線或程序事件。
        if self.stop.is_some() {
            interval = Some(
                interval
                    .unwrap_or(Duration::MAX)
                    .min(Duration::from_millis(25)),
            );
        }
        loop {
            let timeout = self.remaining()?.into_iter().chain(interval).min();
            let ms = timeout.map_or(-1, |t| {
                t.as_nanos().div_ceil(1_000_000).min(i32::MAX as u128) as i32
            });
            let result = unsafe { libc::poll(fds.as_mut_ptr(), fds.len() as _, ms) };
            if result >= 0 {
                return Ok(());
            }
            let e = io::Error::last_os_error();
            if e.kind() != io::ErrorKind::Interrupted {
                return Err(e.into());
            }
        }
    }
}

fn pollfd(fd: i32, events: i16) -> libc::pollfd {
    libc::pollfd {
        fd,
        events,
        revents: 0,
    }
}

fn nonblocking(pipe: &impl AsRawFd) -> io::Result<()> {
    let fd = pipe.as_raw_fd();
    let flags = unsafe { libc::fcntl(fd, libc::F_GETFL) };
    if flags < 0 || unsafe { libc::fcntl(fd, libc::F_SETFL, flags | libc::O_NONBLOCK) } < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

fn retry(err: &io::Error) -> bool {
    matches!(
        err.kind(),
        io::ErrorKind::WouldBlock | io::ErrorKind::Interrupted
    )
}

fn communicate(
    child: &mut Child,
    mut input: &[u8],
    limit: u64,
    wait: &Wait<'_>,
    mut observe: impl FnMut(&[u8]) -> Result<()>,
) -> Result<Option<io::Error>> {
    let mut reader = child.stdout.take();
    nonblocking(reader.as_ref().context("無法取得子程序輸出")?)?;
    let mut writer = child.stdin.take();
    if let Some(pipe) = &writer {
        nonblocking(pipe)?;
    }
    let mut received = 0u64;
    let mut chunk = [0; 8192];
    let mut broken = None;
    while reader.is_some() || writer.is_some() {
        let mut fds = [
            pollfd(reader.as_ref().map_or(-1, AsRawFd::as_raw_fd), libc::POLLIN),
            pollfd(
                writer.as_ref().map_or(-1, AsRawFd::as_raw_fd),
                libc::POLLOUT,
            ),
        ];
        wait.poll(&mut fds, None)?;
        if let Some(pipe) = &mut reader
            && fds[0].revents != 0
        {
            match pipe.read(&mut chunk) {
                Ok(0) => reader = None,
                Ok(n) => {
                    ensure!(
                        n as u64 <= limit - received,
                        "指令輸出超過大小限制"
                    );
                    received += n as u64;
                    observe(&chunk[..n])?;
                }
                Err(e) if retry(&e) => {}
                Err(e) => return Err(e.into()),
            }
        }
        if let Some(pipe) = &mut writer
            && fds[1].revents != 0
        {
            match pipe.write(input) {
                Ok(0) => return Err(io::Error::from(io::ErrorKind::WriteZero).into()),
                Ok(n) => {
                    input = &input[n..];
                    if input.is_empty() {
                        writer = None;
                    }
                }
                Err(e) if retry(&e) => {}
                Err(e) if e.kind() == io::ErrorKind::BrokenPipe => {
                    writer = None;
                    broken = Some(e);
                }
                Err(e) => return Err(e.into()),
            }
        }
    }
    Ok(broken)
}

fn wait_exit(child: &mut Child, wait: &Wait<'_>) -> Result<ExitStatus> {
    wait.remaining()?;
    if let Some(status) = child.try_wait()? {
        return Ok(status);
    }
    #[cfg(target_os = "linux")]
    {
        use std::os::fd::{FromRawFd, OwnedFd};
        // 子程序仍未回收，這裡取得的描述元對應同一個 PID。
        let raw = unsafe { libc::syscall(libc::SYS_pidfd_open, child.id(), 0u32) } as i32;
        if raw >= 0 {
            let fd = unsafe { OwnedFd::from_raw_fd(raw) };
            let mut events = [pollfd(fd.as_raw_fd(), libc::POLLIN)];
            loop {
                wait.poll(&mut events, None)?;
                if events[0].revents & (libc::POLLIN | libc::POLLHUP) != 0 {
                    return Ok(child.wait()?);
                }
                if events[0].revents != 0 {
                    break;
                }
            }
        }
    }
    // 舊核心與 macOS 只在管線已關閉、程序卻仍在運作時走這條路徑。
    let mut delay = Duration::from_millis(1);
    loop {
        wait.poll(&mut [], Some(delay))?;
        if let Some(status) = child.try_wait()? {
            return Ok(status);
        }
        delay = (delay * 2).min(Duration::from_millis(25));
    }
}

pub(crate) fn output(
    command: &mut Command,
    input: &[u8],
    stop: &AtomicBool,
) -> Result<(ExitStatus, Vec<u8>)> {
    bounded_output(command, input, Some(stop), u64::MAX, None)
}

pub(crate) fn bounded_output(
    command: &mut Command,
    input: &[u8],
    stop: Option<&AtomicBool>,
    limit: u64,
    deadline: Option<Instant>,
) -> Result<(ExitStatus, Vec<u8>)> {
    let mut bytes = Vec::new();
    let status = observe_output(command, input, stop, limit, deadline, |chunk| {
        bytes.extend_from_slice(chunk);
        Ok(())
    })?;
    Ok((status, bytes))
}

pub(crate) fn observe_output(
    command: &mut Command,
    input: &[u8],
    stop: Option<&AtomicBool>,
    limit: u64,
    deadline: Option<Instant>,
    observe: impl FnMut(&[u8]) -> Result<()>,
) -> Result<ExitStatus> {
    let wait = Wait { stop, deadline };
    wait.remaining()?;
    let mut child = command
        .process_group(0)
        .stdin(if input.is_empty() {
            Stdio::null()
        } else {
            Stdio::piped()
        })
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()?;
    let result = communicate(&mut child, input, limit, &wait, observe)
        .and_then(|broken| Ok((wait_exit(&mut child, &wait)?, broken)));
    if result.is_err() {
        // 在回收前終止整個工具程序群組，包括仍持有管線的子孫程序。
        unsafe {
            libc::kill(-(child.id() as i32), libc::SIGKILL);
        }
        let _ = child.kill();
        let _ = child.wait();
    }
    let (status, broken) = result?;
    if !status.success()
        && let Some(err) = broken
    {
        return Err(err.into());
    }
    Ok(status)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{thread, time::Instant};

    #[test]
    fn transfers_large_input_while_the_child_fills_stdout() {
        let input = vec![b'x'; 256 * 1024];
        let (status, result) = bounded_output(
            Command::new("sh").args(["-c", "dd if=/dev/zero bs=1024 count=256 2>/dev/null; cat"]),
            &input,
            None,
            (input.len() * 2) as u64,
            Some(Instant::now() + Duration::from_secs(5)),
        )
        .unwrap();
        assert!(status.success());
        assert_eq!(result.len(), input.len() * 2);
        assert!(result[..input.len()].iter().all(|&b| b == 0));
        assert_eq!(result[input.len()..], input);
    }

    #[test]
    fn output_limit_interrupts_a_still_running_tool() {
        let start = Instant::now();
        let err = bounded_output(
            Command::new("sh").args(["-c", "printf ab; sleep 3"]),
            &[],
            None,
            1,
            Some(start + Duration::from_secs(2)),
        )
        .unwrap_err();
        assert_eq!(err.to_string(), "指令輸出超過大小限制");
        assert!(start.elapsed() < Duration::from_secs(2));
    }

    #[test]
    fn observer_can_stop_a_child_before_output_closes() {
        let start = Instant::now();
        let mut received = Vec::new();
        let error = observe_output(
            Command::new("sh").args(["-c", "printf 'hop\\n'; sleep 3"]),
            &[],
            None,
            128,
            Some(start + Duration::from_secs(2)),
            |chunk| {
                received.extend_from_slice(chunk);
                anyhow::bail!("停止讀取")
            },
        ).unwrap_err();
        assert_eq!(error.to_string(), "停止讀取");
        assert_eq!(received, b"hop\n");
        assert!(start.elapsed() < Duration::from_secs(2));
    }

    #[test]
    fn deadline_terminates_descendants_holding_stdout_after_parent_exit() {
        let dir = tempfile::tempdir().unwrap();
        let late = dir.path().join("late");
        let ready = dir.path().join("ready");
        let start = Instant::now();
        let result = bounded_output(
            Command::new("sh")
                .args([
                    "-c",
                    "(sleep 1; echo late > \"$1\") & echo ready > \"$2\"; exit 0",
                    "sh",
                ])
                .arg(&late)
                .arg(&ready),
            &[],
            None,
            128,
            Some(start + Duration::from_millis(300)),
        );
        assert!(ready.exists());
        assert_eq!(result.unwrap_err().to_string(), "工具執行逾時");
        assert!(start.elapsed() < Duration::from_secs(1));
        thread::sleep(Duration::from_secs(1));
        assert!(!late.exists());
    }

    #[test]
    fn closed_pipes_preserve_exit_status_and_cancellation() {
        let (status, result) = bounded_output(
            Command::new("sh").args(["-c", "exec 0<&-; printf ok"]),
            &vec![0; 1024 * 1024],
            None,
            2,
            None,
        )
        .unwrap();
        assert!(status.success());
        assert_eq!(result, b"ok");
        let err = bounded_output(
            Command::new("sh").args(["-c", "exec 0<&-; exit 7"]),
            &vec![0; 1024 * 1024],
            None,
            2,
            None,
        )
        .unwrap_err();
        assert_eq!(
            err.downcast_ref::<io::Error>().unwrap().kind(),
            io::ErrorKind::BrokenPipe
        );
        let end = Instant::now() + Duration::from_millis(125);
        let err = bounded_output(
            Command::new("sh").args(["-c", "exec 1>&-; sleep 2"]),
            &[],
            None,
            8,
            Some(end),
        )
        .unwrap_err();
        assert_eq!(err.to_string(), "工具執行逾時");
    }

    #[test]
    fn expired_request_never_starts_the_command() {
        let result = bounded_output(
            &mut Command::new("/no-such-tool"),
            &[],
            None,
            0,
            Some(Instant::now()),
        );
        assert_eq!(result.unwrap_err().to_string(), "工具執行逾時");
    }

    #[test]
    fn stop_reaps_waiting_child() {
        let stop = AtomicBool::default();
        thread::scope(|scope| {
            scope.spawn(|| {
                thread::sleep(Duration::from_millis(75));
                stop.store(true, Ordering::Release);
            });
            let since = Instant::now();
            let result = output(Command::new("sleep").arg("15"), b"", &stop);
            assert_eq!(result.unwrap_err().to_string(), "interrupted");
            assert!(since.elapsed() < Duration::from_secs(2));
        });
    }
}
