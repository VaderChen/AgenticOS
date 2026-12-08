//! 通知訂閱會先於首次讀取，避免漏掉原子更名。
use anyhow::{Context, Result, ensure};
use std::{io, path::Path};
pub(crate) use watch::Changes;

#[cfg(target_os = "linux")]
mod watch {
    use super::*;
    use std::{
        ffi::CString,
        fs::File,
        io::Read,
        os::{
            fd::{AsRawFd, FromRawFd},
            unix::ffi::OsStrExt,
        },
    };

    pub(crate) struct Changes(File);

    impl Changes {
        pub(crate) fn new(directory: &Path) -> Result<Self> {
            let directory =
                CString::new(directory.as_os_str().as_bytes()).context("無效的資料目錄")?;
            let raw = unsafe { libc::inotify_init1(libc::IN_CLOEXEC) };
            if raw < 0 {
                return Err(io::Error::last_os_error()).context("無法建立資料變更監看");
            }
            let file = unsafe { File::from_raw_fd(raw) };
            let mask = libc::IN_ONLYDIR
                | libc::IN_MOVED_TO
                | libc::IN_CLOSE_WRITE
                | libc::IN_DELETE
                | libc::IN_MOVED_FROM
                | libc::IN_DELETE_SELF
                | libc::IN_MOVE_SELF;
            if unsafe { libc::inotify_add_watch(file.as_raw_fd(), directory.as_ptr(), mask) } < 0 {
                return Err(io::Error::last_os_error()).context("無法監看資料目錄");
            }
            Ok(Self(file))
        }

        pub(crate) fn wait(&mut self, matches: impl Fn(&[u8]) -> bool) -> Result<()> {
            const HEADER: usize = std::mem::size_of::<libc::inotify_event>();
            let mut buffer = [0u8; 4096];
            loop {
                let count = match self.0.read(&mut buffer) {
                    Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
                    result => result?,
                };
                ensure!(count > 0, "資料變更監看已關閉");
                let mut bytes = &buffer[..count];
                let mut changed = false;
                while !bytes.is_empty() {
                    ensure!(bytes.len() >= HEADER, "資料變更通知格式無效");
                    let event = unsafe {
                        bytes
                            .as_ptr()
                            .cast::<libc::inotify_event>()
                            .read_unaligned()
                    };
                    let names_len = event.len as usize;
                    ensure!(names_len <= bytes.len() - HEADER, "資料變更通知長度無效");
                    let (name, rest) = bytes[HEADER..].split_at(names_len);
                    let name = name.split(|&byte| byte == 0).next().unwrap_or_default();
                    bytes = rest;
                    ensure!(
                        event.mask & (libc::IN_IGNORED | libc::IN_DELETE_SELF | libc::IN_MOVE_SELF)
                            == 0,
                        "資料目錄已移動或移除",
                    );
                    changed |=
                        event.mask & libc::IN_Q_OVERFLOW != 0 || matches(name);
                }
                if changed {
                    return Ok(());
                }
            }
        }
    }
}

#[cfg(target_os = "macos")]
mod watch {
    use super::*;
    use std::{
        fs::{File, OpenOptions},
        os::{
            fd::{AsRawFd, FromRawFd},
            unix::fs::OpenOptionsExt,
        },
        ptr,
    };

    pub(crate) struct Changes {
        queue: File,
        _directory: File,
    }

    impl Changes {
        pub(crate) fn new(directory: &Path) -> Result<Self> {
            let directory = OpenOptions::new()
                .read(true)
                .custom_flags(libc::O_DIRECTORY | libc::O_EVTONLY)
                .open(directory)?;
            let raw = unsafe { libc::kqueue() };
            if raw < 0 {
                return Err(io::Error::last_os_error()).context("無法建立資料變更監看");
            }
            let queue = unsafe { File::from_raw_fd(raw) };
            let change = libc::kevent {
                ident: directory.as_raw_fd() as _,
                filter: libc::EVFILT_VNODE,
                flags: libc::EV_ADD | libc::EV_CLEAR,
                fflags: libc::NOTE_WRITE
                    | libc::NOTE_RENAME
                    | libc::NOTE_DELETE
                    | libc::NOTE_REVOKE,
                data: 0,
                udata: ptr::null_mut(),
            };
            if unsafe { libc::fcntl(raw, libc::F_SETFD, libc::FD_CLOEXEC) } < 0
                || unsafe { libc::kevent(raw, &change, 1, ptr::null_mut(), 0, ptr::null()) } < 0
            {
                return Err(io::Error::last_os_error()).context("無法監看資料目錄");
            }
            Ok(Self {
                queue,
                _directory: directory,
            })
        }

        pub(crate) fn wait(&mut self, _matches: impl Fn(&[u8]) -> bool) -> Result<()> {
            loop {
                let mut event = std::mem::MaybeUninit::<libc::kevent>::uninit();
                let ready = unsafe {
                    libc::kevent(
                        self.queue.as_raw_fd(),
                        ptr::null(),
                        0,
                        event.as_mut_ptr(),
                        1,
                        ptr::null(),
                    )
                };
                if ready < 0 {
                    let error = io::Error::last_os_error();
                    if error.kind() == io::ErrorKind::Interrupted {
                        continue;
                    }
                    return Err(error.into());
                }
                ensure!(ready == 1, "資料變更監看已關閉");
                let event = unsafe { event.assume_init() };
                if event.flags & libc::EV_ERROR != 0 {
                    return Err(io::Error::from_raw_os_error(event.data as i32).into());
                }
                ensure!(
                    event.fflags & (libc::NOTE_RENAME | libc::NOTE_DELETE | libc::NOTE_REVOKE) == 0,
                    "資料目錄已移動或移除",
                );
                return Ok(());
            }
        }
    }
}
