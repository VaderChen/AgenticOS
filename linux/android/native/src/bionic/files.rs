//! 每個根函式庫使用獨立的記憶體檔案系統。所有路徑及描述符都不交給主機。
//! Android 64 位元 stat 和 dirent 的欄位位置依 NDK 標頭，與主機 libc 分開。
use super::{c_char, c_void, platform};
use std::{
    collections::{BTreeMap, HashMap},
    ptr,
    sync::{Arc, Mutex, OnceLock},
};

// 只有助手自己的亂數來源與目錄描述符。一般節點從 2 開始編號。
const RANDOM_INO: u64 = 1;
#[cfg(target_arch = "aarch64")]
const DIRECTORY: i32 = 0x4000;
#[cfg(target_arch = "x86_64")]
const DIRECTORY: i32 = 0x10000;
const MAX_DATA: usize = 16 * 1024 * 1024;
const MAX_FILES: usize = 1024;
const MAX_OPEN: usize = 128;
const ACCESS: i32 = 13;
const INVALID: i32 = 22;
const BADFD: i32 = 9;
type Result<T> = std::result::Result<T, i32>;
type Bytes = Arc<Mutex<Vec<u8>>>;
struct Node {
    ino: u64,
    data: Option<Bytes>,
    writable: bool,
}
struct Open {
    ino: u64,
    data: Bytes,
    pos: usize,
    read: bool,
    write: bool,
    append: bool,
    eof: bool,
    directory: bool,
    pipe: bool,
    flags: i32,
}
struct Directory {
    entries: Vec<(String, u64, u8)>,
    pos: usize,
    current: Box<[u64; 35]>,
}
struct Files {
    nodes: BTreeMap<String, Node>,
    directories: HashMap<usize, Directory>,
    files: HashMap<i32, Open>,
    work: String,
    next: u64,
    bytes: usize,
}
static FS: OnceLock<Mutex<Files>> = OnceLock::new();
fn fs() -> std::sync::MutexGuard<'static, Files> {
    FS.get().unwrap().lock().unwrap()
}
pub(crate) fn initialize(package: &str) -> anyhow::Result<()> {
    anyhow::ensure!(
        !package.is_empty()
            && package.len() <= 255
            && package
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || b"_.".contains(&c))
            && !matches!(package, "." | ".."),
        "無效的套件名稱"
    );
    let root = format!("/data/user/0/{package}");
    let mut f = Files {
        nodes: BTreeMap::new(),
        directories: HashMap::new(),
        files: HashMap::new(),
        work: format!("{root}/files"),
        next: 1,
        bytes: 0,
    };
    for dir in ["/", "/data", "/data/user", "/data/user/0", &root, "/tmp"] {
        f.insert(dir.into(), None, dir == root || dir == "/tmp");
    }
    for name in ["files", "cache", "code_cache", "no_backup"] {
        f.insert(format!("{root}/{name}"), None, true);
    }
    f.insert("/dev".into(), None, false);
    f.nodes.insert(
        "/dev/urandom".into(),
        Node {
            ino: RANDOM_INO,
            data: Some(Bytes::default()),
            writable: false,
        },
    );
    anyhow::ensure!(FS.set(Mutex::new(f)).is_ok(), "重複初始化原生目錄");
    Ok(())
}
pub(super) fn error<T>(code: i32, ret: T) -> T {
    unsafe {
        *platform::errno() = code;
    }
    ret
}
fn int(r: Result<i32>) -> i32 {
    r.unwrap_or_else(|e| error(e, -1))
}
fn string(p: *const c_char) -> Result<String> {
    if p.is_null() {
        return Err(14);
    }
    let n = unsafe { libc::strnlen(p, 4097) };
    if n == 0 {
        return Err(2);
    }
    if n > 4096 {
        return Err(36);
    }
    let bytes = unsafe { std::slice::from_raw_parts(p.cast(), n) };
    String::from_utf8(bytes.to_vec()).map_err(|_| 84)
}
impl Files {
    fn insert(&mut self, path: String, data: Option<Bytes>, writable: bool) {
        self.next += 1;
        self.nodes.insert(
            path,
            Node {
                ino: self.next,
                data,
                writable,
            },
        );
    }
    fn path(&self, raw: *const c_char) -> Result<String> {
        let raw = string(raw)?;
        let mut path = if raw.starts_with('/') {
            String::new()
        } else {
            self.work.clone()
        };
        for part in raw.split('/') {
            match part {
                "." | "" => continue,
                ".." => return Err(ACCESS),
                _ if part.len() > 255 => return Err(36),
                _ => {
                    path.push('/');
                    path.push_str(part);
                }
            }
        }
        if path.is_empty() {
            path.push('/');
        }
        if path.len() > 4096 {
            return Err(36);
        }
        Ok(path)
    }
    fn parent(&self, path: &str) -> Result<&Node> {
        let dir = path.rsplit_once('/').ok_or(INVALID)?.0;
        let node = self
            .nodes
            .get(if dir.is_empty() { "/" } else { dir })
            .ok_or(2)?;
        if node.data.is_some() {
            return Err(20);
        }
        Ok(node)
    }
    fn create(&mut self, path: &str, dir: bool) -> Result<()> {
        if self.nodes.contains_key(path) {
            return Err(17);
        }
        if !self.parent(path)?.writable {
            return Err(ACCESS);
        }
        if self.nodes.len() >= MAX_FILES {
            return Err(28);
        }
        self.insert(
            path.to_owned(),
            if dir { None } else { Some(Bytes::default()) },
            true,
        );
        Ok(())
    }
    fn remove(&mut self, raw: *const c_char, dir: Option<bool>) -> Result<i32> {
        let path = self.path(raw)?;
        let node = self.nodes.get(&path).ok_or(2)?;
        if !self.parent(&path)?.writable {
            return Err(ACCESS);
        }
        if node.data.is_none() {
            if dir == Some(false) {
                return Err(21);
            }
            let prefix = format!("{path}/");
            if self.nodes.keys().any(|n| n.starts_with(&prefix)) {
                return Err(39);
            }
        } else if dir == Some(true) {
            return Err(20);
        }
        self.nodes.remove(&path);
        Ok(0)
    }
    fn open(&mut self, raw: *const c_char, flags: i32) -> Result<i32> {
        let path = self.path(raw)?;
        let mode = flags & 3;
        if mode == 3
            || flags & !(DIRECTORY | 3 | 0x40 | 0x80 | 0x200 | 0x400 | 0x8000 | 0x20000 | 0x80000)
                != 0
        {
            return Err(INVALID);
        }
        if self.files.len() >= MAX_OPEN {
            return Err(24);
        }
        if flags & DIRECTORY != 0 && flags & 0x40 != 0 {
            return Err(INVALID);
        }
        if flags & 0x40 != 0 {
            if !self.nodes.contains_key(&path) {
                self.create(&path, false)?;
            } else if flags & 0x80 != 0 {
                return Err(17);
            }
        }
        let node = self.nodes.get(&path).ok_or(2)?;
        let directory = node.data.is_none();
        if directory && (mode != 0 || flags & (0x40 | 0x200) != 0) {
            return Err(21);
        }
        if !directory && flags & DIRECTORY != 0 {
            return Err(20);
        }
        if !node.writable && mode != 0 {
            return Err(ACCESS);
        }
        let data = node.data.clone().unwrap_or_default();
        if flags & 0x200 != 0 && mode != 0 {
            data.lock().unwrap().clear();
        }
        let fd = (3..).find(|fd| !self.files.contains_key(fd)).unwrap();
        self.files.insert(
            fd,
            Open {
                ino: node.ino,
                directory,
                data,
                pos: 0,
                read: mode != 1,
                write: mode != 0,
                append: flags & 0x400 != 0,
                flags,
                pipe: false,
                eof: false,
            },
        );
        Ok(fd)
    }
    fn directory(&mut self, raw: *const c_char) -> Result<usize> {
        if self.directories.len() >= MAX_OPEN {
            return Err(24);
        }
        let path = self.path(raw)?;
        let node = self.nodes.get(&path).ok_or(2)?;
        if node.data.is_some() {
            return Err(20);
        }
        let prefix = if path == "/" {
            "/".to_owned()
        } else {
            format!("{path}/")
        };
        let mut entries = vec![
            (".".into(), node.ino, 4),
            ("..".into(), self.parent(&path)?.ino, 4),
        ];
        for (key, value) in &self.nodes {
            if let Some(name) = key.strip_prefix(&prefix)
                && !name.is_empty()
                && !name.contains('/')
            {
                entries.push((
                    name.to_owned(),
                    value.ino,
                    if value.data.is_none() { 4 } else { 8 },
                ));
            }
        }
        self.next += 1;
        let handle = self.next as usize;
        self.directories.insert(
            handle,
            Directory {
                entries,
                pos: 0,
                current: Box::new([0; 35]),
            },
        );
        Ok(handle)
    }
}
pub(crate) extern "C" fn opendir(path: *const c_char) -> usize {
    fs().directory(path).unwrap_or_else(|e| error(e, 0))
}
pub(crate) extern "C" fn closedir(handle: usize) -> i32 {
    if fs().directories.remove(&handle).is_some() {
        0
    } else {
        error(BADFD, -1)
    }
}
pub(crate) extern "C" fn readdir(handle: usize) -> *mut c_void {
    let mut files = fs();
    let Some(dir) = files.directories.get_mut(&handle) else {
        return error(BADFD, ptr::null_mut());
    };
    let Some((name, ino, ty)) = dir.entries.get(dir.pos) else {
        return ptr::null_mut();
    };
    dir.pos += 1;
    dir.current.fill(0);
    let buf = object::pod::bytes_of_slice_mut(dir.current.as_mut());
    buf[..8].copy_from_slice(&ino.to_le_bytes());
    buf[8..16].copy_from_slice(&(dir.pos as u64).to_le_bytes());
    buf[16..18].copy_from_slice(&280u16.to_le_bytes());
    buf[18] = *ty;
    buf[19..19 + name.len()].copy_from_slice(name.as_bytes());
    buf.as_mut_ptr().cast()
}
// 樣板只在虛擬檔案系統內解析，排他建立成功後才回填六個替代字元。
fn temporary(raw: *mut c_char, suffix: i32, flags: i32, dir: bool) -> Result<i32> {
    let mut name = string(raw.cast_const())?.into_bytes();
    let end = name.len().checked_sub(suffix as usize).ok_or(INVALID)?;
    if end < 6
        || &name[end - 6..end] != b"XXXXXX"
        || flags & !(CLOEXEC | 0x400 | 0x8000 | 0x20000 | 3) != 0
    {
        return Err(INVALID);
    }
    const ALPHABET: &[u8] = b"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    name.push(0);
    for _ in 0..128 {
        let mut digits = [0u8; 6];
        if super::entropy::getrandom(digits.as_mut_ptr(), digits.len(), 0) != 6 {
            return Err(5);
        }
        for (slot, value) in name[end - 6..end].iter_mut().zip(digits) {
            *slot = ALPHABET[value as usize % ALPHABET.len()];
        }
        let mut files = fs();
        let path = name.as_ptr().cast();
        let result = if dir {
            let dest = files.path(path)?;
            files.create(&dest, true).map(|_| 0)
        } else {
            files.open(path, (flags & !3) | 2 | 0x40 | 0x80)
        };
        if result == Err(17) {
            continue;
        }
        let fd = result?;
        unsafe {
            ptr::copy_nonoverlapping(name.as_ptr().add(end - 6), raw.cast::<u8>().add(end - 6), 6);
        }
        return Ok(fd);
    }
    Err(17)
}
pub(crate) extern "C" fn mkdtemp(path: *mut c_char) -> *mut c_char {
    match temporary(path, 0, 0, true) {
        Ok(_) => path,
        Err(e) => error(e, ptr::null_mut()),
    }
}
pub(crate) extern "C" fn mkstemp(path: *mut c_char) -> i32 {
    int(temporary(path, 0, 0, false))
}
pub(crate) extern "C" fn mkstemps(path: *mut c_char, suffix: i32) -> i32 {
    int(temporary(path, suffix, 0, false))
}
pub(crate) extern "C" fn mkostemp(path: *mut c_char, flags: i32) -> i32 {
    int(temporary(path, 0, flags, false))
}
pub(crate) extern "C" fn mkostemps(path: *mut c_char, suffix: i32, flags: i32) -> i32 {
    int(temporary(path, suffix, flags, false))
}
pub(crate) extern "C" fn mkdir(path: *const c_char, _mode: u32) -> i32 {
    let mut files = fs();
    int(files
        .path(path)
        .and_then(|name| files.create(&name, true))
        .map(|()| 0))
}
pub(crate) extern "C" fn remove(path: *const c_char) -> i32 {
    int(fs().remove(path, None))
}
pub(crate) extern "C" fn unlink(path: *const c_char) -> i32 {
    int(fs().remove(path, Some(false)))
}
pub(crate) extern "C" fn rmdir(path: *const c_char) -> i32 {
    int(fs().remove(path, Some(true)))
}
fn fill_stat(buf: *mut u8, ino: u64, data: Option<&Bytes>, pipe: bool) -> i32 {
    if buf.is_null() {
        return error(14, -1);
    }
    #[cfg(target_arch = "aarch64")]
    let (len, mode, links) = (128, 16, 20);
    #[cfg(target_arch = "x86_64")]
    let (len, mode, links) = (144, 24, 16);
    let out = unsafe { std::slice::from_raw_parts_mut(buf, len) };
    out.fill(0);
    let n = data.map_or(0, |f| f.lock().unwrap().len() as u64);
    let bits = if ino == RANDOM_INO {
        0o20444u32
    } else if pipe {
        0o10600u32
    } else if data.is_none() {
        0o40700u32
    } else {
        0o100600u32
    };
    out[..8].copy_from_slice(&1u64.to_le_bytes());
    out[8..16].copy_from_slice(&ino.to_le_bytes());
    out[mode..mode + 4].copy_from_slice(&bits.to_le_bytes());
    out[links] = 1;
    out[48..56].copy_from_slice(&n.to_le_bytes());
    out[56..60].copy_from_slice(&4096u32.to_le_bytes());
    out[64..72].copy_from_slice(&n.div_ceil(512).to_le_bytes());
    0
}
pub(crate) extern "C" fn stat(raw: *const c_char, out: *mut u8) -> i32 {
    let files = fs();
    let path = match files.path(raw) {
        Ok(v) => v,
        Err(e) => return error(e, -1),
    };
    let Some(node) = files.nodes.get(&path) else {
        return error(2, -1);
    };
    fill_stat(out, node.ino, node.data.as_ref(), false)
}
pub(crate) extern "C" fn fstat(fd: i32, out: *mut u8) -> i32 {
    let files = fs();
    let Some(file) = files.files.get(&fd) else {
        return error(BADFD, -1);
    };
    fill_stat(
        out,
        file.ino,
        (!file.directory).then_some(&file.data),
        file.pipe,
    )
}
// 未壓縮資產可取得獨立的唯讀描述符，關閉原本的 AAsset 不影響它。
pub(super) fn readonly(bytes: &Bytes) -> i32 {
    let mut f = fs();
    if f.files.len() >= MAX_OPEN {
        return error(24, -1);
    }
    f.next += 1;
    let ino = f.next;
    let fd = (3..).find(|fd| !f.files.contains_key(fd)).unwrap();
    f.files.insert(
        fd,
        Open {
            ino,
            data: Arc::clone(bytes),
            pos: 0,
            read: true,
            write: false,
            append: false,
            flags: 0,
            directory: false,
            pipe: false,
            eof: false,
        },
    );
    fd
}
pub(crate) extern "C" fn open(path: *const c_char, flags: i32) -> i32 {
    int(fs().open(path, flags))
}
// 共享記憶體管線。每個端點各持有一個 Arc，最後一端關閉時釋放資料。
// 等待以助手內的條件變數完成，絕不把描述符交給主機。
const NONBLOCK: i32 = 0x800;
const CLOEXEC: i32 = 0x80000;
static PIPE_CHANGED: std::sync::Condvar = std::sync::Condvar::new();
pub(crate) extern "C" fn pipe(out: *mut i32) -> i32 {
    pipe2(out, 0)
}
pub(crate) extern "C" fn pipe2(out: *mut i32, flags: i32) -> i32 {
    if out.is_null() {
        return error(14, -1);
    }
    if flags & !(NONBLOCK | CLOEXEC) != 0 {
        return error(INVALID, -1);
    }
    let mut f = fs();
    if f.files.len() + 2 > MAX_OPEN {
        return error(24, -1);
    }
    f.next += 1;
    let ino = f.next;
    let data = Arc::new(Mutex::new(Vec::new()));
    for index in 0..2 {
        let fd = (3..).find(|fd| !f.files.contains_key(fd)).unwrap();
        f.files.insert(
            fd,
            Open {
                ino,
                data: data.clone(),
                pos: 0,
                read: index == 0,
                write: index == 1,
                append: false,
                eof: false,
                directory: false,
                pipe: true,
                flags,
            },
        );
        unsafe {
            out.add(index).write_unaligned(fd);
        }
    }
    0
}
// NDK 的 64 位元 struct flock。檔案不會跨助手共享，傳統 POSIX 記錄鎖的
// 擁有者是整個程序，不能跟自己的任何描述符衝突。這不適用於 OFD 鎖。
fn record_lock(file: &Open, op: i32, addr: usize) -> i32 {
    if file.pipe {
        return error(BADFD, -1);
    }
    if addr == 0 {
        return error(14, -1);
    }
    let ptr = addr as *mut u8;
    let (kind, whence, start, len) = unsafe {
        (
            ptr.cast::<i16>().read_unaligned(),
            ptr.add(2).cast::<i16>().read_unaligned(),
            ptr.add(8).cast::<i64>().read_unaligned(),
            ptr.add(16).cast::<i64>().read_unaligned(),
        )
    };
    let base = match whence {
        0 => 0,
        1 => file.pos as i64,
        2 => file.data.lock().unwrap().len() as i64,
        _ => return error(INVALID, -1),
    };
    let Some(start) = base.checked_add(start) else {
        return error(75, -1);
    };
    if start < 0 || (len < 0 && start + len < 0) || !(0..=2).contains(&kind) {
        return error(INVALID, -1);
    }
    if len > 0 && start.checked_add(len - 1).is_none() {
        return error(75, -1);
    }
    if op == 5 {
        if kind == 2 {
            return error(INVALID, -1);
        }
        unsafe {
            ptr.cast::<i16>().write_unaligned(2);
        }
    } else if kind == 0 && !file.read || kind == 1 && !file.write {
        return error(BADFD, -1);
    }
    0
}
pub(crate) extern "C" fn fcntl(fd: i32, op: i32, arg: usize) -> i32 {
    let mut files = fs();
    let Some(file) = files.files.get_mut(&fd) else {
        return error(BADFD, -1);
    };
    if matches!(op, 5..=7) {
        return record_lock(file, op, arg);
    }
    let arg = arg as i32;
    match op {
        1 => i32::from(file.flags & CLOEXEC != 0),
        2 => {
            file.flags = (file.flags & !CLOEXEC) | ((arg & 1) * CLOEXEC);
            0
        }
        3 => {
            (file.flags & NONBLOCK)
                | if file.read && file.write {
                    2
                } else {
                    i32::from(file.write)
                }
                | if file.append { 0x400 } else { 0 }
        }
        4 => {
            if arg & !(3 | 0x400 | NONBLOCK | 0x8000) != 0 {
                return error(INVALID, -1);
            }
            file.flags = (file.flags & !NONBLOCK) | (arg & NONBLOCK);
            file.append = arg & 0x400 != 0;
            0
        }
        _ => error(INVALID, -1),
    }
}
fn pipe_io(
    mut files: std::sync::MutexGuard<'_, Files>,
    fd: i32,
    ino: u64,
    ptr: *mut u8,
    n: usize,
    write: bool,
) -> isize {
    const CAP: usize = 65536;
    if n == 0 {
        return 0;
    }
    let start = std::time::Instant::now();
    loop {
        let Some(file) = files
            .files
            .get(&fd)
            .filter(|f| f.ino == ino && f.write == write)
        else {
            return error(BADFD, -1);
        };
        let peer = Arc::strong_count(&file.data) > 1;
        let mut buf = file.data.lock().unwrap();
        if write && !peer {
            return error(32, -1);
        }
        let available = if write { CAP - buf.len() } else { buf.len() };
        if available > 0 && (!write || n > 4096 || available >= n) {
            let size = n.min(available);
            if write {
                buf.extend_from_slice(unsafe { std::slice::from_raw_parts(ptr, size) });
            } else {
                unsafe {
                    std::ptr::copy(buf.as_ptr(), ptr, size);
                }
                buf.drain(..size);
            }
            PIPE_CHANGED.notify_all();
            return size as isize;
        }
        if !peer {
            return 0;
        }
        let left = std::time::Duration::from_secs(2).saturating_sub(start.elapsed());
        if file.flags & NONBLOCK != 0 || left.is_zero() {
            return error(11, -1);
        }
        drop(buf);
        files = PIPE_CHANGED.wait_timeout(files, left).unwrap().0;
    }
}

