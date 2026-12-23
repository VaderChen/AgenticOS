//! 受限原生助手內的 Android C 介面。只對應已知、呼叫慣例相符的符號。
//! 不能用 APK 的名稱在主機開檔、載入模組、取得主機程序符號或啟動主機程序。
use std::{
    cell::RefCell,
    ffi::{CStr, c_char, c_void},
};

#[cfg(target_pointer_width = "64")]
pub fn platform(name: &str) -> bool {
    // 只用名稱判斷來源，所有必需符號仍要通過下方的解析器。
    include_str!("../../../../assets/android-ndk-libraries.txt")
        .lines()
        .any(|n| n == name)
}
// 每個工作程序產生獨立的堆疊保護值。不要將主程式或 libc 的 guard 交給 APK。
static GUARD: std::sync::OnceLock<usize> = std::sync::OnceLock::new();
pub fn initialize() -> std::io::Result<()> {
    use std::io::Read;
    platform::available_cpus();
    data::zone();
    let mut bytes = [0u8; size_of::<usize>()];
    let mut source = std::fs::File::open("/dev/urandom")?;
    source.read_exact(&mut bytes)?;
    entropy::initialize(&mut source)?;
    #[cfg(target_pointer_width = "64")]
    jump::initialize();
    GUARD
        .set(usize::from_ne_bytes(bytes))
        .map_err(|_| std::io::Error::other("重複初始化堆疊保護值"))
}
type Hook = Option<unsafe extern "C" fn()>;
type ForkHooks = (Hook, Hook, Hook, *mut c_void);
// 沙箱不提供 fork，因此只維護每個共享庫的登記與釋放，不掛接主機 libc。
extern "C" fn at_fork(prepare: Hook, parent: Hook, child: Hook, dso: *mut c_void) -> i32 {
    HOOKS.with_borrow_mut(|slots| {
        if slots.len() >= 2048 {
            return libc::ENOMEM;
        }
        slots.push((prepare, parent, child, dso));
        0
    })
}

unsafe extern "C" fn memcpy_chk(
    dst: *mut c_void,
    src: *const c_void,
    n: usize,
    limit: usize,
) -> *mut c_void {
    if n > limit {
        fail()
    }
    unsafe { libc::memcpy(dst, src, n) }
}
unsafe extern "C" fn memmove_chk(
    dst: *mut c_void,
    src: *const c_void,
    n: usize,
    limit: usize,
) -> *mut c_void {
    if n > limit {
        fail()
    }
    unsafe { libc::memmove(dst, src, n) }
}
unsafe extern "C" fn memset_chk(
    dst: *mut c_void,
    value: i32,
    n: usize,
    limit: usize,
) -> *mut c_void {
    if n > limit {
        fail()
    }
    unsafe { libc::memset(dst, value, n) }
}
unsafe extern "C" fn strlen_chk(s: *const c_char, limit: usize) -> usize {
    let n = unsafe { libc::strnlen(s, limit) };
    if n == limit {
        fail()
    }
    n
}
unsafe extern "C" fn gnu_strerror(code: i32, buf: *mut c_char, n: usize) -> *mut c_char {
    unsafe {
        if platform::error_r(code, buf, n) == 0 {
            buf
        } else {
            platform::error_string(code)
        }
    }
}

extern "C" fn aligned_alloc(alignment: usize, n: usize) -> *mut c_void {
    if !alignment.is_power_of_two() || !n.is_multiple_of(alignment) {
        unsafe {
            *platform::errno() = libc::EINVAL;
        }
        return std::ptr::null_mut();
    }
    memalign(alignment, n)
}
extern "C" fn memalign(alignment: usize, n: usize) -> *mut c_void {
    let mut p = std::ptr::null_mut();
    let Some(align) = alignment
        .max(size_of::<usize>())
        .checked_next_power_of_two()
    else {
        unsafe {
            *platform::errno() = libc::EINVAL;
        }
        return p;
    };
    let error = unsafe { heap::aligned(&mut p, align, n) };
    if error != 0 {
        unsafe {
            *platform::errno() = error;
        }
        return std::ptr::null_mut();
    }
    p
}
// Android wchar_t 固定為 32 位元，搜尋回傳原輸入內的指標。
unsafe extern "C" fn wide_len(text: *const u32) -> usize {
    let mut len = 0;
    while unsafe { *text.add(len) } != 0 {
        len += 1;
    }
    len
}
unsafe extern "C" fn wide_find(text: *const u32, word: u32, n: usize) -> *mut u32 {
    for index in 0..n {
        let p = unsafe { text.add(index) };
        if unsafe { *p } == word {
            return p.cast_mut();
        }
    }
    std::ptr::null_mut()
}
#[repr(C)]
struct Division {
    quot: libc::c_long,
    rem: libc::c_long,
}
extern "C" fn long_div(a: libc::c_long, b: libc::c_long) -> Division {
    if b == 0 {
        fail();
    }
    Division {
        quot: a.wrapping_div(b),
        rem: a.wrapping_rem(b),
    }
}
#[cfg(target_pointer_width = "64")]
extern "C" fn difftime(end: i64, start: i64) -> f64 {
    (end as i128 - start as i128) as f64
}

