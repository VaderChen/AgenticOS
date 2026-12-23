//! JNI 相容的 C 函式表。只有平台與 APK 原本宣告的類別及 native 方法能完成註冊。
//! jni-sys 僅提供 jni.h 的資料結構。沒有 JNI_CreateJavaVM 或任何 Java 執行引擎。
use crate::wire::{self, Key, Param, Signature};
use anyhow::{Context, Result, bail, ensure};
use jni_sys::*;
use std::{
    collections::HashMap,
    ffi::{CStr, c_char, c_void},
    fs::File,
    io::{Read, Write},
    ptr,
};

mod direct;
mod strings;
mod worker;
const ARRAY: usize = 0x10000;
const LOCAL: usize = 0x40000;
const EXCEPTION: usize = 0x30000;
struct Array {
    id: u32,
    kind: u8,
    words: Vec<u32>,
    wide: Vec<u64>,
    shorts: Vec<u16>,
    bytes: Vec<u8>,
}
impl Array {
    fn new(id: u32, kind: u8, n: usize) -> Result<Self> {
        ensure!(
            wire::PRIMITIVES.contains(&kind)
                && n <= if kind == b'B' { wire::MAX_BYTES } else { 65536 },
            "JNI 陣列大小或型別錯誤"
        );
        let mut a = Self {
            id,
            kind,
            words: vec![],
            wide: vec![],
            shorts: vec![],
            bytes: vec![],
        };
        match kind {
            b'B' | b'Z' => a.bytes.resize(n, 0),
            b'C' | b'S' => a.shorts.resize(n, 0),
            b'J' | b'D' => a.wide.resize(n, 0),
            _ => a.words.resize(n, 0),
        }
        Ok(a)
    }
    fn len(&self) -> usize {
        match self.kind {
            b'B' | b'Z' => self.bytes.len(),
            b'C' | b'S' => self.shorts.len(),
            b'J' | b'D' => self.wide.len(),
            _ => self.words.len(),
        }
    }
    fn data(&mut self) -> *mut c_void {
        match self.kind {
            b'B' | b'Z' => self.bytes.as_mut_ptr().cast(),
            b'C' | b'S' => self.shorts.as_mut_ptr().cast(),
            b'J' | b'D' => self.wide.as_mut_ptr().cast(),
            _ => self.words.as_mut_ptr().cast(),
        }
    }
    // DEX 窄型別使用一個暫存器，寬型別分成兩個。回讀不可移動 JNI 借出的位址。
    fn refresh(&mut self, io: &mut impl Read) -> Result<()> {
        if self.kind == b'B' {
            io.read_exact(&mut self.bytes)?;
            return Ok(());
        }
        let low = wire::read_words(io, self.len())?;
        match self.kind {
            b'Z' => {
                for (slot, v) in self.bytes.iter_mut().zip(low) {
                    *slot = u8::from(v != 0);
                }
            }
            b'C' | b'S' => {
                for (slot, v) in self.shorts.iter_mut().zip(low) {
                    *slot = v as u16;
                }
            }
            b'J' | b'D' => {
                let high = wire::read_words(io, self.len())?;
                for (slot, (l, h)) in self.wide.iter_mut().zip(low.into_iter().zip(high)) {
                    *slot = u64::from(l) | (u64::from(h) << 32);
                }
            }
            _ => self.words.copy_from_slice(&low),
        }
        Ok(())
    }
    fn send(&self, io: &mut impl Write) -> Result<()> {
        match self.kind {
            b'B' => io.write_all(&self.bytes)?,
            b'Z' => wire::write_words(
                io,
                &self
                    .bytes
                    .iter()
                    .map(|&v| u32::from(v != 0))
                    .collect::<Vec<_>>(),
            )?,
            b'C' => wire::write_words(
                io,
                &self.shorts.iter().map(|&v| v as u32).collect::<Vec<_>>(),
            )?,
            b'S' => wire::write_words(
                io,
                &self
                    .shorts
                    .iter()
                    .map(|&v| v as i16 as u32)
                    .collect::<Vec<_>>(),
            )?,
            b'J' | b'D' => {
                for shift in [0, 32] {
                    wire::write_words(
                        io,
                        &self
                            .wide
                            .iter()
                            .map(|n| (*n >> shift) as u32)
                            .collect::<Vec<_>>(),
                    )?;
                }
            }
            _ => wire::write_words(io, &self.words)?,
        }
        Ok(())
    }
}
#[repr(C)]
struct Invoke {
    functions: JavaVM,
    env: *mut JNIEnv,
}
// 助手本身的錯誤不可被 DEX 當成 Java 例外處理。
#[derive(Clone, PartialEq, Eq, Debug)]
enum Pending {
    Fault(String),
    Callback(u32),
    Reference { slot: u32, id: u32 },
    Java { class: String, units: Vec<u16> },
}
impl From<String> for Pending {
    fn from(value: String) -> Self {
        Self::Fault(value)
    }
}
impl From<&str> for Pending {
    fn from(value: &str) -> Self {
        Self::Fault(value.to_owned())
    }
}
#[repr(C)]
struct Bridge<'a> {
    functions: JNIEnv,
    invoke: Invoke,
    io: &'a mut &'static File,
    executable: &'a dyn Fn(usize) -> bool,
    lookup: &'a dyn Fn(&Key) -> Option<usize>,
    classes: Vec<String>,
    members: Vec<([u8; 4], Key)>,
    methods: HashMap<Key, usize>,
    nesting: usize,
    class: usize,
    arrays: Vec<Array>,
    direct: HashMap<u32, direct::Direct>,
    strings: strings::Strings,
    pending: Option<Pending>,
    caught: Vec<Pending>,
    frames: Vec<usize>,
}

// 固定表格存活到助手結束。JNIEnv 指向第一個欄位，不能由父程序提供任意指標。
unsafe fn state<'a>(env: *mut JNIEnv) -> &'a mut Bridge<'a> {
    unsafe { &mut *env.cast::<Bridge<'a>>() }
}
fn version(v: i32) -> bool {
    matches!(
        v,
        JNI_VERSION_1_1 | JNI_VERSION_1_2 | JNI_VERSION_1_4 | JNI_VERSION_1_6
    )
}
unsafe extern "system" fn get_env(vm: *mut JavaVM, out: *mut *mut c_void, v: i32) -> i32 {
    if out.is_null() {
        return JNI_ERR;
    }
    if crate::bionic::threads::current() != 1 {
        let env = worker::find(vm, false);
        unsafe {
            *out = if version(v) { env } else { ptr::null_mut() };
        }
        return if env.is_null() {
            JNI_EDETACHED
        } else if version(v) {
            JNI_OK
        } else {
            JNI_EVERSION
        };
    }
    if !version(v) {
        unsafe { *out = ptr::null_mut() };
        return JNI_EVERSION;
    }
    unsafe {
        *out = (*vm.cast::<Invoke>()).env.cast();
    }
    JNI_OK
}
unsafe extern "system" fn get_interface(env: *mut JNIEnv, out: *mut *mut JavaVM) -> i32 {
    if out.is_null() {
        return JNI_ERR;
    }
    unsafe {
        *out = ptr::addr_of_mut!((*env.cast::<Bridge>()).invoke.functions);
    }
    JNI_OK
}
unsafe extern "system" fn get_version(_: *mut JNIEnv) -> i32 {
    JNI_VERSION_1_6
}

