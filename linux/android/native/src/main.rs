//! 原生 JNI 子程序，一個函式庫一個程序。32 與 64 位元共用同一份通訊協定。
//! JNI 介面與原生方法入口位於助手內，沒有主機指標跨越程序。
#[cfg(not(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64"))))]
fn main() {
    std::process::exit(77)
}

#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
fn main() {
    if std::env::args().nth(1).as_deref() == Some("--symbols") {
        for name in bionic::names() {
            println!("{name}");
        }
        return;
    }
    if let Err(e) = worker::run() {
        eprintln!("{e}");
        std::process::exit(1)
    }
}

#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
mod bionic;
#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
mod bridge;
#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
#[cfg(target_pointer_width = "64")]
mod image;
#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
#[cfg(target_pointer_width = "64")]
mod packed;
#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
#[cfg(target_pointer_width = "64")]
mod tls;
#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
mod wire;
#[cfg(any(target_os = "linux", all(target_os = "macos", target_arch = "aarch64")))]
mod worker {
    use std::io::{self, Read, Write};

    #[cfg(target_os = "macos")]
    fn restrict() -> io::Result<()> {
        unsafe extern "C" {
            fn sandbox_init(
                profile: *const libc::c_char,
                flags: u64,
                error: *mut *mut libc::c_char,
            ) -> libc::c_int;
        }
        // Darwin 僅供 ARM64 開發驗證。若本機無法套用限制則拒絕原生執行。
        unsafe {
            for (kind, limit) in [(libc::RLIMIT_CORE, 0), (libc::RLIMIT_CPU, 8)] {
                if libc::setrlimit(
                    kind,
                    &libc::rlimit {
                        rlim_cur: limit,
                        rlim_max: limit,
                    },
                ) != 0
                {
                    return Err(io::Error::last_os_error());
                }
            }
            let highest = libc::sysconf(libc::_SC_OPEN_MAX);
            if highest < 1 {
                return Err(io::Error::last_os_error());
            }
            for fd in 1..highest as i32 {
                libc::close(fd);
            }
            if sandbox_init(
                c"(version 1)(deny default)".as_ptr(),
                0,
                std::ptr::null_mut(),
            ) != 0
            {
                return Err(io::Error::other("系統拒絕設定原生助手權限"));
            }
        }
        Ok(())
    }

