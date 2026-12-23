//! NDK 的訊號集合使用客體位元寬度。助手的訊號處理器、遮罩和堆疊由主機管理，
//! 不允許 APK 更換。查詢回傳客體初始狀態，無法提供的操作回報 ENOTSUP。
use super::platform::errno;
type Mask = libc::c_ulong;

fn fail(code: i32) -> i32 {
    unsafe {
        *errno() = code;
    }
    -1
}
unsafe fn store(set: *mut Mask, word: Mask) -> i32 {
    if set.is_null() || !set.is_aligned() {
        return fail(14);
    }
    unsafe {
        set.write(word);
    }
    0
}
pub(super) unsafe extern "C" fn empty(set: *mut Mask) -> i32 {
    unsafe { store(set, 0) }
}
pub(super) unsafe extern "C" fn fill(set: *mut Mask) -> i32 {
    unsafe { store(set, Mask::MAX) }
}

#[repr(C)]
#[derive(Default)]
pub(super) struct Action {
    #[cfg(target_pointer_width = "64")]
    flags: i32,
    handler: usize,
    mask: Mask,
    #[cfg(target_pointer_width = "32")]
    flags: i32,
    restorer: usize,
}
pub(super) unsafe extern "C" fn action(sig: i32, new: *const Action, old: *mut Action) -> i32 {
    if !(1..=64).contains(&sig) || matches!(sig, 9 | 19) {
        return fail(22);
    }
    if !new.is_null() {
        return fail(95);
    }
    if !old.is_null() {
        if !old.is_aligned() {
            return fail(14);
        }
        unsafe { old.write(Action::default()) };
    }
    0
}
#[repr(C)]
pub(super) struct Stack {
    ptr: usize,
    flags: i32,
    size: usize,
}
pub(super) unsafe extern "C" fn altstack(new: *const Stack, old: *mut Stack) -> i32 {
    if !new.is_null() {
        return fail(95);
    }
    if !old.is_null() {
        if !old.is_aligned() {
            return fail(14);
        }
        unsafe {
            old.write(Stack {
                ptr: 0,
                flags: 2,
                size: 0,
            })
        };
    }
    0
}