unsafe fn string(p: *const c_char) -> Result<String> {
    ensure!(!p.is_null(), "JNI 字串為空");
    let n = unsafe { libc::strnlen(p, 4097) };
    ensure!((1..=4096).contains(&n), "JNI 名稱長度無效");
    let data = unsafe { std::slice::from_raw_parts(p.cast(), n + 1) };
    Ok(CStr::from_bytes_with_nul(data)?.to_str()?.to_owned())
}
impl Bridge<'_> {
    fn query(&mut self, tag: &[u8; 4], key: &Key) -> Result<()> {
        self.io.write_all(tag)?;
        key.write(self.io)?;
        ensure!(
            wire::word(self.io)? == 1,
            "找不到 JNI 宣告 {}.{}{}",
            key.class,
            key.name,
            key.sig
        );
        Ok(())
    }
    fn class_id(&mut self, class: String) -> Result<usize> {
        if let Some(i) = self.classes.iter().position(|c| c == &class) {
            return Ok(i + 1);
        }
        ensure!(self.classes.len() < 4096, "JNI 類別過多");
        let key = Key {
            class,
            name: String::new(),
            sig: String::new(),
        };
        self.query(b"TYPE", &key)?;
        self.classes.push(key.class);
        Ok(self.classes.len())
    }
    fn class_name(&self, handle: jclass) -> Result<&str> {
        self.classes
            .get((handle as usize).wrapping_sub(1))
            .map(String::as_str)
            .context("JNI 類別編號無效")
    }
    fn check(&mut self) -> Result<()> {
        match self.pending.take() {
            Some(Pending::Callback(_) | Pending::Reference { .. }) => bail!("JNI 載入回呼拋出例外"),
            Some(Pending::Fault(reason)) => bail!("{reason}"),
            Some(Pending::Java { class, units }) => {
                bail!("JNI 載入例外 {class} {}", String::from_utf16_lossy(&units))
            }
            None => {}
        }
        Ok(())
    }
    fn array(&mut self, handle: jarray, kind: u8) -> Option<&mut Array> {
        let index = (handle as usize).wrapping_sub(ARRAY);
        let arr = self
            .arrays
            .get_mut(index)
            .filter(|a| kind == b'*' || kind == 0 || kind == a.kind);
        if arr.is_none() {
            self.pending = Some("JNI 陣列編號或型別無效".into());
        }
        arr
    }
}

unsafe extern "system" fn find_class(env: *mut JNIEnv, name: *const c_char) -> jclass {
    let b = unsafe { state(env) };
    match unsafe { string(name) }.and_then(|s| b.class_id(s)) {
        Ok(index) => index as jclass,
        Err(e) => {
            b.pending = Some(e.to_string().into());
            ptr::null_mut()
        }
    }
}
unsafe extern "system" fn superclass(env: *mut JNIEnv, class: jclass) -> jclass {
    let b = unsafe { state(env) };
    let result = (|| -> Result<usize> {
        let key = Key {
            class: b.class_name(class)?.to_owned(),
            name: String::new(),
            sig: String::new(),
        };
        b.query(b"SUPR", &key)?;
        let name = wire::text(b.io)?;
        if name.is_empty() {
            Ok(0)
        } else {
            b.class_id(name)
        }
    })();
    match result {
        Ok(n) => n as jclass,
        Err(e) => {
            b.pending = Some(e.to_string().into());
            ptr::null_mut()
        }
    }
}
unsafe fn member_id(
    tag: [u8; 4],
    env: *mut JNIEnv,
    class: jclass,
    name: *const c_char,
    sig: *const c_char,
) -> usize {
    let b = unsafe { state(env) };
    let result = (|| -> Result<usize> {
        let key = Key {
            class: b.class_name(class)?.to_owned(),
            name: unsafe { string(name)? },
            sig: unsafe { string(sig)? },
        };
        if let Some(i) = b.members.iter().position(|(t, k)| *t == tag && k == &key) {
            return Ok(i + 1);
        }
        ensure!(b.members.len() < 4096, "JNI 成員過多");
        b.query(&tag, &key)?;
        b.members.push((tag, key));
        Ok(b.members.len())
    })();
    match result {
        Ok(index) => index,
        Err(e) => {
            b.pending = Some(e.to_string().into());
            0
        }
    }
}
macro_rules! member_lookup {
    ($entry:ident, $tag:literal, $id:ty) => {
        unsafe extern "system" fn $entry(
            env: *mut JNIEnv,
            class: jclass,
            name: *const c_char,
            sig: *const c_char,
        ) -> $id {
            unsafe { member_id(*$tag, env, class, name, sig) as $id }
        }
    };
}
member_lookup!(get_field, b"FLD?", jfieldID);
member_lookup!(get_static_field, b"SFD?", jfieldID);

