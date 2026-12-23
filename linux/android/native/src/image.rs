//! 依 androidrecomp runtime/elf_image 的順序處理同架構共享庫。詳見 assets/NOTICE.txt。
//! 只在限制過的 64 位元助手內執行。無跨架構轉譯、動態主機符號查找或檔案系統搜尋。
use crate::{bionic::linker, packed, tls};
use anyhow::{Context, Result, bail, ensure};
use libc::{PROT_EXEC, PROT_READ, PROT_WRITE};
use object::{
    Object, ObjectSegment, ObjectSymbol, ObjectSymbolTable, RelocationFlags, RelocationTarget,
    SegmentFlags,
    elf::*,
    read::elf::{Dyn, ElfFile64, ProgramHeader},
};
use std::sync::Arc;
use std::{collections::HashMap, ops::Range};

#[cfg(target_arch = "aarch64")]
use object::elf::{
    R_AARCH64_ABS64 as ABS64, R_AARCH64_GLOB_DAT as GLOB_DAT, R_AARCH64_JUMP_SLOT as JUMP_SLOT,
    R_AARCH64_RELATIVE as RELATIVE, R_AARCH64_TLSDESC as TLSDESC,
};
#[cfg(target_arch = "x86_64")]
use object::elf::{
    R_X86_64_64 as ABS64, R_X86_64_GLOB_DAT as GLOB_DAT, R_X86_64_JUMP_SLOT as JUMP_SLOT,
    R_X86_64_RELATIVE as RELATIVE, R_X86_64_TLSDESC as TLSDESC,
};