    #[cfg(target_os = "linux")]
    fn restrict() -> io::Result<()> {
        // 只保留 stdin 的 Unix socket。讀取 ELF 之前即禁止檔案、網路、執行其他程序。
        #[cfg(target_arch = "aarch64")]
        let arch = 0xc00000b7;
        #[cfg(target_arch = "arm")]
        let arch = 0x40000028;
        #[cfg(target_arch = "x86_64")]
        let arch = 0xc000003e;
        #[cfg(target_arch = "arm")]
        let map = libc::SYS_mmap2;
        #[cfg(not(target_arch = "arm"))]
        let map = libc::SYS_mmap;
        let ins = |code, jt, k| libc::sock_filter { code, jt, jf: 0, k };
        let mut filter = vec![
            ins(0x20, 0, 4),
            ins(0x15, 1, arch),
            ins(6, 0, libc::SECCOMP_RET_KILL_PROCESS),
            ins(0x20, 0, 0),
        ];
        for call in [
            libc::SYS_clock_gettime,
            #[cfg(target_arch = "arm")]
            403, // ARM Linux 的 clock_gettime64，供新版 musl 使用。
            libc::SYS_getpid,
            libc::SYS_read,
            libc::SYS_write,
            libc::SYS_close,
            libc::SYS_exit,
            libc::SYS_exit_group,
            libc::SYS_brk,
            map,
            libc::SYS_munmap,
            libc::SYS_mprotect,
            libc::SYS_mremap,
            libc::SYS_madvise,
            libc::SYS_futex,
            libc::SYS_rt_sigreturn,
            libc::SYS_rt_sigprocmask,
        ] {
            filter.push(libc::sock_filter {
                code: 0x15,
                jt: 0,
                jf: 1,
                k: call as u32,
            });
            filter.push(ins(6, 0, libc::SECCOMP_RET_ALLOW));
        }
        filter.push(ins(6, 0, libc::SECCOMP_RET_KILL_PROCESS));
        let prog = libc::sock_fprog {
            len: filter.len() as u16,
            filter: filter.as_mut_ptr(),
        };
        unsafe {
            for (kind, value) in [
                (libc::RLIMIT_CORE, 0),
                (libc::RLIMIT_CPU, 8),
                (libc::RLIMIT_AS, 256 * 1024 * 1024),
            ] {
                if libc::setrlimit(
                    kind,
                    &libc::rlimit {
                        rlim_cur: value,
                        rlim_max: value,
                    },
                ) != 0
                {
                    return Err(io::Error::last_os_error());
                }
            }
            if libc::syscall(libc::SYS_close_range, 1u32, u32::MAX, 0) != 0 {
                // 舊版平板核心沒有 close_range，啟用 seccomp 前逐一關閉繼承描述符。
                let mut fds = Vec::new();
                for entry in std::fs::read_dir("/proc/self/fd")? {
                    let fd = entry?
                        .file_name()
                        .to_string_lossy()
                        .parse::<i32>()
                        .map_err(io::Error::other)?;
                    if fd > 0 {
                        fds.push(fd);
                    }
                }
                for fd in fds {
                    if libc::close(fd) != 0
                        && io::Error::last_os_error().raw_os_error() != Some(libc::EBADF)
                    {
                        return Err(io::Error::last_os_error());
                    }
                }
            }
            if libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 {
                return Err(io::Error::last_os_error());
            }
            // 64 位元助手已建立工作執行緒。必須同步套用，任何失敗皆不得載入 ELF。
            #[cfg(target_pointer_width = "64")]
            let rc = libc::syscall(
                libc::SYS_seccomp,
                libc::SECCOMP_SET_MODE_FILTER,
                libc::SECCOMP_FILTER_FLAG_TSYNC,
                &prog,
            );
            #[cfg(target_pointer_width = "32")]
            let rc = libc::prctl(libc::PR_SET_SECCOMP, libc::SECCOMP_MODE_FILTER, &prog);
            if rc < 0 {
                return Err(io::Error::last_os_error());
            }
            // TSYNC 也可能回傳未完成同步的正值 TID。
            if rc != 0 {
                return Err(io::Error::other("原生助手無法同步執行緒限制"));
            }
        }
        Ok(())
    }
    fn word(s: &mut impl Read) -> io::Result<u32> {
        let mut b = [0; 4];
        s.read_exact(&mut b)?;
        Ok(u32::from_le_bytes(b))
    }

