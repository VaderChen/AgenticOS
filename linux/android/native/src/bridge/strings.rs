//! JNI 的字串保留原始 UTF-16 碼元與結尾為零的 Modified UTF-8。
//! 參照只在這個助手有效，原生呼叫返回後僅保留全域參照。
use super::*;

const LIMIT: usize = wire::MAX_STRING_UNITS;
pub(super) fn decode(bytes: &[u8]) -> Result<Vec<u16>> {
    let mut out = Vec::with_capacity(bytes.len());
    let mut it = bytes.iter().copied();
    while let Some(first) = it.next() {
        let mut cont = || -> Result<u16> {
            let b = it.next().context("JNI 字串截斷")?;
            ensure!(b & 0xc0 == 0x80, "JNI 字串續接位元組錯誤");
            Ok((b & 63).into())
        };
        let unit = match first {
            1..=0x7f => first.into(),
            0xc0..=0xdf => {
                let n = ((first as u16 & 31) << 6) | cont()?;
                ensure!(n == 0 || n >= 128, "JNI 字串含過長編碼");
                n
            }
            0xe0..=0xef => {
                let n = ((first as u16 & 15) << 12) | (cont()? << 6) | cont()?;
                ensure!(n >= 2048, "JNI 字串含過長編碼");
                n
            }
            _ => bail!("JNI Modified UTF-8 編碼錯誤"),
        };
        out.push(unit);
    }
    Ok(out)
}
fn encode(chars: &[u16]) -> Vec<u8> {
    let mut out = Vec::with_capacity(chars.len() + 1);
    for &c in chars {
        match c {
            1..=127 => out.push(c as u8),
            0..=2047 => out.extend([0xc0 | (c >> 6) as u8, 0x80 | (c & 63) as u8]),
            _ => out.extend([
                0xe0 | (c >> 12) as u8,
                0x80 | ((c >> 6) & 63) as u8,
                0x80 | (c & 63) as u8,
            ]),
        }
    }
    out.push(0);
    out
}
struct Text {
    units: Box<[u16]>,
    utf: Box<[u8]>,
    mark: usize,
}
#[derive(Default)]
pub(super) struct Strings {
    next: usize,
    values: HashMap<usize, Text>,
    bytes: usize,
}
impl Strings {
    fn store(&mut self, id: usize, units: Vec<u16>) -> Result<()> {
        ensure!(
            units.len() <= LIMIT && self.values.len() < 8192 && self.next < 1 << 24,
            "JNI 字串長度或數量超限"
        );
        let utf = encode(&units);
        let len = units.len() * 2 + utf.len();
        ensure!(self.bytes + len <= 8 * LIMIT, "JNI 字串空間已滿");
        self.bytes += len;
        self.next += 1;
        self.values.insert(
            id,
            Text {
                units: units.into_boxed_slice(),
                utf: utf.into_boxed_slice(),
                mark: self.next,
            },
        );
        Ok(())
    }
    pub(super) fn units(&self, obj: jobject) -> Option<&[u16]> {
        self.values.get(&(obj as usize)).map(|s| s.units.as_ref())
    }
    pub(super) fn mark(&self) -> usize {
        self.next
    }
    pub(super) fn end_frame(&mut self) {
        self.release_since(0, ptr::null_mut());
    }
    pub(super) fn release_since(&mut self, mark: usize, keep: jobject) {
        self.values
            .retain(|&id, s| s.mark <= mark || id == keep as usize);
        self.bytes = self
            .values
            .values()
            .map(|s| s.units.len() * 2 + s.utf.len())
            .sum();
    }
}
unsafe extern "system" fn delete_global(env: *mut JNIEnv, obj: jobject) {
    let b = unsafe { state(env) };
    if let Some(id) = local_id(obj)
        && let Err(e) = reference_command(b, b"DROP", id)
    {
        b.pending = Some(e.to_string().into());
    }
}
// 在父程序取得真正的 String 參照，才可送入 DEX 回呼或保留為全域參照。
// 不成對的代理碼元也原樣送出，與 DEX 的字串切片共用原始碼元儲存。
fn create(b: &mut Bridge<'_>, units: Vec<u16>) -> Result<jstring> {
    ensure!(units.len() <= LIMIT, "JNI 字串過長");
    let mut packet = Vec::with_capacity(8 + units.len() * 2);
    packet.extend_from_slice(b"SNEW");
    wire::put(&mut packet, units.len() as u32)?;
    packet.extend(units.iter().flat_map(|u| u.to_le_bytes()));
    b.io.write_all(&packet)?;
    let id = wire::word(b.io)? as usize;
    ensure!((1..wire::OBJECT_LIMIT).contains(&id), "JNI 字串編號無效");
    b.strings.store(LOCAL + id, units)?;
    Ok((LOCAL + id) as jstring)
}
unsafe extern "system" fn new_utf(env: *mut JNIEnv, p: *const c_char) -> jstring {
    if p.is_null() {
        return ptr::null_mut();
    }
    let b = unsafe { state(env) };
    let n = unsafe { libc::strnlen(p, LIMIT + 1) };
    if n > LIMIT {
        b.pending = Some("JNI 字串過長".into());
        return ptr::null_mut();
    }
    let bytes = unsafe { std::slice::from_raw_parts(p.cast(), n) };
    decode(bytes)
        .and_then(|v| create(b, v))
        .unwrap_or_else(|e| {
            b.pending = Some(e.to_string().into());
            ptr::null_mut()
        })
}
unsafe extern "system" fn new_chars(env: *mut JNIEnv, p: *const u16, n: jsize) -> jstring {
    let b = unsafe { state(env) };
    if n as usize > LIMIT || n != 0 && (p.is_null() || !p.is_aligned()) {
        b.pending = Some("JNI UTF-16 字串無效".into());
        return ptr::null_mut();
    }
    let units = if n == 0 {
        vec![]
    } else {
        unsafe { std::slice::from_raw_parts(p, n as usize) }.to_vec()
    };
    create(b, units).unwrap_or_else(|e| {
        b.pending = Some(e.to_string().into());
        ptr::null_mut()
    })
}
fn import(b: &mut Bridge<'_>, obj: jstring, id: u32) -> Result<()> {
    reference_command(b, b"STR?", id)?;
    let len = wire::word(b.io)? as usize;
    ensure!(len <= LIMIT, "JNI 字串過長");
    let mut bytes = vec![0; len * 2];
    b.io.read_exact(&mut bytes)?;
    let units = bytes
        .chunks_exact(2)
        .map(|c| u16::from_le_bytes([c[0], c[1]]))
        .collect();
    b.strings.store(obj as usize, units)?;
    Ok(())
}
fn get<'a>(b: &'a mut Bridge<'_>, obj: jstring) -> Option<&'a Text> {
    if let Some(id) = local_id(obj)
        && !b.strings.values.contains_key(&(obj as usize))
        && let Err(e) = import(b, obj, id)
    {
        b.pending = Some(e.to_string().into());
        return None;
    }
    let text = b.strings.values.get(&(obj as usize));
    if text.is_none() {
        b.pending = Some("無效的 JNI 字串參照".into());
    }
    text
}
unsafe extern "system" fn len(env: *mut JNIEnv, obj: jstring) -> jsize {
    get(unsafe { state(env) }, obj).map_or(0, |s| s.units.len() as i32)
}
unsafe extern "system" fn utf_len(env: *mut JNIEnv, obj: jstring) -> jsize {
    get(unsafe { state(env) }, obj).map_or(0, |s| s.utf.len() as i32 - 1)
}
unsafe extern "system" fn chars(env: *mut JNIEnv, obj: jstring, copy: *mut jboolean) -> *const u16 {
    if !copy.is_null() {
        unsafe { *copy = JNI_FALSE }
    }
    get(unsafe { state(env) }, obj).map_or(ptr::null(), |s| s.units.as_ptr())
}
unsafe extern "system" fn utf_chars(
    env: *mut JNIEnv,
    obj: jstring,
    copy: *mut jboolean,
) -> *const c_char {
    if !copy.is_null() {
        unsafe { *copy = JNI_FALSE }
    }
    get(unsafe { state(env) }, obj).map_or(ptr::null(), |s| s.utf.as_ptr().cast())
}
unsafe extern "system" fn release_chars(_: *mut JNIEnv, _: jstring, _: *const u16) {}
unsafe extern "system" fn release_utf(_: *mut JNIEnv, _: jstring, _: *const c_char) {}
pub(super) fn setup(t: &mut JNINativeInterface_) {
    t.NewStringUTF = Some(new_utf);
    t.NewString = Some(new_chars);
    t.GetStringLength = Some(len);
    t.GetStringUTFLength = Some(utf_len);
    t.GetStringChars = Some(chars);
    t.GetStringCritical = Some(chars);
    t.GetStringUTFChars = Some(utf_chars);
    t.ReleaseStringChars = Some(release_chars);
    t.ReleaseStringCritical = Some(release_chars);
    t.ReleaseStringUTFChars = Some(release_utf);
    t.DeleteGlobalRef = Some(delete_global);
    t.DeleteWeakGlobalRef = Some(delete_global);
}

#[cfg(test)]
#[test]
fn modified_utf8() {
    let units = [0, 1, 127, 128, 2047, 2048, 0xd83d, 0xde00, 0xffff];
    let bytes = encode(&units);
    assert_eq!(bytes[..3], [0xc0, 0x80, 1]);
    assert_eq!(decode(&bytes[..bytes.len() - 1]).unwrap(), units);
    assert!(decode(&[0xc1, 0x80]).is_err());
    assert!(decode(&[0xf0, 0x9f, 0x98, 0x80]).is_err());
    let mut strings = Strings::default();
    let outer = LOCAL + 10;
    let inner = LOCAL + 2;
    let keep = LOCAL + 1;
    strings.store(outer, vec![1]).unwrap();
    let mark = strings.mark();
    strings.store(inner, vec![0xd800]).unwrap();
    strings.store(keep, units.to_vec()).unwrap();
    strings.release_since(mark, keep as jobject);
    assert!(strings.units(inner as jobject).is_none());
    assert_eq!(strings.units(outer as jobject), Some([1].as_slice()));
    assert_eq!(strings.units(keep as jobject), Some(units.as_slice()));
    strings.end_frame();
    assert!(strings.values.is_empty());
}