mod ndk;
struct Image {
    base: *mut u8,
    size: usize,
    spans: Vec<(Range<usize>, i32)>,
    exports: Arc<HashMap<String, usize>>,
    constructors: Vec<usize>,
    tls: Option<tls::Block>,
}
impl Drop for Image {
    fn drop(&mut self) {
        unsafe {
            libc::munmap(self.base.cast(), self.size);
        }
    }
}
impl Image {
    fn offset(&self, offset: usize, n: usize, flags: i32) -> Result<usize> {
        let end = offset.checked_add(n).context("ELF 位移溢位")?;
        ensure!(
            self.spans
                .iter()
                .any(|(r, f)| offset >= r.start && end <= r.end && flags & f == flags),
            "ELF 位址超出區段或權限不符"
        );
        Ok(self.base as usize + offset)
    }
    fn function(&self, addr: usize) -> Result<usize> {
        #[cfg(target_arch = "aarch64")]
        ensure!(addr.is_multiple_of(4), "ARM64 入口未對齊");
        self.offset(
            addr.checked_sub(self.base as usize)
                .context("ELF 函式位址無效")?,
            if cfg!(target_arch = "aarch64") { 4 } else { 1 },
            PROT_EXEC,
        )
    }
    fn map(file: &ElfFile64, available: usize, page: usize) -> Result<(Self, Vec<i32>)> {
        let mut spans = vec![];
        let mut size = 0;
        for segment in file.segments() {
            let SegmentFlags::Elf { p_flags } = segment.flags() else {
                bail!("區段格式錯誤")
            };
            let mut prot = 0;
            for (flag, permission) in [(PF_R, PROT_READ), (PF_W, PROT_WRITE), (PF_X, PROT_EXEC)] {
                if p_flags & flag != 0 {
                    prot |= permission;
                }
            }
            let start = segment.address() as usize;
            let end = start
                .checked_add(segment.size() as usize)
                .context("ELF 區段長度溢位")?;
            ensure!(
                spans.len() < 128
                    && start >= size
                    && end <= available
                    && segment.data()?.len() <= end - start,
                "ELF 區段重疊或超出容量"
            );
            spans.push((start..end, prot));
            size = end;
        }
        ensure!(
            size != 0 && page.is_power_of_two() && page <= 65536,
            "不支援此分頁或空映像"
        );
        size = size.next_multiple_of(page);
        #[cfg(target_os = "macos")]
        {
            size += page;
        }
        ensure!(size <= available, "原生映像過大");
        let mut flags = vec![0; size / page];
        let base = unsafe {
            libc::mmap(
                std::ptr::null_mut(),
                size,
                PROT_READ | PROT_WRITE,
                libc::MAP_PRIVATE | libc::MAP_ANON,
                -1,
                0,
            )
        };
        ensure!(
            base != libc::MAP_FAILED && !base.is_null(),
            "無法保留 ELF 記憶體"
        );
        let image = Self {
            base: base.cast(),
            size,
            spans,
            exports: Default::default(),
            constructors: vec![],
            tls: None,
        };
        for ((r, prot), segment) in image.spans.iter().zip(file.segments()) {
            let data = segment.data()?;
            // 段內資料長度已檢查，匿名頁的其餘部分保持為零。
            unsafe {
                std::ptr::copy_nonoverlapping(data.as_ptr(), image.base.add(r.start), data.len());
            }
            for f in &mut flags[r.start / page..r.end.div_ceil(page)] {
                *f |= prot;
                ensure!(
                    *f & (PROT_WRITE | PROT_EXEC) != (PROT_WRITE | PROT_EXEC),
                    "ELF 同頁需要寫入與執行權限"
                );
            }
        }
        #[cfg(target_os = "macos")]
        {
            *flags.last_mut().unwrap() = PROT_READ;
        }
        Ok((image, flags))
    }
    // Darwin 的 TPIDR_EL0 不是 Android 執行緒指標。帶有本地 TLSDESC 的映像
    // 每條執行緒都以同一個映像唯讀基址配合各自的描述子位移。
    // 編譯器可以把 TP 提前到迴圈外，或在多次描述子查詢間重用同一份基址。
    // 不改變 guard 的讀取、比較、失敗處理或主機的執行緒暫存器。
    #[cfg(target_os = "macos")]
    fn android_thread_base(&self, file: &ElfFile64, page: usize, local_tls: bool) -> Result<()> {
        use object::ObjectSection;
        let Some(section) = file.section_by_name(".text") else {
            return Ok(());
        };
        let size = section.size() as usize;
        if size == 0 {
            return Ok(());
        }
        let text = self.offset(section.address() as usize, size, PROT_EXEC)?;
        ensure!(text.is_multiple_of(4) && page >= 4096, "Android 指令未對齊");
        let guard = self.base as usize + self.size - page;
        unsafe {
            libc::arc4random_buf((guard + 40) as *mut _, 8);
        }
        let insns = unsafe { std::slice::from_raw_parts_mut(text as *mut u32, size / 4) };
        for i in 0..insns.len() {
            if insns[i] & !31 != 0xd53bd040 {
                continue;
            }
            let reg = insns[i] & 31;

            let descriptor = self.tls.is_some() && local_tls;
            ensure!(
                reg != 31 && (guard_load_at(reg, insns, i + 1) || descriptor),
                "尚不支援此 Android 執行緒資料存取"
            );
            // ADRP 使用 4 KiB 單位，與主機的實體分頁大小無關。
            let delta = ((guard >> 12) - ((text + i * 4) >> 12)) as u32;
            ensure!(delta < 1 << 20, "Android 保護槽距離過遠");
            insns[i] = 0x90000000 | ((delta & 3) << 29) | ((delta >> 2) << 5) | reg;
        }
        Ok(())
    }
    fn protect(&self, page: usize, flags: &[i32]) -> Result<()> {
        let bytes = unsafe { std::slice::from_raw_parts(self.base, self.size) };
        dynasmrt::cache_control::synchronize_icache(bytes);
        let mut first = 0;
        while first < flags.len() {
            let prot = flags[first];
            let mut end = first + 1;
            while end < flags.len() && flags[end] == prot {
                end += 1;
            }
            let rc = unsafe {
                libc::mprotect(
                    self.base.add(first * page).cast(),
                    (end - first) * page,
                    prot,
                )
            };
            if rc != 0 {
                return Err(std::io::Error::last_os_error().into());
            }
            first = end;
        }
        Ok(())
    }
}

