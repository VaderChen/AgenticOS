//! 檔案視窗用雙向 socket 查閱進度，並在傳輸檢查點暫停或取消。
use super::transfer::{Event, Observer};
use std::{
    io::{self, ErrorKind, Write},
    time::{Duration, Instant},
};

const REPLY_INTERVAL: Duration = Duration::from_millis(150);

fn receive(flags: libc::c_int) -> io::Result<Option<u8>> {
    let mut byte = 0u8;
    loop {
        let got = unsafe {
            libc::recv(
                libc::STDIN_FILENO,
                (&mut byte as *mut u8).cast(),
                1,
                flags,
            )
        };
        if got >= 0 {
            return Ok((got == 1).then_some(byte));
        }
        let error = io::Error::last_os_error();
        if error.kind() != ErrorKind::Interrupted {
            return Err(error);
        }
    }
}

fn requested() -> bool {
    match receive(libc::MSG_DONTWAIT) {
        Ok(byte) => byte == Some(b'p'),
        Err(err) if err.kind() == ErrorKind::WouldBlock => {
            let mut fd = libc::pollfd {
                fd: libc::STDIN_FILENO,
                events: libc::POLLIN,
                revents: 0,
            };
            (unsafe { libc::poll(&mut fd, 1, 250) } > 0)
                && receive(libc::MSG_DONTWAIT).is_ok_and(|byte| byte == Some(b'p'))
        }
        Err(_) => false,
    }
}

pub(super) fn cancel_pending() -> bool {
    matches!(receive(libc::MSG_PEEK | libc::MSG_DONTWAIT), Ok(Some(b'c') | None))
}

pub(super) struct Progress<'a> {
    out: &'a mut dyn Write,
    active: bool,
    pausable: bool,
    pub cancelled: bool,
    pub completed: usize,
    total: usize,
    copied: u64,
    size: u64,
    next: Instant,
}

impl<'a> Progress<'a> {
    pub fn start(out: &'a mut dyn Write, opt_in: bool, total: usize) -> io::Result<Self> {
        let active = opt_in && requested();
        let pausable = active
            && matches!(receive(libc::MSG_PEEK | libc::MSG_DONTWAIT), Ok(Some(b'V')))
            && receive(libc::MSG_DONTWAIT)? == Some(b'V');
        let mut progress = Self {
            out,
            active,
            pausable,
            cancelled: false,
            completed: 0,
            total,
            copied: 0,
            size: 0,
            next: Instant::now(),
        };
        if progress.active {
            progress.publish()?;
        }
        if progress.pausable {
            progress.publish_state("running")?;
        }
        Ok(progress)
    }

    pub fn observer(&mut self) -> Option<&mut dyn Observer> {
        if self.active { Some(self) } else { None }
    }

    pub fn enabled(&self) -> bool {
        self.active
    }

    pub fn set_totals(&mut self, total: usize, size: u64) -> io::Result<()> {
        self.total = total;
        self.size = size;
        if self.active {
            self.publish()?;
        }
        Ok(())
    }

    pub fn observe(&mut self, event: Event) -> io::Result<()> {
        self.observer()
            .map_or(Ok(()), |observer| observer.update(event))
    }

    fn publish(&mut self) -> io::Result<()> {
        writeln!(
            self.out,
            "P\t{}\t{}\t{}\t{}",
            self.completed, self.total, self.copied, self.size
        )?;
        self.out.flush()?;
        self.next = Instant::now() + REPLY_INTERVAL;
        Ok(())
    }

    fn publish_state(&mut self, state: &str) -> io::Result<()> {
        writeln!(self.out, "S\t{state}")?;
        self.out.flush()
    }

    fn control(&mut self) -> io::Result<()> {
        if self.cancelled {
            return Err(ErrorKind::Interrupted.into());
        }
        let mut paused = false;
        loop {
            match receive(if paused { 0 } else { libc::MSG_DONTWAIT }) {
                Ok(Some(b'c') | None) => {
                    self.cancelled = true;
                    return Err(ErrorKind::Interrupted.into());
                }
                Ok(Some(b'h')) if self.pausable && !paused => {
                    self.publish()?;
                    self.publish_state("paused")?;
                    paused = true;
                }
                Ok(Some(b'r')) if paused => {
                    self.publish_state("running")?;
                    paused = false;
                }
                Ok(_) => (),
                Err(err) if !paused && err.kind() == ErrorKind::WouldBlock => return Ok(()),
                Err(err) => return Err(err),
            }
        }
    }
}

impl Observer for Progress<'_> {
    fn update(&mut self, event: Event) -> io::Result<()> {
        match event {
            Event::RootSize(size) if self.total == 1 => self.size = size,
            Event::Copied(bytes) => self.copied = self.copied.saturating_add(bytes),
            _ => (),
        }
        self.control()?;
        if Instant::now() >= self.next {
            self.publish()?;
        }
        Ok(())
    }
}
