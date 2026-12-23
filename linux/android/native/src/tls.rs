//! 每個 ELF 有自己的 PT_TLS 範本。每條實體工作執行緒有固定槽位，
//! 每次開始新的客體工作前，重設該槽的 .tdata 及 .tbss。
use crate::bionic::threads::pool::LIMIT;
use anyhow::{Context, Result, ensure};
use std::sync::OnceLock;

const COUNT: usize = LIMIT + 1;
static THREADS: [OnceLock<usize>; COUNT] = [const { OnceLock::new() }; COUNT];
static MODULES: OnceLock<Vec<Option<Template>>> = OnceLock::new();
#[cfg(target_arch = "x86_64")]
thread_local! {static SLOT:std::cell::Cell<usize>=const {std::cell::Cell::new(0)};}

pub fn register(slot: usize) {
    let key: usize;
    unsafe {
        #[cfg(target_os = "macos")]
        core::arch::asm!("mrs {0}, tpidrro_el0","and {0},{0},#-8",out(reg)key,options(nostack,preserves_flags));
        #[cfg(all(target_os = "linux", target_arch = "aarch64"))]
        core::arch::asm!("mrs {}, tpidr_el0",out(reg)key,options(nostack,preserves_flags));
        #[cfg(target_arch = "x86_64")]
        core::arch::asm!("mov {}, fs:[0]",out(reg)key,options(nostack,preserves_flags,readonly));
    }
    THREADS[slot].set(key).expect("重複登記執行緒");
    #[cfg(target_arch = "x86_64")]
    SLOT.set(slot);
}
struct Template {
    starts: [usize; COUNT],
    bytes: Vec<u8>,
    len: usize,
}
impl Template {
    fn reset(&self, slot: usize) {
        let dst = self.starts[slot] as *mut u8;
        // 各槽只由登記的執行緒寫入，ELF 及儲存空間由助手持有至程序結束。
        unsafe {
            std::ptr::copy_nonoverlapping(self.bytes.as_ptr(), dst, self.bytes.len());
            dst.add(self.bytes.len())
                .write_bytes(0, self.len - self.bytes.len());
        }
    }
}
pub fn publish<'a>(blocks: impl Iterator<Item = Option<&'a mut Block>>) -> Result<()> {
    let modules = blocks.map(|b| b.map(|b| b.snapshot())).collect();
    ensure!(MODULES.set(modules).is_ok(), "TLS 模組已登記");
    Ok(())
}
pub fn reset(slot: usize) {
    for t in MODULES.get().unwrap().iter().flatten() {
        t.reset(slot);
    }
}