unsafe fn read_static(env: *mut JNIEnv, class: jclass, id: jfieldID, sig: &str) -> u64 {
    let b = unsafe { state(env) };
    let result = (|| -> Result<u64> {
        let (tag, key) = b
            .members
            .get((id as usize).wrapping_sub(1))
            .context("無效的 JNI 欄位識別碼")?;
        ensure!(
            tag == b"SFD?"
                && key.class == b.class_name(class)?
                && (key.sig == sig || (sig == "L" && key.sig.starts_with(['L', '[']))),
            "JNI 靜態欄位型別不符"
        );
        b.io.write_all(b"GETS")?;
        key.write(b.io)?;
        let n = u64::from(wire::word(b.io)?) | u64::from(wire::word(b.io)?) << 32;
        let array = primitive_array(&key.sig);
        field_value(b, n, sig.as_bytes()[0], array)
    })();
    result.unwrap_or_else(|e| {
        b.pending = Some(e.to_string().into());
        0
    })
}
fn instance_value(b: &mut Bridge<'_>, obj: jobject, id: jfieldID, kind: u8) -> Result<u64> {
    let receiver = local_id(obj).context("缺少 JNI 欄位接收者")?;
    let (tag, key) = b
        .members
        .get((id as usize).wrapping_sub(1))
        .context("JNI 欄位編號無效")?;
    ensure!(
        tag == b"FLD?"
            && (key.sig.as_bytes().first() == Some(&kind)
                || (kind == b'L' && key.sig.starts_with('['))),
        "JNI 欄位宣告不符"
    );
    b.io.write_all(b"GETI")?;
    key.write(b.io)?;
    wire::put(b.io, receiver)?;
    let n = u64::from(wire::word(b.io)?) | u64::from(wire::word(b.io)?) << 32;
    let array = primitive_array(&key.sig);
    field_value(b, n, kind, array)
}
use wire::primitive_array;
fn field_value(b: &mut Bridge<'_>, n: u64, kind: u8, array: Option<u8>) -> Result<u64> {
    if kind != b'L' || n == 0 {
        return Ok(n);
    }
    ensure!(n < wire::OBJECT_LIMIT as u64, "JNI 欄位參照超限");
    if let Some(kind) = array {
        let id = n as u32;
        if let Some(i) = b.arrays.iter().position(|a| a.id == id && a.kind == kind) {
            return Ok((ARRAY + i) as u64);
        }
        ensure!(b.arrays.len() < wire::MAX_ARRAYS, "JNI 陣列過多");
        reference_command(b, b"ABUF", id)?;
        wire::put(b.io, u32::from(kind))?;
        let count = wire::word(b.io)? as usize;
        let mut a = Array::new(id, kind, count)?;
        a.refresh(b.io)?;
        let handle = ARRAY + b.arrays.len();
        b.arrays.push(a);
        return Ok(handle as u64);
    }
    Ok(LOCAL as u64 + n)
}
fn instance_set(b: &mut Bridge<'_>, obj: jobject, id: jfieldID, kind: u8, bits: u64) -> Result<()> {
    let receiver = local_id(obj).context("缺少 JNI 欄位接收者")?;
    let (tag, key) = b
        .members
        .get((id as usize).wrapping_sub(1))
        .context("JNI 欄位編號無效")?;
    ensure!(
        tag == b"FLD?"
            && (key.sig.as_bytes().first() == Some(&kind)
                || kind == b'L' && key.sig.starts_with('[')),
        "JNI 欄位寫入型別不符"
    );
    let value = if kind == b'L' {
        u64::from(object_value(b, bits as jobject)?)
    } else {
        bits
    };
    b.io.write_all(b"SETI")?;
    key.write(b.io)?;
    wire::put(b.io, receiver)?;
    b.io.write_all(&value.to_le_bytes())?;
    ensure!(wire::word(b.io)? == 1, "不允許寫入該 JNI 欄位");
    Ok(())
}
macro_rules! instance_setter {
    ($name:ident,$sig:literal,$ty:ty,$convert:expr) => {
        unsafe extern "system" fn $name(env: *mut JNIEnv, obj: jobject, id: jfieldID, value: $ty) {
            let b = unsafe { state(env) };
            if b.pending.is_none()
                && let Err(err) = instance_set(b, obj, id, $sig, ($convert)(value))
            {
                b.pending = Some(err.to_string().into());
            }
        }
    };
}
instance_setter!(set_bool, b'Z', jboolean, |v| u64::from(v != 0));
instance_setter!(set_byte, b'B', jbyte, |v| v as i32 as u32 as u64);
instance_setter!(set_char, b'C', jchar, |v| v as u64);
instance_setter!(set_short, b'S', jshort, |v| v as i32 as u32 as u64);
instance_setter!(set_int, b'I', jint, |v| v as u32 as u64);
instance_setter!(set_long, b'J', jlong, |v| v as u64);
instance_setter!(set_float, b'F', jfloat, |v: f32| u64::from(v.to_bits()));
instance_setter!(set_double, b'D', jdouble, f64::to_bits);
instance_setter!(set_object, b'L', jobject, |v| v as usize as u64);
macro_rules! instance_getter {
    ($name:ident,$sig:literal,$ty:ty,$convert:expr) => {
        unsafe extern "system" fn $name(env: *mut JNIEnv, obj: jobject, id: jfieldID) -> $ty {
            let b = unsafe { state(env) };
            let bits = instance_value(b, obj, id, $sig).unwrap_or_else(|e| {
                b.pending = Some(e.to_string().into());
                0
            });
            ($convert)(bits)
        }
    };
}
instance_getter!(instance_bool, b'Z', jboolean, |v| v as jboolean);
instance_getter!(instance_byte, b'B', jbyte, |v| v as jbyte);
instance_getter!(instance_char, b'C', jchar, |v| v as jchar);
instance_getter!(instance_short, b'S', jshort, |v| v as jshort);
instance_getter!(instance_int, b'I', jint, |v| v as jint);
instance_getter!(instance_long, b'J', jlong, |v| v as jlong);
instance_getter!(instance_float, b'F', jfloat, |v| f32::from_bits(v as u32));
instance_getter!(instance_double, b'D', jdouble, f64::from_bits);
instance_getter!(instance_object, b'L', jobject, |v| v as jobject);
macro_rules! static_getter {
    ($name:ident,$sig:literal,$ty:ty,$convert:expr) => {
        unsafe extern "system" fn $name(env: *mut JNIEnv, class: jclass, id: jfieldID) -> $ty {
            let bits = unsafe { read_static(env, class, id, $sig) };
            ($convert)(bits)
        }
    };
}
static_getter!(get_object, "L", jobject, |v| v as jobject);
static_getter!(get_bool, "Z", jboolean, |v| v as jboolean);
static_getter!(get_byte, "B", jbyte, |v| v as jbyte);
static_getter!(get_char, "C", jchar, |v| v as jchar);
static_getter!(get_short, "S", jshort, |v| v as jshort);
static_getter!(get_int, "I", jint, |v| v as jint);
static_getter!(get_long, "J", jlong, |v| v as jlong);
static_getter!(get_float, "F", jfloat, |v| f32::from_bits(v as u32));
static_getter!(get_double, "D", jdouble, f64::from_bits);
member_lookup!(get_method, b"MTH?", jmethodID);
member_lookup!(get_static_method, b"STM?", jmethodID);
unsafe extern "system" fn register(
    env: *mut JNIEnv,
    class: jclass,
    methods: *const JNINativeMethod,
    n: jint,
) -> jint {
    let b = unsafe { state(env) };
    let result = (|| -> Result<()> {
        ensure!(
            (1..=4096).contains(&n)
                && !methods.is_null()
                && methods.is_aligned()
                && b.methods.len() + n as usize <= 4096,
            "JNI 註冊表過大或無效"
        );
        let class = b.class_name(class)?.to_owned();
        let mut checked = Vec::new();
        for entry in unsafe { std::slice::from_raw_parts(methods, n as usize) } {
            let name = unsafe { string(entry.name) }?;
            let sig = unsafe { string(entry.signature) }?;
            // Android 舊版 FastNative 在簽章前加驚嘆號，函式的 C 呼叫慣例相同。
            let sig = sig.strip_prefix('!').unwrap_or(&sig).to_owned();
            let key = Key {
                class: class.clone(),
                name,
                sig,
            };
            let address = entry.fnPtr as usize;
            ensure!((b.executable)(address), "JNI 方法入口不在可執行區段");
            b.query(b"BIND", &key)?;
            checked.push((key, address));
        }
        b.methods.extend(checked);
        Ok(())
    })();
    match result {
        Ok(()) => JNI_OK,
        Err(e) => {
            b.pending = Some(e.to_string().into());
            JNI_ERR
        }
    }
}
unsafe extern "system" fn unregister(env: *mut JNIEnv, class: jclass) -> jint {
    let b = unsafe { state(env) };
    let Ok(name) = b.class_name(class).map(str::to_owned) else {
        return JNI_ERR;
    };
    b.methods.retain(|k, _| k.class != name);
    JNI_OK
}
unsafe extern "system" fn same(_: *mut JNIEnv, a: jobject, b: jobject) -> jboolean {
    (a == b) as u8
}
unsafe extern "system" fn copy_reference(_: *mut JNIEnv, obj: jobject) -> jobject {
    obj
}
unsafe extern "system" fn drop_reference(_: *mut JNIEnv, _: jobject) {}
fn local_id(obj: jobject) -> Option<u32> {
    let id = (obj as usize).checked_sub(LOCAL)?;
    (1..wire::OBJECT_LIMIT).contains(&id).then_some(id as u32)
}
fn reference_command(b: &mut Bridge<'_>, tag: &[u8; 4], id: u32) -> Result<()> {
    b.io.write_all(tag)?;
    wire::put(b.io, id)
}
unsafe extern "system" fn global(env: *mut JNIEnv, obj: jobject) -> jobject {
    if let Some(id) = local_id(obj) {
        let b = unsafe { state(env) };
        if let Err(e) = reference_command(b, b"KEEP", id) {
            b.pending = Some(e.to_string().into());
            return ptr::null_mut();
        }
        return obj;
    }
    if (obj as usize) >= ARRAY {
        unsafe { state(env) }.pending = Some("JNI 目前只保留類別的全域參照".into());
        return ptr::null_mut();
    }
    obj
}
unsafe extern "system" fn assignable(env: *mut JNIEnv, src: jclass, target: jclass) -> jboolean {
    let b = unsafe { state(env) };
    let result = (|| -> Result<jboolean> {
        let src = b.class_name(src)?.to_owned();
        let target = b.class_name(target)?.to_owned();
        b.io.write_all(b"ASGN")?;
        wire::send(b.io, &src)?;
        wire::send(b.io, &target)?;
        Ok((wire::word(b.io)? != 0).into())
    })();
    result.unwrap_or_else(|e| {
        b.pending = Some(e.to_string().into());
        0
    })
}
unsafe extern "system" fn instance_of(env: *mut JNIEnv, obj: jobject, target: jclass) -> jboolean {
    // JNI 允許將 null 轉型為任意參照型別。
    if obj.is_null() {
        return JNI_TRUE;
    }
    let source = unsafe { object_class(env, obj) };
    if source.is_null() {
        return JNI_FALSE;
    }
    unsafe { assignable(env, source, target) }
}
unsafe extern "system" fn object_class(env: *mut JNIEnv, obj: jobject) -> jclass {
    let b = unsafe { state(env) };
    if obj as usize == crate::bionic::assets::HANDLE {
        return unsafe { find_class(env, c"android/content/res/AssetManager".as_ptr()) };
    }
    if b.strings.units(obj).is_some() {
        return unsafe { find_class(env, c"java/lang/String".as_ptr()) };
    }
    if let Some(id) = local_id(obj) {
        let result = (|| -> Result<usize> {
            reference_command(b, b"CLAS", id)?;
            let ty = wire::text(b.io)?;
            b.class_id(ty)
        })();
        return match result {
            Ok(class) => class as jclass,
            Err(e) => {
                b.pending = Some(e.to_string().into());
                ptr::null_mut()
            }
        };
    }
    if let Some(array) = b.arrays.get((obj as usize).wrapping_sub(ARRAY)) {
        let tag = format!("[{}", array.kind as char);
        return match b.class_id(tag) {
            Ok(class) => class as jclass,
            Err(e) => {
                b.pending = Some(e.to_string().into());
                ptr::null_mut()
            }
        };
    }
    if b.class_name(obj).is_ok() {
        return unsafe { find_class(env, c"java/lang/Class".as_ptr()) };
    }
    b.pending = Some("JNI 無法取得物件類別".into());
    ptr::null_mut()
}
unsafe extern "system" fn ensure_capacity(env: *mut JNIEnv, count: jint) -> jint {
    if !(0..=65536).contains(&count) {
        unsafe { state(env) }.pending = Some("JNI 區域參照容量超限".into());
        return JNI_ERR;
    }
    JNI_OK
}
unsafe extern "system" fn push_frame(env: *mut JNIEnv, count: jint) -> jint {
    if unsafe { ensure_capacity(env, count) } != JNI_OK {
        return JNI_ERR;
    }
    let b = unsafe { state(env) };
    if b.frames.len() >= 64 {
        b.pending = Some("JNI 參照框架過深".into());
        return JNI_ERR;
    }
    if let Err(e) = b.io.write_all(b"PUSH") {
        b.pending = Some(e.to_string().into());
        return JNI_ERR;
    }
    b.frames.push(b.strings.mark());
    JNI_OK
}
unsafe extern "system" fn pop_frame(env: *mut JNIEnv, result: jobject) -> jobject {
    let b = unsafe { state(env) };
    let Some(mark) = b.frames.pop() else {
        b.pending = Some("缺少 JNI 區域框架".into());
        return ptr::null_mut();
    };
    if let Err(e) = reference_command(b, b"POP!", local_id(result).unwrap_or(0)) {
        b.pending = Some(e.to_string().into());
        return ptr::null_mut();
    }
    b.strings.release_since(mark, result);
    result
}
unsafe extern "system" fn exception_check(env: *mut JNIEnv) -> u8 {
    unsafe { state(env) }.pending.is_some() as u8
}
unsafe extern "system" fn exception_clear(env: *mut JNIEnv) {
    unsafe { state(env) }.pending = None;
}
unsafe extern "system" fn exception_occurred(env: *mut JNIEnv) -> jthrowable {
    let b = unsafe { state(env) };
    let Some(reason) = &b.pending else {
        return ptr::null_mut();
    };
    if let Pending::Reference { id, .. } = reason {
        return (LOCAL + *id as usize) as jthrowable;
    }
    if let Some(i) = b.caught.iter().position(|s| s == reason) {
        return (EXCEPTION + i) as jthrowable;
    }
    if b.caught.len() >= 256 {
        return ptr::null_mut();
    }
    let i = b.caught.len();
    b.caught.push(reason.clone());
    (EXCEPTION + i) as jthrowable
}
unsafe extern "system" fn throw_new(env: *mut JNIEnv, class: jclass, msg: *const c_char) -> jint {
    let b = unsafe { state(env) };
    if b.pending.is_some() {
        return JNI_ERR;
    }
    let make = || -> Result<Pending> {
        let class = b.class_name(class)?.to_owned();
        let units = if msg.is_null() {
            vec![]
        } else {
            let n = unsafe { libc::strnlen(msg, 4097) };
            ensure!(n <= 4096, "JNI 例外訊息過長");
            strings::decode(unsafe { std::slice::from_raw_parts(msg.cast(), n) })?
        };
        Ok(Pending::Java { class, units })
    };
    match make() {
        Ok(p) => {
            b.pending = Some(p);
            JNI_OK
        }
        Err(e) => {
            b.pending = Some(e.to_string().into());
            JNI_ERR
        }
    }
}
unsafe extern "system" fn throw(env: *mut JNIEnv, error: jthrowable) -> jint {
    let b = unsafe { state(env) };
    if let Some(id) = local_id(error) {
        if b.pending.is_some() {
            return JNI_ERR;
        }
        // 先由執行器驗證參照的擁有權與 Throwable 型別，再把例外留在這次呼叫的表內。
        match reference_command(b, b"EXOB", id).and_then(|_| wire::word(b.io)) {
            Ok(slot) => {
                b.pending = Some(Pending::Reference { slot, id });
                return JNI_OK;
            }
            Err(err) => {
                b.pending = Some(err.to_string().into());
                return JNI_ERR;
            }
        }
    }
    let Some(reason) = b.caught.get((error as usize).wrapping_sub(EXCEPTION)) else {
        if b.pending.is_none() {
            b.pending = Some("JNI Throw 缺少當前呼叫的例外參照".into())
        }
        return JNI_ERR;
    };
    b.pending = Some(reason.clone());
    JNI_OK
}
fn new_array(b: &mut Bridge<'_>, kind: u8, n: jsize) -> jarray {
    let mut make = || -> Result<jarray> {
        let len = usize::try_from(n).context("JNI 陣列長度為負數")?;
        ensure!(
            b.arrays.len() < wire::MAX_ARRAYS
                && len <= if kind == b'B' { wire::MAX_BYTES } else { 65536 },
            "JNI 陣列超限"
        );
        b.io.write_all(b"ANEW")?;
        wire::put(b.io, kind.into())?;
        wire::put(b.io, n as u32)?;
        let id = wire::word(b.io)?;
        ensure!(
            (1..wire::OBJECT_LIMIT).contains(&(id as usize)),
            "無效的 JNI 陣列編號"
        );
        let handle = ARRAY + b.arrays.len();
        b.arrays.push(Array::new(id, kind, len)?);
        Ok(handle as jarray)
    };
    make().unwrap_or_else(|e| {
        b.pending = Some(e.to_string().into());
        ptr::null_mut()
    })
}
unsafe extern "system" fn new_bools(env: *mut JNIEnv, n: jsize) -> jarray {
    new_array(unsafe { state(env) }, b'Z', n)
}
unsafe extern "system" fn new_chars(env: *mut JNIEnv, n: jsize) -> jarray {
    new_array(unsafe { state(env) }, b'C', n)
}
unsafe extern "system" fn new_shorts(env: *mut JNIEnv, n: jsize) -> jarray {
    new_array(unsafe { state(env) }, b'S', n)
}
unsafe extern "system" fn new_bytes(env: *mut JNIEnv, n: jsize) -> jbyteArray {
    new_array(unsafe { state(env) }, b'B', n)
}
unsafe extern "system" fn new_ints(env: *mut JNIEnv, n: jsize) -> jintArray {
    new_array(unsafe { state(env) }, b'I', n)
}
unsafe extern "system" fn new_longs(env: *mut JNIEnv, n: jsize) -> jlongArray {
    new_array(unsafe { state(env) }, b'J', n)
}
unsafe extern "system" fn new_doubles(env: *mut JNIEnv, n: jsize) -> jdoubleArray {
    new_array(unsafe { state(env) }, b'D', n)
}
unsafe extern "system" fn new_floats(env: *mut JNIEnv, n: jsize) -> jfloatArray {
    new_array(unsafe { state(env) }, b'F', n)
}
unsafe extern "system" fn length(env: *mut JNIEnv, obj: jarray) -> i32 {
    let b = unsafe { state(env) };
    if let Some(id) = local_id(obj) {
        return (|| -> Result<i32> {
            reference_command(b, b"ALEN", id)?;
            Ok(i32::try_from(wire::word(b.io)?)?)
        })()
        .unwrap_or_else(|e| {
            b.pending = Some(e.to_string().into());
            0
        });
    }
    b.array(obj, b'*').map_or(0, |a| a.len() as i32)
}
macro_rules! elements {
    ($get:ident,$release:ident,$ty:ty,$kind:expr) => {
        unsafe extern "system" fn $get(
            env: *mut JNIEnv,
            obj: jarray,
            copy: *mut jboolean,
        ) -> *mut $ty {
            if !copy.is_null() {
                unsafe { *copy = JNI_FALSE };
            }
            unsafe { state(env) }
                .array(obj, $kind)
                .map_or(ptr::null_mut(), |a| a.data().cast())
        }
        unsafe extern "system" fn $release(
            env: *mut JNIEnv,
            obj: jarray,
            buf: *mut $ty,
            mode: jint,
        ) {
            let b = unsafe { state(env) };
            if let Some(a) = b.array(obj, $kind)
                && (a.data().cast::<$ty>() != buf || !matches!(mode, 0 | JNI_ABORT | JNI_COMMIT))
            {
                b.pending = Some("JNI 陣列釋放錯誤".into());
            }
        }
    };
}
elements!(bools_elements, release_bools, u8, b'Z');
elements!(chars_elements, release_chars, u16, b'C');
elements!(shorts_elements, release_shorts, i16, b'S');
elements!(byte_elements, release_byte, i8, b'B');
elements!(int_elements, release_int, i32, b'I');
elements!(long_elements, release_long, i64, b'J');
elements!(double_elements, release_double, f64, b'D');
elements!(float_elements, release_float, f32, b'F');
elements!(critical, release_critical, c_void, 0);