#[derive(Default)]
pub struct Libraries {
    images: Vec<Image>,
    names: HashMap<String, Option<usize>>,
    mapped: usize,
    modules: Vec<linker::Module>,
}
impl Libraries {
    pub fn open(bytes: &[u8], mut fetch: impl FnMut(&str) -> Result<Vec<u8>>) -> Result<Self> {
        let mut libs = Self::default();
        let root = std::env::args()
            .nth(2)
            .unwrap_or_else(|| "libroot.so".into());
        ensure!(
            root.len() <= 128
                && root.ends_with(".so")
                && root
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"._+-".contains(&c)),
            "根函式庫名稱無效"
        );
        libs.load(bytes, &root, &mut fetch)?;
        linker::publish(std::mem::take(&mut libs.modules))?;
        dynasmrt::cache_control::prepare_for_execution(&[]);
        tls::publish(libs.images.iter_mut().map(|image| image.tls.as_mut()))?;
        {
            let ranges = libs
                .images
                .iter()
                .flat_map(|image| {
                    image
                        .spans
                        .iter()
                        .filter(|(_, prot)| prot & PROT_EXEC != 0)
                        .map(|(r, _)| {
                            let base = image.base as usize;
                            base + r.start..base + r.end
                        })
                })
                .collect();
            crate::bionic::threads::pool::enable(ranges)?;
        }
        Ok(libs)
    }
    pub fn initialize(&self) {
        // 載入與驗證完所有相依庫才開始執行。建構子順序為相依庫在前。
        for image in &self.images {
            for &address in &image.constructors {
                let init: extern "C" fn() = unsafe { std::mem::transmute(address) };
                init();
            }
        }
    }
    pub fn executable(&self, addr: usize) -> bool {
        self.images.iter().any(|image| image.function(addr).is_ok())
    }
    pub fn lookup(&self, name: &str) -> Option<usize> {
        let root = self.images.last()?;
        // JNI_OnLoad 屬於明確載入的根庫。一般 JNI 入口也可由其相依庫匯出。
        if let Some(&addr) = root.exports.get(name) {
            return root.function(addr).ok();
        }
        let address = linker::jni_export(name)?;
        self.executable(address).then_some(address)
    }
    fn load(
        &mut self,
        bytes: &[u8],
        library: &str,
        fetch: &mut impl FnMut(&str) -> Result<Vec<u8>>,
    ) -> Result<usize> {
        let file = ElfFile64::parse(bytes)?;
        ensure!(
            file.is_little_endian()
                && file.architecture()
                    == if cfg!(target_arch = "aarch64") {
                        object::Architecture::Aarch64
                    } else {
                        object::Architecture::X86_64
                    }
                && file.kind() == object::ObjectKind::Dynamic,
            "相依庫的 ELF 架構或格式不符"
        );
        let endian = file.endian();
        let mut imports = vec![];
        let mut system = Vec::new();
        let mut block = None;
        let mut aps = packed::Packed::default();
        let mut relr = packed::Packed::default();
        let (mut init, mut array, mut len, mut relsize) = (0, 0, 0, 0usize);
        let table = file.dynamic_symbol_table().context("缺少 ELF 動態符號表")?;
        ensure!(
            file.elf_dynamic_symbol_table().symbols().len() <= 100_000,
            "ELF 符號過多"
        );
        for ph in file.elf_program_headers() {
            if ph.p_type(endian) == PT_TLS {
                ensure!(block.is_none(), "ELF TLS 區段重複");
                block = Some(tls::Block::new(
                    ph.p_vaddr(endian) as usize,
                    ph.p_filesz(endian) as usize,
                    ph.p_memsz(endian) as usize,
                    ph.p_align(endian) as usize,
                )?);
            }
            if let Some(entries) = ph.dynamic(endian, bytes)? {
                for item in entries {
                    let value = item.d_val(endian) as usize;
                    match item.tag32(endian).context("動態標記錯誤")? {
                        DT_NULL => break,
                        DT_NEEDED => {
                            let name = std::str::from_utf8(
                                item.string(endian, file.elf_dynamic_symbol_table().strings())?,
                            )?;
                            ensure!(
                                imports.len() < 32
                                    && (4..=128).contains(&name.len())
                                    && name.ends_with(".so")
                                    && name
                                        .bytes()
                                        .all(|c| c.is_ascii_alphanumeric() || b"._+-".contains(&c)),
                                "不合法的相依庫名稱"
                            );
                            if crate::bionic::platform(name) {
                                ensure!(system.len() < 32, "系統相依庫過多");
                                system.push(name.to_owned());
                                continue;
                            }
                            let index = if let Some(index) = self.names.get(name) {
                                index.context("循環相依庫")?
                            } else {
                                ensure!(self.names.len() < 7, "相依庫過多");
                                self.names.insert(name.to_owned(), None);
                                let data = fetch(name)?;
                                let index = self
                                    .load(&data, name, fetch)
                                    .with_context(|| format!("載入 {name}"))?;
                                self.names.insert(name.to_owned(), Some(index));
                                index
                            };
                            imports.push(index);
                        }
                        DT_RELASZ | DT_PLTRELSZ => {
                            ensure!(value <= 24 * 262144, "重定位表過大");
                            relsize = relsize.checked_add(value).context("重定位長度溢位")?;
                        }
                        DT_INIT => init = value,
                        DT_INIT_ARRAY => array = value,
                        DT_INIT_ARRAYSZ => len = value,
                        0x60000011 => aps.addr = value,
                        0x60000012 => aps.len = value,
                        36 | 0x6fffe000 => relr.addr = value,
                        35 | 0x6fffe001 => relr.len = value,
                        37 | 0x6fffe003 => ensure!(value == 8, "RELR 項目大小錯誤"),
                        DT_REL | DT_TEXTREL | 0x6000000f => {
                            bail!("不支援此 ELF 重定位格式")
                        }
                        _ => (),
                    }
                }
            }
        }
        let page = unsafe { libc::sysconf(libc::_SC_PAGESIZE) } as usize;
        let (mut image, flags) = Image::map(&file, 96 * 1024 * 1024 - self.mapped, page)?;
        self.mapped += image.size;
        image.tls = block;
        #[cfg(target_os = "macos")]
        let thread_base = Some(image.base as usize + image.size - page);
        #[cfg(target_os = "linux")]
        let thread_base = None;

        packed::relr(relr.data(&file)?, |slot| {
            let dest = image.offset(slot, 8, PROT_WRITE)? as *mut usize;
            let addend = unsafe { dest.read_unaligned() };
            let v = (image.base as usize)
                .checked_add(addend)
                .context("RELR 加數溢位")?;
            unsafe {
                dest.write_unaligned(v);
            }
            Ok(())
        })?;
        // 缺少符號時繼續解析剩餘重定位，但不執行任何建構子或 JNI。
        let mut missing = std::collections::BTreeSet::new();
        let providers = ndk::libraries(&system);
        #[cfg(target_os = "macos")]
        let mut local_tls = false;
        let mut apply = |slot: usize, r_type: u32, index: usize, addend: i64| -> Result<()> {
            if r_type == 0 {
                return Ok(());
            }
            let dest = image.offset(slot, if r_type == TLSDESC { 16 } else { 8 }, PROT_WRITE)?
                as *mut usize;
            let symbol = || table.symbol_by_index(object::SymbolIndex(index));
            let tls_offset = || -> Result<usize> {
                let local = if index == 0 {
                    0
                } else {
                    let sym = symbol()?;
                    ensure!(
                        !sym.is_undefined() && sym.kind() == object::SymbolKind::Tls,
                        "不支援跨模組 TLS"
                    );
                    sym.address() as usize
                };
                local
                    .checked_add_signed(addend as isize)
                    .context("TLS 欄位溢位")
            };
            let base = match r_type {
                RELATIVE => image.base as usize,
                TLSDESC => {
                    let argument = image
                        .tls
                        .as_mut()
                        .context("缺少 TLS 區段")?
                        .descriptor(tls_offset()?, thread_base)?;
                    #[cfg(target_os = "macos")]
                    {
                        local_tls = true;
                    }
                    unsafe {
                        dest.write_unaligned(tls::resolve as *const () as usize);
                        dest.add(1).write_unaligned(argument);
                    }
                    return Ok(());
                }
                #[cfg(target_arch = "x86_64")]
                R_X86_64_DTPMOD64 => {
                    if index != 0 {
                        tls_offset()?;
                    }
                    ensure!(image.tls.is_some(), "缺少 TLS 區段");
                    let module = self.images.len() + 1;
                    unsafe {
                        dest.write_unaligned(module);
                    }
                    return Ok(());
                }
                #[cfg(target_arch = "x86_64")]
                R_X86_64_DTPOFF64 => {
                    let offset = tls_offset()?;
                    image.tls.as_ref().context("缺少 TLS 區段")?.addr(offset)?;
                    unsafe {
                        dest.write_unaligned(offset);
                    }
                    return Ok(());
                }
                ABS64 | GLOB_DAT | JUMP_SLOT => {
                    ensure!(index != 0, "重定位缺少符號");
                    let sym = symbol()?;
                    if sym.is_undefined() {
                        let name = sym.name()?;
                        #[cfg(target_arch = "x86_64")]
                        if name == "__tls_get_addr" && image.tls.is_some() {
                            ensure!(addend == 0, "TLS 解析器位移錯誤");
                            unsafe {
                                dest.write_unaligned(tls::get_addr as *const () as usize);
                            }
                            return Ok(());
                        }
                        ensure!(!name.is_empty() && name.len() <= 4096, "ELF 匯入名稱無效");
                        let Some(address) = imports
                            .iter()
                            .find_map(|&index| self.images[index].exports.get(name))
                            .copied()
                            .or_else(|| {
                                if !system.is_empty() {
                                    crate::bionic::symbol(name).map(|f| f as usize)
                                } else {
                                    None
                                }
                            })
                            .or_else(|| sym.is_weak().then_some(0))
                            // 限定已宣告的 NDK 函式，資料、未知符號及帶位移的參照仍須立即解析。
                            .or_else(|| {
                                if addend == 0 && sym.kind() == object::SymbolKind::Text {
                                    ndk::entry(name, providers)
                                } else {
                                    None
                                }
                            })
                        else {
                            missing.insert(name);
                            return Ok(());
                        };
                        address
                    } else {
                        image.offset(sym.address() as usize, 1, 0)?
                    }
                }
                _ => bail!("不支援 ELF 重定位 {r_type}"),
            };
            let value = base
                .checked_add_signed(addend as isize)
                .context("重定位位址溢位")?;
            unsafe {
                dest.write_unaligned(value);
            }
            Ok(())
        };
        packed::aps2(aps.data(&file)?, &mut apply)?;
        let mut seen = 0;
        for (slot, rel) in file.dynamic_relocations().into_iter().flatten() {
            seen += 24;
            ensure!(
                seen <= relsize && !rel.has_implicit_addend(),
                "重定位格式不符"
            );
            let RelocationFlags::Elf { r_type } = rel.flags() else {
                bail!("重定位類型錯誤")
            };
            let i = if let RelocationTarget::Symbol(i) = rel.target() {
                i.0
            } else {
                0
            };
            apply(slot as usize, r_type, i, rel.addend())?;
        }
        ensure!(seen == relsize, "ELF 重定位表不完整");
        if !missing.is_empty() {
            return Err(crate::wire::Missing::collect(library, missing).into());
        }
        if let Some(block) = image.tls.as_ref()
            && block.filesz != 0
        {
            let addr = image.offset(block.template, block.filesz, PROT_READ)?;
            let data = unsafe { std::slice::from_raw_parts(addr as *const u8, block.filesz) };
            image.tls.as_mut().unwrap().init(data);
        }
        #[cfg(target_os = "macos")]
        image.android_thread_base(&file, page, local_tls)?;
        let mut names_len = 0;
        for sym in file
            .dynamic_symbols()
            .filter(|s| s.is_global() && s.is_definition())
        {
            let name = sym.name()?;
            if name.is_empty()
                || !matches!(
                    sym.kind(),
                    object::SymbolKind::Text | object::SymbolKind::Data
                )
            {
                continue;
            }
            names_len += name.len();
            ensure!(names_len <= 4 * 1024 * 1024, "ELF 匯出名稱過大");
            let address = image.offset(sym.address() as usize, 1, 0)?;
            if name.starts_with("Java_") || name == "JNI_OnLoad" {
                image.function(address)?;
            }
            Arc::get_mut(&mut image.exports)
                .unwrap()
                .insert(name.into(), address);
        }
        if init != 0 {
            image
                .constructors
                .push(image.function(image.offset(init, 4, PROT_EXEC)?)?);
        }
        if len != 0 {
            ensure!(len <= 32768 && len.is_multiple_of(8), "建構子數量錯誤");
            let first = image.offset(array, len, PROT_READ)?;
            for i in (0..len).step_by(8) {
                let addr = unsafe { ((first + i) as *const usize).read_unaligned() };
                if addr != 0 && addr != usize::MAX {
                    image.constructors.push(image.function(addr)?);
                }
            }
        }
        image.protect(page, &flags)?;
        self.modules.push(linker::Module::new(
            library,
            image.base as usize,
            &file,
            image.exports.clone(),
            imports,
            system,
        )?);
        self.images.push(image);
        Ok(self.images.len() - 1)
    }
}

