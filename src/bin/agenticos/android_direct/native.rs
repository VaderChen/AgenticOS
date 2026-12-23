//! 將單一已驗證的方法編成主機函式。只有編譯器可選擇呼叫目標。
//! APK 內的參照一律是物件編號，沒有指標轉型或動態連結。
use super::*;
use dynasmrt::{AssemblyOffset, DynamicLabel, DynasmApi, DynasmLabelApi, ExecutableBuffer, dynasm};
use std::any::Any;

// 區域暫存器、傳回值和暫存空間必須互不重疊。兩種指令集和暫停快照共用排列。
pub(super) const MAX_REGS: usize = 512;
pub const RESULT: usize = MAX_REGS;
pub const TEMP: usize = RESULT + 2;
pub const TARGET: usize = TEMP + 1;
const SLOTS: usize = TARGET + 1;
const _: () = assert!(SLOTS <= 4096);
#[repr(C)]
pub struct Frame<'a> {
    pub r: [u32; SLOTS],
    pub app: &'a mut App,
    error: Option<anyhow::Error>,
    high: u32,
    pub(super) returned: Option<Result<u64>>,
}

// 不保留程式頁、Rust 參照或原生地址。方法快取淘汰後可由相同 DEX 重建入口。
#[derive(Debug)]
pub(super) struct SavedCall {
    pub completions: Vec<concurrent::Completion>,
    pub key: Member,
    pub site: usize,
    pub registers: Box<[u32; SLOTS]>,
}
pub struct Method {
    pub(super) reused: std::cell::Cell<bool>,
    code: ExecutableBuffer,
    continuations: Vec<AssemblyOffset>,
    // 每個外部呼叫點的唯讀參數與機器碼同壽命。
    _bindings: Vec<Box<dyn Any>>,
    regs: usize,
    ins: usize,
}
impl Frame<'_> {
    pub fn wide(&self, i: usize) -> u64 {
        u64::from(self.r[i]) | u64::from(self.r[i + 1]) << 32
    }
    pub fn store(&mut self, i: usize, value: u64) {
        self.r[i] = value as u32;
        self.r[i + 1] = (value >> 32) as u32
    }
    pub fn return_high(&mut self, i: usize) {
        self.high = self.r[i + 1]
    }
}
impl Method {
    // 只計入快取擁有的機器碼及方法資料。已淘汰而仍在呼叫堆疊中的 Rc 會在返回後釋放。
    pub(super) fn cached_bytes(&self) -> usize {
        self.code.len()
            + self.continuations.capacity() * size_of::<AssemblyOffset>()
            + self._bindings.capacity() * size_of::<Box<dyn Any>>()
            + self
                ._bindings
                .iter()
                .map(|v| std::mem::size_of_val(v.as_ref()))
                .sum::<usize>()
    }
    pub(super) fn call(
        &self,
        app: &mut App,
        args: &[u32],
        resume: Option<(SavedCall, Result<u64>)>,
    ) -> Result<u64> {
        let mut frame = Frame {
            r: [0; SLOTS],
            app,
            error: None,
            high: 0,
            returned: None,
        };
        let offset = if let Some((saved, value)) = resume {
            ensure!(
                frame.app.call_stack.last() == Some(&saved.key),
                "恢復方法不一致"
            );
            frame.r = *saved.registers;
            frame.returned = Some(value);
            *self.continuations.get(saved.site).context("恢復點無效")?
        } else {
            ensure!(self.ins == args.len(), "DEX 參數數量不符");
            frame.r[self.regs - self.ins..self.regs].copy_from_slice(args);
            AssemblyOffset(0)
        };
        // SAFETY: 入口與返回固定使用 C ABI。位移經暫存器上限檢查，
        // 分支只能指向已定義的指令邊界。執行期間不會寫入或釋放程式頁。
        let entry: extern "C" fn(&mut Frame) -> u32 =
            unsafe { std::mem::transmute(self.code.ptr(offset)) };
        let value = entry(&mut frame);
        if let Some(e) = frame.error {
            return Err(e);
        }
        Ok(u64::from(value) | u64::from(frame.high) << 32)
    }
}