pub(crate) extern "C" fn close(fd: i32) -> i32 {
    if let Some(open) = fs().files.remove(&fd) {
        if open.pipe {
            drop(open);
            PIPE_CHANGED.notify_all();
        }
        0
    } else {
        error(BADFD, -1)
    }
}
pub(crate) extern "C" fn seek(fd: i32, offset: i64, kind: i32) -> i64 {
    let mut files = fs();
    let Some(file) = files.files.get_mut(&fd) else {
        return error(BADFD, -1);
    };
    if file.pipe {
        return error(29, -1);
    }
    let base = match kind {
        0 => 0,
        1 => file.pos,
        2 => file.data.lock().unwrap().len(),
        _ => return error(INVALID, -1),
    };
    let Some(end) = base.checked_add_signed(offset as isize) else {
        return error(INVALID, -1);
    };
    if end > MAX_DATA && (file.write || end > file.data.lock().unwrap().len()) {
        return error(27, -1);
    }
    file.pos = end;
    file.eof = false;
    end as i64
}
pub(crate) extern "C" fn read(fd: i32, out: *mut u8, count: usize) -> isize {
    read_at(fd, out, count, None)
}
pub(crate) extern "C" fn pread(fd: i32, out: *mut u8, count: usize, offset: i64) -> isize {
    if offset < 0 {
        return error(INVALID, -1);
    }
    if fd == 0 {
        return error(29, -1);
    }
    read_at(fd, out, count, Some(offset as usize))
}
fn read_at(fd: i32, out: *mut u8, count: usize, offset: Option<usize>) -> isize {
    if count != 0 && out.is_null() {
        return error(14, -1);
    }
    if fd == 0 {
        return 0;
    }
    let mut files = fs();
    if let Some(ino) = files.files.get(&fd).filter(|v| v.pipe).map(|v| v.ino) {
        if offset.is_some() {
            return error(29, -1);
        }
        return pipe_io(files, fd, ino, out, count, false);
    }
    let Some(file) = files.files.get_mut(&fd).filter(|f| f.read) else {
        return error(BADFD, -1);
    };
    if file.directory {
        return error(21, -1);
    }
    if file.ino == RANDOM_INO {
        return super::entropy::getrandom(out, count, 0);
    }
    let data = file.data.lock().unwrap();
    let pos = offset.unwrap_or(file.pos);
    let n = data.len().saturating_sub(pos).min(count);
    if n > 0 {
        unsafe {
            ptr::copy(data.as_ptr().add(pos), out, n);
        }
    }
    if offset.is_none() {
        file.pos += n;
        file.eof |= n < count;
    }
    n as isize
}
pub(crate) extern "C" fn write(fd: i32, src: *const u8, count: usize) -> isize {
    write_at(fd, src, count, None)
}
pub(crate) extern "C" fn pwrite(fd: i32, src: *const u8, count: usize, offset: i64) -> isize {
    if offset < 0 {
        return error(INVALID, -1);
    }
    if matches!(fd, 1 | 2) {
        return error(29, -1);
    }
    write_at(fd, src, count, Some(offset as usize))
}
fn write_at(fd: i32, src: *const u8, count: usize, offset: Option<usize>) -> isize {
    if count != 0 && src.is_null() {
        return error(14, -1);
    }
    if count > MAX_DATA {
        return error(27, -1);
    }
    if matches!(fd, 1 | 2) {
        if count > 0 {
            super::output::log(unsafe { std::slice::from_raw_parts(src, count) });
        }
        return count as isize;
    }
    let mut files = fs();
    if let Some(ino) = files.files.get(&fd).filter(|v| v.pipe).map(|v| v.ino) {
        if offset.is_some() {
            return error(29, -1);
        }
        return pipe_io(files, fd, ino, src.cast_mut(), count, true);
    }
    let files = &mut *files;
    let Some(file) = files.files.get_mut(&fd).filter(|f| f.write) else {
        return error(BADFD, -1);
    };
    if count == 0 {
        return 0;
    }
    let mut data = file.data.lock().unwrap();
    let pos = if file.append {
        data.len()
    } else {
        offset.unwrap_or(file.pos)
    };
    if pos > MAX_DATA {
        return error(27, -1);
    }
    let end = pos + count;
    let added = end.saturating_sub(data.len());
    if files.bytes + added > MAX_DATA {
        return error(28, -1);
    }
    files.bytes += added;
    if added > 0 {
        data.resize(end, 0)
    }
    unsafe {
        ptr::copy(src, data.as_mut_ptr().add(pos), count);
    }
    if offset.is_none() {
        file.pos = end;
    }
    count as isize
}
// NDK 舊版 __sF[] 使用 152 位元組的 LP64 FILE。只允許以 stdio 函式存取串流。
#[repr(C, align(8))]
pub(crate) struct Standard([[u8; 152]; 3]);
pub(crate) static STANDARD: Standard = Standard([[0; 152]; 3]);
pub(crate) static STREAMS: OnceLock<[usize; 3]> = OnceLock::new();
pub(crate) fn streams() -> &'static [usize; 3] {
    STREAMS.get_or_init(|| std::array::from_fn(|i| STANDARD.0[i].as_ptr() as usize))
}
pub(super) fn fd(stream: usize) -> i32 {
    if let Some(index) = streams().iter().position(|&p| p == stream) {
        return index as i32;
    }
    if (0x10003..0x10003 + MAX_OPEN).contains(&stream) {
        return (stream - 0x10000) as i32;
    }
    -1
}
fn mode_flags(mode: *const c_char) -> Option<i32> {
    let mode = string(mode).ok()?;
    let update = mode.contains('+');
    let flags = match mode.as_bytes().first() {
        Some(b'r') => {
            if update {
                2
            } else {
                0
            }
        }
        Some(b'w') => 0x240 | if update { 2 } else { 1 },
        Some(b'a') => 0x440 | if update { 2 } else { 1 },
        _ => return None,
    } | if mode.contains('x') { 0x80 } else { 0 };
    Some(flags)
}
pub(crate) extern "C" fn fdopen(handle: i32, mode: *const c_char) -> usize {
    let Some(flags) = mode_flags(mode) else {
        return error(INVALID, 0);
    };
    let mut files = fs();
    let Some(file) = files.files.get_mut(&handle) else {
        return error(BADFD, 0);
    };
    if (!file.read && flags & 3 != 1) || (!file.write && flags & 3 != 0) {
        return error(INVALID, 0);
    }
    if flags & 0x400 != 0 {
        file.append = true;
    }
    0x10000 + handle as usize
}
pub(crate) extern "C" fn fileno(stream: usize) -> i32 {
    let handle = fd(stream);
    if (0..3).contains(&handle) || fs().files.contains_key(&handle) {
        handle
    } else {
        error(BADFD, -1)
    }
}
pub(crate) extern "C" fn fopen(path: *const c_char, mode: *const c_char) -> usize {
    let Some(flags) = mode_flags(mode) else {
        return error(INVALID, 0);
    };
    let handle = open(path, flags);
    if handle < 0 {
        0
    } else {
        0x10000 + handle as usize
    }
}
pub(crate) extern "C" fn fclose(stream: usize) -> i32 {
    close(fd(stream))
}
pub(crate) extern "C" fn fflush(stream: usize) -> i32 {
    let id = fd(stream);
    if stream == 0 || (0..3).contains(&id) || fs().files.contains_key(&id) {
        0
    } else {
        error(BADFD, -1)
    }
}
pub(crate) extern "C" fn feof(stream: usize) -> i32 {
    if fd(stream) == 0 {
        return 1;
    }
    fs().files
        .get(&fd(stream))
        .is_some_and(|file| file.eof)
        .into()
}
pub(crate) extern "C" fn fseek(stream: usize, offset: i64, kind: i32) -> i32 {
    if seek(fd(stream), offset, kind) < 0 {
        -1
    } else {
        0
    }
}
pub(crate) extern "C" fn ftell(stream: usize) -> i64 {
    fs().files
        .get(&fd(stream))
        .map(|file| file.pos as i64)
        .unwrap_or_else(|| error(BADFD, -1))
}
pub(crate) extern "C" fn rewind(stream: usize) {
    fseek(stream, 0, 0);
}
pub(crate) extern "C" fn fgetc(stream: usize) -> i32 {
    let mut b = 0u8;
    if read(fd(stream), &mut b, 1) == 1 {
        i32::from(b)
    } else {
        -1
    }
}
pub(crate) extern "C" fn fgets(dst: *mut c_char, size: i32, stream: usize) -> *mut c_char {
    if size < 1 || dst.is_null() {
        return error(INVALID, ptr::null_mut());
    }
    let handle = fd(stream);
    if handle == 0 {
        return ptr::null_mut();
    }
    let mut files = fs();
    let Some(file) = files.files.get_mut(&handle).filter(|f| f.read) else {
        return error(BADFD, ptr::null_mut());
    };
    let data = file.data.lock().unwrap();
    let bytes = data.get(file.pos..).unwrap_or_default();
    let limit = size as usize - 1;
    let available = &bytes[..bytes.len().min(limit)];
    let n = match available.iter().position(|&b| b == b'\n') {
        Some(i) => i + 1,
        None => {
            if available.len() < limit {
                file.eof = true;
                if available.is_empty() {
                    return ptr::null_mut();
                }
            }
            available.len()
        }
    };
    unsafe {
        ptr::copy(available.as_ptr(), dst.cast(), n);
        dst.add(n).write(0);
    }
    file.pos += n;
    dst
}