macro_rules! regions {
    ($get:ident,$set:ident,$ty:ty,$kind:expr) => {
        unsafe extern "system" fn $get(
            env: *mut JNIEnv,
            obj: jarray,
            start: i32,
            n: i32,
            buf: *mut $ty,
        ) {
            let b = unsafe { state(env) };
            if let Some(data) = region::<$ty>(b, obj, $kind, start, n, buf) {
                unsafe { ptr::copy(data, buf.cast(), n as usize) };
            }
        }
        unsafe extern "system" fn $set(
            env: *mut JNIEnv,
            obj: jarray,
            start: i32,
            n: i32,
            buf: *const $ty,
        ) {
            let b = unsafe { state(env) };
            if let Some(data) = region::<$ty>(b, obj, $kind, start, n, buf) {
                unsafe { ptr::copy(buf.cast(), data, n as usize) };
            }
        }
    };
}
fn region<T>(
    b: &mut Bridge,
    obj: jarray,
    kind: u8,
    start: i32,
    n: i32,
    buf: *const T,
) -> Option<*mut T> {
    let a = b.array(obj, kind)?;
    if start < 0
        || n < 0
        || start as usize + n as usize > a.len()
        || (n != 0 && (buf.is_null() || !buf.is_aligned()))
    {
        b.pending = Some("JNI 陣列範圍超出界限".into());
        return None;
    }
    if n == 0 {
        return None;
    }
    Some(a.data().cast::<T>().wrapping_add(start as usize))
}
regions!(get_bools, set_bools, u8, b'Z');
regions!(get_chars, set_chars, u16, b'C');
regions!(get_shorts, set_shorts, i16, b'S');
regions!(get_bytes, set_bytes, i8, b'B');
fn object_value(b: &Bridge<'_>, value: jobject) -> Result<u32> {
    if value.is_null() {
        return Ok(0);
    }
    if let Some(id) = local_id(value) {
        return Ok(id);
    }
    b.arrays
        .get((value as usize).wrapping_sub(ARRAY))
        .map(|a| a.id)
        .context("JNI 物件陣列元素無效")
}
fn array_exception(b: &mut Bridge<'_>, class: &str) {
    b.pending = Some(Pending::Java {
        class: class.to_owned(),
        units: vec![],
    });
}
unsafe extern "system" fn new_object_array(
    env: *mut JNIEnv,
    n: jsize,
    class: jclass,
    initial: jobject,
) -> jobjectArray {
    let b = unsafe { state(env) };
    if n < 0 {
        array_exception(b, "java/lang/NegativeArraySizeException");
        return ptr::null_mut();
    }
    (|| -> Result<jobjectArray> {
        ensure!(n <= 65536, "JNI 物件陣列長度超限");
        let name = b.class_name(class)?.to_owned();
        let value = object_value(b, initial)?;
        b.io.write_all(b"OARR")?;
        wire::send(b.io, &name)?;
        wire::put(b.io, n as u32)?;
        wire::put(b.io, value)?;
        let id = wire::word(b.io)? as usize;
        if id == 0 {
            array_exception(b, "java/lang/ArrayStoreException");
            return Ok(ptr::null_mut());
        }
        ensure!(id < wire::OBJECT_LIMIT, "JNI 物件陣列編號無效");
        Ok((LOCAL + id) as jobjectArray)
    })()
    .unwrap_or_else(|e| {
        b.pending = Some(e.to_string().into());
        ptr::null_mut()
    })
}
unsafe extern "system" fn set_object_element(
    env: *mut JNIEnv,
    obj: jobjectArray,
    index: jsize,
    value: jobject,
) {
    let b = unsafe { state(env) };
    if obj.is_null() {
        array_exception(b, "java/lang/NullPointerException");
        return;
    }
    if let Err(e) = (|| -> Result<()> {
        let id = local_id(obj).context("JNI 需要物件陣列參照")?;
        let value = object_value(b, value)?;
        reference_command(b, b"ASET", id)?;
        wire::put(b.io, index as u32)?;
        wire::put(b.io, value)?;
        match wire::word(b.io)? {
            0 => (),
            1 => array_exception(b, "java/lang/ArrayIndexOutOfBoundsException"),
            2 => array_exception(b, "java/lang/ArrayStoreException"),
            _ => bail!("JNI 物件陣列寫入狀態無效"),
        }
        Ok(())
    })() {
        b.pending = Some(e.to_string().into())
    }
}
unsafe extern "system" fn get_object_element(
    env: *mut JNIEnv,
    obj: jobjectArray,
    index: jsize,
) -> jobject {
    let b = unsafe { state(env) };
    if let Some(id) = local_id(obj) {
        return (|| -> Result<jobject> {
            reference_command(b, b"AELT", id)?;
            wire::put(b.io, index as u32)?;
            let value = wire::word(b.io)? as usize;
            if value == u32::MAX as usize {
                array_exception(b, "java/lang/ArrayIndexOutOfBoundsException");
                return Ok(ptr::null_mut());
            }
            ensure!(value < wire::OBJECT_LIMIT, "JNI 陣列元素超限");
            if value == 0 {
                return Ok(ptr::null_mut());
            }
            // 同一個基本型別陣列經由外層陣列再次取回時，須沿用已借出的緩衝區。
            reference_command(b, b"CLAS", value as u32)?;
            let ty = wire::text(b.io)?;
            Ok(field_value(b, value as u64, b'L', primitive_array(&ty))? as jobject)
        })()
        .unwrap_or_else(|e| {
            b.pending = Some(e.to_string().into());
            ptr::null_mut()
        });
    }
    b.pending = Some("JNI 需要物件陣列參照".into());
    ptr::null_mut()
}
regions!(get_ints, set_ints, i32, b'I');
regions!(get_longs, set_longs, i64, b'J');
regions!(get_doubles, set_doubles, f64, b'D');
regions!(get_floats, set_floats, f32, b'F');

