//! APK 與 XAPK 交由 Waydroid 的套件管理員及 ART 執行。
//! 工作程序只傳遞已開啟的檔案、視窗像素和桌面輸入，不執行 APK 內的主機程式碼。
#[path = "android_icon.rs"]
pub(super) mod icon;
#[path = "android_manifest.rs"]
mod manifest_info;
#[path = "android_package.rs"]
mod package;
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    env,
    ffi::OsString,
    fs::File,
    io::{Read, Seek, Write},
    os::{fd::BorrowedFd, unix::net::UnixStream},
    path::Path,
    time::Duration,
};
const SOCKET: &str = "/run/agenticos-waydroid/session";
const LIMIT: u64 = 768 * 1024 * 1024;
const HELP: &str = "用法  agenticos --android [--check | --desktop] 檔案.apk|檔案.xapk|捷徑.android [--json]\n      agenticos --android --status [--json]";
// ELF EI_CLASS、EI_DATA 與 e_machine。只讀標頭，不把 APK 內的程式庫載入程序。
fn elf_abi(header: &[u8; 20]) -> &'static str {
    if &header[..4] != b"\x7fELF" || header[5] != 1 {
        return "invalid";
    }
    match (header[4], u16::from_le_bytes([header[18], header[19]])) {
        (1, 3) => "x86",
        (2, 62) => "x86_64",
        (1, 40) => "armeabi-v7a",
        (2, 183) => "arm64-v8a",
        (2, 243) => "riscv64",
        _ => "unknown",
    }
}
fn inspect(path: &Path) -> Result<Value> {
    let mut pkg = package::Package::open(path)?;
    let package::Inventory {
        abis,
        dex,
        libraries,
        mismatches,
        examples,
    } = pkg.inventory(true)?;
    let selected = package::select(&abis, &mismatches, host_abi(), false);
    let split_ids = pkg
        .splits
        .iter()
        .map(|(id, _)| id.clone())
        .collect::<Vec<_>>();
    let metadata = pkg.metadata;
    let manifest_bytes = pkg.manifest_bytes;
    let native_match = (!abis.is_empty())
        .then(|| abis.contains_key(host_abi()) && !mismatches.contains_key(host_abi()));
    Ok(
        json!({"selected_native_abi":selected,"split_apks":split_ids,"manifest_bytes":manifest_bytes,"manifest":metadata,"dex_files":dex,"native_libraries":libraries,
        "elf_issues_by_abi":mismatches,"elf_issue_examples":examples,"native_abis":abis.keys().collect::<Vec<_>>(),"libraries_by_abi":abis,"environment":status(false),"host_abi":host_abi(),"native_abi_matches":native_match,
        "signature_verified":false,"executed":false}),
    )
}

fn host_abi() -> &'static str {
    match env::consts::ARCH {
        "aarch64" => "arm64-v8a",
        "arm" => "armeabi-v7a",
        arch => arch,
    }
}

#[cfg(not(target_os = "linux"))]
fn desktop_session() -> Value {
    json!({"state":"unavailable"})
}
#[cfg(target_os = "linux")]
fn desktop_session() -> Value {
    let unavailable = json!({"state":"unavailable"});
    let Ok(channel) = super::open::desktop_channel(0x1d, b"status") else {
        return unavailable;
    };
    let mut data = Vec::new();
    if channel.take(513).read_to_end(&mut data).is_err() || data.len() > 512 {
        return unavailable;
    }
    let Ok(value) = serde_json::from_slice::<Value>(&data) else {
        return unavailable;
    };
    if !matches!(
        value["state"].as_str(),
        Some(
            "idle"
                | "starting"
                | "streaming"
                | "closed"
                | "exited"
                | "failed"
                | "incompatible"
                | "crashed"
        )
    ) {
        return unavailable;
    }
    let reason = value["end_reason"].as_str().filter(|r| {
        matches!(
            *r,
            "window_closed"
                | "channel_closed"
                | "process_exit"
                | "system_exit"
                | "runtime_abort"
                | "incompatible"
        )
    });
    json!({"state":value["state"], "end_reason":reason, "frames":value["frames"].as_u64(),
        "width":value["width"].as_u64(), "height":value["height"].as_u64(),
        "black_frame":value["black_frame"].as_bool(), "elapsed_ms":value["elapsed_ms"].as_u64()})
}

