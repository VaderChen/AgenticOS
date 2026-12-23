//! APK 的動態連結命名空間。只查詢已載入的同架構 ELF 和助手明列的系統介面，
//! 不轉交主機的 dlopen、dlsym、dl_iterate_phdr，亦不載入任意路徑。
use super::*;
use anyhow::{Result, ensure};
use object::read::elf::ElfFile64;
use std::{
    collections::HashMap,
    ffi::CString,
    ptr,
    sync::{Arc, Mutex, OnceLock},
};

pub(crate) struct Module {
    name: CString,
    base: usize,
    headers: Vec<[u64; 7]>,
    exports: Arc<HashMap<String, usize>>,
    imports: Vec<usize>,
    system: Vec<String>,
}
impl Module {
    pub(crate) fn new(
        name: &str,
        base: usize,
        file: &ElfFile64,
        exports: Arc<HashMap<String, usize>>,
        imports: Vec<usize>,
        system: Vec<String>,
    ) -> Result<Self> {
        let ph = file.elf_program_headers();
        ensure!(!ph.is_empty() && ph.len() <= 512, "原生庫程式標頭數量無效");
        let mut headers = vec![[0u64; 7]; ph.len()];
        object::pod::bytes_of_slice_mut(&mut headers)
            .copy_from_slice(object::pod::bytes_of_slice(ph));
        Ok(Self {
            name: CString::new(name)?,
            base,
            headers,
            exports,
            imports,
            system,
        })
    }
}

static MODULES: OnceLock<Vec<Module>> = OnceLock::new();
const SYSTEM: &[&str] = &[
    "libc.so",
    "libdl.so",
    "libm.so",
    "libandroid.so",
    "liblog.so",
];
static REFS: Mutex<[u32; 16]> = Mutex::new([0; 16]);
thread_local! {
    static ERROR:RefCell<(bool,CString)>=RefCell::new((false,CString::default()));
}
pub(crate) fn publish(modules: Vec<Module>) -> Result<()> {
    ensure!(
        !modules.is_empty() && modules.len() + SYSTEM.len() <= 16 && MODULES.set(modules).is_ok(),
        "原生庫命名空間無效"
    );
    Ok(())
}
pub(crate) fn reset() {
    ERROR.with_borrow_mut(|state| state.0 = false);
}
fn fail(message: &str) -> usize {
    let s = CString::new(message).unwrap_or_default();
    ERROR.with_borrow_mut(|state| *state = (true, s));
    0
}
pub(crate) extern "C" fn error() -> *const c_char {
    ERROR.with_borrow_mut(|state| {
        if !state.0 {
            return ptr::null();
        }
        state.0 = false;
        state.1.as_ptr()
    })
}
fn name(p: *const c_char) -> Option<String> {
    if p.is_null() {
        return None;
    }
    let len = unsafe { libc::strnlen(p, 4097) };
    if !(1..=4096).contains(&len) {
        return None;
    }
    let s = unsafe { std::slice::from_raw_parts(p.cast(), len) };
    std::str::from_utf8(s).ok().map(str::to_owned)
}
pub(crate) extern "C" fn open(path: *const c_char, flags: i32) -> usize {
    let Some(modules) = MODULES.get() else {
        return fail("尚未載入相依庫");
    };
    if flags & !0x1107 != 0 {
        return fail("不支援此載入旗標");
    }
    let index = if path.is_null() {
        modules.len() - 1
    } else {
        let Some(key) = name(path) else {
            return fail("無效的原生庫名稱");
        };
        if let Some(i) = modules
            .iter()
            .position(|m| m.name.as_bytes() == key.as_bytes())
        {
            i
        } else if let Some(i) = SYSTEM.iter().position(|&s| s == key) {
            modules.len() + i
        } else {
            return fail(&format!("原生庫未載入或未開放 {key}"));
        }
    };
    let mut refs = REFS.lock().unwrap();
    if refs[index] == u32::MAX {
        return fail("原生庫參照超限");
    }
    refs[index] += 1;
    index + 1
}
pub(crate) extern "C" fn close(handle: usize) -> i32 {
    let mut refs = REFS.lock().unwrap();
    if let Some(n) = refs.get_mut(handle.wrapping_sub(1)).filter(|v| **v > 0) {
        *n -= 1;
        return 0;
    }
    fail("無效的原生庫控制代碼");
    -1
}