// 缺少 JNI 實作時不回傳假值，也不讓呼叫落在空位址。失敗入口不讀任何
// 參數、不存取 JNIEnv、不返回呼叫端。保留 JNI 的 reserved 欄位不動。
fn missing(name: &'static str) -> ! {
    let mut packet = b"FAIL".to_vec();
    let msg = format!("尚未支援 JNI 介面 {name}");
    packet.extend((msg.len() as u32).to_le_bytes());
    packet.extend(msg.as_bytes());
    unsafe {
        libc::write(0, packet.as_ptr().cast(), packet.len());
        libc::_exit(126)
    }
}
trait CompleteTable {
    fn guard_unavailable(&mut self);
}
macro_rules! slots {
    ($interface:ident,$($index:literal => $name:ident,)+)=>{
        impl CompleteTable for $interface {
            fn guard_unavailable(&mut self){
                $({
                    const _:()=assert!(std::mem::offset_of!($interface,$name)==$index*size_of::<usize>());
                    if self.$name.is_none(){
                        // 不接收參數的終止入口在各支援 ABI 只執行一次尾跳轉。
                        extern "C" fn report()->! {missing(stringify!($name))}
                        #[unsafe(naked)]
                        unsafe extern "C" fn entry()->!{
                            #[cfg(target_arch="x86_64")]
                            core::arch::naked_asm!("jmp {}",sym report);
                            #[cfg(any(target_arch="aarch64",target_arch="arm"))]
                            core::arch::naked_asm!("b {}",sym report);
                        }
                        self.$name=Some(unsafe{std::mem::transmute::<*const (),_>(entry as *const ())});
                    }
                })+
            }
        }
    }
}
include!("jni_slots.rs");