#[cfg(target_os = "linux")]
fn system_tag() -> Option<String> {
    // AgenticOS 的系統語言可與輸入法及登入環境不同，只讀桌面回覆的語言欄位。
    let mut channel = crate::open::desktop_channel(b'L', &[]).ok()?;
    channel
        .set_read_timeout(Some(std::time::Duration::from_millis(300)))
        .ok()?;
    let mut status = [1u8];
    channel.read_exact(&mut status).ok()?;
    if status[0] != 0 {
        return None;
    }
    let mut reply = String::new();
    channel.take(257).read_to_string(&mut reply).ok()?;
    if reply.len() > 256 {
        return None;
    }
    let lang = reply.strip_prefix("v1\t")?.split_once('\t')?.0;
    agenticos::LANGUAGES
        .contains(&lang)
        .then(|| lang.to_owned())
}
#[cfg(not(target_os = "linux"))]
fn system_tag() -> Option<String> {
    env::var("AGENTICOS_DESKTOP_LOCALE").ok()
}
fn language() -> String {
    let value = system_tag()
        .or_else(|| env::var("LANG").ok())
        .unwrap_or_default();
    let tag = value
        .split(['.', '@'])
        .next()
        .unwrap_or("")
        .replace('_', "-");
    if tag.len() <= 32
        && tag.len() >= 2
        && tag.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
    {
        tag
    } else {
        String::new()
    }
}
fn socket_path() -> std::path::PathBuf {
    #[cfg(target_os = "macos")]
    if let Some(path) = env::var_os("AGENTICOS_WAYDROID_SOCKET") {
        return path.into();
    }
    SOCKET.into()
}
fn status(probe: bool) -> Value {
    use std::os::unix::fs::FileTypeExt;
    let ready = socket_path()
        .symlink_metadata()
        .is_ok_and(|m| m.file_type().is_socket());
    let mut info = json!({"preference":"waydroid","runtime":ready.then_some("waydroid"),
        "desktop_components_present":ready,"native_priority":package::candidates(host_abi(),false),
        "translation":false,"host_abi":host_abi()});
    if probe {
        info["session"] = desktop_session();
    }
    info
}
pub(super) fn run(mut args: Vec<OsString>) -> Result<()> {
    if args.last().is_some_and(|x| x == "--json") {
        args.pop();
    }
    match args.as_slice() {
        [flag] if flag == "--status" => println!("{}", status(true)),
        [flag, p] if flag == "--check" => println!("{}", inspect(Path::new(p))?),
        #[cfg(target_os = "linux")]
        [p] | [_, p] if args.len() == 1 || args[0] == "--desktop" => {
            ensure!(
                unsafe { libc::geteuid() } != 0,
                "請使用一般桌面帳號開啟 APK"
            );
            let path = Path::new(p).canonicalize()?;
            ensure!(
                path.is_file()
                    && path
                        .extension()
                        .is_some_and(|e| e.eq_ignore_ascii_case("apk")
                            || e.eq_ignore_ascii_case("xapk")
                            || e.eq_ignore_ascii_case("android")),
                "請指定 APK、XAPK 或 Android 捷徑"
            );
            if args.len() == 1 {
                return super::open::android(&path);
            }
            println!("{}", super::open::android_request(&path));
        }
        _ => bail!("{HELP}"),
    }
    Ok(())
}
fn valid_id(name: &str) -> bool {
    name.len() <= 255
        && name.contains('.')
        && name.split('.').all(|word| {
            word.as_bytes().first().is_some_and(u8::is_ascii_alphabetic)
                && word.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_')
        })
}
fn shortcut(data: &[u8]) -> Result<&str> {
    let payload = data.strip_prefix(b"AOSAPP1\n").context("捷徑格式錯誤")?;
    let end = payload
        .iter()
        .position(|b| *b == b'\n')
        .context("捷徑套件名稱錯誤")?;
    let name = std::str::from_utf8(&payload[..end])?;
    ensure!(
        valid_id(name) && matches!(payload.len() - end - 1, 0 | 36864),
        "無效的 Android 捷徑"
    );
    Ok(name)
}
fn send_header(stream: &mut UnixStream, name: &str, v2: bool) -> Result<()> {
    ensure!(valid_id(name), "套件名稱有誤");
    stream.write_all(if v2 { b"AOS2" } else { b"AOS1" })?;
    for field in [name, &language()] {
        stream.write_all(&[field.len() as u8])?;
        stream.write_all(field.as_bytes())?;
    }
    Ok(())
}
fn send_package(stream: &mut UnixStream, package: package::Package) -> Result<()> {
    let name = package.metadata["package"]
        .as_str()
        .context("缺少套件名稱")?;
    ensure!(
        (1..=255).contains(&name.len())
            && name
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"._".contains(&b)),
        "套件名稱有誤"
    );
    ensure!((1..=LIMIT).contains(&package.installed_bytes), "套件過大");
    send_header(stream, name, env::var_os("AGENTICOS_WAYDROID_V2").is_some())?;
    stream.write_all(&[1 + package.splits.len() as u8])?;
    stream.write_all(&(package.installed_bytes as u32).to_be_bytes())?;
    let mut left = package.installed_bytes;
    for archive in
        std::iter::once(package.archive).chain(package.splits.into_iter().map(|(_, a)| a))
    {
        let mut file = archive.into_inner();
        let n = file.metadata()?.len();
        left = left.checked_sub(n).context("檔案長度已變更")?;
        file.rewind()?;
        stream.write_all(&(n as u32).to_be_bytes())?;
        ensure!(
            std::io::copy(&mut file.take(n), stream)? == n,
            "讀取 APK 失敗"
        );
    }
    ensure!(left == 0, "套件未傳完");
    Ok(())
}
fn packet(out: &mut impl Write, words: [u32; 5]) -> Result<()> {
    out.write_all(words.map(u32::to_le_bytes).as_flattened())?;
    Ok(())
}
// Android 的 RGBA 只在第一次或有變化的行轉換，桌面沿用原生圖片加速與縮放。
fn present(
    out: &mut impl Write,
    data: &mut [u8],
    prev: &mut [u8],
    w: usize,
    h: usize,
    first: bool,
) -> Result<()> {
    let row = w * 4;
    let mut dirty = (h, 0);
    for (i, (a, b)) in data
        .chunks_exact_mut(row)
        .zip(prev.chunks_exact_mut(row))
        .enumerate()
    {
        if !first && a == b {
            continue;
        }
        dirty.0 = dirty.0.min(i);
        dirty.1 = i + 1;
    }
    if dirty.0 >= dirty.1 {
        return Ok(());
    }
    let range = dirty.0 * row..dirty.1 * row;
    prev[range.clone()].copy_from_slice(&data[range.clone()]);
    let changed = &mut data[range];
    send_rows(out, changed, w, h, dirty.0, first)
}
fn send_rows(
    out: &mut impl Write,
    changed: &mut [u8],
    w: usize,
    h: usize,
    top: usize,
    first: bool,
) -> Result<()> {
    let rows = changed.len() / (w * 4);
    let mut tail = &mut *changed;
    #[cfg(target_arch = "aarch64")]
    {
        use std::arch::aarch64::*;
        let mut blocks = tail.chunks_exact_mut(64);
        for block in &mut blocks {
            // 每組為 16 個完整的 RGBA 像素，可不對齊。ARM64 的 NEON 直接分離四個通道。
            unsafe {
                let p = vld4q_u8(block.as_ptr());
                vst4q_u8(
                    block.as_mut_ptr(),
                    uint8x16x4_t(p.2, p.1, p.0, vdupq_n_u8(0)),
                );
            }
        }
        tail = blocks.into_remainder();
    }
    for pixel in tail.chunks_exact_mut(4) {
        pixel.swap(0, 2);
        pixel[3] = 0;
    }
    if first {
        packet(out, [1, 0, 0, w as u32, h as u32])?;
    }
    packet(out, [2, 0, top as u32, w as u32, rows as u32])?;
    out.write_all(changed)?;
    packet(out, [4, 0, 0, 0, 0])
}
// 只寫宿主為本次連線建立的暫存清單。由宿主決定桌面位置和檔名。
fn catalog(input: &mut impl Read) -> Result<()> {
    let count = read_word(input)?;
    ensure!(count <= 96, "應用清單過大");
    let mut data = Vec::new();
    for _ in 0..count {
        let n = read_word(input)? as usize;
        let label = read_word(input)? as usize;
        ensure!(
            (1..=255).contains(&n) && (1..=160).contains(&label),
            "應用名稱長度錯誤"
        );
        data.extend([n as u8, label as u8]);
        let offset = data.len();
        data.resize(offset + n + label + 96 * 96 * 4, 0);
        input.read_exact(&mut data[offset..])?;
        ensure!(
            valid_id(std::str::from_utf8(&data[offset..offset + n])?),
            "清單套件名稱錯誤"
        );
        std::str::from_utf8(&data[offset + n..offset + n + label])?;
    }
    if let Some(path) = env::var_os("AGENTICOS_WAYDROID_CATALOG") {
        let output = Path::new(&path);
        let tmp = output.with_extension("part");
        std::fs::write(&tmp, data)?;
        std::fs::rename(tmp, output)?;
    }
    Ok(())
}
fn read_word(input: &mut impl Read) -> Result<u32> {
    let mut bytes = [0; 4];
    input.read_exact(&mut bytes)?;
    Ok(u32::from_be_bytes(bytes))
}
// 關窗時，仍需讀完 virtio 佇列中的畫格，直到 Android 停止繪圖並回覆。
// 若直接中斷套接字，尚未送完的畫格可能使客體無法正常關機。
struct DesktopWriter<'a>(&'a mut UnixStream);
impl Write for DesktopWriter<'_> {
    fn write(&mut self, data: &[u8]) -> std::io::Result<usize> {
        match self.0.write(data) {
            Err(e)
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::BrokenPipe | std::io::ErrorKind::ConnectionReset
                ) =>
            {
                Ok(data.len())
            }
            result => result,
        }
    }
    fn flush(&mut self) -> std::io::Result<()> {
        self.0.flush()
    }
}
fn relay_events(mut events: UnixStream, mut input: UnixStream) {
    let _ = std::io::copy(&mut events, &mut input);
    if packet(&mut input, [6, 0, 0, 0, 0]).is_err() {
        let _ = input.shutdown(std::net::Shutdown::Both);
    }
}
fn bridge(out: &mut UnixStream, file: &Path) -> Result<()> {
    let mut android = UnixStream::connect(socket_path()).context("Waydroid 尚未啟動")?;
    android.set_write_timeout(Some(Duration::from_secs(100)))?;
    android.set_read_timeout(Some(Duration::from_secs(140)))?;
    if file
        .extension()
        .is_some_and(|e| e.eq_ignore_ascii_case("android"))
    {
        let mut data = Vec::new();
        File::open(file)?.take(37130).read_to_end(&mut data)?;
        send_header(&mut android, shortcut(&data)?, true)?;
        android.write_all(&[0; 5])?;
    } else {
        send_package(&mut android, package::Package::open(file)?)?;
    }
    let events = out.try_clone()?;
    let input = android.try_clone()?;
    std::thread::spawn(move || relay_events(events, input));
    forward_frames(&mut android, &mut DesktopWriter(out))
}
// 單一寫入者與讀取者。先複製到工作程序的私有記憶體才還給客體覆寫。
const FRAME_CAPACITY: usize = 8 << 20;
const FRAME_OFFSET: usize = 64;
struct FrameSlot(*mut u8);

