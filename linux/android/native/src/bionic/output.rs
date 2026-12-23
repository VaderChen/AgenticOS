//! 原生程式的訊息只傳回本工作階段，禁止接觸主機的 syslog 或標準串流。
use super::*;
use std::sync::Mutex;

#[derive(Default)]
struct Trace {
    ident: Vec<u8>,
    data: Vec<u8>,
    abort: Vec<u8>,
}
static TRACE: Mutex<Trace> = Mutex::new(Trace {
    ident: vec![],
    data: vec![],
    abort: vec![],
});
fn message(value: *const c_char, limit: usize) -> Vec<u8> {
    if value.is_null() {
        return vec![];
    }
    let len = unsafe { libc::strnlen(value, limit) };
    unsafe { std::slice::from_raw_parts(value.cast(), len) }.to_vec()
}
#[cfg(target_pointer_width = "64")]
fn append(data: &mut Vec<u8>, msg: &[u8]) {
    let n = msg.len().min(4096 - data.len());
    data.extend_from_slice(&msg[..n]);
}
#[cfg(target_pointer_width = "64")]
pub(super) fn log(msg: &[u8]) {
    append(&mut TRACE.lock().unwrap().data, msg)
}
#[cfg(target_pointer_width = "64")]
pub(super) extern "C" fn perror(prefix: *const c_char) {
    let value = unsafe { *platform::errno() };
    let mut record = message(prefix, 1024);
    if !record.is_empty() {
        record.extend_from_slice(b": ");
    }
    let mut buf = [0; 256];
    unsafe {
        platform::error_r(value, buf.as_mut_ptr(), buf.len());
    }
    record.extend(message(buf.as_ptr(), buf.len()));
    record.push(b'\n');
    log(&record);
    unsafe {
        *platform::errno() = value;
    }
}
pub(crate) extern "C" fn openlog(ident: *const c_char, _option: i32, _facility: i32) {
    TRACE.lock().unwrap().ident = message(ident, 128);
}
pub(crate) extern "C" fn closelog() {
    TRACE.lock().unwrap().ident.clear();
}
#[cfg(target_pointer_width = "64")]
pub(super) fn syslog(priority: i32, msg: &[u8]) {
    let mut trace = TRACE.lock().unwrap();
    let Trace { data, ident, .. } = &mut *trace;
    append(data, format!("<{priority}>").as_bytes());
    if !ident.is_empty() {
        append(data, ident);
        append(data, b": ");
    }
    append(data, msg);
    append(data, b"\n");
}
pub(crate) extern "C" fn abort_message(value: *const c_char) {
    TRACE.lock().unwrap().abort = message(value, 1024);
}
pub(super) extern "C" fn failure() -> ! {
    if let Ok(trace) = TRACE.try_lock() {
        // abort() 只回傳明確的中止原因或最後一筆致命記錄。
        let reason = if !trace.abort.is_empty() {
            trace.abort.as_slice()
        } else {
            trace
                .data
                .split(|&c| c == b'\n')
                .rev()
                .find(|line| line.windows(3).any(|s| s == b"<7>"))
                .unwrap_or_default()
        };
        let msg =
            String::from_utf8_lossy(&reason[reason.len().saturating_sub(800)..]).replace('\0', "�");
        let text = format!("abort() {msg}");
        let bytes = text.as_bytes();
        let mut packet = b"FAIL".to_vec();
        packet.extend((bytes.len() as u32).to_le_bytes());
        packet.extend(bytes);
        unsafe {
            libc::write(0, packet.as_ptr().cast(), packet.len());
        }
    }
    super::fail()
}
pub(crate) fn flush(io: &mut impl std::io::Write) -> anyhow::Result<()> {
    let bytes = std::mem::take(&mut TRACE.lock().unwrap().data);
    if !bytes.is_empty() {
        let text = String::from_utf8_lossy(&bytes).replace('\0', "�");
        let mut len = text.len().min(4096);
        while !text.is_char_boundary(len) {
            len -= 1;
        }
        io.write_all(b"LOG!")?;
        crate::wire::send(io, &text[..len])?;
    }
    Ok(())
}