#[cfg(target_pointer_width = "64")]
mod static_calls;
fn interface() -> JNINativeInterface_ {
    // jni-sys 0.3 的表格只包含可空函式及原始指標。
    let mut t: JNINativeInterface_ = unsafe { std::mem::zeroed() };
    t.GetVersion = Some(get_version);
    t.GetJavaVM = Some(get_interface);
    t.FindClass = Some(find_class);
    t.GetFieldID = Some(get_field);
    t.GetBooleanField = Some(instance_bool);
    t.GetByteField = Some(instance_byte);
    t.GetCharField = Some(instance_char);
    t.GetShortField = Some(instance_short);
    t.GetIntField = Some(instance_int);
    t.GetLongField = Some(instance_long);
    t.GetFloatField = Some(instance_float);
    t.GetDoubleField = Some(instance_double);
    t.GetObjectField = Some(instance_object);
    t.SetBooleanField = Some(set_bool);
    t.SetByteField = Some(set_byte);
    t.SetCharField = Some(set_char);
    t.SetShortField = Some(set_short);
    t.SetIntField = Some(set_int);
    t.SetLongField = Some(set_long);
    t.SetFloatField = Some(set_float);
    t.SetDoubleField = Some(set_double);
    t.SetObjectField = Some(set_object);
    t.GetStaticFieldID = Some(get_static_field);
    t.GetStaticObjectField = Some(get_object);
    t.GetStaticBooleanField = Some(get_bool);
    t.GetStaticByteField = Some(get_byte);
    t.GetStaticCharField = Some(get_char);
    t.GetStaticShortField = Some(get_short);
    t.GetStaticIntField = Some(get_int);
    t.GetStaticLongField = Some(get_long);
    t.GetStaticFloatField = Some(get_float);
    t.GetStaticDoubleField = Some(get_double);
    t.GetMethodID = Some(get_method);
    t.GetStaticMethodID = Some(get_static_method);
    #[cfg(target_pointer_width = "64")]
    static_calls::setup(&mut t);
    t.RegisterNatives = Some(register);
    t.UnregisterNatives = Some(unregister);
    t.IsSameObject = Some(same);
    t.NewGlobalRef = Some(global);
    // DEX 物件在工作階段內不回收。弱參照使用同一張有上限的跨呼叫授權表，
    // 刪除時只歸還該次取得的計數，不影響其他全域或區域參照。
    t.NewWeakGlobalRef = Some(global);
    t.NewLocalRef = Some(copy_reference);
    t.DeleteLocalRef = Some(drop_reference);
    strings::setup(&mut t);
    t.GetObjectClass = Some(object_class);
    t.GetSuperclass = Some(superclass);
    t.IsAssignableFrom = Some(assignable);
    t.IsInstanceOf = Some(instance_of);
    t.PushLocalFrame = Some(push_frame);
    t.PopLocalFrame = Some(pop_frame);
    t.EnsureLocalCapacity = Some(ensure_capacity);
    t.Throw = Some(throw);
    t.ThrowNew = Some(throw_new);
    t.ExceptionOccurred = Some(exception_occurred);
    t.ExceptionCheck = Some(exception_check);
    t.ExceptionClear = Some(exception_clear);
    t.GetArrayLength = Some(length);
    direct::install(&mut t);
    t.NewBooleanArray = Some(new_bools);
    t.GetBooleanArrayElements = Some(bools_elements);
    t.ReleaseBooleanArrayElements = Some(release_bools);
    t.GetBooleanArrayRegion = Some(get_bools);
    t.SetBooleanArrayRegion = Some(set_bools);
    t.NewCharArray = Some(new_chars);
    t.GetCharArrayElements = Some(chars_elements);
    t.ReleaseCharArrayElements = Some(release_chars);
    t.GetCharArrayRegion = Some(get_chars);
    t.SetCharArrayRegion = Some(set_chars);
    t.NewShortArray = Some(new_shorts);
    t.GetShortArrayElements = Some(shorts_elements);
    t.ReleaseShortArrayElements = Some(release_shorts);
    t.GetShortArrayRegion = Some(get_shorts);
    t.SetShortArrayRegion = Some(set_shorts);
    t.NewByteArray = Some(new_bytes);
    t.NewIntArray = Some(new_ints);
    t.NewLongArray = Some(new_longs);
    t.NewDoubleArray = Some(new_doubles);
    t.GetLongArrayElements = Some(long_elements);
    t.ReleaseLongArrayElements = Some(release_long);
    t.GetDoubleArrayElements = Some(double_elements);
    t.ReleaseDoubleArrayElements = Some(release_double);
    t.GetLongArrayRegion = Some(get_longs);
    t.SetLongArrayRegion = Some(set_longs);
    t.GetDoubleArrayRegion = Some(get_doubles);
    t.SetDoubleArrayRegion = Some(set_doubles);
    t.NewFloatArray = Some(new_floats);
    t.GetByteArrayElements = Some(byte_elements);
    t.ReleaseByteArrayElements = Some(release_byte);
    t.GetByteArrayRegion = Some(get_bytes);
    t.SetByteArrayRegion = Some(set_bytes);
    t.NewObjectArray = Some(new_object_array);
    t.SetObjectArrayElement = Some(set_object_element);
    t.GetObjectArrayElement = Some(get_object_element);
    t.GetIntArrayElements = Some(int_elements);
    t.ReleaseIntArrayElements = Some(release_int);
    t.GetFloatArrayElements = Some(float_elements);
    t.ReleaseFloatArrayElements = Some(release_float);
    t.GetPrimitiveArrayCritical = Some(critical);
    t.ReleasePrimitiveArrayCritical = Some(release_critical);
    t.GetFloatArrayRegion = Some(get_floats);
    t.SetFloatArrayRegion = Some(set_floats);
    t.GetIntArrayRegion = Some(get_ints);
    t.SetIntArrayRegion = Some(set_ints);
    t.guard_unavailable();
    t
}
fn mangle(s: &str) -> String {
    let mut out = String::new();
    for unit in s.encode_utf16() {
        match unit {
            47 => out.push('_'),
            95 => out.push_str("_1"),
            59 => out.push_str("_2"),
            91 => out.push_str("_3"),
            48..=57 | 65..=90 | 97..=122 => out.push(unit as u8 as char),
            _ => out.push_str(&format!("_0{unit:04x}")),
        }
    }
    out
}

fn symbol(key: &Key, lookup: &impl Fn(&str) -> Option<usize>) -> Option<usize> {
    let params = key.sig.strip_prefix('(')?.split_once(')')?.0;
    let short = format!("Java_{}_{}", mangle(&key.class), mangle(&key.name));
    lookup(&short).or_else(|| lookup(&format!("{}__{}", short, mangle(params))))
}