impl FrameSlot {
    fn open() -> Option<Self> {
        #[cfg(target_os = "macos")]
        {
            let fd = env::var("AGENTICOS_FRAME_FD").ok()?.parse::<i32>().ok()?;
            if fd < 3 {
                return None;
            }
            unsafe {
                let mut st = std::mem::zeroed();
                if libc::fstat(fd, &mut st) != 0
                    || st.st_size != FRAME_CAPACITY as i64
                    || st.st_mode & libc::S_IFMT != 0
                    || st.st_nlink != 0
                    || st.st_uid != libc::geteuid()
                {
                    return None;
                }
                let ptr = libc::mmap(
                    std::ptr::null_mut(),
                    FRAME_CAPACITY,
                    libc::PROT_READ | libc::PROT_WRITE,
                    libc::MAP_SHARED,
                    fd,
                    0,
                );
                libc::close(fd);
                (ptr != libc::MAP_FAILED)
                    .then_some(())
                    .map(|_| Self(ptr.cast()))
            }
        }
        #[cfg(not(target_os = "macos"))]
        None
    }
    fn consume(&self, dst: &mut [u8]) -> Result<()> {
        use std::sync::atomic::{AtomicU32, Ordering};
        ensure!(
            !dst.is_empty() && dst.len() <= FRAME_CAPACITY - FRAME_OFFSET,
            "共享畫面超出容量"
        );
        // 只用已檢查的本機尺寸決定複製範圍。客體即使變更標頭也無法改變長度。
        unsafe {
            let ready = &*self.0.cast::<AtomicU32>();
            ensure!(
                ready.load(Ordering::Acquire) as usize == dst.len(),
                "共享畫面長度錯誤"
            );
            std::ptr::copy_nonoverlapping(self.0.add(FRAME_OFFSET), dst.as_mut_ptr(), dst.len());
            ready.store(0, Ordering::Release);
        }
        Ok(())
    }
}
impl Drop for FrameSlot {
    fn drop(&mut self) {
        unsafe {
            libc::munmap(self.0.cast(), FRAME_CAPACITY);
        }
    }
}