#[cfg(any(test, target_arch = "aarch64"))]
mod arm64 {
    use super::*;
    use dynasmrt::aarch64::Assembler;
    macro_rules! emit {
        ($a:ident, [$($arm:tt)*], [$($x64:tt)*]) => {dynasm!($a ; .arch aarch64 $($arm)*)};
    }
    include!("emit.rs");
}
#[cfg(any(test, target_arch = "x86_64"))]
mod x64 {
    use super::*;
    use dynasmrt::x64::Assembler;
    macro_rules! emit {
        ($a:ident, [$($arm:tt)*], [$($x64:tt)*]) => {dynasm!($a ; .arch x64 $($x64)*)};
    }
    include!("emit.rs");
}
#[cfg(target_arch = "aarch64")]
pub use arm64::Emitter;
#[cfg(target_arch = "x86_64")]
pub use x64::Emitter;

#[cfg(test)]
mod tests {
    use super::*;
    use capstone::prelude::*;

    #[test]
    fn both_instruction_sets() -> Result<()> {
        // 只反組譯異架構，絕不在本機執行異架構的指令。
        macro_rules! check {
            ($backend:ident,$cs:expr,$call:expr,$branch:expr) => {{
                let mut e = $backend::Emitter::new()?;
                e.mark(0)?;
                e.constant(0, 0x7f012345);
                e.copy(MAX_REGS - 1, 0);
                e.copy(RESULT, MAX_REGS - 1);
                e.copy(1, RESULT);
                for op in [0, 1, 2, 5, 6, 7, 8, 9, 10] {
                    e.integer(op, 0, 0, 1)?;
                }
                e.jump(1, 2, Some((0, 0, 1)))?;
                e.checkpoint(0);
                e.helper(|f| f.app.tick());
                e.mark(3)?;
                e.ret(1);
                let method = e.finish(MAX_REGS, 0)?;
                let cs = $cs;
                let bytes = &method.code[..];
                let decoded = cs.disasm_all(bytes, 0).unwrap();
                assert_eq!(
                    decoded.iter().map(|i| i.bytes().len()).sum::<usize>(),
                    bytes.len()
                );
                let ops = decoded
                    .iter()
                    .map(|i| i.mnemonic().unwrap())
                    .collect::<Vec<_>>();
                assert!(ops.contains(&"ret"));
                assert_eq!(method.continuations.len(), 1);
                let resume = decoded
                    .iter()
                    .find(|insn| insn.address() == method.continuations[0].0 as u64)
                    .unwrap();
                assert_eq!(resume.mnemonic(), ops.first().copied());
                assert!(matches!(ops.last(), Some(&"jmp" | &"b")));
                assert!(ops.contains(&$call) && ops.contains(&$branch));
            }};
        }
        check!(
            x64,
            Capstone::new()
                .x86()
                .mode(arch::x86::ArchMode::Mode64)
                .build()
                .unwrap(),
            "call",
            "je"
        );
        check!(
            arm64,
            Capstone::new()
                .arm64()
                .mode(arch::arm64::ArchMode::Arm)
                .build()
                .unwrap(),
            "blr",
            "b.eq"
        );
        Ok(())
    }
    #[test]
    #[ignore = "需先產生 control.apk"]
    fn high_register_and_resume() -> Result<()> {
        let mut app = compatibility_tests::fixture()?;
        let mut e = Emitter::new()?;
        e.mark(0)?;
        e.constant(RESULT, 1);
        e.copy(256, MAX_REGS - 1);
        let site = e.checkpoint(1);
        e.mark(1)?;
        e.integer(0, 0, 256, RESULT)?;
        e.ret(0);
        let method = e.finish(MAX_REGS, 1)?;
        assert_eq!(method.call(&mut app, &[40], None)?, 41);
        let key = Member::new("Ldemo;", "count", "(I)I");
        app.call_stack.push(key.clone());
        let mut registers = Box::new([0; SLOTS]);
        registers[256] = 39;
        registers[RESULT] = 3;
        let saved = SavedCall {
            key,
            site,
            registers,
            completions: Vec::new(),
        };
        assert_eq!(method.call(&mut app, &[], Some((saved, Ok(0))))?, 42);
        Ok(())
    }
    #[test]
    fn invalid_branch() {
        let mut e = Emitter::new().unwrap();
        e.jump(0, 3, None).unwrap();
        assert!(e.finish(1, 0).is_err());
    }
}
