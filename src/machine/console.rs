//! 由主機服務持有桌面的 Linux VT，讓繪圖子程序離開或崩潰後仍可恢復文字終端。
use linux_raw_sys::ioctl::{
    KDGETMODE, KDGKBMODE, KDSETMODE, KDSKBMODE, VT_ACTIVATE, VT_GETSTATE, VT_OPENQRY, VT_WAITACTIVE,
};
use std::{
    fs::{File, OpenOptions},
    io,
    os::{fd::AsRawFd, unix::fs::OpenOptionsExt},
};

#[derive(Default)]
#[repr(C)]
struct VtState {
    active: u16,
    signal: u16,
    allocated: u16,
}

fn tty(path: &str) -> io::Result<File> {
    OpenOptions::new()
        .read(true)
        .write(true)
        .custom_flags(libc::O_NOCTTY)
        .open(path)
}
fn result(ret: libc::c_int) -> io::Result<()> {
    if ret < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}
fn state(file: &File) -> io::Result<VtState> {
    let mut vt = VtState::default();
    result(unsafe { libc::ioctl(file.as_raw_fd(), VT_GETSTATE as _, &mut vt) })?;
    Ok(vt)
}
fn get(file: &File, op: u32) -> io::Result<i32> {
    let mut value = 0i32;
    result(unsafe { libc::ioctl(file.as_raw_fd(), op as _, &mut value) })?;
    Ok(value)
}
fn set(file: &File, op: u32, value: i32) -> io::Result<()> {
    result(unsafe { libc::ioctl(file.as_raw_fd(), op as _, libc::c_ulong::from(value as u32)) })
}
pub(super) struct Console {
    control: File,
    display: File,
    previous: i32,
    number: i32,
    mode: i32,
    keyboard: i32,
}
impl Console {
    pub(super) fn acquire() -> io::Result<Option<Self>> {
        let control = match tty("/dev/tty0") {
            Ok(f) => f,
            Err(e)
                if matches!(
                    e.raw_os_error(),
                    Some(libc::ENOENT | libc::ENODEV | libc::ENXIO)
                ) =>
            {
                return Ok(None);
            }
            Err(e) => return Err(e),
        };
        let vt = state(&control)?;
        // 優先保留通常用於 getty 的低編號 VT。若高編號皆在用，由核心尋找其他空位。
        let number = match (7..16)
            .rev()
            .find(|&n| n != i32::from(vt.active) && vt.allocated & (1 << n) == 0)
        {
            Some(n) => n,
            None => get(&control, VT_OPENQRY)?,
        };
        if number <= 0 {
            return Err(io::Error::from_raw_os_error(libc::EBUSY));
        }
        let display = tty(&format!("/dev/tty{number}"))?;
        let mode = get(&display, KDGETMODE)?;
        let keyboard = get(&display, KDGKBMODE)?;
        let console = Self {
            control,
            display,
            number,
            previous: vt.active.into(),
            mode,
            keyboard,
        };
        // linux/kd.h：KD_GRAPHICS 將顯示交給桌面，K_OFF 只停用此 VT 的鍵盤轉譯；evdev 仍能收鍵。
        set(&console.display, KDSETMODE, 1)?;
        set(&console.display, KDSKBMODE, 4)?;
        set(&console.control, VT_ACTIVATE, number)?;
        set(&console.control, VT_WAITACTIVE, number)?;
        Ok(Some(console))
    }
}
impl Drop for Console {
    fn drop(&mut self) {
        let _ = set(&self.display, KDSKBMODE, self.keyboard);
        let _ = set(&self.display, KDSETMODE, self.mode);
        if state(&self.control).is_ok_and(|vt| i32::from(vt.active) == self.number) {
            let _ = set(&self.control, VT_ACTIVATE, self.previous);
        }
    }
}
