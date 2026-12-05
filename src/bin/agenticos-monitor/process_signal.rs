use agenticos::monitor::process_identity;
use anyhow::{Result, bail};
use std::{fs::File, io, os::fd::AsRawFd};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Fault {
    Invalid,
    Changed,
    Gone,
    Permission,
    Unsupported,
    Io,
}

impl Fault {
    fn code(self) -> &'static str {
        match self {
            Self::Invalid => "invalid",
            Self::Changed => "changed",
            Self::Gone => "gone",
            Self::Permission => "permission",
            Self::Unsupported => "unsupported",
            Self::Io => "io",
        }
    }

    fn message(self) -> &'static str {
        match self {
            Self::Invalid => "用法：agenticos-monitor process-signal PID START_TICKS term|kill|stop|cont",
            Self::Changed => "PID 的啟動時間已變更，請重新選取程序",
            Self::Gone => "程序已結束",
            Self::Permission => "目前帳號無法管理這個程序",
            Self::Unsupported => "核心不支援以程序描述元送出訊號",
            Self::Io => "無法核對程序身分或送出訊號",
        }
    }

    fn from_errno(code: Option<i32>) -> Self {
        match code {
            Some(libc::ESRCH | libc::ENOENT) => Self::Gone,
            Some(libc::EPERM | libc::EACCES) => Self::Permission,
            Some(libc::ENOSYS) => Self::Unsupported,
            _ => Self::Io,
        }
    }
}

fn send(directory: &File, signal: i32) -> io::Result<()> {
    let result = unsafe {
        libc::syscall(
            libc::SYS_pidfd_send_signal,
            directory.as_raw_fd(),
            signal,
            std::ptr::null::<libc::siginfo_t>(),
            0u32,
        )
    };
    if result == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

pub(super) fn supported() -> bool {
    File::open("/proc/self")
        .and_then(|dir| send(&dir, 0))
        .is_ok()
}

fn act(pid: u32, expected: u64, signal: i32) -> std::result::Result<(), Fault> {
    if pid <= 1 || pid == std::process::id() {
        return Err(Fault::Invalid);
    }
    let dir =
        File::open(format!("/proc/{pid}")).map_err(|e| Fault::from_errno(e.raw_os_error()))?;
    // 核對身分與送出訊號共用同一個描述元。PID 回收後，此描述元仍只指向原程序。
    let report = process_identity::read_at(pid, &dir).map_err(|err| {
        let code = err.chain().find_map(|cause| {
            cause
                .downcast_ref::<io::Error>()
                .and_then(io::Error::raw_os_error)
                .or_else(|| {
                    cause
                        .downcast_ref::<rustix::io::Errno>()
                        .map(|e| e.raw_os_error())
                })
        });
        Fault::from_errno(code)
    })?;
    if report.start_ticks != expected {
        return Err(Fault::Changed);
    }
    let own = unsafe { libc::geteuid() };
    if !report
        .uid
        .is_some_and(|ids| ids.real == own && ids.effective == own && ids.saved == own)
    {
        return Err(Fault::Permission);
    }
    send(&dir, signal).map_err(|e| Fault::from_errno(e.raw_os_error()))
}

pub(super) fn run(args: &[String]) -> Result<()> {
    let ui = args.last().is_some_and(|arg| arg == "--ui");
    let result = (|| {
        let [pid, start, signal] = &args[..args.len() - usize::from(ui)] else {
            return Err(Fault::Invalid);
        };
        let pid = super::activity::positive_pid(pid).map_err(|_| Fault::Invalid)?;
        let start = start.parse().map_err(|_| Fault::Invalid)?;
        let signal = match signal.as_str() {
            "term" => libc::SIGTERM,
            "kill" => libc::SIGKILL,
            "stop" => libc::SIGSTOP,
            "cont" => libc::SIGCONT,
            _ => return Err(Fault::Invalid),
        };
        act(pid, start, signal)
    })();
    if ui {
        println!("SIGNAL\t{}", result.err().map_or("sent", Fault::code));
    } else if let Err(fault) = result {
        bail!("{}", fault.message());
    } else {
        println!("已送出訊號");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        os::unix::process::{CommandExt, ExitStatusExt},
        process::{Child, Command},
        time::{Duration, Instant},
    };

    struct ChildGuard(Child);
    impl Drop for ChildGuard {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }

    #[test]
    fn confirms_identity_before_sending_each_signal() -> Result<()> {
        assert!(supported());
        for signal in [libc::SIGTERM, libc::SIGKILL] {
            let mut child = ChildGuard(Command::new("/bin/sleep").arg("60").spawn()?);
            let pid = child.0.id();
            let start = process_identity::read(&pid.to_string())?.start_ticks;
            assert_eq!(act(pid, start + 1, signal), Err(Fault::Changed));
            assert!(child.0.try_wait()?.is_none());
            assert_eq!(act(pid, start, signal), Ok(()));
            assert_eq!(child.0.wait()?.signal(), Some(signal));
            assert_eq!(act(pid, start, signal), Err(Fault::Gone));
        }
        assert_eq!(act(1, 0, libc::SIGKILL), Err(Fault::Invalid));
        Ok(())
    }

    #[test]
    fn a_different_account_remains_running() -> Result<()> {
        if unsafe { libc::geteuid() } != 0 {
            return Ok(());
        }
        let mut child = ChildGuard(Command::new("/bin/sleep").arg("60").uid(65534).spawn()?);
        let pid = child.0.id();
        let start = process_identity::read(&pid.to_string())?.start_ticks;
        for signal in [libc::SIGKILL, libc::SIGSTOP, libc::SIGCONT] {
            assert_eq!(act(pid, start, signal), Err(Fault::Permission));
        }
        assert!(child.0.try_wait()?.is_none());
        Ok(())
    }

    #[test]
    fn stops_and_continues_the_same_child() -> Result<()> {
        let mut child = ChildGuard(Command::new("/bin/sleep").arg("60").spawn()?);
        let pid = child.0.id();
        let start = process_identity::read(&pid.to_string())?.start_ticks;
        for signal in [libc::SIGSTOP, libc::SIGCONT] {
            assert_eq!(act(pid, start + 1, signal), Err(Fault::Changed));
            assert_eq!(act(pid, start, signal), Ok(()));
            let until = Instant::now() + Duration::from_secs(3);
            loop {
                let mut status = 0;
                let result = unsafe {
                    libc::waitpid(
                        pid as libc::pid_t,
                        &mut status,
                        libc::WNOHANG | libc::WUNTRACED | libc::WCONTINUED,
                    )
                };
                if result == pid as libc::pid_t {
                    if signal == libc::SIGSTOP {
                        assert!(libc::WIFSTOPPED(status));
                        assert_eq!(libc::WSTOPSIG(status), libc::SIGSTOP);
                    } else {
                        assert!(libc::WIFCONTINUED(status));
                    }
                    break;
                }
                assert_eq!(result, 0);
                assert!(Instant::now() < until, "程序狀態未更新");
                std::thread::sleep(Duration::from_millis(5));
            }
        }
        assert!(child.0.try_wait()?.is_none());
        Ok(())
    }
}