    pub fn run() -> Result<(), Box<dyn std::error::Error>> {
        if unsafe { libc::geteuid() } == 0
            || (!cfg!(target_arch = "aarch64")
                && unsafe { libc::sysconf(libc::_SC_PAGESIZE) } != 4096)
        {
            return Err("需要一般帳號和 4 KiB 分頁".into());
        }
        let probe = std::env::args().nth(1).as_deref() == Some("--probe");
        if probe {
            #[cfg(target_arch = "arm")]
            {
                let mut header = [0; 20];
                std::fs::File::open("/proc/self/exe")?.read_exact(&mut header)?;
                if cfg!(target_arch = "arm") && (header[4] != 1 || header[18..20] != [40, 0]) {
                    return Err("需要真正的 ARM32 程序".into());
                }
            }
            // 檢測也要經過和執行相同的權限與核心功能檢查。
            if unsafe { libc::dup2(1, 0) } != 0 {
                return Err(io::Error::last_os_error().into());
            }
        }
        use std::os::fd::FromRawFd;
        // 直接用 read/write，stdin 必須由父程序接到雙向 socket。
        // 唯一的父程序通道由助手保留至退出。JNI 回呼及 NDK 資產只在主呼叫執行緒同步讀寫。
        static CHANNEL: std::sync::OnceLock<std::fs::File> = std::sync::OnceLock::new();
        let mut io = CHANNEL.get_or_init(|| unsafe { std::fs::File::from_raw_fd(0) });
        super::bionic::initialize()?;
        #[cfg(target_pointer_width = "64")]
        super::bionic::files::initialize(
            &std::env::args()
                .nth(3)
                .unwrap_or_else(|| "org.agenticos.native".into()),
        )?;
        #[cfg(all(target_os = "linux", target_pointer_width = "64"))]
        super::bionic::threads::pool::prepare()?;
        restrict()?;
        #[cfg(target_os = "macos")]
        if !probe {
            super::bionic::threads::pool::prepare()?;
        }
        if probe {
            io.write_all(std::env::consts::ARCH.as_bytes())?;
            io.write_all(b"\n")?;
            unsafe { libc::_exit(0) }
        }
        let mut protocol = [0; 4];
        io.read_exact(&mut protocol)?;
        if &protocol != b"AOS2" {
            return Err("JNI 版本錯誤".into());
        }
        let n = word(&mut io)? as usize;
        if !(52..=64 * 1024 * 1024).contains(&n) {
            return Err("函式庫長度錯誤".into());
        }
        let mut bytes = vec![0; n];
        io.read_exact(&mut bytes)?;
        if &bytes[..4] != b"\x7fELF"
            || bytes[5] != 1
            || bytes[4]
                != if cfg!(target_pointer_width = "64") {
                    2
                } else {
                    1
                }
            || u16::from_le_bytes([bytes[16], bytes[17]]) != 3
            || u16::from_le_bytes([bytes[18], bytes[19]])
                != if cfg!(target_arch = "arm") {
                    40
                } else if cfg!(target_arch = "aarch64") {
                    183
                } else {
                    62
                }
        {
            return Err("JNI ELF 架構不符".into());
        }
        let serve = |io: &mut &'static std::fs::File| -> anyhow::Result<()> {
            #[cfg(target_pointer_width = "64")]
            let lib = super::image::Libraries::open(&bytes, |name| {
                io.write_all(b"NEED")?;
                io.write_all(&(name.len() as u32).to_le_bytes())?;
                io.write_all(name.as_bytes())?;
                let n = word(io)? as usize;
                anyhow::ensure!((52..=64 * 1024 * 1024).contains(&n), "相依庫大小錯誤");
                let mut dep = vec![0; n];
                io.read_exact(&mut dep)?;
                Ok(dep)
            })?;
            #[cfg(target_pointer_width = "64")]
            {
                // 次執行緒可能仍在使用 ELF，保留到助手 _exit 時由核心回收。
                let lib = std::mem::ManuallyDrop::new(lib);
                io.write_all(b"CTOR")?;
                lib.initialize();
                return super::bridge::serve(
                    io,
                    |name| lib.lookup(name),
                    |addr| lib.executable(addr),
                );
            }
            #[cfg(target_pointer_width = "32")]
            {
                let lib = elf_loader::load_dylib!("jni.so",&bytes,lazy:false)
                    .and_then(|lib| lib.easy_relocate([], &super::bionic::symbol))
                    .map_err(|_| anyhow::anyhow!("無法連結 ARM32 JNI"))?;
                let valid = |pc: usize| {
                    let Some(offset) = (pc & !1).checked_sub(lib.base()) else {
                        return false;
                    };
                    lib.phdrs().iter().any(|p| {
                        p.p_type == 1
                            && p.p_flags & 1 != 0
                            && offset >= p.p_vaddr as usize
                            && offset - (p.p_vaddr as usize) < p.p_memsz as usize
                    })
                };
                super::bridge::serve(
                    io,
                    |name| {
                        unsafe { lib.get::<extern "C" fn()>(name) }.map(|s| s.into_raw() as usize)
                    },
                    valid,
                )
            }
        };
        if let Err(e) = serve(&mut io) {
            if let Some(missing) = e.downcast_ref::<super::wire::Missing>() {
                let _ = io.write_all(b"MISS");
                let _ = missing.write(&mut io);
                unsafe { libc::_exit(1) }
            }
            let reason = format!("{e:#}").replace('\0', "�");
            let short = reason.chars().take(1024).collect::<String>();
            let _ = io.write_all(b"FAIL");
            let _ = super::wire::send(&mut io, &short);
            unsafe { libc::_exit(1) }
        }
        unsafe { libc::_exit(0) }
    }
}
