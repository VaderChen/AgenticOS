//! 背景工作只使用執行緒自己的 JNI 表格。參照異動交由主執行緒送出，
//! 保留單一父程序通道的訊息順序。尚無法從背景工作同步回呼 DEX。
use super::*;
use std::{cell::RefCell, sync::Mutex};
#[repr(C)]
struct Context {
    functions: JNIEnv,
    vm: *mut JavaVM,
    owner: usize,
    _table: Box<JNINativeInterface_>,
}
thread_local! {static ATTACHED: RefCell<Option<Box<Context>>>= const{RefCell::new(None)};}
static CHANGES: Mutex<Vec<([u8; 4], u32)>> = Mutex::new(Vec::new());
fn enqueue(tag: [u8; 4], obj: jobject) {
    let Some(id) = local_id(obj) else { return };
    let mut changes = CHANGES.lock().unwrap();
    if changes.len() >= 8192 {
        missing("背景全域參照異動過多")
    }
    changes.push((tag, id));
}
pub(super) fn flush(b: &mut Bridge<'_>) -> Result<()> {
    let pending = std::mem::take(&mut *CHANGES.lock().unwrap());
    for (tag, id) in pending {
        reference_command(b, &tag, id)?;
    }
    Ok(())
}
unsafe extern "system" fn keep(_: *mut JNIEnv, obj: jobject) -> jobject {
    if (obj as usize) >= ARRAY && local_id(obj).is_none() {
        return ptr::null_mut();
    }
    enqueue(*b"KEEP", obj);
    obj
}
unsafe extern "system" fn release(_: *mut JNIEnv, obj: jobject) {
    enqueue(*b"DROP", obj);
}
unsafe extern "system" fn vm(env: *mut JNIEnv, out: *mut *mut JavaVM) -> jint {
    if out.is_null() {
        return JNI_ERR;
    }
    unsafe {
        *out = (*env.cast::<Context>()).vm;
    }
    JNI_OK
}
unsafe extern "system" fn exception_check(_: *mut JNIEnv) -> jboolean {
    0
}
unsafe extern "system" fn no_exception(_: *mut JNIEnv) -> jthrowable {
    ptr::null_mut()
}
unsafe extern "system" fn clear(_: *mut JNIEnv) {}
pub(super) fn find(vm: *mut JavaVM, attach: bool) -> *mut c_void {
    let owner = crate::bionic::threads::current();
    ATTACHED.with_borrow_mut(|ctx| {
        if attach && !ctx.as_ref().is_some_and(|c| c.owner == owner && c.vm == vm) {
            let mut table: Box<JNINativeInterface_> = Box::new(unsafe { std::mem::zeroed() });
            table.GetVersion = Some(get_version);
            table.GetJavaVM = Some(self::vm);
            table.IsSameObject = Some(same);
            table.NewLocalRef = Some(copy_reference);
            table.DeleteLocalRef = Some(drop_reference);
            table.NewGlobalRef = Some(keep);
            table.DeleteGlobalRef = Some(release);
            table.NewWeakGlobalRef = Some(keep);
            table.DeleteWeakGlobalRef = Some(release);
            table.ExceptionCheck = Some(exception_check);
            table.ExceptionOccurred = Some(no_exception);
            table.ExceptionClear = Some(clear);
            table.guard_unavailable();
            *ctx = Some(Box::new(Context {
                functions: &*table,
                vm,
                owner,
                _table: table,
            }));
        }
        match ctx.as_deref_mut() {
            Some(c) if c.owner == owner && c.vm == vm => ptr::from_mut(&mut c.functions).cast(),
            _ => ptr::null_mut(),
        }
    })
}
pub(super) unsafe extern "system" fn attach(
    vm: *mut JavaVM,
    out: *mut *mut c_void,
    _: *mut c_void,
) -> jint {
    if out.is_null() || vm.is_null() {
        return JNI_ERR;
    }
    if crate::bionic::threads::current() == 1 {
        return unsafe { get_env(vm, out, JNI_VERSION_1_6) };
    }
    unsafe {
        *out = find(vm, true);
    }
    JNI_OK
}
pub(super) unsafe extern "system" fn detach(vm: *mut JavaVM) -> jint {
    if crate::bionic::threads::current() == 1 {
        return JNI_ERR;
    }
    if !find(vm, false).is_null() {
        ATTACHED.with_borrow_mut(|c| *c = None);
    }
    JNI_OK
}