// 同一條通道可在畫格邊界重新宣告尺寸，不重裝、不重啟 Activity。
fn forward_frames(android: &mut UnixStream, out: &mut impl Write) -> Result<()> {
    let slot = FrameSlot::open();
    let mut shared = false;
    const SIZE: u32 = 0x414f5331;
    let mut header = read_word(android)?;
    if header == 0x49434f4e {
        // 圖示只接受固定大小的 RGBA。後續顯示器旋轉不再傳送。
        let mut rgba = [0; 96 * 96 * 4];
        android.read_exact(&mut rgba)?;
        packet(out, [10, 0, 0, 96, 96])?;
        out.write_all(&rgba)?;
        header = read_word(android)?;
    }
    loop {
        ensure!(header == SIZE, "Waydroid 未能啟動套件");
        let w = read_word(android)? as usize;
        let h = read_word(android)? as usize;
        ensure!(
            (1..=2160).contains(&w) && (1..=2160).contains(&h),
            "顯示尺寸錯誤"
        );
        let mut data = vec![0; w * h * 4];
        let mut prev = Vec::new();
        let mut first = true;
        loop {
            header = read_word(android)?;
            if header == 0x414f534c {
                catalog(android)?;
                continue;
            }
            if header == 0x414f534b {
                let state = read_word(android)?;
                ensure!(state <= 2, "不明的帳號連結狀態");
                packet(out, [11, state, 0, 0, 0])?;
                continue;
            }
            if header == SIZE {
                break;
            }
            if header == 0 {
                return packet(out, [8, 0, 0, 0, 0]);
            }
            if header == 0x414f5352 || header == 0x414f534d {
                let top = read_word(android)? as usize;
                let rows = read_word(android)? as usize;
                ensure!(
                    top < h && rows > 0 && rows <= h - top && (!first || rows == h),
                    "更新列超出畫面"
                );
                let changed = &mut data[..rows * w * 4];
                if header == 0x414f534d {
                    slot.as_ref()
                        .context("沒有共享畫面映射")?
                        .consume(changed)?;
                    if !shared {
                        eprintln!("AOS_FRAME shared=1");
                        shared = true;
                    }
                } else {
                    android.read_exact(changed)?;
                }
                send_rows(out, changed, w, h, top, first)?;
                prev.clear();
            } else {
                ensure!(header as usize == data.len(), "畫面長度錯誤");
                android.read_exact(&mut data)?;
                let reset = prev.is_empty();
                prev.resize(data.len(), 0);
                present(out, &mut data, &mut prev, w, h, first || reset)?;
            }
            if first {
                android.set_read_timeout(None)?;
                first = false;
            }
        }
    }
}
pub(super) fn worker(file: OsString) -> Result<()> {
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "請使用一般桌面帳號開啟 APK"
    );
    let fd = unsafe { BorrowedFd::borrow_raw(libc::STDIN_FILENO) }.try_clone_to_owned()?;
    let mut out = UnixStream::from(fd);
    out.peer_addr()?;
    if let Err(e) = bridge(&mut out, Path::new(&file)) {
        let _ = packet(&mut out, [7, 2, 0, 0, 0]);
        return Err(e);
    }
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn shared_rows_check_size_and_acknowledge_after_copy() {
        let ptr = unsafe {
            libc::mmap(
                std::ptr::null_mut(),
                FRAME_CAPACITY,
                libc::PROT_READ | libc::PROT_WRITE,
                libc::MAP_PRIVATE | libc::MAP_ANON,
                -1,
                0,
            )
        };
        assert_ne!(ptr, libc::MAP_FAILED);
        let slot = FrameSlot(ptr.cast());
        let ready = unsafe { &*slot.0.cast::<std::sync::atomic::AtomicU32>() };
        use std::sync::atomic::Ordering;
        let mut pixels = vec![0; 1920 * 1080 * 4];
        assert!(slot.consume(&mut pixels).is_err());
        unsafe {
            *slot.0.add(FRAME_OFFSET + pixels.len() - 1) = 93;
        }
        ready.store(pixels.len() as u32, Ordering::Release);
        assert!(slot.consume(&mut pixels[4..]).is_err());
        slot.consume(&mut pixels).unwrap();
        assert_eq!(pixels.last(), Some(&93));
        assert_eq!(ready.load(Ordering::Acquire), 0);
        assert!(slot.consume(&mut pixels).is_err());
        ready.store(FRAME_CAPACITY as u32, Ordering::Release);
        pixels.resize(FRAME_CAPACITY, 0);
        assert!(slot.consume(&mut pixels).is_err());
    }
    #[test]
    fn shortcuts_and_rows() {
        assert_eq!(
            shortcut(b"AOSAPP1\njp.naver.line.android\n").unwrap(),
            "jp.naver.line.android"
        );
        for name in ["bad/path", "a..x", "com.0", "x.y --bad", "x.y\nnext"] {
            assert!(shortcut(format!("AOSAPP1\n{name}\n").as_bytes()).is_err());
        }
        for (top, rows) in [(0u32, 2u32), (0, 1), (0, 0), (1, 2), (u32::MAX, 1)] {
            let (mut sender, mut peer) = UnixStream::pair().unwrap();
            for n in [0x414f5331, 17, 2, 0x414f5352, top, rows] {
                sender.write_all(&n.to_be_bytes()).unwrap();
            }
            sender.write_all(&[1, 2, 3, 4].repeat(34)).unwrap();
            for n in [0x414f5352u32, 1, 1] {
                sender.write_all(&n.to_be_bytes()).unwrap();
            }
            sender.write_all(&[5, 6, 7, 8].repeat(17)).unwrap();
            sender.write_all(&[0; 4]).unwrap();
            let mut out = Vec::new();
            let r = forward_frames(&mut peer, &mut out);
            if top == 0 && rows == 2 {
                r.unwrap();
                assert_eq!(&out[40..176], &[3, 2, 1, 0].repeat(34));
                assert_eq!(&out[216..284], &[7, 6, 5, 0].repeat(17));
            } else {
                assert!(r.is_err());
            }
        }
    }
    #[test]
    fn account_status_is_only_an_enum() {
        for state in [0, 1, 2, 3, u32::MAX] {
            let (mut a, mut b) = UnixStream::pair().unwrap();
            for word in [0x414f5331, 1, 1, 0x414f534b, state, 0] {
                a.write_all(&word.to_be_bytes()).unwrap();
            }
            let mut out = Vec::new();
            let result = forward_frames(&mut b, &mut out);
            if state <= 2 {
                assert!(result.is_ok());
                assert_eq!(&out[..5], &[11, 0, 0, 0, state as u8]);
                assert_eq!(out.len(), 40);
            } else {
                assert!(result.is_err());
                assert!(out.is_empty());
            }
        }
    }
    #[test]
    fn close_waits_for_pending_pixels() {
        let (mut desktop, peer) = UnixStream::pair().unwrap();
        let (mut android, mut guest) = UnixStream::pair().unwrap();
        let events = desktop.try_clone().unwrap();
        let input = android.try_clone().unwrap();
        drop(peer);
        relay_events(events, input);
        let mut request = [0; 20];
        guest.read_exact(&mut request).unwrap();
        assert_eq!(request[0], 6);
        for word in [0x414f5331u32, 1, 1, 4, 0xffffffff, 0] {
            guest.write_all(&word.to_be_bytes()).unwrap();
        }
        forward_frames(&mut android, &mut DesktopWriter(&mut desktop)).unwrap();
    }
    #[test]
    fn icon_before_surface() {
        let (mut a, mut b) = UnixStream::pair().unwrap();
        std::thread::spawn(move || {
            a.write_all(b"ICON").unwrap();
            a.write_all(&[42; 96 * 96 * 4]).unwrap();
            for word in [0x414f5331u32, 1, 2, 0] {
                a.write_all(&word.to_be_bytes()).unwrap();
            }
        });
        let mut out = Vec::new();
        forward_frames(&mut b, &mut out).unwrap();
        assert_eq!(out[0], 10);
        assert_eq!(out[20], 42);
        assert_eq!(out[20 + 96 * 96 * 4], 8);
    }
    #[test]
    fn rotate_keeps_channel_and_forces_new_frame() {
        let (mut a, mut b) = UnixStream::pair().unwrap();
        for pair in [[2u32, 1], [1, 2], [2, 1]] {
            for word in [0x414f5331, pair[0], pair[1], 8, 0, 0] {
                a.write_all(&word.to_be_bytes()).unwrap();
            }
        }
        a.write_all(&0u32.to_be_bytes()).unwrap();
        let mut out = Vec::new();
        forward_frames(&mut b, &mut out).unwrap();
        assert_eq!(out.len(), 3 * 68 + 20);
        for (i, w) in [2, 1, 2].into_iter().enumerate() {
            assert_eq!(out[68 * i], 1);
            assert_eq!(out[68 * i + 12], w);
        }
    }
    #[test]
    fn dirty_rows_and_channels() {
        let mut data = vec![0; 24];
        let mut prev = data.clone();
        let mut out = Vec::new();
        present(&mut out, &mut data, &mut prev, 2, 3, true).unwrap();
        assert_eq!(out.len(), 84);
        out.clear();
        data[8..12].copy_from_slice(&[1, 2, 3, 255]);
        present(&mut out, &mut data, &mut prev, 2, 3, false).unwrap();
        assert_eq!(&out[20..24], &[3, 2, 1, 0]);
        assert_eq!(out.len(), 48);
        out.clear();
        data.copy_from_slice(&prev);
        present(&mut out, &mut data, &mut prev, 2, 3, false).unwrap();
        assert!(out.is_empty());
    }
}