// NDK 的強化入口把緩衝區容量放在最後一個參數。越界時只終止隔離助手。
macro_rules! checked_io {
    ($checked:ident, $call:ident, $ty:ty) => {
        pub(crate) extern "C" fn $checked(fd: i32, p: $ty, n: usize, limit: usize) -> isize {
            if n > limit {
                super::fail();
            }
            $call(fd, p, n)
        }
    };
    ($checked:ident, $call:ident, $ty:ty, offset) => {
        pub(crate) extern "C" fn $checked(
            fd: i32,
            p: $ty,
            n: usize,
            pos: i64,
            limit: usize,
        ) -> isize {
            if n > limit {
                super::fail();
            }
            $call(fd, p, n, pos)
        }
    };
    ($checked:ident, $call:ident, $ty:ty, stream) => {
        pub(crate) extern "C" fn $checked(
            p: $ty,
            size: usize,
            count: usize,
            stream: usize,
            limit: usize,
        ) -> usize {
            if size.checked_mul(count).is_none_or(|n| n > limit) {
                super::fail();
            }
            $call(p, size, count, stream)
        }
    };
}
checked_io!(read_chk, read, *mut u8);
checked_io!(write_chk, write, *const u8);
checked_io!(pread_chk, pread, *mut u8, offset);
checked_io!(pwrite_chk, pwrite, *const u8, offset);
checked_io!(fread_chk, fread, *mut u8, stream);
checked_io!(fwrite_chk, fwrite, *const u8, stream);