type Finalizer = unsafe extern "C" fn(*mut c_void);
type Entry = (Finalizer, *mut c_void, *mut c_void);
thread_local! {
    static HOOKS:RefCell<Vec<ForkHooks>>=const{RefCell::new(Vec::new())};
    static FINI:RefCell<Vec<Entry>>=const{RefCell::new(Vec::new())};
}

extern "C" fn at_exit(f: Finalizer, data: *mut c_void, dso: *mut c_void) -> i32 {
    FINI.with_borrow_mut(|entries| {
        if entries.len() >= 2048 {
            return -1;
        }
        entries.push((f, data, dso));
        0
    })
}
extern "C" fn finalize(dso: *mut c_void) {
    HOOKS.with_borrow_mut(|slots| slots.retain(|slot| !dso.is_null() && slot.3 != dso));
    while let Some((f, arg, _)) = FINI.with_borrow_mut(|entries| {
        entries
            .iter()
            .rposition(|entry| dso.is_null() || entry.2 == dso)
            .map(|i| entries.remove(i))
    }) {
        unsafe {
            f(arg);
        }
    }
}
extern "C" fn fail() -> ! {
    unsafe { libc::_exit(125) }
}
// 工作階段沒有啟動 Android 系統追蹤服務，與 android.os.Trace 的狀態一致。
// 追蹤關閉時不讀取名稱，也不將事件送到主機。
extern "C" fn trace_enabled() -> bool {
    false
}
extern "C" fn trace_begin(_section: *const c_char) {}
extern "C" fn trace_end() {}
extern "C" fn trace_async(_section: *const c_char, _cookie: i32) {}
extern "C" fn trace_counter(_name: *const c_char, _value: i64) {}
extern "C" fn api_level() -> i32 {
    28
}
pub(crate) mod assets;
mod data;
mod entropy;
#[cfg(target_pointer_width = "64")]
pub(crate) mod files;
#[cfg(target_pointer_width = "64")]
pub(crate) mod format;
mod fortify;
#[cfg(target_pointer_width = "64")]
mod futex;
pub(crate) mod heap;
#[cfg(target_pointer_width = "64")]
mod jump;
#[cfg(target_pointer_width = "64")]
pub(crate) mod linker;
mod locale;
mod locks;
#[cfg(target_pointer_width = "64")]
mod mapping;
mod multibyte;
pub(crate) mod output;
mod platform;
#[cfg(target_pointer_width = "64")]
mod process;
mod semaphore;
mod signals;
pub(crate) mod threads;
// 從系統的靜態連結集合取出 C 數學函式，Android 32 位元使用 softfp 呼叫慣例。
macro_rules! math {
    ($($func:ident($($param:ident:$ty:ty),*)->$out:ty);+ $(;)?)=>{
        #[link(name="m")]
        unsafe extern "C" { $(fn $func($($param:$ty),*)->$out;)+ }
        const MATH:&[&str]=&[$(stringify!($func),)+];
        fn math_symbol(name:&str)->Option<*const ()>{
            Some(match name { $(stringify!($func)=>$func as *const (),)+ _=>return None })
        }
    }
}
math! {
    sin(a:f64)->f64; cos(a:f64)->f64; tan(a:f64)->f64; sqrt(a:f64)->f64;
    asin(a:f64)->f64; acos(a:f64)->f64; atan(a:f64)->f64; atan2(a:f64,b:f64)->f64;
    ceil(a:f64)->f64; floor(a:f64)->f64; round(a:f64)->f64; pow(a:f64,b:f64)->f64;
    log(a:f64)->f64; log2(a:f64)->f64; exp(a:f64)->f64; fmod(a:f64,b:f64)->f64;
    sinf(a:f32)->f32; cosf(a:f32)->f32; tanf(a:f32)->f32; sqrtf(a:f32)->f32;
    asinf(a:f32)->f32; acosf(a:f32)->f32; atanf(a:f32)->f32; atan2f(a:f32,b:f32)->f32;
    ceilf(a:f32)->f32; floorf(a:f32)->f32; roundf(a:f32)->f32; powf(a:f32,b:f32)->f32;
    logf(a:f32)->f32; log2f(a:f32)->f32; expf(a:f32)->f32; fmodf(a:f32,b:f32)->f32;
    acosh(a:f64)->f64; asinh(a:f64)->f64; atanh(a:f64)->f64;
    cbrt(a:f64)->f64; cosh(a:f64)->f64; sinh(a:f64)->f64;
    tanh(a:f64)->f64; erf(a:f64)->f64; erfc(a:f64)->f64;
    exp2(a:f64)->f64; expm1(a:f64)->f64; log10(a:f64)->f64;
    log1p(a:f64)->f64; logb(a:f64)->f64; nearbyint(a:f64)->f64;
    rint(a:f64)->f64; trunc(a:f64)->f64; fabs(a:f64)->f64;
    fmax(a:f64,b:f64)->f64; fmin(a:f64,b:f64)->f64; hypot(a:f64,b:f64)->f64;
    nextafter(a:f64,b:f64)->f64; remainder(a:f64,b:f64)->f64; copysign(a:f64,b:f64)->f64;
    fdim(a:f64,b:f64)->f64;
    fma(a:f64,b:f64,c:f64)->f64;
    frexp(a:f64,ex:*mut i32)->f64;
    ldexp(a:f64,ex:i32)->f64; scalbn(a:f64,ex:i32)->f64;
    ilogb(a:f64)->i32;
    llrint(a:f64)->i64; llround(a:f64)->i64;
    lrint(a:f64)->libc::c_long; lround(a:f64)->libc::c_long;
    modf(a:f64,p:*mut f64)->f64;
    nan(tag:*const c_char)->f64;
    acoshf(a:f32)->f32; asinhf(a:f32)->f32; atanhf(a:f32)->f32;
    cbrtf(a:f32)->f32; coshf(a:f32)->f32; sinhf(a:f32)->f32;
    tanhf(a:f32)->f32; erff(a:f32)->f32; erfcf(a:f32)->f32;
    exp2f(a:f32)->f32; expm1f(a:f32)->f32; log10f(a:f32)->f32;
    log1pf(a:f32)->f32; logbf(a:f32)->f32; nearbyintf(a:f32)->f32;
    rintf(a:f32)->f32; truncf(a:f32)->f32; fabsf(a:f32)->f32;
    fmaxf(a:f32,b:f32)->f32; fminf(a:f32,b:f32)->f32; hypotf(a:f32,b:f32)->f32;
    nextafterf(a:f32,b:f32)->f32; remainderf(a:f32,b:f32)->f32; copysignf(a:f32,b:f32)->f32;
    fdimf(a:f32,b:f32)->f32;
    fmaf(a:f32,b:f32,c:f32)->f32;
    frexpf(a:f32,ex:*mut i32)->f32;
    ldexpf(a:f32,ex:i32)->f32; scalbnf(a:f32,ex:i32)->f32;
    ilogbf(a:f32)->i32;
    llrintf(a:f32)->i64; llroundf(a:f32)->i64;
    lrintf(a:f32)->libc::c_long; lroundf(a:f32)->libc::c_long;
    modff(a:f32,p:*mut f32)->f32;
    nanf(tag:*const c_char)->f32;
}
// Bionic 以兩個輸出指標回傳三角函式值。不同主機對此擴充函式的命名不同。
unsafe extern "C" fn sincos(a: f64, s: *mut f64, c: *mut f64) {
    let (sin, cos) = a.sin_cos();
    unsafe {
        s.write(sin);
        c.write(cos);
    }
}
unsafe extern "C" fn sincosf(a: f32, s: *mut f32, c: *mut f32) {
    let (sin, cos) = a.sin_cos();
    unsafe {
        s.write(sin);
        c.write(cos);
    }
}
// 以相同清單生成解析器與分析端的能力表，防止報表和實作脫節。
macro_rules! exports {
    ($($(#[$meta:meta])* $name:literal => $value:expr),+ $(,)?)=>{
        pub fn names()->impl Iterator<Item=&'static str>{
            [$($(#[$meta])* $name,)+].into_iter().chain(MATH.iter().copied()).chain(data::NAMES.iter().copied())
        }
        pub fn symbol(name:&str)->Option<*const ()>{
            match name{
                $($(#[$meta])* $name=>Some($value as *const ()),)+
                _=>math_symbol(name).or_else(||data::media(name))
            }
        }
    }
}
unsafe extern "C" {
    fn get_crc_table() -> *const u32;
}
exports! {
    #[cfg(target_pointer_width="64")] "setjmp"=>jump::save,
    #[cfg(target_pointer_width="64")] "_setjmp"=>jump::save,
    #[cfg(target_pointer_width="64")] "sigsetjmp"=>jump::save,
    #[cfg(target_pointer_width="64")] "longjmp"=>jump::restore,
    #[cfg(target_pointer_width="64")] "_longjmp"=>jump::restore,
    #[cfg(target_pointer_width="64")] "siglongjmp"=>jump::restore,
    "timezone"=>std::ptr::addr_of!(data::zone().west),
    "daylight"=>std::ptr::addr_of!(data::zone().daylight),
    "tzname"=>data::zone().names.as_ptr(),
    "environ"=>data::environment(),
    "getenv"=>data::getenv,
    "in6addr_any"=>std::ptr::addr_of!(data::ANY),
    "in6addr_loopback"=>std::ptr::addr_of!(data::LOOPBACK),
    "sincos"=>sincos,
    "sincosf"=>sincosf,
    // 僅開放記憶體內的 zlib 操作。不將 gzopen 等路徑交給主機。
    "get_crc_table"=>get_crc_table,
    "adler32"=>libz_sys::adler32,
    "crc32"=>libz_sys::crc32,
    "zlibVersion"=>libz_sys::zlibVersion,
    "zlibCompileFlags"=>libz_sys::zlibCompileFlags,
    "compress"=>libz_sys::compress,
    "compress2"=>libz_sys::compress2,
    "compressBound"=>libz_sys::compressBound,
    "uncompress"=>libz_sys::uncompress,
    "deflate"=>libz_sys::deflate,
    "deflateInit_"=>libz_sys::deflateInit_,
    "deflateInit2_"=>libz_sys::deflateInit2_,
    "deflateEnd"=>libz_sys::deflateEnd,
    "deflateReset"=>libz_sys::deflateReset,
    "deflateSetDictionary"=>libz_sys::deflateSetDictionary,
    "deflateBound"=>libz_sys::deflateBound,
    "deflateParams"=>libz_sys::deflateParams,
    "inflate"=>libz_sys::inflate,
    "inflateInit_"=>libz_sys::inflateInit_,
    "inflateInit2_"=>libz_sys::inflateInit2_,
    "inflateEnd"=>libz_sys::inflateEnd,
    "inflateReset"=>libz_sys::inflateReset,
    "inflateReset2"=>libz_sys::inflateReset2,
    "inflateSetDictionary"=>libz_sys::inflateSetDictionary,
    "inflateSync"=>libz_sys::inflateSync,
    "ATrace_isEnabled"=>trace_enabled,
    "ATrace_beginSection"=>trace_begin,
    "ATrace_endSection"=>trace_end,
    "ATrace_beginAsyncSection"=>trace_async,
    "ATrace_endAsyncSection"=>trace_async,
    "ATrace_setCounter"=>trace_counter,
    "AAssetManager_fromJava"=>assets::from_java,
    "AAssetManager_open"=>assets::open,
    "AAssetManager_openDir"=>assets::open_dir,
    "AAssetDir_getNextFileName"=>assets::next,
    "AAssetDir_rewind"=>assets::rewind,
    "AAssetDir_close"=>assets::close,
    "AAsset_close"=>assets::close,
    "AAsset_getBuffer"=>assets::buffer,
    "AAsset_isAllocated"=>assets::is_allocated,
    "AAsset_getLength"=>assets::length,
    "AAsset_getLength64"=>assets::length64,
    "AAsset_getRemainingLength"=>assets::remaining,
    "AAsset_getRemainingLength64"=>assets::remaining64,
    "AAsset_read"=>assets::read,
    "AAsset_seek"=>assets::seek,
    "AAsset_seek64"=>assets::seek64,
    #[cfg(target_pointer_width="64")] "AAsset_openFileDescriptor"=>assets::descriptor,
    #[cfg(target_pointer_width="64")] "AAsset_openFileDescriptor64"=>assets::descriptor,
    #[cfg(target_pointer_width="64")] "dlopen"=>linker::open,
    #[cfg(target_pointer_width="64")] "dlclose"=>linker::close,
    #[cfg(target_pointer_width="64")] "dlerror"=>linker::error,
    #[cfg(target_pointer_width="64")] "dlsym"=>linker::symbol,
    #[cfg(target_pointer_width="64")] "dl_iterate_phdr"=>linker::iterate,
    #[cfg(target_pointer_width="64")] "opendir"=>files::opendir,
    #[cfg(target_pointer_width="64")] "readdir"=>files::readdir,
    #[cfg(target_pointer_width="64")] "closedir"=>files::closedir,
    #[cfg(target_pointer_width="64")] "mkdtemp"=>files::mkdtemp,
    #[cfg(target_pointer_width="64")] "mkstemp"=>files::mkstemp,
    #[cfg(target_pointer_width="64")] "mkstemp64"=>files::mkstemp,
    #[cfg(target_pointer_width="64")] "mkstemps"=>files::mkstemps,
    #[cfg(target_pointer_width="64")] "mkstemps64"=>files::mkstemps,
    #[cfg(target_pointer_width="64")] "mkostemp"=>files::mkostemp,
    #[cfg(target_pointer_width="64")] "mkostemp64"=>files::mkostemp,
    #[cfg(target_pointer_width="64")] "mkostemps"=>files::mkostemps,
    #[cfg(target_pointer_width="64")] "mkostemps64"=>files::mkostemps,
    #[cfg(target_pointer_width="64")] "mkdir"=>files::mkdir,
    #[cfg(target_pointer_width="64")] "unlink"=>files::unlink,
    #[cfg(target_pointer_width="64")] "remove"=>files::remove,
    #[cfg(target_pointer_width="64")] "rmdir"=>files::rmdir,
    #[cfg(target_pointer_width="64")] "stat"=>files::stat,
    #[cfg(target_pointer_width="64")] "fstat"=>files::fstat,
    #[cfg(target_pointer_width="64")] "open"=>files::open,
    #[cfg(target_pointer_width="64")] "close"=>files::close,
    #[cfg(target_pointer_width="64")] "pipe"=>files::pipe,
    #[cfg(target_pointer_width="64")] "pipe2"=>files::pipe2,
    #[cfg(target_pointer_width="64")] "fcntl"=>files::fcntl,
    #[cfg(target_pointer_width="64")] "fcntl64"=>files::fcntl,
    #[cfg(target_pointer_width="64")] "pread"=>files::pread,
    #[cfg(target_pointer_width="64")] "pwrite"=>files::pwrite,
    #[cfg(target_pointer_width="64")] "fdopen"=>files::fdopen,
    #[cfg(target_pointer_width="64")] "fileno"=>files::fileno,
    #[cfg(target_pointer_width="64")] "rewind"=>files::rewind,
    #[cfg(target_pointer_width="64")] "fgetc"=>files::fgetc,
    #[cfg(target_pointer_width="64")] "fgets"=>files::fgets,
    #[cfg(target_pointer_width="64")] "pread64"=>files::pread,
    #[cfg(target_pointer_width="64")] "pwrite64"=>files::pwrite,
    #[cfg(target_pointer_width="64")] "__pread_chk"=>files::pread_chk,
    #[cfg(target_pointer_width="64")] "__pread64_chk"=>files::pread_chk,
    #[cfg(target_pointer_width="64")] "__pwrite_chk"=>files::pwrite_chk,
    #[cfg(target_pointer_width="64")] "__pwrite64_chk"=>files::pwrite_chk,
    #[cfg(target_pointer_width="64")] "__read_chk"=>files::read_chk,
    #[cfg(target_pointer_width="64")] "__write_chk"=>files::write_chk,
    #[cfg(target_pointer_width="64")] "__fread_chk"=>files::fread_chk,
    #[cfg(target_pointer_width="64")] "__fwrite_chk"=>files::fwrite_chk,
    #[cfg(target_pointer_width="64")] "lstat"=>files::stat,
    #[cfg(target_pointer_width="64")] "lstat64"=>files::stat,
    #[cfg(target_pointer_width="64")] "fseeko"=>files::fseek,
    #[cfg(target_pointer_width="64")] "fseeko64"=>files::fseek,
    #[cfg(target_pointer_width="64")] "ftello"=>files::ftell,
    #[cfg(target_pointer_width="64")] "ftello64"=>files::ftell,
    #[cfg(target_pointer_width="64")] "getc"=>files::fgetc,
    #[cfg(target_pointer_width="64")] "read"=>files::read,
    #[cfg(target_pointer_width="64")] "write"=>files::write,
    #[cfg(target_pointer_width="64")] "fopen"=>files::fopen,
    #[cfg(target_pointer_width="64")] "fread"=>files::fread,
    #[cfg(target_pointer_width="64")] "fwrite"=>files::fwrite,
    #[cfg(target_pointer_width="64")] "fclose"=>files::fclose,
    #[cfg(target_pointer_width="64")] "fputc"=>files::fputc,
    #[cfg(target_pointer_width="64")] "fputs"=>files::fputs,
    #[cfg(target_pointer_width="64")] "fseek"=>files::fseek,
    #[cfg(target_pointer_width="64")] "ftell"=>files::ftell,
    #[cfg(target_pointer_width="64")] "fflush"=>files::fflush,
    #[cfg(target_pointer_width="64")] "feof"=>files::feof,
    #[cfg(target_pointer_width="64")] "fopen64"=>files::fopen,
    #[cfg(target_pointer_width="64")] "open64"=>files::open,
    #[cfg(target_pointer_width="64")] "stat64"=>files::stat,
    #[cfg(target_pointer_width="64")] "fstat64"=>files::fstat,
    #[cfg(target_pointer_width="64")] "readdir64"=>files::readdir,
    #[cfg(target_pointer_width="64")] "lseek"=>files::seek,
    #[cfg(target_pointer_width="64")] "lseek64"=>files::seek,
    #[cfg(target_pointer_width="64")] "getauxval"=>process::auxv,
    #[cfg(target_pointer_width="64")] "syscall"=>process::syscall,
    #[cfg(target_pointer_width="64")] "__sF"=>std::ptr::addr_of!(files::STANDARD),
    #[cfg(target_pointer_width="64")] "stdin"=>&files::streams()[0] as *const usize,
    #[cfg(target_pointer_width="64")] "stdout"=>&files::streams()[1] as *const usize,
    #[cfg(target_pointer_width="64")] "stderr"=>&files::streams()[2] as *const usize,
    "android_set_abort_message"=>output::abort_message,
    "openlog"=>output::openlog,
    "closelog"=>output::closelog,
    #[cfg(target_pointer_width="64")] "fprintf"=>format::fprintf,
    #[cfg(target_pointer_width="64")] "snprintf"=>format::snprintf,
    #[cfg(target_pointer_width="64")] "syslog"=>format::syslog,
    #[cfg(target_pointer_width="64")] "vasprintf"=>format::vasprintf,
    #[cfg(target_pointer_width="64")] "vfprintf"=>format::vfprintf,
    #[cfg(target_pointer_width="64")] "vsnprintf"=>format::vsnprintf,
    #[cfg(target_pointer_width="64")] "asprintf"=>format::asprintf,
    #[cfg(target_pointer_width="64")] "printf"=>format::printf,
    #[cfg(target_pointer_width="64")] "__android_log_print"=>format::android_print,
    #[cfg(target_pointer_width="64")] "__android_log_write"=>format::android_write,
    #[cfg(target_pointer_width="64")] "__snprintf_chk"=>format::snprintf_chk,
    "__stack_chk_guard"=>GUARD.get()? as *const usize,
    "__register_atfork"=>at_fork,
    "__memcpy_chk"=>memcpy_chk,
    "__memmove_chk"=>memmove_chk,
    "__memset_chk"=>memset_chk,
    "__strlen_chk"=>strlen_chk,
    "__stpcpy_chk"=>fortify::stpcpy,
    "__strcpy_chk"=>fortify::strcpy,
    "__strncpy_chk"=>fortify::strncpy,
    "__strncpy_chk2"=>fortify::strncpy2,
    "__strchr_chk"=>fortify::strchr,
    "__FD_SET_chk"=>fortify::set,
    "__FD_CLR_chk"=>fortify::clear,
    "__FD_ISSET_chk"=>fortify::is_set,
    #[cfg(target_pointer_width="64")] "__android_log_vprint"=>format::android_vprint,
    #[cfg(target_pointer_width="64")] "__vsnprintf_chk"=>format::vsnprintf_chk,
    "__gnu_strerror_r"=>gnu_strerror,
    "strcasecmp"=>libc::strcasecmp,
    "qsort"=>libc::qsort,
    "bsearch"=>libc::bsearch,
    "aligned_alloc"=>aligned_alloc,
    "memalign"=>memalign,
    "wcslen"=>wide_len,
    "wmemchr"=>wide_find,
    "ldiv"=>long_div,
    #[cfg(target_pointer_width="64")] "difftime"=>difftime,
    "strcpy"=>libc::strcpy,
    "strncpy"=>libc::strncpy,
    "strcat"=>libc::strcat,
    "strncat"=>libc::strncat,
    "strspn"=>libc::strspn,
    "strcspn"=>libc::strcspn,
    "strpbrk"=>libc::strpbrk,
    "strndup"=>libc::strndup,
    "strtoll"=>libc::strtoll,
    "strtoull"=>libc::strtoull,
    "atol"=>libc::atol,
    "atoll"=>libc::atoll,
    "atof"=>libc::atof,
    "strtof"=>libc::strtof,
    "strtod"=>libc::strtod,
    "malloc"=>heap::malloc,
    "calloc"=>heap::calloc,
    "realloc"=>heap::realloc,
    "free"=>heap::free,
    "memcpy"=>libc::memcpy,
    "memmove"=>libc::memmove,
    "memcmp"=>libc::memcmp,
    "memset"=>libc::memset,
    "memchr"=>libc::memchr,
    "strlen"=>libc::strlen,
    "strnlen"=>libc::strnlen,
    "strcmp"=>libc::strcmp,
    "strncmp"=>libc::strncmp,
    "strchr"=>libc::strchr,
    "strrchr"=>libc::strrchr,
    "strstr"=>libc::strstr,
    "strdup"=>libc::strdup,
    "strtol"=>libc::strtol,
    "strtoul"=>libc::strtoul,
    "atoi"=>libc::atoi,
    "abs"=>libc::abs,
    "__cxa_atexit"=>at_exit,
    "__cxa_finalize"=>finalize,
    "__system_property_get"=>platform::property_get,
    "__system_property_find"=>platform::property_find,
    "__system_property_read"=>platform::property_read,
    "__system_property_read_callback"=>platform::property_callback,
    "__system_property_foreach"=>platform::property_foreach,
    "sem_init"=>semaphore::init,
    "sem_destroy"=>semaphore::destroy,
    "sem_post"=>semaphore::post,
    "sem_getvalue"=>semaphore::value,
    "sem_wait"=>semaphore::wait,
    "sem_trywait"=>semaphore::trywait,
    "sem_timedwait"=>semaphore::timedwait,
    "sem_timedwait_monotonic_np"=>semaphore::monotonic,
    "sem_clockwait"=>semaphore::clockwait,
    "pthread_once"=>threads::once,
    "pthread_key_create"=>threads::key_create,
    "pthread_key_delete"=>threads::key_delete,
    "pthread_getspecific"=>threads::getspecific,
    "pthread_setspecific"=>threads::setspecific,
    #[cfg(target_pointer_width="64")] "pthread_attr_init"=>threads::pool::init,
    #[cfg(target_pointer_width="64")] "pthread_attr_destroy"=>threads::pool::destroy,
    #[cfg(target_pointer_width="64")] "pthread_attr_setdetachstate"=>threads::pool::setdetachstate,
    #[cfg(target_pointer_width="64")] "pthread_attr_getdetachstate"=>threads::pool::getdetachstate,
    #[cfg(target_pointer_width="64")] "pthread_attr_setinheritsched"=>threads::pool::setinheritsched,
    #[cfg(target_pointer_width="64")] "pthread_attr_getinheritsched"=>threads::pool::getinheritsched,
    #[cfg(target_pointer_width="64")] "pthread_attr_setscope"=>threads::pool::setscope,
    #[cfg(target_pointer_width="64")] "pthread_attr_getscope"=>threads::pool::getscope,
    #[cfg(target_pointer_width="64")] "pthread_attr_setschedparam"=>threads::pool::setschedparam,
    #[cfg(target_pointer_width="64")] "pthread_attr_getschedparam"=>threads::pool::getschedparam,
    #[cfg(target_pointer_width="64")] "pthread_attr_getstack"=>threads::pool::getstack,
    #[cfg(target_pointer_width="64")] "pthread_attr_setstacksize"=>threads::pool::setstacksize,
    #[cfg(target_pointer_width="64")] "pthread_attr_getstacksize"=>threads::pool::getstacksize,
    #[cfg(target_pointer_width="64")] "pthread_attr_setguardsize"=>threads::pool::setguardsize,
    #[cfg(target_pointer_width="64")] "pthread_attr_getguardsize"=>threads::pool::getguardsize,
    #[cfg(target_pointer_width="64")] "pthread_attr_setschedpolicy"=>threads::pool::setschedpolicy,
    #[cfg(target_pointer_width="64")] "pthread_attr_getschedpolicy"=>threads::pool::getschedpolicy,
    #[cfg(target_pointer_width="64")] "__pthread_cleanup_push"=>threads::pool::cleanup_push,
    #[cfg(target_pointer_width="64")] "__pthread_cleanup_pop"=>threads::pool::cleanup_pop,
    #[cfg(target_pointer_width="64")] "pthread_getschedparam"=>threads::pool::sched_get,
    #[cfg(target_pointer_width="64")] "pthread_setschedparam"=>threads::pool::sched_set,
    #[cfg(target_pointer_width="64")] "pthread_kill"=>threads::pool::probe,
    "pthread_self"=>threads::current,
    "pthread_equal"=>threads::equal,
    #[cfg(target_pointer_width="64")] "pthread_create"=>threads::pool::create,
    #[cfg(target_pointer_width="64")] "pthread_join"=>threads::pool::join,
    #[cfg(target_pointer_width="64")] "pthread_detach"=>threads::pool::detach,
    "pthread_mutexattr_init"=>locks::attr_reset,
    "pthread_mutexattr_destroy"=>locks::attr_reset,
    "pthread_mutexattr_settype"=>locks::attr_type,
    "pthread_condattr_init"=>locks::attr_reset,
    "pthread_condattr_destroy"=>locks::attr_reset,
    "pthread_condattr_setclock"=>locks::attr_clock,
    "pthread_mutex_init"=>locks::mutex_init,
    "pthread_mutex_destroy"=>locks::mutex_destroy,
    "pthread_mutex_lock"=>locks::lock,
    "pthread_mutex_trylock"=>locks::trylock,
    "pthread_mutex_unlock"=>locks::unlock,
    "pthread_cond_init"=>locks::cond_init,
    "pthread_cond_destroy"=>locks::cond_destroy,
    "pthread_cond_signal"=>locks::signal,
    "pthread_cond_broadcast"=>locks::broadcast,
    "pthread_cond_wait"=>locks::wait,
    "pthread_cond_timedwait"=>locks::timedwait,
    "pthread_rwlock_init"=>locks::rw_init,
    "pthread_rwlock_destroy"=>locks::rw_destroy,
    "pthread_rwlock_rdlock"=>locks::rdlock,
    "pthread_rwlock_wrlock"=>locks::wrlock,
    "pthread_rwlock_tryrdlock"=>locks::tryrdlock,
    "pthread_rwlock_trywrlock"=>locks::trywrlock,
    "pthread_rwlock_unlock"=>locks::rw_unlock,
    "__errno"=>platform::errno,
    #[cfg(target_pointer_width="64")] "perror"=>output::perror,
    "strerror"=>platform::error_string,
    "strerror_r"=>platform::error_r,
    "getrandom"=>entropy::getrandom,
    "getentropy"=>entropy::getentropy,
    "getpagesize"=>platform::pagesize,
    "posix_memalign"=>heap::aligned,
    "sigemptyset"=>signals::empty,
    "sigfillset"=>signals::fill,
    "sigaction"=>signals::action,
    "sigaltstack"=>signals::altstack,
    "clock_gettime"=>platform::clock,
    "nanosleep"=>platform::nanosleep,
    "usleep"=>platform::usleep,
    "getpid"=>libc::getpid,
    #[cfg(target_pointer_width="64")] "prctl"=>process::prctl,
    #[cfg(target_pointer_width="64")] "pthread_setname_np"=>process::pthread_setname_np,
    #[cfg(target_pointer_width="64")] "pthread_getname_np"=>process::pthread_getname_np,
    #[cfg(target_pointer_width="64")] "mmap"=>mapping::mmap,
    #[cfg(target_pointer_width="64")] "mmap64"=>mapping::mmap,
    #[cfg(target_pointer_width="64")] "mprotect"=>mapping::mprotect,
    #[cfg(target_pointer_width="64")] "munmap"=>mapping::munmap,
    #[cfg(target_pointer_width="64")] "madvise"=>mapping::madvise,
    #[cfg(target_pointer_width="64")] "__open_2"=>files::open2,
    #[cfg(target_pointer_width="64")] "__openat_2"=>files::openat2,
    #[cfg(target_pointer_width="64")] "openat"=>files::openat,
    #[cfg(target_pointer_width="64")] "openat64"=>files::openat,
    #[cfg(target_pointer_width="64")] "fstatat"=>files::fstatat,
    #[cfg(target_pointer_width="64")] "fstatat64"=>files::fstatat,
    #[cfg(target_pointer_width="64")] "access"=>files::access,
    #[cfg(target_pointer_width="64")] "ftruncate"=>files::ftruncate,
    #[cfg(target_pointer_width="64")] "ftruncate64"=>files::ftruncate,
    #[cfg(target_pointer_width="64")] "getcwd"=>files::getcwd,
    #[cfg(target_pointer_width="64")] "fsync"=>files::fsync,
    "mbtowc"=>multibyte::mbtowc,
    "mbrtowc"=>multibyte::mbrtowc,
    "mbsinit"=>multibyte::mbsinit,
    "mbrlen"=>multibyte::mbrlen,
    "wcrtomb"=>multibyte::wcrtomb,
    "sysconf"=>platform::sysconf,
    "getuid"=>platform::uid,
    "geteuid"=>platform::uid,
    "gettid"=>platform::gettid,
    "time"=>platform::time,
    "gettimeofday"=>platform::gettimeofday,
    "newlocale"=>locale::newlocale,
    "uselocale"=>locale::uselocale,
    "setlocale"=>locale::setlocale,
    "freelocale"=>locale::freelocale,
    "duplocale"=>locale::duplocale,
    "localeconv"=>locale::localeconv,
    "__ctype_get_mb_cur_max"=>locale::mb_max,
    "strtod_l"=>locale::strtod_l,
    "strtoll_l"=>locale::strtoll_l,
    "strtoull_l"=>locale::strtoull_l,
    "android_get_device_api_level"=>api_level,
    "__stack_chk_fail"=>fail,
    "abort"=>output::failure,
}