// 依各架構 ABI 分配整數、浮點暫存器與溢出堆疊參數。呼叫目標必須是本次已驗證的匯出或登錄位址。
unsafe fn invoke(
    address: usize,
    env: *mut JNIEnv,
    receiver: usize,
    sig: &Signature,
    words: &[u32],
    arrays: &[(u32, u8)],
) -> Result<u64> {
    let mut integer = [0u64; 6];
    let integer_limit = if cfg!(target_arch = "x86_64") {
        4
    } else {
        integer.len()
    };
    #[cfg(target_pointer_width = "64")]
    let mut stack = [0u64; 32];
    #[cfg(target_pointer_width = "64")]
    let mut spills = 0usize;
    let mut float = [0f64; 8];
    let (mut ni, mut nf, mut i) = (0, 0, 0);
    for &ty in &sig.params {
        let low = words[i];
        i += 1;
        let value = match ty {
            Param::Object
                if low != 0
                    && sig
                        .objects
                        .iter()
                        .any(|(pos, ty)| *pos == i - 1 && ty == "Ljava/lang/Class;") =>
            {
                low as u64
            }
            Param::Object if low != 0 => {
                ensure!((low as usize) < wire::OBJECT_LIMIT, "JNI 物件編號超限");
                (LOCAL + low as usize) as u64
            }
            Param::AssetManager if low != 0 => crate::bionic::assets::HANDLE as u64,
            Param::Array(k) if low != 0 => {
                let index = arrays
                    .iter()
                    .position(|&e| e == (low, k))
                    .context("JNI 陣列參數錯誤")?;
                (ARRAY + index) as u64
            }
            Param::Long | Param::Double => {
                let bits = low as u64 | ((words[i] as u64) << 32);
                i += 1;
                bits
            }
            _ => low as u64,
        };
        let fp = matches!(ty, Param::Float | Param::Double) && cfg!(target_pointer_width = "64");
        if fp && nf < float.len() {
            float[nf] = f64::from_bits(value);
            nf += 1;
        } else if !fp && ni < integer_limit {
            integer[ni] = value;
            ni += 1;
        } else {
            #[cfg(target_pointer_width = "64")]
            {
                *stack.get_mut(spills).context("JNI 堆疊參數過多")? = value;
                spills += 1;
            }
            #[cfg(target_pointer_width = "32")]
            bail!("ARM32 JNI 參數過多");
        }
    }
    #[cfg(target_arch = "aarch64")]
    let (output, fp): (u64, f64) = {
        let (out, fp);
        unsafe {
            core::arch::asm!(
                // 維持 16 位元組對齊，依宣告順序將多出的參數放入 8 位元組槽位。
                "sub sp,sp,#256",
                "ldp q16,q17,[x10]", "stp q16,q17,[sp]",
                "ldp q16,q17,[x10,#32]", "stp q16,q17,[sp,#32]",
                "ldp q16,q17,[x10,#64]", "stp q16,q17,[sp,#64]",
                "ldp q16,q17,[x10,#96]", "stp q16,q17,[sp,#96]",
                "ldp q16,q17,[x10,#128]", "stp q16,q17,[sp,#128]",
                "ldp q16,q17,[x10,#160]", "stp q16,q17,[sp,#160]",
                "ldp q16,q17,[x10,#192]", "stp q16,q17,[sp,#192]",
                "ldp q16,q17,[x10,#224]", "stp q16,q17,[sp,#224]",
                "blr x9", "add sp,sp,#256",
                in("x10")stack.as_ptr(),in("x9")address, inlateout("x0")env as usize=>out,in("x1")receiver,
                in("x2")integer[0],in("x3")integer[1],in("x4")integer[2],in("x5")integer[3],in("x6")integer[4],in("x7")integer[5],
                inlateout("v0")float[0]=>fp,in("v1")float[1],in("v2")float[2],in("v3")float[3],
                in("v4")float[4],in("v5")float[5],in("v6")float[6],in("v7")float[7],
                clobber_abi("C")
            );
        }
        (out, fp)
    };
    #[cfg(target_arch = "x86_64")]
    let (output, fp): (u64, f64) = {
        let (out, fp);
        unsafe {
            core::arch::asm!(
                "sub rsp,256",
                "movdqu xmm8,[r10]", "movdqu [rsp],xmm8",
                "movdqu xmm8,[r10+16]", "movdqu [rsp+16],xmm8",
                "movdqu xmm8,[r10+32]", "movdqu [rsp+32],xmm8",
                "movdqu xmm8,[r10+48]", "movdqu [rsp+48],xmm8",
                "movdqu xmm8,[r10+64]", "movdqu [rsp+64],xmm8",
                "movdqu xmm8,[r10+80]", "movdqu [rsp+80],xmm8",
                "movdqu xmm8,[r10+96]", "movdqu [rsp+96],xmm8",
                "movdqu xmm8,[r10+112]", "movdqu [rsp+112],xmm8",
                "movdqu xmm8,[r10+128]", "movdqu [rsp+128],xmm8",
                "movdqu xmm8,[r10+144]", "movdqu [rsp+144],xmm8",
                "movdqu xmm8,[r10+160]", "movdqu [rsp+160],xmm8",
                "movdqu xmm8,[r10+176]", "movdqu [rsp+176],xmm8",
                "movdqu xmm8,[r10+192]", "movdqu [rsp+192],xmm8",
                "movdqu xmm8,[r10+208]", "movdqu [rsp+208],xmm8",
                "movdqu xmm8,[r10+224]", "movdqu [rsp+224],xmm8",
                "movdqu xmm8,[r10+240]", "movdqu [rsp+240],xmm8",
                "call r11", "add rsp,256",in("r10")stack.as_ptr(),in("r11")address, in("rdi")env,in("rsi")receiver,
                in("rdx")integer[0],in("rcx")integer[1],in("r8")integer[2],in("r9")integer[3],lateout("rax")out,
                inlateout("xmm0")float[0]=>fp,in("xmm1")float[1],in("xmm2")float[2],in("xmm3")float[3],
                in("xmm4")float[4],in("xmm5")float[5],in("xmm6")float[6],in("xmm7")float[7],
                clobber_abi("C")
            );
        }
        (out, fp)
    };
    #[cfg(target_arch = "arm")]
    let (output, fp): (u64, f64) = {
        ensure!(
            !sig.params
                .iter()
                .any(|p| matches!(p, Param::Long | Param::Double)),
            "ARM32 尚不支援此原生方法原型"
        );
        // Android armeabi-v7a 使用 AAPCS softfp。前兩個參數在 r0、r1，
        // 其餘由編譯器放入 r2、r3 與已對齊的堆疊，浮點值以原始位元傳遞。
        let f: unsafe extern "C" fn(*mut JNIEnv, usize, u32, u32, u32, u32, u32, u32) -> u64 =
            unsafe { std::mem::transmute(address) };
        let [a, b, c, d, e, h] = integer.map(|v| v as u32);
        let out = unsafe { f(env, receiver, a, b, c, d, e, h) };
        (out, f64::from_bits(out))
    };
    Ok(match sig.ret {
        b'V' => 0,
        b'D' => fp.to_bits(),
        b'F' => fp.to_bits() & 0xffffffff,
        b'J' => output,
        _ => output & 0xffffffff,
    })
}

pub fn serve(
    io: &mut &'static File,
    lookup: impl Fn(&str) -> Option<usize>,
    executable: impl Fn(usize) -> bool,
) -> Result<()> {
    let table = interface();
    let mut api: JNIInvokeInterface_ = unsafe { std::mem::zeroed() };
    api.GetEnv = Some(get_env);
    api.AttachCurrentThread = Some(worker::attach);
    api.AttachCurrentThreadAsDaemon = Some(worker::attach);
    api.DetachCurrentThread = Some(worker::detach);
    api.guard_unavailable();
    let mut b = Bridge {
        functions: &table,
        invoke: Invoke {
            functions: &api,
            env: ptr::null_mut(),
        },
        io,
        executable: &executable,
        lookup: &|key| symbol(key, &lookup),
        classes: vec![],
        members: vec![],
        methods: HashMap::new(),
        nesting: 0,
        class: 0,
        arrays: vec![],
        direct: HashMap::new(),
        strings: strings::Strings::default(),
        pending: None,
        caught: Vec::new(),
        frames: Vec::new(),
    };
    let env = ptr::from_mut(&mut b).cast::<JNIEnv>();
    b.invoke.env = env;
    if let Some(address) = lookup("JNI_OnLoad") {
        ensure!(executable(address), "JNI_OnLoad 入口無效");
        let init: unsafe extern "system" fn(*mut JavaVM, *mut c_void) -> jint =
            unsafe { std::mem::transmute(address) };
        b.io.write_all(b"LOAD")?;
        let v = unsafe { init(ptr::addr_of_mut!(b.invoke.functions), ptr::null_mut()) };
        b.check()?;
        ensure!(version(v), "JNI_OnLoad 回傳不支援的版本 {v:#x}");
    }
    crate::bionic::output::flush(b.io)?;
    b.io.write_all(b"JN14")?;
    wire::put(b.io, b.methods.len() as u32)?;
    loop {
        b.strings.end_frame();
        b.caught.clear();
        b.frames.clear();
        serve_one(&mut b)?;
    }
}

