//! 直接緩衝區的位址只存在原生助手。跨程序只傳遞有長度上限的內容與 DEX 物件編號。
//! 原生程式借出的儲存區只在本次 JNI 呼叫內存取，不在返回後解參照。
use super::*;
pub(super) struct Direct {
    pointer: *mut u8,
    len: usize,
    owned: Option<Vec<u8>>,
}
impl Direct {
    fn data(&self) -> &[u8] {
        if self.len == 0 {
            return &[];
        }
        unsafe { std::slice::from_raw_parts(self.pointer, self.len) }
    }
}
fn capacity_ok(b: &Bridge<'_>, len: usize) -> Result<()> {
    ensure!(
        len <= wire::MAX_BYTES
            && b.direct.len() < 64
            && b.direct.values().map(|x| x.len).sum::<usize>() + len <= 16 * 1024 * 1024,
        "JNI 直接緩衝區超限"
    );
    Ok(())
}
unsafe extern "system" fn create(env: *mut JNIEnv, p: *mut c_void, capacity: jlong) -> jobject {
    let b = unsafe { state(env) };
    let mut make = || -> Result<jobject> {
        let len = usize::try_from(capacity)?;
        capacity_ok(b, len)?;
        ensure!(len == 0 || !p.is_null(), "JNI 直接緩衝區位置為空");
        let buf = Direct {
            pointer: p.cast(),
            len,
            owned: None,
        };
        b.io.write_all(b"DBUF")?;
        wire::put(b.io, len as u32)?;
        b.io.write_all(buf.data())?;
        let id = wire::word(b.io)?;
        ensure!(
            (1..wire::OBJECT_LIMIT).contains(&(id as usize)),
            "JNI 直接緩衝區編號錯誤"
        );
        b.direct.insert(id, buf);
        Ok((LOCAL + id as usize) as jobject)
    };
    make().unwrap_or_else(|err| {
        b.pending = Some(err.to_string().into());
        ptr::null_mut()
    })
}
fn read(io: &mut &'static File, id: u32) -> Result<Option<Vec<u8>>> {
    io.write_all(b"DBRD")?;
    wire::put(io, id)?;
    let len = wire::word(io)?;
    if len == u32::MAX {
        return Ok(None);
    }
    ensure!((len as usize) <= wire::MAX_BYTES, "JNI 直接緩衝區回應超限");
    let mut bytes = vec![0; len as usize];
    io.read_exact(&mut bytes)?;
    Ok(Some(bytes))
}
fn get<'a>(b: &'a mut Bridge<'_>, obj: jobject) -> Result<Option<&'a Direct>> {
    let Some(id) = local_id(obj) else {
        return Ok(None);
    };
    if !b.direct.contains_key(&id) {
        let Some(mut bytes) = read(b.io, id)? else {
            return Ok(None);
        };
        capacity_ok(b, bytes.len())?;
        let buf = Direct {
            pointer: bytes.as_mut_ptr(),
            len: bytes.len(),
            owned: Some(bytes),
        };
        b.direct.insert(id, buf);
    }
    Ok(b.direct.get(&id))
}
unsafe extern "system" fn address(env: *mut JNIEnv, obj: jobject) -> *mut c_void {
    let b = unsafe { state(env) };
    match get(b, obj) {
        Ok(Some(buf)) => buf.pointer.cast(),
        Ok(None) => ptr::null_mut(),
        Err(err) => {
            b.pending = Some(err.to_string().into());
            ptr::null_mut()
        }
    }
}
unsafe extern "system" fn capacity(env: *mut JNIEnv, obj: jobject) -> jlong {
    let b = unsafe { state(env) };
    match get(b, obj) {
        Ok(Some(buf)) => buf.len as jlong,
        Ok(None) => -1,
        Err(err) => {
            b.pending = Some(err.to_string().into());
            -1
        }
    }
}
pub(super) fn publish(b: &mut Bridge<'_>, ids: &[u32]) -> Result<()> {
    for &id in ids {
        let Some(buf) = b.direct.get(&id) else {
            continue;
        };
        b.io.write_all(b"DBWR")?;
        wire::put(b.io, id)?;
        wire::put(b.io, buf.len as u32)?;
        b.io.write_all(buf.data())?;
    }
    Ok(())
}
pub(super) fn refresh(b: &mut Bridge<'_>, ids: &[u32]) -> Result<()> {
    for &id in ids {
        let Some(buf) = b.direct.get(&id) else {
            continue;
        };
        let bytes = read(b.io, id)?.context("JNI 緩衝區已失效")?;
        ensure!(buf.len == bytes.len(), "JNI 緩衝區長度已變更");
        if buf.data() != bytes.as_slice() {
            unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), buf.pointer, buf.len) }
        }
    }
    Ok(())
}
pub(super) fn finish(b: &mut Bridge<'_>, returned: Option<u32>) -> Result<()> {
    let ids = b
        .direct
        .iter()
        .filter(|(id, buf)| buf.owned.is_some() || Some(**id) == returned)
        .map(|(&id, _)| id)
        .collect::<Vec<_>>();
    publish(b, &ids)?;
    b.direct.clear();
    Ok(())
}
pub(super) fn install(t: &mut JNINativeInterface_) {
    t.NewDirectByteBuffer = Some(create);
    t.GetDirectBufferAddress = Some(address);
    t.GetDirectBufferCapacity = Some(capacity);
}