pub(crate) extern "C" fn fwrite(src: *const u8, size: usize, count: usize, stream: usize) -> usize {
    if size == 0 || count == 0 {
        return 0;
    }
    let Some(total) = size.checked_mul(count) else {
        return error(75, 0);
    };
    write(fd(stream), src, total).max(0) as usize / size
}
pub(crate) extern "C" fn fread(dst: *mut u8, size: usize, count: usize, stream: usize) -> usize {
    if size == 0 || count == 0 {
        return 0;
    }
    let Some(total) = size.checked_mul(count) else {
        return error(75, 0);
    };
    read(fd(stream), dst, total).max(0) as usize / size
}
pub(crate) extern "C" fn fputc(c: i32, stream: usize) -> i32 {
    let ch = c as u8;
    if write(fd(stream), &ch, 1) == 1 {
        ch.into()
    } else {
        -1
    }
}
pub(crate) extern "C" fn fputs(s: *const c_char, stream: usize) -> i32 {
    if s.is_null() {
        return error(14, -1);
    }
    let n = unsafe { libc::strnlen(s, MAX_DATA + 1) };
    if write(fd(stream), s.cast(), n) < 0 {
        -1
    } else {
        0
    }
}

// 本工作階段目前僅開放一般檔案描述符。絕對路徑會忽略 dirfd，
// 相對路徑支援 AT_FDCWD。主機檔案描述符絕不參與查找。
fn at(dir: i32, path: *const c_char) -> Result<()> {
    if path.is_null() {
        return Err(14);
    }
    if dir == -100 || unsafe { *path } == b'/' as c_char {
        return Ok(());
    }
    if fs().files.contains_key(&dir) {
        Err(20)
    } else {
        Err(BADFD)
    }
}
pub(crate) extern "C" fn openat(dir: i32, path: *const c_char, flags: i32) -> i32 {
    if let Err(e) = at(dir, path) {
        return error(e, -1);
    }
    open(path, flags)
}
pub(crate) extern "C" fn open2(path: *const c_char, flags: i32) -> i32 {
    // O_CREAT 和 O_TMPFILE 需要額外的 mode。沒有 mode 的 fortify 入口不得接受。
    if flags & 0x40 != 0 || flags & 0x410000 == 0x410000 {
        super::fail()
    }
    open(path, flags)
}
pub(crate) extern "C" fn openat2(dir: i32, path: *const c_char, flags: i32) -> i32 {
    if flags & 0x40 != 0 || flags & 0x410000 == 0x410000 {
        super::fail()
    }
    openat(dir, path, flags)
}
pub(crate) extern "C" fn fstatat(dir: i32, path: *const c_char, out: *mut u8, flags: i32) -> i32 {
    if flags & !0x100 != 0 {
        return error(INVALID, -1);
    }
    if let Err(e) = at(dir, path) {
        return error(e, -1);
    }
    stat(path, out)
}
pub(crate) extern "C" fn access(path: *const c_char, mode: i32) -> i32 {
    if mode & !7 != 0 {
        return error(INVALID, -1);
    }
    let files = fs();
    int(files.path(path).and_then(|p| {
        let n = files.nodes.get(&p).ok_or(2)?;
        if mode & 2 != 0 && !n.writable || mode & 1 != 0 && n.data.is_some() {
            return Err(ACCESS);
        }
        Ok(0)
    }))
}
pub(crate) extern "C" fn ftruncate(fd: i32, len: i64) -> i32 {
    if len < 0 {
        return error(INVALID, -1);
    }
    let len = len as usize;
    if len > MAX_DATA {
        return error(27, -1);
    }
    let mut files = fs();
    let Some(f) = files.files.get(&fd) else {
        return error(BADFD, -1);
    };
    if !f.write || f.pipe {
        return error(INVALID, -1);
    }
    let bytes = f.data.clone();
    let mut data = bytes.lock().unwrap();
    let used = files.bytes.saturating_sub(data.len()) + len;
    if used > MAX_DATA {
        return error(28, -1);
    }
    data.resize(len, 0);
    files.bytes = used;
    0
}
pub(crate) extern "C" fn getcwd(dst: *mut c_char, capacity: usize) -> *mut c_char {
    let f = fs();
    let n = f.work.len() + 1;
    if capacity == 0 && !dst.is_null() {
        return error(INVALID, ptr::null_mut());
    }
    if capacity < n && capacity != 0 {
        return error(34, ptr::null_mut());
    }
    let dst = if dst.is_null() {
        unsafe { libc::malloc(capacity.max(n)).cast::<c_char>() }
    } else {
        dst
    };
    if dst.is_null() {
        return error(12, dst);
    }
    unsafe {
        ptr::copy_nonoverlapping(f.work.as_ptr(), dst.cast(), n - 1);
        *dst.add(n - 1) = 0;
    }
    dst
}
pub(crate) extern "C" fn fsync(fd: i32) -> i32 {
    // 記憶體檔案寫入後已同步可見。
    if fs().files.contains_key(&fd) {
        0
    } else {
        error(BADFD, -1)
    }
}
