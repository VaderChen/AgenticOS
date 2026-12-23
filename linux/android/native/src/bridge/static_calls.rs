//! 讀取 Android va_list 或 jvalue 陣列，按宣告重建 DEX 參數暫存器。
//! 原生助手只回傳方法識別資料與純量，父程序重新查驗後執行方法。
use super::*;
use crate::bionic::format::Args;

enum Arguments {
    List(va_list),
    Array(*const jvalue),
}
// 同一陣列即使出現在多個參數位置，也只傳一次。回呼結束時同步回借出的區域。
fn sync_arrays(b: &mut Bridge<'_>, indices: &[usize], send: bool) -> Result<()> {
    for &index in indices {
        let a = &mut b.arrays[index];
        // byte[] 保留既有的緊密位元組封包，其他型別以 DEX 暫存器格式傳送。
        b.io.write_all(match (a.kind, send) {
            (b'B', true) => b"BYWR",
            (b'B', false) => b"BYRD",
            (_, true) => b"ARWR",
            (_, false) => b"ARRD",
        })?;
        wire::put(b.io, a.id)?;
        if send {
            wire::put(b.io, a.len() as u32)?;
            a.send(b.io)?;
        } else {
            ensure!(
                wire::word(b.io)? as usize == a.len(),
                "JNI 回呼後陣列長度改變"
            );
            a.refresh(b.io)?;
        }
    }
    Ok(())
}
// 只有來自實際 long 引數且確屬本助手尚存配置的值才附帶唯讀範圍。
// 不傳主機堆疊、程式區或任意位置。父程序按原型再次檢查位置與區間。
fn callback_header(
    b: &mut Bridge<'_>,
    tag: &[u8; 4],
    sig: &wire::Callback<'_>,
    words: &[u32],
) -> Result<()> {
    let mut regions = Vec::new();
    for &i in &sig.longs {
        let value = u64::from(words[i]) | (u64::from(words[i + 1]) << 32);
        if let Some(region) = crate::bionic::heap::grant(value) {
            regions.push((i, region));
        }
    }
    if !regions.is_empty() {
        b.io.write_all(b"LOAN")?;
        wire::put(b.io, regions.len() as u32)?;
        for (pos, region) in regions {
            wire::put(b.io, pos as u32)?;
            for v in region {
                b.io.write_all(&v.to_le_bytes())?;
            }
        }
    }
    b.io.write_all(tag)?;
    Ok(())
}
fn call(
    b: &mut Bridge<'_>,
    class: jclass,
    method: jmethodID,
    args: Arguments,
    ret: u8,
) -> Result<u64> {
    let (tag, key) = b
        .members
        .get((method as usize).wrapping_sub(1))
        .context("JNI 靜態方法編號無效")?;
    // N 表示建構子，小寫回傳碼表示實例呼叫，大寫表示靜態呼叫。
    let construct = ret == b'N';
    let instance = ret.is_ascii_lowercase();
    let ret = ret.to_ascii_uppercase();
    if instance {
        ensure!(tag == b"MTH?" && key.name != "<init>", "JNI 實例方法不符");
    } else {
        ensure!(
            key.class == b.class_name(class)?
                && if construct {
                    tag == b"MTH?" && key.name == "<init>"
                } else {
                    tag == b"STM?"
                },
            "JNI 方法類別不符"
        );
    }
    let key = key.clone();
    let sig = wire::callback(&key.sig)
        .with_context(|| format!("回呼 {}.{}{}", key.class, key.name, key.sig))?;
    let params = &sig.kinds;
    let count = sig.words;
    ensure!(
        (if sig.ret.starts_with('[') {
            b'L'
        } else {
            sig.ret.as_bytes()[0]
        }) == if construct { b'V' } else { ret },
        "JNI 回呼方法回傳型別不符"
    );
    let mut list = match args {
        Arguments::List(p) if !params.is_empty() => {
            Some(Args::va(p.cast()).map_err(|_| anyhow::anyhow!("JNI va_list 無效"))?)
        }
        Arguments::Array(p) if !params.is_empty() => {
            ensure!(!p.is_null() && p.is_aligned(), "JNI 參數陣列無效");
            None
        }
        _ => None,
    };
    let mut words = Vec::with_capacity(count);
    let mut buffers = Vec::new();
    let mut arrays = Vec::new();
    if instance
        && let Some(id) = local_id(class)
        && b.direct.contains_key(&id)
    {
        buffers.push(id)
    }
    for (i, &ty) in params.iter().enumerate() {
        let bits = if let Arguments::Array(p) = args {
            // jvalue 是聯集，不能把未初始化的高位元當成參數。
            let v = unsafe { &*p.add(i) };
            unsafe {
                match ty {
                    b'L' => v.l as usize as u64,
                    b'Z' => u64::from(v.z),
                    b'B' => v.b as i64 as u64,
                    b'C' => u64::from(v.c),
                    b'S' => v.s as i64 as u64,
                    b'I' => v.i as u64,
                    b'J' => v.j as u64,
                    b'F' => v.f.to_bits() as u64,
                    b'D' => v.d.to_bits(),
                    _ => unreachable!(),
                }
            }
        } else {
            let value = list
                .as_mut()
                .context("缺少 JNI 參數")?
                .next(matches!(ty, b'D' | b'F')) as u64;
            match ty {
                b'F' => (f64::from_bits(value) as f32).to_bits() as u64,
                b'Z' => u64::from(value as u8 != 0),
                b'B' => value as i8 as i64 as u64,
                b'C' => value as u16 as u64,
                b'S' => value as i16 as i64 as u64,
                _ => value,
            }
        };
        let bits = if ty == b'L' && bits != 0 {
            let id = object_value(b, bits as jobject).with_context(|| {
                format!("JNI 回呼參數未授權 {}.{}{}", key.class, key.name, key.sig)
            })?;
            if let Some(index) = b.arrays.iter().position(|a| a.id == id)
                && !arrays.contains(&index)
            {
                arrays.push(index);
            }
            u64::from(id)
        } else {
            bits
        };
        if ty == b'L' && b.direct.contains_key(&(bits as u32)) && !buffers.contains(&(bits as u32))
        {
            buffers.push(bits as u32);
        }
        words.push(bits as u32);
        if matches!(ty, b'J' | b'D') {
            words.push((bits >> 32) as u32);
        }
    }
    // 多維陣列的內層可與其他參數共用同一物件。回呼前後同步本次已借用的基本型別陣列。
    if sig
        .objects
        .iter()
        .any(|&(pos, ty)| words[pos] != 0 && ty.starts_with("[["))
    {
        arrays = (0..b.arrays.len()).collect();
    }
    sync_arrays(b, &arrays, true)?;
    direct::publish(b, &buffers)?;
    if instance || (!construct && ret == b'L') {
        let receiver = if instance {
            Some(local_id(class).with_context(|| {
                format!(
                    "JNI 接收物件無效 {}.{}{}，已保存的例外 {:?}",
                    key.class,
                    key.name,
                    key.sig,
                    b.caught.last()
                )
            })?)
        } else {
            None
        };
        callback_header(b, if instance { b"VIRT" } else { b"SCAL" }, &sig, &words)?;
        key.write(b.io)?;
        if let Some(id) = receiver {
            wire::put(b.io, id)?
        }
        wire::write_words(b.io, &words)?;
        callback_return(b)?;
        let result = u64::from(wire::word(b.io)?) | u64::from(wire::word(b.io)?) << 32;
        sync_arrays(b, &arrays, false)?;
        direct::refresh(b, &buffers)?;
        if ret != b'L' || result == 0 {
            return Ok(result);
        }
        return field_value(b, result, ret, primitive_array(sig.ret));
    }
    if construct {
        callback_header(b, b"NEW!", &sig, &words)?;
        key.write(b.io)?;
        wire::write_words(b.io, &words)?;
        callback_return(b)?;
        let id = wire::word(b.io)? as usize;
        sync_arrays(b, &arrays, false)?;
        direct::refresh(b, &buffers)?;
        if b.pending.is_some() {
            return Ok(0);
        }
        ensure!((1..wire::OBJECT_LIMIT).contains(&id), "超出範圍的 JNI 物件");
        return Ok((LOCAL + id) as u64);
    }
    // RegisterNatives 已向父程序確認 DEX 宣告並檢查可執行範圍。
    // JNI_OnLoad 可在返回以前呼叫同一份表中的方法，不能再啟動第二個助手。
    if let Some(&address) = b.methods.get(&key) {
        ensure!(
            sig.objects.is_empty() && ret != b'L',
            "巢狀原生方法只接受純量"
        );
        ensure!(
            b.nesting < 16 && (b.executable)(address),
            "JNI 巢狀呼叫過深或入口無效"
        );
        let sig = Signature::parse(&key.sig)?;
        b.nesting += 1;
        let env = ptr::from_mut(&mut *b).cast::<JNIEnv>();
        let value = unsafe { invoke(address, env, class as usize, &sig, &words, &[]) };
        b.nesting -= 1;
        return value;
    }
    callback_header(b, b"SCAL", &sig, &words)?;
    key.write(b.io)?;
    wire::write_words(b.io, &words)?;
    callback_return(b)?;
    let result = u64::from(wire::word(b.io)?) | u64::from(wire::word(b.io)?) << 32;
    sync_arrays(b, &arrays, false)?;
    direct::refresh(b, &buffers)?;
    Ok(result)
}
fn run(b: &mut Bridge<'_>, class: jclass, method: jmethodID, args: Arguments, ret: u8) -> u64 {
    if b.pending.is_some() {
        return 0;
    }
    call(b, class, method, args, ret).unwrap_or_else(|e| {
        b.pending = Some(format!("{e:#}").into());
        0
    })
}
macro_rules! scalar {
    ($v:ident,$a:ident,$ret:literal,$ty:ty,$convert:expr) => {
        #[allow(non_snake_case)]
        unsafe extern "system" fn $v(
            env: *mut JNIEnv,
            c: jclass,
            m: jmethodID,
            args: va_list,
        ) -> $ty {
            let bits = run(unsafe { state(env) }, c, m, Arguments::List(args), $ret);
            ($convert)(bits)
        }
        #[allow(non_snake_case)]
        unsafe extern "system" fn $a(
            env: *mut JNIEnv,
            c: jclass,
            m: jmethodID,
            args: *const jvalue,
        ) -> $ty {
            let bits = run(unsafe { state(env) }, c, m, Arguments::Array(args), $ret);
            ($convert)(bits)
        }
    };
}
macro_rules! install {
    ($(($v:ident,$a:ident,$ret:literal,$ty:ty,$convert:expr)),+) => {
        $(scalar!($v,$a,$ret,$ty,$convert);)+
        pub(super) fn setup(t:&mut JNINativeInterface_){$(t.$v=Some($v);t.$a=Some($a);)+}
    }
}
install!(
    (NewObjectV, NewObjectA, b'N', jobject, |n| n as jobject),
    (
        CallStaticObjectMethodV,
        CallStaticObjectMethodA,
        b'L',
        jobject,
        |n| n as jobject
    ),
    (CallObjectMethodV, CallObjectMethodA, b'l', jobject, |n| n
        as jobject),
    (
        CallBooleanMethodV,
        CallBooleanMethodA,
        b'z',
        jboolean,
        |n: u64| u8::from(n as u8 != 0)
    ),
    (CallIntMethodV, CallIntMethodA, b'i', jint, |n| n as jint),
    (CallLongMethodV, CallLongMethodA, b'j', jlong, |n| n
        as jlong),
    (CallVoidMethodV, CallVoidMethodA, b'v', (), |_| ()),
    (
        CallStaticBooleanMethodV,
        CallStaticBooleanMethodA,
        b'Z',
        jboolean,
        |n: u64| u8::from(n as u8 != 0)
    ),
    (
        CallStaticByteMethodV,
        CallStaticByteMethodA,
        b'B',
        jbyte,
        |n| n as jbyte
    ),
    (
        CallStaticShortMethodV,
        CallStaticShortMethodA,
        b'S',
        jshort,
        |n| n as jshort
    ),
    (
        CallStaticCharMethodV,
        CallStaticCharMethodA,
        b'C',
        jchar,
        |n| n as jchar
    ),
    (
        CallStaticIntMethodV,
        CallStaticIntMethodA,
        b'I',
        jint,
        |n| n as jint
    ),
    (
        CallStaticLongMethodV,
        CallStaticLongMethodA,
        b'J',
        jlong,
        |n| n as jlong
    ),
    (
        CallStaticFloatMethodV,
        CallStaticFloatMethodA,
        b'F',
        jfloat,
        |n| f32::from_bits(n as u32)
    ),
    (
        CallStaticDoubleMethodV,
        CallStaticDoubleMethodA,
        b'D',
        jdouble,
        f64::from_bits
    ),
    (
        CallStaticVoidMethodV,
        CallStaticVoidMethodA,
        b'V',
        (),
        |_| ()
    )
);
