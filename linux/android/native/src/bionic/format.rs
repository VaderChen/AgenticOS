//! Android AAPCS64、System V AMD64 的可變參數。Darwin ARM64 的可變參數
//! 一律從堆疊讀取，不能直接將 Android 參數或 va_list 轉交 Darwin libc。
use super::{c_char, files, output};
use std::{ffi::CString, ptr};

const MAX: usize = 1 << 20;
type Result<T> = std::result::Result<T, i32>;
const INVALID: i32 = 22;
const OVERFLOW: i32 = 75;

// 共用暫存區前 64 位元組為整數暫存器，其次是八個 16 位元組向量暫存器。
// 保留原呼叫者的返回位址，原堆疊第一個參數在暫存區位移 208。
macro_rules! variadic {
    ($name:ident,$op:literal)=>{
        #[unsafe(naked)]
        pub(crate) unsafe extern "C" fn $name(){
            #[cfg(target_arch="aarch64")]
            core::arch::naked_asm!(
                "sub sp, sp, #208",
                "stp x0,x1,[sp]", "stp x2,x3,[sp,#16]",
                "stp x4,x5,[sp,#32]", "stp x6,x7,[sp,#48]",
                "stp q0,q1,[sp,#64]", "stp q2,q3,[sp,#96]",
                "stp q4,q5,[sp,#128]", "stp q6,q7,[sp,#160]",
                "str x30,[sp,#192]", "mov x0,sp", "mov x1,#{op}",
                "bl {run}", "ldr x30,[sp,#192]", "add sp,sp,#208","ret",
                op=const $op,run=sym dispatch
            );
            #[cfg(target_arch="x86_64")]
            core::arch::naked_asm!(
                "sub rsp,200","mov [rsp],rdi","mov [rsp+8],rsi",
                "mov [rsp+16],rdx","mov [rsp+24],rcx",
                "mov [rsp+32],r8","mov [rsp+40],r9",
                "movaps [rsp+64],xmm0","movaps [rsp+80],xmm1",
                "movaps [rsp+96],xmm2","movaps [rsp+112],xmm3",
                "movaps [rsp+128],xmm4","movaps [rsp+144],xmm5",
                "movaps [rsp+160],xmm6","movaps [rsp+176],xmm7",
                "mov rdi,rsp","mov esi,{op}","call {run}","add rsp,200","ret",
                op=const $op,run=sym dispatch
            );
        }
    }
}
variadic!(snprintf, 0);
variadic!(fprintf, 1);
variadic!(syslog, 2);
variadic!(asprintf, 3);
variadic!(printf, 4);
variadic!(android_print, 5);
variadic!(snprintf_chk, 6);

pub(crate) struct Args {
    gp: usize,
    gp_end: usize,
    fp: usize,
    fp_end: usize,
    stack: usize,
}
impl Args {
    fn saved(base: usize) -> Self {
        let gp_end = base
            + if cfg!(target_arch = "aarch64") {
                64
            } else {
                48
            };
        Self {
            gp: base,
            gp_end,
            fp: base + 64,
            fp_end: base + 192,
            stack: base + 208,
        }
    }
    #[cfg(target_arch = "aarch64")]
    pub(crate) fn va(p: *const usize) -> Result<Self> {
        #[repr(C)]
        struct List {
            stack: usize,
            gtop: usize,
            ftop: usize,
            goff: i32,
            foff: i32,
        }
        if p.is_null() || !p.is_aligned() {
            return Err(INVALID);
        }
        let list = unsafe { &*p.cast::<List>() };
        if !(-64..=0).contains(&list.goff)
            || list.goff % 8 != 0
            || !(-128..=0).contains(&list.foff)
            || list.foff % 16 != 0
        {
            return Err(INVALID);
        }
        Ok(Self {
            gp: list.gtop.wrapping_add_signed(list.goff as isize),
            gp_end: list.gtop,
            fp: list.ftop.wrapping_add_signed(list.foff as isize),
            fp_end: list.ftop,
            stack: list.stack,
        })
    }
    #[cfg(target_arch = "x86_64")]
    pub(crate) fn va(p: *const usize) -> Result<Self> {
        #[repr(C)]
        struct List {
            goff: u32,
            foff: u32,
            stack: usize,
            save: usize,
        }
        if p.is_null() || !p.is_aligned() {
            return Err(INVALID);
        }
        let list = unsafe { &*p.cast::<List>() };
        if list.goff > 48
            || !list.goff.is_multiple_of(8)
            || !(48..=176).contains(&list.foff)
            || !list.foff.is_multiple_of(16)
        {
            return Err(INVALID);
        }
        Ok(Self {
            gp: list.save + list.goff as usize,
            gp_end: list.save + 48,
            fp: list.save + list.foff as usize,
            fp_end: list.save + 176,
            stack: list.stack,
        })
    }
    pub(crate) fn next(&mut self, float: bool) -> usize {
        let p = if float && self.fp < self.fp_end {
            let p = self.fp;
            self.fp += 16;
            p
        } else if !float && self.gp < self.gp_end {
            let p = self.gp;
            self.gp += 8;
            p
        } else {
            let p = self.stack;
            self.stack += 8;
            p
        };
        if p == 0 {
            super::fail()
        }
        unsafe { (p as *const usize).read_unaligned() }
    }
    fn word(&mut self) -> usize {
        self.next(false)
    }
}