// 以主機執行緒識別值查詢預先計算的位移。零識別值為結尾。
// 每個描述子的資料均置於固定地址，解析時不配置記憶體，也不呼叫主機 API。
type Descriptor = [(usize, usize); COUNT + 1];
pub struct Block {
    storage: Vec<u8>,
    start: usize,
    stride: usize,
    len: usize,
    pub template: usize,
    pub filesz: usize,
    descriptors: std::collections::HashMap<usize, Box<Descriptor>>,
}
impl Block {
    pub fn new(template: usize, filesz: usize, len: usize, align: usize) -> Result<Self> {
        let align = align.max(1);
        ensure!(
            filesz <= len
                && (1..=1024 * 1024).contains(&len)
                && align.is_power_of_two()
                && align <= 65536,
            "ELF TLS 大小或對齊錯誤"
        );
        let stride = len.next_multiple_of(align);
        let mut storage = Vec::new();
        let total = stride * COUNT + align;
        storage.try_reserve_exact(total).context("TLS 配置失敗")?;
        storage.resize(total, 0u8);
        let start = template.wrapping_sub(storage.as_ptr() as usize) & (align - 1);
        Ok(Self {
            storage,
            start,
            stride,
            len,
            template,
            filesz,
            descriptors: Default::default(),
        })
    }
    pub fn init(&mut self, data: &[u8]) {
        self.storage[self.start..self.start + self.filesz].copy_from_slice(data);
    }
    fn snapshot(&mut self) -> Template {
        let bytes = self.storage[self.start..self.start + self.filesz].to_vec();
        let starts = std::array::from_fn(|i| {
            self.storage.as_mut_ptr() as usize + self.start + i * self.stride
        });
        Template {
            starts,
            bytes,
            len: self.len,
        }
    }
    pub fn addr(&self, offset: usize) -> Result<usize> {
        ensure!(offset < self.len, "TLS 欄位超出範圍");
        Ok(self.storage.as_ptr() as usize + self.start + offset)
    }
    pub fn descriptor(&mut self, offset: usize, guest_base: Option<usize>) -> Result<usize> {
        let first = self.addr(offset)?;
        if let Some(d) = self.descriptors.get(&offset) {
            return Ok(d.as_ptr() as usize);
        }
        ensure!(self.descriptors.len() < 16384, "TLS 描述子過多");
        let mut entries = Box::new([(0, 0); COUNT + 1]);
        for (i, t) in THREADS.iter().enumerate() {
            let key = *t.get().context("TLS 工作執行緒未就緒")?;
            ensure!(
                key != 0 && !entries[..i].iter().any(|e| e.0 == key),
                "無法區分 TLS 執行緒"
            );
            let address = first + i * self.stride;
            entries[i] = (key, address.wrapping_sub(guest_base.unwrap_or(key)));
        }
        let arg = entries.as_ptr() as usize;
        self.descriptors.insert(offset, entries);
        Ok(arg)
    }
}

// TLSDESC 僅可改變回傳暫存器。比對失敗即停止，絕不借用其他執行緒的槽位。
#[cfg(target_arch = "aarch64")]
#[unsafe(naked)]
pub unsafe extern "C" fn resolve() {
    core::arch::naked_asm!(
        "stp x1,x2,[sp,#-16]!",
        "ldr x0,[x0,#8]",
        "cbz x0,5f",
        ".if {darwin}",
        "mrs x1,tpidrro_el0","and x1,x1,#-8",
        ".else","mrs x1,tpidr_el0",".endif",
        "2:","ldr x2,[x0]","cbz x2,5f","eor x2,x2,x1","cbz x2,3f",
        "add x0,x0,#16","b 2b",
        "3:","ldr x0,[x0,#8]","ldp x1,x2,[sp],#16","ret",
        "5:","brk #0",
        darwin=const cfg!(target_os="macos") as usize
    );
}
#[cfg(target_arch = "x86_64")]
#[unsafe(naked)]
pub unsafe extern "C" fn resolve() {
    core::arch::naked_asm!(
        "pushfq",
        "push rcx",
        "mov rcx,fs:[0]",
        "mov rax,[rax+8]",
        "2:",
        "cmp qword ptr [rax],0",
        "je 5f",
        "cmp [rax],rcx",
        "je 3f",
        "add rax,16",
        "jmp 2b",
        "3:",
        "mov rax,[rax+8]",
        "pop rcx",
        "popfq",
        "ret",
        "5:",
        "ud2"
    );
}
#[cfg(target_arch = "x86_64")]
pub unsafe extern "C" fn get_addr(index: *const usize) -> *mut u8 {
    if index.is_null() || !index.is_aligned() {
        return std::ptr::null_mut();
    }
    let (module, offset) = unsafe { (*index, *index.add(1)) };
    match MODULES.get().and_then(|m| m.get(module.wrapping_sub(1))) {
        Some(Some(t)) if offset < t.len => (t.starts[SLOT.get()] + offset) as *mut u8,
        _ => std::ptr::null_mut(),
    }
}
#[cfg(test)]
#[test]
fn template_and_zero_fill() {
    let mut block = Block::new(32, 2, 9, 32).unwrap();
    block.init(&[7, 9]);
    assert!(block.addr(0).unwrap().is_multiple_of(32));
    assert_eq!(&block.storage[block.start..block.start + 4], &[7, 9, 0, 0]);
    assert!(block.addr(9).is_err());
    assert!(Block::new(0, 5, 4, 8).is_err());
}