fn system_symbol(lib: &str, key: &str) -> Option<usize> {
    let owner = if MATH.contains(&key) {
        "libm.so"
    } else {
        match key {
            "dlopen" | "dlsym" | "dlclose" | "dlerror" | "dl_iterate_phdr" => "libdl.so",
            "__android_log_print" | "__android_log_write" => "liblog.so",
            "android_get_device_api_level" => "libandroid.so",
            _ if key.starts_with("ATrace_") => "libandroid.so",
            _ if super::data::media(key).is_some() => "libmediandk.so",
            _ => "libc.so",
        }
    };
    if owner != lib {
        return None;
    }
    super::symbol(key).map(|f| f as usize)
}
fn local_symbol(modules: &[Module], root: usize, key: &str) -> Option<usize> {
    if root >= modules.len() {
        return system_symbol(SYSTEM.get(root - modules.len())?, key);
    }
    let mut order = vec![root];
    let mut i = 0;
    while i < order.len() {
        let m = &modules[order[i]];
        if let Some(&addr) = m.exports.get(key) {
            return Some(addr);
        }
        for &index in &m.imports {
            if !order.contains(&index) {
                order.push(index);
            }
        }
        i += 1;
    }
    order
        .into_iter()
        .flat_map(|i| &modules[i].system)
        .find_map(|lib| system_symbol(lib, key))
}
// 僅查詢目前 APK 根庫與 DT_NEEDED 可達的匯出。呼叫端再驗證目標位址。
pub(crate) fn jni_export(name: &str) -> Option<usize> {
    if !name.starts_with("Java_") {
        return None;
    }
    let modules = MODULES.get()?;
    local_symbol(modules, modules.len().checked_sub(1)?, name)
}
pub(crate) extern "C" fn symbol(handle: usize, raw: *const c_char) -> usize {
    let Some(key) = name(raw) else {
        return fail("無效的符號名稱");
    };
    let Some(modules) = MODULES.get() else {
        return fail("尚未載入相依庫");
    };
    let found = if handle == 0 {
        local_symbol(modules, modules.len() - 1, &key)
            .or_else(|| super::symbol(&key).map(|p| p as usize))
    } else {
        let index = handle - 1;
        if !REFS.lock().unwrap().get(index).is_some_and(|&v| v > 0) {
            return fail("無效的原生庫控制代碼");
        }
        local_symbol(modules, index, &key)
    };
    found.unwrap_or_else(|| fail(&format!("找不到符號 {key}")))
}

// API 28 的 dl_phdr_info 到 dlpi_phnum 為止。
#[repr(C)]
pub(crate) struct Info {
    addr: usize,
    name: *const c_char,
    phdr: *const [u64; 7],
    count: u16,
    padding: [u16; 3],
}
type Callback = unsafe extern "C" fn(*mut Info, usize, *mut c_void) -> i32;
pub(crate) extern "C" fn iterate(callback: Option<Callback>, data: *mut c_void) -> i32 {
    let (Some(modules), Some(callback)) = (MODULES.get(), callback) else {
        return -1;
    };
    for m in modules.iter().rev() {
        let mut info = Info {
            addr: m.base,
            name: m.name.as_ptr(),
            phdr: m.headers.as_ptr(),
            count: m.headers.len() as u16,
            padding: [0; 3],
        };
        let rc = unsafe { callback(&mut info, size_of::<Info>(), data) };
        if rc != 0 {
            return rc;
        }
    }
    0
}
