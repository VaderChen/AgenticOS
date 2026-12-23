//! 進入沙箱前為每個助手獨立取得種子。沙箱內沒有開檔需求，
//! 避免把客體要求的系統呼叫與位址轉交主機。
use rand_chacha::{
    ChaCha20Rng,
    rand_core::{RngCore, SeedableRng},
};
use std::sync::{Mutex, OnceLock};

static RANDOM: OnceLock<Mutex<ChaCha20Rng>> = OnceLock::new();
pub(super) fn initialize(input: &mut impl std::io::Read) -> std::io::Result<()> {
    let mut seed = [0; 32];
    input.read_exact(&mut seed)?;
    RANDOM
        .set(Mutex::new(ChaCha20Rng::from_seed(seed)))
        .map_err(|_| std::io::Error::other("重複初始化亂數來源"))
}
fn error(code: i32) -> isize {
    unsafe { *super::platform::errno() = code };
    -1
}
pub(super) extern "C" fn getrandom(dst: *mut u8, n: usize, flags: u32) -> isize {
    if flags & !7 != 0 || flags & 6 == 6 {
        return error(22);
    }
    if n == 0 {
        return 0;
    }
    if dst.is_null() {
        return error(14);
    }
    let Some(source) = RANDOM.get() else {
        return error(5);
    };
    let mut rng = source.lock().unwrap();
    let count = n.min(if flags & 2 != 0 { 512 } else { 256 * 1024 });
    let mut buf = [0u8; 1024];
    for offset in (0..count).step_by(buf.len()) {
        let len = buf.len().min(count - offset);
        rng.fill_bytes(&mut buf[..len]);
        unsafe { std::ptr::copy_nonoverlapping(buf.as_ptr(), dst.add(offset), len) }
    }
    count as isize
}
pub(super) extern "C" fn getentropy(dst: *mut u8, n: usize) -> i32 {
    if n > 256 {
        return error(5) as i32;
    }
    if getrandom(dst, n, 0) < 0 { -1 } else { 0 }
}