// LLVM 有時把相同的序列抽到共用的短函式。只沿 .text 內可核對的
// 直接 BL 追一層，逐一確認直到對應的讀取。條件跳躍、間接跳躍、
// 覆寫基址或未知指令仍一律拒絕。保留原始載入與保護檢查。
#[cfg(any(target_os = "macos", test))]
fn guard_load_at(reg: u32, code: &[u32], mut pc: usize) -> bool {
    let mut resume = None;
    for _ in 0..24 {
        let Some(&ins) = code.get(pc) else {
            return false;
        };
        if ins & 0xfc000000 == 0x94000000 {
            if resume.is_some() || reg >= 30 {
                return false;
            }
            let delta = ((ins << 6) as i32 >> 6) as isize;
            resume = Some(pc + 1);
            let Some(to) = pc.checked_add_signed(delta) else {
                return false;
            };
            pc = to;
            continue;
        }
        if ins == 0xd65f03c0 {
            let Some(next) = resume.take() else {
                return false;
            };
            pc = next;
            continue;
        }
        pc += 1;
        if ins & !31 == 0xf9401400 | (reg << 5) {
            return reg != 31;
        }
        let rd = ins & 31;
        let rn = (ins >> 5) & 31;
        let rt2 = (ins >> 10) & 31;
        let rm = (ins >> 16) & 31;
        let independent = if ins == 0xd503201f {
            true // NOP
        } else if matches!(ins & 0x7f800000, 0x12800000 | 0x52800000 | 0x72800000)
            || ins & 0x1f000000 == 0x10000000
        {
            rd != reg // MOVN、MOVZ、MOVK、ADR、ADRP
        } else if ins & 0x7fe0ffe0 == 0x2a0003e0 {
            rd != reg && rm != reg // MOV 暫存器
        } else if ins & 0x9ff80400 == 0x0f000400 {
            true // SIMD 立即數不存取通用暫存器
        } else if ins & 0x1f800000 == 0x13000000 {
            rd != reg && rn != reg // SBFM、UBFM
        } else if ins & 0x7fe0f000 == 0x1ac02000 {
            rd != reg && rn != reg && rm != reg // 暫存器位移
        } else if ins & 0x7fe00800 == 0x1a800000 {
            rd != reg && rn != reg && rm != reg // CSEL、CSINC
        } else if matches!(ins & 0xffc00000, 0xa9000000 | 0xf9000000)
            || ins & 0xffe00c00 == 0xf8000000
        {
            rn != reg // STP、STR、STUR 無回寫，允許暫存基址，禁止透過基址寫入
        } else if matches!(ins & 0x1f800000, 0x11000000 | 0x12000000)
            || ins & 0x3f000000 == 0x39000000
        {
            rd != reg && rn != reg // ADD/SUB 立即數、無回寫的整數 LDR/STR
        } else if matches!(ins & 0xff000000, 0xa9000000 | 0x29000000) {
            rd != reg && rn != reg && rt2 != reg // 無回寫的 STP/LDP
        } else {
            false
        };
        if !independent {
            return false;
        }
    }
    false
}
#[test]
fn guard_requires_intact_base() {
    let guard_load = |reg, code: &[u32]| guard_load_at(reg, code, 0);
    let load = 0xf9401509;
    assert!(guard_load(8, &[0x94000002, load, 0xaa0103f4, 0xd65f03c0]));
    assert!(guard_load_at(8, &[load, 0xd65f03c0, 0x97fffffe], 2));
    assert!(!guard_load(8, &[0x94000002, load, 0xaa0103e8, 0xd65f03c0]));
    assert!(!guard_load(8, &[0x94000000, load]));
    assert!(!guard_load(8, &[0x97ffffff, load]));
    assert!(!guard_load(30, &[0x94000002, load, 0xd65f03c0])); // LDR X9,[X8,#40]
    assert!(guard_load(8, &[0xaa0103f4, 0xaa0003f3, 0x910003e1, load]));
    assert!(guard_load(8, &[0xf90013e0, load]));
    assert!(guard_load(8, &[0xf90013e8, 0x6f00e400, load]));
    assert!(guard_load(8, &[0xa90023e0, 0x1a820020, load]));
    assert!(guard_load(8, &[0xa9002028, 0xf81f83a8, load]));
    assert!(!guard_load(8, &[0xf94013e8, load]));
    assert!(!guard_load(8, &[0xf9000500, load]));
    assert!(!guard_load(8, &[0xaa0103e8, load]));
    assert!(!guard_load(8, &[0xaa0803e1, load]));
    assert!(!guard_load(8, &[0x14000001, load]));
    assert!(!guard_load(8, &[0xf9401109]));
    assert!(!guard_load(8, &[0x91000508, load]));
}
