//! AAssetManager 以私有通道向持有 APK 的主程序要求單一資產。助手只保留讀取快照。
//! 目錄及檔案控制代碼與原生檔案描述符各自獨立，沒有主機路徑或跨程序指標。
use crate::wire;
use anyhow::{Result, ensure};
use std::{
    cell::OnceCell,
    collections::HashMap,
    ffi::{CString, c_char, c_void},
    fs::File,
    io::{Read, Write},
    ptr,
    sync::{Arc, Mutex, OnceLock, Weak},
};

pub(crate) const HANDLE: usize = 0x50000;
const LIMIT: usize = 64 * 1024 * 1024;
thread_local! {
    static CHANNEL:OnceCell<&'static File>=const {OnceCell::new()};
}
pub(crate) fn authorize(io: &'static File) {
    CHANNEL.with(|c| {
        c.get_or_init(|| io);
    });
}

#[derive(Default)]
struct Manager {
    next: usize,
    allocated: usize,
    retained: Vec<(Weak<Mutex<Vec<u8>>>, usize)>,
    handles: HashMap<usize, Entry>,
}
struct Entry {
    pos: usize,
    size: usize,
    data: Contents,
}
enum Contents {
    Asset {
        data: Arc<Mutex<Vec<u8>>>,
        #[cfg(target_pointer_width = "64")]
        stored: bool,
    },
    Directory(Vec<CString>),
}
fn manager() -> std::sync::MutexGuard<'static, Manager> {
    static STATE: OnceLock<Mutex<Manager>> = OnceLock::new();
    STATE.get_or_init(Default::default).lock().unwrap()
}
impl Manager {
    fn available(&mut self, size: usize) -> bool {
        // 描述符可能比 AAsset 存活更久。最後一個參照釋放後才歸還記憶體額度。
        self.retained.retain(|(entry, len)| {
            if entry.strong_count() == 0 {
                self.allocated -= *len;
                false
            } else {
                true
            }
        });
        self.handles.len() < 128 && size <= LIMIT - self.allocated
    }
    fn insert(&mut self, data: Contents, size: usize) -> Result<usize> {
        ensure!(self.available(size), "開啟的資產過多");
        self.next = self
            .next
            .checked_add(1)
            .ok_or_else(|| anyhow::anyhow!("資產識別碼用盡"))?;
        self.allocated += size;
        self.handles.insert(self.next, Entry { pos: 0, size, data });
        Ok(self.next)
    }
}
pub(super) extern "C" fn from_java(env: *mut c_void, obj: usize) -> usize {
    if !env.is_null() && obj == HANDLE && CHANNEL.with(|c| c.get().is_some()) {
        HANDLE
    } else {
        0
    }
}
fn request(mgr: usize, path: *const c_char, dir: bool) -> Result<usize> {
    ensure!(mgr == HANDLE && !path.is_null(), "缺少資產管理器或路徑");
    let Some(mut io) = CHANNEL.with(|c| c.get().copied()) else {
        anyhow::bail!("須在 JNI 主呼叫執行緒開啟資產")
    };
    let n = unsafe { libc::strnlen(path, 4097) };
    ensure!(n <= 4096, "資產路徑過長");
    let name = std::str::from_utf8(unsafe { std::slice::from_raw_parts(path.cast(), n) })?;
    io.write_all(if dir { b"ASLS" } else { b"ASOP" })?;
    wire::send(&mut io, name)?;
    let code = wire::word(&mut io)?;
    if dir {
        ensure!(code <= 8192, "資產目錄過大");
        let mut names = Vec::with_capacity(code as usize);
        let mut bytes = 0;
        for _ in 0..code {
            let value = wire::text(&mut io)?;
            bytes += value.len();
            ensure!(bytes <= 1024 * 1024, "資產目錄過大");
            names.push(CString::new(value)?);
        }
        manager().insert(Contents::Directory(names), bytes + code as usize * 24)
    } else {
        if code == 0 {
            return Ok(0);
        }
        ensure!(code <= 2, "無效資產狀態");
        let size = wire::word(&mut io)? as usize;
        ensure!(size <= LIMIT, "資產過大");
        if !manager().available(size) {
            std::io::copy(&mut io.take(size as u64), &mut std::io::sink())?;
            return Ok(0);
        }
        let mut data = vec![0u8; size];
        io.read_exact(&mut data)?;
        manager().insert(
            Contents::Asset {
                data: Arc::new(Mutex::new(data)),
                #[cfg(target_pointer_width = "64")]
                stored: code == 2,
            },
            size,
        )
    }
}
pub(super) extern "C" fn open(mgr: usize, path: *const c_char, mode: i32) -> usize {
    if !(0..=3).contains(&mode) {
        return 0;
    }
    request(mgr, path, false).unwrap_or(0)
}
pub(super) extern "C" fn open_dir(mgr: usize, path: *const c_char) -> usize {
    request(mgr, path, true).unwrap_or(0)
}
pub(super) extern "C" fn close(id: usize) {
    let mut m = manager();
    if let Some(entry) = m.handles.remove(&id) {
        if let Contents::Asset { data, .. } = &entry.data
            && Arc::strong_count(data) > 1
        {
            m.retained.push((Arc::downgrade(data), entry.size));
        } else {
            m.allocated -= entry.size;
        }
    }
}
pub(super) extern "C" fn rewind(id: usize) {
    if let Some(Entry {
        data: Contents::Directory(_),
        pos,
        ..
    }) = manager().handles.get_mut(&id)
    {
        *pos = 0;
    }
}
pub(super) extern "C" fn next(id: usize) -> *const c_char {
    if let Some(Entry {
        data: Contents::Directory(names),
        pos,
        ..
    }) = manager().handles.get_mut(&id)
        && let Some(name) = names.get(*pos)
    {
        *pos += 1;
        return name.as_ptr();
    }
    ptr::null()
}
pub(super) extern "C" fn buffer(id: usize) -> *const c_void {
    match manager().handles.get(&id) {
        Some(Entry {
            data: Contents::Asset { data, .. },
            ..
        }) => data.lock().unwrap().as_ptr().cast(),
        _ => ptr::null(),
    }
}
pub(super) extern "C" fn is_allocated(id: usize) -> i32 {
    (!buffer(id).is_null()) as i32
}
pub(super) extern "C" fn read(id: usize, buf: *mut u8, count: usize) -> i32 {
    let mut m = manager();
    let Some(Entry {
        pos,
        data: Contents::Asset { data, .. },
        ..
    }) = m.handles.get_mut(&id)
    else {
        return -1;
    };
    let data = data.lock().unwrap();
    let n = count.min(data.len() - *pos);
    if n > 0 {
        if buf.is_null() {
            return -1;
        }
        unsafe { ptr::copy(data.as_ptr().add(*pos), buf, n) };
        *pos += n;
    }
    n as i32
}
pub(super) extern "C" fn seek64(id: usize, offset: i64, whence: i32) -> i64 {
    let mut m = manager();
    let Some(Entry {
        pos,
        data: Contents::Asset { data, .. },
        ..
    }) = m.handles.get_mut(&id)
    else {
        return -1;
    };
    let data = data.lock().unwrap();
    let base = match whence {
        0 => 0,
        1 => *pos,
        2 => data.len(),
        _ => return -1,
    };
    let Some(end) = (base as i64).checked_add(offset) else {
        return -1;
    };
    if !(0..=data.len() as i64).contains(&end) {
        return -1;
    }
    *pos = end as usize;
    end
}
pub(super) extern "C" fn seek(id: usize, offset: isize, whence: i32) -> isize {
    seek64(id, offset as i64, whence) as isize
}
pub(super) extern "C" fn length64(id: usize) -> i64 {
    match manager().handles.get(&id) {
        Some(Entry {
            data: Contents::Asset { data, .. },
            ..
        }) => data.lock().unwrap().len() as i64,
        _ => -1,
    }
}
pub(super) extern "C" fn length(id: usize) -> isize {
    length64(id) as isize
}
pub(super) extern "C" fn remaining64(id: usize) -> i64 {
    match manager().handles.get(&id) {
        Some(Entry {
            pos,
            data: Contents::Asset { data, .. },
            ..
        }) => (data.lock().unwrap().len() - *pos) as i64,
        _ => -1,
    }
}
pub(super) extern "C" fn remaining(id: usize) -> isize {
    remaining64(id) as isize
}
#[cfg(target_pointer_width = "64")]
pub(super) extern "C" fn descriptor(id: usize, start: *mut i64, length: *mut i64) -> i32 {
    if start.is_null() || length.is_null() {
        return -1;
    }
    let m = manager();
    let Some(Entry {
        data: Contents::Asset { data, stored: true },
        ..
    }) = m.handles.get(&id)
    else {
        return -1;
    };
    let fd = super::files::readonly(data);
    if fd >= 0 {
        unsafe {
            start.write(0);
            length.write(data.lock().unwrap().len() as i64);
        }
    }
    fd
}