// 等待 DEX 回呼返回時，同一個執行緒可再進入已載入的原生程式。
// 只共用類別、符號、方法註冊與程序內資料，不共用區域陣列及字串框架。
fn callback_return(b: &mut Bridge<'_>) -> Result<()> {
    loop {
        let mut op = [0; 4];
        b.io.read_exact(&mut op)?;
        match &op {
            b"RETN" => return Ok(()),
            b"RAIS" => {
                b.pending = Some(Pending::Callback(wire::word(b.io)?));
                return Ok(());
            }
            b"CALL" => {}
            _ => bail!("不明的巢狀 JNI 命令"),
        }
        ensure!(b.nesting < 16, "JNI 回呼巢狀過深");
        let outer = (
            b.class,
            std::mem::take(&mut b.arrays),
            std::mem::take(&mut b.strings),
            std::mem::take(&mut b.direct),
            std::mem::take(&mut b.caught),
            std::mem::take(&mut b.frames),
            b.pending.take(),
        );
        b.nesting += 1;
        let result = serve_one(b);
        b.nesting -= 1;
        (
            b.class, b.arrays, b.strings, b.direct, b.caught, b.frames, b.pending,
        ) = outer;
        result?;
    }
}
fn serve_one(b: &mut Bridge<'_>) -> Result<()> {
    let key = Key::read(b.io)?;
    if key.class.is_empty() && key.sig.is_empty() {
        if key.name == "HEAP" {
            b.io.write_all(b"HEAP")?;
            b.io.write_all(&crate::bionic::heap::live_bytes().to_le_bytes())?;
            return Ok(());
        }
        ensure!(
            key.name == "READ" || key.name == "WRIT",
            "未支援的原生資料命令"
        );
        let address = wire::wide(b.io)?;
        let generation = wire::wide(b.io)?;
        let size = wire::word(b.io)?;
        let input = if key.name == "WRIT" {
            Some(wire::wide(b.io)?)
        } else {
            None
        };
        if let Some((bits, child)) =
            crate::bionic::heap::access_link(address, generation, size, input)
        {
            b.io.write_all(if child.is_some() { b"LINK" } else { b"DATA" })?;
            b.io.write_all(&bits.to_le_bytes())?;
            if let Some(info) = child {
                for v in info {
                    b.io.write_all(&v.to_le_bytes())?;
                }
            }
        } else {
            b.io.write_all(b"GONE")?;
        }
        return Ok(());
    }
    let sig = Signature::parse(&key.sig)?;
    let receiver = wire::word(b.io)?;
    let mut words = wire::read_words(b.io, sig.words)?;
    let arrays = sig.arrays(&words)?;
    ensure!(
        sig.objects
            .iter()
            .all(|(i, _)| (words[*i] as usize) < wire::OBJECT_LIMIT),
        "JNI 物件編號超限"
    );
    if sig.managers.iter().any(|&pos| words[pos] != 0) {
        crate::bionic::assets::authorize(b.io);
    }
    b.arrays.clear();
    for &(id, kind) in &arrays {
        let count = wire::word(b.io)?;
        let mut array = Array::new(id, kind, count as usize)?;
        array.refresh(b.io)?;
        b.arrays.push(array);
    }
    let Some(address) = b.methods.get(&key).copied().or_else(|| (b.lookup)(&key)) else {
        b.io.write_all(b"NONE")?;
        return Ok(());
    };
    ensure!((b.executable)(address), "原生入口無效");
    // java.lang.Class 引數與 FindClass 必須得到同一個 jclass。先讀完陣列資料再查詢父程序。
    for (pos, ty) in &sig.objects {
        if ty == "Ljava/lang/Class;" && words[*pos] != 0 {
            reference_command(b, b"JCLS", words[*pos])?;
            let name = wire::text(b.io)?;
            words[*pos] = b.class_id(name)? as u32;
        }
    }
    b.class = b.class_id(key.class.clone())?;
    ensure!((receiver as usize) < wire::OBJECT_LIMIT, "JNI 接收物件超限");
    let obj = if receiver == 0 {
        b.class
    } else {
        LOCAL + receiver as usize
    };
    let bits = unsafe { invoke(address, b.invoke.env, obj, &sig, &words, &arrays)? };
    let mut raised = None;
    worker::flush(b)?;
    let thrown = match b.pending.take() {
        Some(Pending::Callback(slot) | Pending::Reference { slot, .. }) => {
            raised = Some(slot);
            None
        }
        Some(Pending::Java { class, units }) => Some((class, units)),
        Some(Pending::Fault(reason)) => {
            bail!("JNI 方法 {}.{}{} {reason}", key.class, key.name, key.sig)
        }
        None => None,
    };
    crate::bionic::output::flush(b.io)?;
    // 父程序依這次參數、陣列元素、已保留參照及宣告型別再次驗證。
    let bits = if raised.is_some() || thrown.is_some() {
        0
    } else if sig.ret == b'L' {
        let handle = bits as usize;
        if handle == 0 {
            0
        } else if let Some(a) = b.arrays.get(handle.wrapping_sub(ARRAY)) {
            a.id as u64
        } else if let Some(id) = local_id(handle as jobject) {
            u64::from(id)
        } else {
            bail!("JNI 回傳未知物件參照")
        }
    } else {
        bits
    };
    direct::finish(
        b,
        if sig.ret == b'L' {
            Some(bits as u32)
        } else {
            None
        },
    )?;
    if let Some(slot) = raised {
        b.io.write_all(b"RTHR")?;
        wire::put(b.io, slot)?;
    } else if let Some((class, units)) = thrown {
        b.io.write_all(b"THRW")?;
        wire::send(b.io, &class)?;
        wire::put(b.io, units.len() as u32)?;
        for unit in units {
            b.io.write_all(&unit.to_le_bytes())?;
        }
    } else if key.sig.ends_with(")[J")
        && bits != 0
        && let Some(a) = b
            .arrays
            .iter()
            .find(|a| a.kind == b'J' && u64::from(a.id) == bits)
    {
        // 只描述本次回傳的 long[] 中落在客體存活配置內的元素，絕不解參照任意數值。
        let mut grants = std::collections::BTreeMap::new();
        for (index, &value) in a.wide.iter().enumerate() {
            if let Some([base, len, generation]) = crate::bionic::heap::grant(value) {
                grants
                    .entry(base)
                    .or_insert((index as u32, len, generation));
                ensure!(grants.len() <= 32768, "JNI 陣列配置過多");
            }
        }
        b.io.write_all(b"HARR")?;
        wire::put(b.io, grants.len() as u32)?;
        for (base, (index, len, generation)) in grants {
            wire::put(b.io, index)?;
            for field in [base, len, generation] {
                b.io.write_all(&field.to_le_bytes())?;
            }
        }
    } else if sig.ret == b'J'
        && let Some(info) = crate::bionic::heap::grant(bits)
    {
        b.io.write_all(b"HEAP")?;
        for value in info {
            b.io.write_all(&value.to_le_bytes())?;
        }
    } else {
        b.io.write_all(b"DONE")?;
    }
    b.io.write_all(&bits.to_le_bytes())?;
    for a in &b.arrays {
        a.send(b.io)?;
    }
    Ok(())
}

#[cfg(all(test, target_pointer_width = "64"))]
#[test]
// 物件參照在 Android 與 macOS 都使用指標寬度，避免 Darwin 窄整數的緊密堆疊規則干擾驗證。
fn all_native_slots() -> Result<()> {
    extern "C" fn probe(
        _: *mut JNIEnv,
        _: usize,
        p0: usize,
        p1: usize,
        p2: usize,
        p3: usize,
        p4: usize,
        p5: usize,
        p6: usize,
        p7: usize,
        p8: usize,
        p9: usize,
        p10: usize,
        p11: usize,
        p12: usize,
        p13: usize,
        p14: usize,
        p15: usize,
        p16: usize,
        p17: usize,
        p18: usize,
        p19: usize,
        p20: usize,
        p21: usize,
        p22: usize,
        p23: usize,
        p24: usize,
        p25: usize,
        p26: usize,
        p27: usize,
        p28: usize,
        p29: usize,
        p30: usize,
        p31: usize,
    ) -> u64 {
        let values = [
            p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15, p16, p17, p18,
            p19, p20, p21, p22, p23, p24, p25, p26, p27, p28, p29, p30, p31,
        ];
        values
            .iter()
            .enumerate()
            .filter(|(i, n)| **n == LOCAL + *i + 1)
            .count() as u64
    }
    let sig = Signature::parse(&format!("({})J", "Ljava/lang/Object;".repeat(32)))?;
    let data: Vec<_> = (1..=32).collect();
    let output = unsafe {
        invoke(
            probe as *const () as usize,
            std::ptr::null_mut(),
            0,
            &sig,
            &data,
            &[],
        )?
    };
    assert_eq!(output, 32);
    Ok(())
}
