//! Android 的 jmp_buf 長度在 x64 只有 11 個字組，不能用主機 libc 的配置。
//! 只允許助手同一條原生執行緒返回原先的 C 框架。工作階段沒有可變的
//! 訊號遮罩或訊號處理器，三組入口的效果相同，不將遮罩轉交給主機。
use super::{fail, threads};
use std::{
    hash::{BuildHasher, RandomState},
    sync::OnceLock,
};
#[cfg(target_arch = "aarch64")]
const WORDS: usize = 21;
#[cfg(target_arch = "x86_64")]
const WORDS: usize = 8;
static CHECK: OnceLock<RandomState> = OnceLock::new();
pub(super) fn initialize() {
    CHECK.get_or_init(RandomState::new);
}

fn tag(address: usize, words: &[usize; WORDS]) -> u64 {
    let Some(state) = CHECK.get() else { fail() };
    state.hash_one((threads::current(), address, words))
}

unsafe extern "C" fn finish(env: *mut usize) -> i32 {
    let record = unsafe { env.cast::<[usize; WORDS]>().read_unaligned() };
    unsafe {
        env.add(WORDS)
            .write_unaligned(tag(env as usize, &record) as usize)
    }
    0
}
// 在助手端複製後再核對，還原期間不再讀取來自 APK 的緩衝區。
unsafe extern "C" fn verify(env: *const usize, result: i32, out: *mut usize) -> i32 {
    let record = unsafe { env.cast::<[usize; WORDS]>().read_unaligned() };
    if tag(env as usize, &record) as usize != unsafe { env.add(WORDS).read_unaligned() } {
        fail()
    }
    unsafe { out.cast::<[usize; WORDS]>().write(record) }
    if result == 0 { 1 } else { result }
}

// 保留呼叫 sigsetjmp 的 C 端返回位址。正常返回 0，longjmp 由同一處傳回非零值。
#[unsafe(naked)]
pub(super) unsafe extern "C" fn save() {
    #[cfg(target_arch = "aarch64")]
    core::arch::naked_asm!(
        "stp x19,x20,[x0]", "stp x21,x22,[x0,#16]",
        "stp x23,x24,[x0,#32]", "stp x25,x26,[x0,#48]",
        "stp x27,x28,[x0,#64]", "stp x29,x30,[x0,#80]",
        "stp d8,d9,[x0,#96]", "stp d10,d11,[x0,#112]",
        "stp d12,d13,[x0,#128]", "stp d14,d15,[x0,#144]",
        "mov x9, sp", "str x9,[x0,#160]", "b {finish}",finish=sym finish
    );
    #[cfg(target_arch = "x86_64")]
    core::arch::naked_asm!(
        "mov [rdi],rbx","mov [rdi+8],rbp","mov [rdi+16],r12","mov [rdi+24],r13",
        "mov [rdi+32],r14","mov [rdi+40],r15","lea rax,[rsp+8]","mov [rdi+48],rax",
        "mov rax,[rsp]","mov [rdi+56],rax","jmp {finish}",finish=sym finish
    );
}

#[unsafe(naked)]
pub(super) unsafe extern "C" fn restore() -> ! {
    #[cfg(target_arch = "aarch64")]
    core::arch::naked_asm!(
        "sub sp, sp, #176", "mov x2, sp", "bl {verify}",
        "ldp x19,x20,[sp]", "ldp x21,x22,[sp,#16]",
        "ldp x23,x24,[sp,#32]", "ldp x25,x26,[sp,#48]",
        "ldp x27,x28,[sp,#64]", "ldp x29,x30,[sp,#80]",
        "ldp d8,d9,[sp,#96]", "ldp d10,d11,[sp,#112]",
        "ldp d12,d13,[sp,#128]", "ldp d14,d15,[sp,#144]",
        "ldr x9,[sp,#160]", "mov sp,x9", "ret",verify=sym verify
    );
    #[cfg(target_arch = "x86_64")]
    core::arch::naked_asm!(
        "sub rsp,72","mov rdx,rsp","call {verify}",
        "mov rbx,[rsp]","mov rbp,[rsp+8]","mov r12,[rsp+16]","mov r13,[rsp+24]",
        "mov r14,[rsp+32]","mov r15,[rsp+40]","mov rcx,[rsp+56]","mov rsp,[rsp+48]",
        "jmp rcx",verify=sym verify
    );
}