fn limited(s: *const c_char, limit: usize) -> Result<Vec<u8>> {
    if s.is_null() {
        return Err(INVALID);
    }
    let n = unsafe { libc::strnlen(s, limit + 1) };
    if n > limit {
        return Err(OVERFLOW);
    }
    Ok(unsafe { std::slice::from_raw_parts(s.cast(), n) }.to_vec())
}
fn number(fmt: &[u8], pos: &mut usize, args: &mut Args) -> Result<Option<i32>> {
    if fmt.get(*pos) == Some(&b'*') {
        *pos += 1;
        let n = args.word() as i32;
        if n.unsigned_abs() > MAX as u32 {
            return Err(OVERFLOW);
        }
        return Ok(Some(n));
    }
    let start = *pos;
    let mut n = 0;
    while let Some(&digit @ b'0'..=b'9') = fmt.get(*pos) {
        *pos += 1;
        n = n * 10 + (digit - b'0') as i32;
        if n > MAX as i32 {
            return Err(OVERFLOW);
        }
    }
    Ok((*pos != start).then_some(n))
}

// 先依 Android 的長度修飾字取出一個值，再用受限的單值格式排版。
// 禁止 %n 及未解析的格式、位置參數和超過上限的輸出。
fn render(raw: *const c_char, args: &mut Args) -> Result<Vec<u8>> {
    let fmt = limited(raw, 65536)?;
    let mut out = Vec::new();
    let mut pos = 0;
    while pos < fmt.len() {
        if out.len() >= MAX {
            return Err(OVERFLOW);
        }
        let b = fmt[pos];
        pos += 1;
        if b != b'%' {
            out.push(b);
            continue;
        }
        if fmt.get(pos) == Some(&b'%') {
            out.push(b'%');
            pos += 1;
            continue;
        }
        let mut spec = String::from("%");
        while let Some(&flag) = fmt.get(pos).filter(|c| b"#0- +".contains(c)) {
            if !spec.contains(flag as char) {
                spec.push(flag as char)
            }
            pos += 1;
        }
        if let Some(width) = number(&fmt, &mut pos, args)? {
            if width < 0 {
                spec.push('-')
            }
            spec.push_str(&width.abs().to_string());
        }
        let mut precision = None;
        if fmt.get(pos) == Some(&b'.') {
            pos += 1;
            let n = number(&fmt, &mut pos, args)?.unwrap_or(0);
            if n >= 0 {
                precision = Some(n as usize);
                spec.push('.');
                spec.push_str(&n.to_string());
            }
        }
        let begin = pos;
        while fmt.get(pos).is_some_and(|ch| b"hlzjtL".contains(ch)) {
            pos += 1
        }
        let size = &fmt[begin..pos];
        let token = *fmt.get(pos).ok_or(INVALID)?;
        pos += 1;
        let value = match token {
            b'd' | b'i' | b'o' | b'u' | b'x' | b'X' => {
                let v = args.word();
                let signed = matches!(token, b'd' | b'i');
                spec.push_str("ll");
                match (size, signed) {
                    (b"hh", true) => v as i8 as usize,
                    (b"hh", false) => v as u8 as usize,
                    (b"h", true) => v as i16 as usize,
                    (b"h", false) => v as u16 as usize,
                    (b"", true) => v as i32 as usize,
                    (b"", false) => v as u32 as usize,
                    (b"l" | b"ll" | b"z" | b"j" | b"t", _) => v,
                    _ => return Err(INVALID),
                }
            }
            b'c' | b'p' if size.is_empty() => args.word(),
            b's' if size.is_empty() => {
                let p = args.word() as *const c_char;
                if p.is_null() {
                    c"(null)".as_ptr() as usize
                } else {
                    if precision.is_none() && unsafe { libc::strnlen(p, MAX + 1) } > MAX {
                        return Err(OVERFLOW);
                    }
                    p as usize
                }
            }
            b'a' | b'A' | b'e' | b'E' | b'f' | b'F' | b'g' | b'G' if matches!(size, b"" | b"l") => {
                args.next(true)
            }
            _ => return Err(INVALID),
        };
        spec.push(token as char);
        let spec = CString::new(spec).map_err(|_| INVALID)?;
        let at = out.len();
        let mut capacity = (MAX + 1 - at).min(128);
        loop {
            out.resize(at + capacity, 0);
            let dst = out[at..].as_mut_ptr().cast();
            let n = unsafe {
                match token {
                    b'a' | b'A' | b'e' | b'E' | b'f' | b'F' | b'g' | b'G' => {
                        libc::snprintf(dst, capacity, spec.as_ptr(), f64::from_bits(value as u64))
                    }
                    b's' | b'p' => {
                        libc::snprintf(dst, capacity, spec.as_ptr(), value as *const c_char)
                    }
                    b'c' => libc::snprintf(dst, capacity, spec.as_ptr(), value as i32),
                    b'd' | b'i' => libc::snprintf(dst, capacity, spec.as_ptr(), value as i64),
                    _ => libc::snprintf(dst, capacity, spec.as_ptr(), value as u64),
                }
            };
            if n < 0 {
                return Err(INVALID);
            }
            let n = n as usize;
            if n < capacity {
                out.truncate(at + n);
                break;
            }
            if n > MAX - at {
                return Err(OVERFLOW);
            }
            capacity = n + 1;
        }
    }
    Ok(out)
}
fn copy(dst: *mut u8, capacity: usize, bytes: Vec<u8>) -> Result<i32> {
    if capacity > 0 {
        if dst.is_null() {
            return Err(14);
        }
        let n = bytes.len().min(capacity - 1);
        unsafe {
            ptr::copy_nonoverlapping(bytes.as_ptr(), dst, n);
            *dst.add(n) = 0;
        }
    }
    Ok(bytes.len() as i32)
}
fn allocate(result: *mut *mut u8, bytes: Vec<u8>) -> Result<i32> {
    if result.is_null() || !result.is_aligned() {
        return Err(14);
    }
    let n = bytes.len() + 1;
    let out = unsafe { libc::malloc(n).cast::<u8>() };
    unsafe {
        *result = out;
    }
    if out.is_null() {
        return Err(12);
    }
    copy(out, n, bytes)
}
fn print(stream: usize, bytes: Vec<u8>) -> Result<i32> {
    Ok(files::write(files::fd(stream), bytes.as_ptr(), bytes.len()) as i32)
}
fn call(op: usize, args: &mut Args) -> Result<i32> {
    match op {
        0 | 6 => {
            let dst = args.word() as *mut u8;
            let n = args.word();
            if op == 6 {
                let _flags = args.word();
                if n > args.word() {
                    super::fail()
                }
            }
            copy(dst, n, render(args.word() as _, args)?)
        }
        1 | 4 => {
            let stream = if op == 1 {
                args.word()
            } else {
                files::streams()[1]
            };
            print(stream, render(args.word() as _, args)?)
        }
        2 | 5 => {
            let priority = args.word() as i32;
            let tag = if op == 5 {
                Some(limited(args.word() as _, 128)?)
            } else {
                None
            };
            let bytes = render(args.word() as _, args)?;
            if let Some(tag) = tag {
                output::log(&tag);
                output::log(b" ");
            }
            output::syslog(priority, &bytes);
            Ok(if op == 5 { 1 } else { 0 })
        }
        3 => allocate(args.word() as _, render(args.word() as _, args)?),
        _ => Err(INVALID),
    }
}
extern "C" fn dispatch(base: usize, op: usize) -> i32 {
    call(op, &mut Args::saved(base)).unwrap_or_else(|e| files::error(e, -1))
}
pub(crate) extern "C" fn vasprintf(
    dst: *mut *mut u8,
    fmt: *const c_char,
    list: *const usize,
) -> i32 {
    Args::va(list)
        .and_then(|mut args| render(fmt, &mut args))
        .and_then(|bytes| allocate(dst, bytes))
        .unwrap_or_else(|e| files::error(e, -1))
}
pub(crate) extern "C" fn vfprintf(stream: usize, fmt: *const c_char, list: *const usize) -> i32 {
    Args::va(list)
        .and_then(|mut args| render(fmt, &mut args))
        .and_then(|bytes| print(stream, bytes))
        .unwrap_or_else(|e| files::error(e, -1))
}
pub(crate) extern "C" fn vsnprintf(
    dst: *mut u8,
    n: usize,
    fmt: *const c_char,
    list: *const usize,
) -> i32 {
    Args::va(list)
        .and_then(|mut args| render(fmt, &mut args))
        .and_then(|bytes| copy(dst, n, bytes))
        .unwrap_or_else(|e| files::error(e, -1))
}
pub(crate) extern "C" fn vsnprintf_chk(
    dst: *mut u8,
    n: usize,
    _flags: i32,
    cap: usize,
    fmt: *const c_char,
    list: *const usize,
) -> i32 {
    if n > cap {
        super::fail();
    }
    vsnprintf(dst, n, fmt, list)
}
pub(crate) extern "C" fn android_vprint(
    priority: i32,
    tag: *const c_char,
    fmt: *const c_char,
    list: *const usize,
) -> i32 {
    let Ok(tag) = limited(tag, 128) else {
        return -INVALID;
    };
    match Args::va(list).and_then(|mut args| render(fmt, &mut args)) {
        Ok(bytes) => {
            output::log(&tag);
            output::log(b" ");
            output::syslog(priority, &bytes);
            1
        }
        Err(e) => -e,
    }
}
pub(crate) extern "C" fn android_write(
    priority: i32,
    tag: *const c_char,
    text: *const c_char,
) -> i32 {
    let (Ok(tag), Ok(text)) = (limited(tag, 128), limited(text, 4096)) else {
        return -22;
    };
    output::log(&tag);
    output::log(b" ");
    output::syslog(priority, &text);
    1
}
