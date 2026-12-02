use std::fs::{File, OpenOptions};
use std::io::{self, Write};
use std::os::fd::AsRawFd;

const UINPUT: u32 = b'U' as u32;
const EV_SYN: u16 = 0;
const EV_KEY: u16 = 1;
const EV_REL: u16 = 2;
const BTN_LEFT: u16 = 0x110;
const BTN_TASK: u16 = 0x117;

pub struct Event {
    pub kind: u16,
    pub code: u16,
    pub value: i32,
}
impl Event {
    pub fn decode(frame: [u8; 8]) -> Self {
        Self {
            kind: u16::from_le_bytes([frame[0], frame[1]]),
            code: u16::from_le_bytes([frame[2], frame[3]]),
            value: i32::from_le_bytes(frame[4..].try_into().unwrap()),
        }
    }
    fn allowed(&self) -> bool {
        match self.kind {
            EV_SYN => self.code == 0 && self.value == 0,
            EV_KEY => key_supported(self.code) && (0..=2).contains(&self.value),
            EV_REL => matches!(self.code, 0 | 1 | 6 | 8) && (-32767..=32767).contains(&self.value),
            _ => false,
        }
    }
}
fn key_supported(code: u16) -> bool {
    (1..=248).contains(&code) || (BTN_LEFT..=BTN_TASK).contains(&code)
}
fn ioctl(file: &File, request: libc::Ioctl, arg: libc::c_int) -> io::Result<()> {
    if unsafe { libc::ioctl(file.as_raw_fd(), request, arg) } < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}
// 傳給 uinput 的兩個 Linux UAPI 結構由本模組清零後填寫。
fn as_bytes<T>(value: &T) -> &[u8] {
    unsafe { std::slice::from_raw_parts(std::ptr::from_ref(value).cast(), size_of::<T>()) }
}
pub struct Input(File);
impl Input {
    pub fn create() -> io::Result<Self> {
        let mut file = OpenOptions::new().write(true).open("/dev/uinput")?;
        for kind in [EV_KEY, EV_REL] {
            ioctl(&file, libc::_IOW::<i32>(UINPUT, 100), kind.into())?;
        }
        for code in (1..=248).chain(BTN_LEFT..=BTN_TASK) {
            ioctl(&file, libc::_IOW::<i32>(UINPUT, 101), code.into())?;
        }
        for code in [0, 1, 6, 8] {
            ioctl(&file, libc::_IOW::<i32>(UINPUT, 102), code)?;
        }
        let mut dev: libc::uinput_user_dev = unsafe { std::mem::zeroed() };
        for (out, byte) in dev.name.iter_mut().zip(b"AgenticOS Bluetooth HID") {
            *out = *byte as _;
        }
        dev.id.bustype = 0x05; // BUS_BLUETOOTH
        dev.id.version = 1;
        file.write_all(as_bytes(&dev))?;
        ioctl(&file, libc::_IO(UINPUT, 1), 0)?;
        Ok(Self(file))
    }
    pub fn send(&mut self, e: &Event) -> io::Result<()> {
        if !e.allowed() {
            return Ok(());
        }
        let mut event: libc::input_event = unsafe { std::mem::zeroed() };
        event.type_ = e.kind;
        event.code = e.code;
        event.value = e.value;
        self.0.write_all(as_bytes(&event))
    }
}
impl Drop for Input {
    fn drop(&mut self) {
        let _ = ioctl(&self.0, libc::_IO(UINPUT, 2), 0);
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn input_accepts_hid_but_separates_control_frames() {
        for e in [
            [1, 0, 30, 0, 1, 0, 0, 0],
            [2, 0, 1, 0, 0xff, 0xff, 0xff, 0xff],
            [0; 8],
        ] {
            assert!(Event::decode(e).allowed());
        }
        for e in [
            [0xff, 0xff, 1, 0, 1, 0, 0, 0],
            [1, 0, 30, 0, 3, 0, 0, 0],
            [2, 0, 0, 0, 0xff, 0xff, 0xff, 0x7f],
        ] {
            assert!(!Event::decode(e).allowed());
        }
    }
}
