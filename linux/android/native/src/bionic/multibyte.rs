//! Android wchar_t 為 32 位元，mbstate_t 前四個位元組用於保留尚未完成的 UTF-8。
//! 不可把 Android 的狀態指標交給使用不同配置的主機 libc。
use super::platform;
use std::{cell::Cell, ptr};

type State = [u8; 4];
const INVALID: usize = usize::MAX;
const PARTIAL: usize = usize::MAX - 1;
thread_local! {
 static READ: Cell<State>=const{Cell::new([0;4])};
 static LENGTH: Cell<State>=const{Cell::new([0;4])};
}
fn illegal() -> usize {
    unsafe { *platform::errno() = 84 };
    INVALID
}

pub(super) extern "C" fn mbsinit(state: *const State) -> i32 {
    (state.is_null() || unsafe { *state } == [0; 4]).into()
}
pub(super) extern "C" fn mbrtowc(
    out: *mut u32,
    src: *const u8,
    n: usize,
    mut state: *mut State,
) -> usize {
    if state.is_null() {
        state = READ.with(Cell::as_ptr);
    }
    let mut seq = unsafe { *state };
    if src.is_null() {
        unsafe {
            *state = [0; 4];
        }
        return if seq == [0; 4] { 0 } else { illegal() };
    }
    let mut used = seq.iter().position(|&b| b == 0).unwrap_or(4);
    let mut count = 0;
    while used < 4 && count < n {
        seq[used] = unsafe { *src.add(count) };
        used += 1;
        count += 1;
        match std::str::from_utf8(&seq[..used]) {
            Ok(text) => {
                let Some(value) = text.chars().next().filter(|c| c.len_utf8() == used) else {
                    break;
                };
                unsafe {
                    *state = [0; 4];
                    if !out.is_null() {
                        out.write_unaligned(value as u32);
                    }
                }
                return if value == '\0' { 0 } else { count };
            }
            Err(e) if e.error_len().is_none() => (),
            Err(_) => break,
        }
    }
    if used < 4
        && count == n
        && std::str::from_utf8(&seq[..used])
            .err()
            .is_none_or(|e| e.error_len().is_none())
    {
        unsafe {
            *state = seq;
        }
        return PARTIAL;
    }
    unsafe {
        *state = [0; 4];
    }
    illegal()
}
pub(super) extern "C" fn mbrlen(src: *const u8, n: usize, state: *mut State) -> usize {
    mbrtowc(
        ptr::null_mut(),
        src,
        n,
        if state.is_null() {
            LENGTH.with(Cell::as_ptr)
        } else {
            state
        },
    )
}
pub(super) extern "C" fn mbtowc(out: *mut u32, src: *const u8, n: usize) -> i32 {
    match mbrtowc(out, src, n, &mut [0; 4]) {
        PARTIAL => illegal() as i32,
        value => value as i32,
    }
}
pub(super) extern "C" fn wcrtomb(dst: *mut u8, value: u32, state: *mut State) -> usize {
    if !state.is_null() {
        unsafe { *state = [0; 4] };
    }
    if dst.is_null() {
        return 1;
    }
    let Some(ch) = char::from_u32(value) else {
        return illegal();
    };
    let mut b = [0; 4];
    let s = ch.encode_utf8(&mut b);
    unsafe { ptr::copy_nonoverlapping(s.as_ptr(), dst, s.len()) };
    s.len()
}

#[cfg(test)]
#[test]
fn partial_and_invalid() {
    let mut state = [0; 4];
    let mut ch = 0;
    let bytes = "語".as_bytes();
    assert_eq!(mbrtowc(&mut ch, bytes.as_ptr(), 1, &mut state), PARTIAL);
    assert_eq!(mbsinit(&state), 0);
    assert_eq!(mbrtowc(&mut ch, bytes[1..].as_ptr(), 2, &mut state), 2);
    assert_eq!(ch, '語' as u32);
    assert_eq!(mbsinit(&state), 1);
    assert_eq!(mbtowc(&mut ch, [0xed, 0xa0, 0x80].as_ptr(), 3), -1);
    assert_eq!(mbtowc(&mut ch, [0].as_ptr(), 1), 0);
    assert_eq!(ch, 0);
    let mut dst = [0; 4];
    assert_eq!(wcrtomb(dst.as_mut_ptr(), 0x1f34e, &mut state), 4);
    assert_eq!(std::str::from_utf8(&dst).unwrap(), "🍎");
    assert_eq!(wcrtomb(dst.as_mut_ptr(), 0xd800, &mut state), INVALID);
}
