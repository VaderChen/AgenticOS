//! 父程序與受限助手共用的 JNI 協定。每個長度在配置前設限，桌面端將原生位置視為純量，只有原生助手可解參照。
use anyhow::{Context, Result, bail, ensure};
use std::io::{Read, Write};

pub const MAX_STRING_UNITS: usize = 1 << 20;
pub fn wide(input: &mut impl Read) -> Result<u64> {
    let mut b = [0; 8];
    input.read_exact(&mut b)?;
    Ok(u64::from_le_bytes(b))
}
pub fn word(input: &mut impl Read) -> Result<u32> {
    let mut data = [0; 4];
    input.read_exact(&mut data)?;
    Ok(u32::from_le_bytes(data))
}
pub fn put(out: &mut impl Write, n: u32) -> Result<()> {
    out.write_all(&n.to_le_bytes())?;
    Ok(())
}
pub fn send(out: &mut impl Write, value: &str) -> Result<()> {
    ensure!(value.len() <= 4096 && !value.contains('\0'), "JNI 名稱無效");
    put(out, value.len() as u32)?;
    out.write_all(value.as_bytes())?;
    Ok(())
}
pub fn text(input: &mut impl Read) -> Result<String> {
    let size = word(input)? as usize;
    ensure!(size <= 4096, "JNI 回應過長");
    let mut s = vec![0; size];
    input.read_exact(&mut s)?;
    ensure!(!s.contains(&0), "JNI 名稱含有空字元");
    Ok(String::from_utf8(s)?)
}

#[derive(Clone, Debug, PartialEq, Eq, Hash)]
pub struct Key {
    pub class: String,
    pub name: String,
    pub sig: String,
}
impl Key {
    pub fn write(&self, out: &mut impl Write) -> Result<()> {
        for part in [&self.class, &self.name, &self.sig] {
            send(out, part)?;
        }
        Ok(())
    }
    pub fn read(input: &mut impl Read) -> Result<Self> {
        Ok(Self {
            class: text(input)?,
            name: text(input)?,
            sig: text(input)?,
        })
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Param {
    Word,
    Long,
    Float,
    Double,
    Array(u8),
    AssetManager,
    Object,
}
pub struct Signature {
    pub params: Vec<Param>,
    pub words: usize,
    pub ret: u8,
    pub objects: Vec<(usize, String)>,
    pub managers: Vec<usize>,
}
// JNI 的區域參照只是工作階段物件編號。識別空間和字串、陣列、類別互不重疊。
pub const OBJECT_LIMIT: usize = 1_048_576;
fn object_descriptor(desc: &str) -> bool {
    desc.strip_prefix('L')
        .and_then(|s| s.strip_suffix(';'))
        .is_some_and(|class| {
            class.len() <= 4094
                && class.split('/').all(|part| {
                    !part.is_empty()
                        && !part.chars().any(|c| {
                            c.is_control() || matches!(c, '.' | ';' | '[' | ']' | '(' | ')')
                        })
                })
        })
}
pub const PRIMITIVES: &[u8] = b"ZBCSIJFD";

pub fn primitive_array(desc: &str) -> Option<u8> {
    match desc.as_bytes() {
        [b'[', ty] if PRIMITIVES.contains(ty) => Some(*ty),
        _ => None,
    }
}

// 只有一維基本型別陣列能直接借用元素緩衝區。高維陣列須像其他物件一樣逐層核對參照。
fn array_prefix(desc: &str) -> Result<usize> {
    let element = desc.trim_start_matches('[');
    let depth = desc.len() - element.len();
    ensure!((1..=255).contains(&depth), "JNI 陣列維度無效");
    if element
        .as_bytes()
        .first()
        .is_some_and(|c| PRIMITIVES.contains(c))
    {
        return Ok(depth + 1);
    }
    let end = element.find(';').context("JNI 陣列參數缺少結尾")? + 1;
    ensure!(object_descriptor(&element[..end]), "JNI 陣列成員型別無效");
    Ok(depth + end)
}
fn reference_descriptor(desc: &str) -> bool {
    object_descriptor(desc)
        || (desc.starts_with('[') && array_prefix(desc).is_ok_and(|n| n == desc.len()))
}
impl Signature {
    pub fn parse(sig: &str) -> Result<Self> {
        let (params, ret) = sig
            .strip_prefix('(')
            .and_then(|s| s.split_once(')'))
            .context("JNI 原型不符")?;
        let ret = match ret {
            value if reference_descriptor(value) => b'L',
            r if r.len() == 1 && b"VZBCSIJFD".contains(&r.as_bytes()[0]) => r.as_bytes()[0],
            _ => bail!("尚未支援此 JNI 回傳型別"),
        };
        let mut rest = params;
        let mut types = vec![];
        let mut words = 0;
        let mut managers = vec![];
        let mut objects = Vec::new();
        while !rest.is_empty() {
            let (ty, used) = match rest.as_bytes() {
                [b'Z' | b'B' | b'C' | b'S' | b'I', ..] => (Param::Word, 1),
                [b'J', ..] => (Param::Long, 1),
                [b'F', ..] => (Param::Float, 1),
                [b'D', ..] => (Param::Double, 1),
                [b'[', t, ..] if PRIMITIVES.contains(t) => (Param::Array(*t), 2),
                _ if rest.starts_with("Landroid/content/res/AssetManager;") => {
                    managers.push(words);
                    (
                        Param::AssetManager,
                        "Landroid/content/res/AssetManager;".len(),
                    )
                }
                [b'[', ..] => {
                    let n = array_prefix(rest)?;
                    objects.push((words, rest[..n].to_owned()));
                    (Param::Object, n)
                }
                [b'L', ..] => {
                    let n = rest.find(';').context("物件參數缺少結尾")? + 1;
                    ensure!(object_descriptor(&rest[..n]), "JNI 物件參數無效");
                    objects.push((words, rest[..n].to_owned()));
                    (Param::Object, n)
                }
                _ => bail!("尚未支援此 JNI 參數型別"),
            };
            rest = &rest[used..];
            words += if matches!(ty, Param::Double | Param::Long) {
                2
            } else {
                1
            };
            ensure!(words <= 32, "JNI 參數過多");
            types.push(ty);
        }
        Ok(Self {
            params: types,
            words,
            managers,
            objects,
            ret,
        })
    }

    pub fn arrays(&self, words: &[u32]) -> Result<Vec<(u32, u8)>> {
        ensure!(words.len() == self.words, "JNI 參數數量不符");
        let mut refs = vec![];
        let mut i = 0;
        for &ty in &self.params {
            if let Param::Array(t) = ty
                && words[i] != 0
            {
                let entry = (words[i], t);
                if !refs.contains(&entry) {
                    refs.push(entry);
                }
            }
            i += if matches!(ty, Param::Double | Param::Long) {
                2
            } else {
                1
            };
        }
        Ok(refs)
    }
}

pub fn read_words(input: &mut impl Read, n: usize) -> Result<Vec<u32>> {
    ensure!(n <= 65536, "JNI 陣列過長");
    let mut words = vec![0u32; n];
    // 所有支援的 ABI 都是小端，u32 允許所有位元模式。
    input
        .read_exact(unsafe { std::slice::from_raw_parts_mut(words.as_mut_ptr().cast(), n * 4) })?;
    Ok(words)
}
pub fn write_words(out: &mut impl Write, words: &[u32]) -> Result<()> {
    ensure!(words.len() <= 65536, "JNI 陣列過長");
    out.write_all(unsafe {
        std::slice::from_raw_parts(words.as_ptr().cast(), std::mem::size_of_val(words))
    })?;
    Ok(())
}

/// 未解析的必要符號。限制筆數和總長，避免把不受信任的字串無限傳回桌面程序。
#[derive(Debug)]
pub struct Missing {
    pub library: String,
    pub count: usize,
    pub symbols: Vec<String>,
}
impl std::fmt::Display for Missing {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let names = self
            .symbols
            .iter()
            .take(5)
            .map(|name| name.escape_debug().to_string())
            .collect::<Vec<_>>()
            .join("、");
        write!(
            f,
            "{} 缺少 ELF 符號 {names}（共 {} 個）",
            self.library, self.count
        )
    }
}
impl std::error::Error for Missing {}
impl Missing {
    const MAX_COUNT: usize = 2048;
    const MAX_BYTES: usize = 256 * 1024;
    #[allow(dead_code)]
    pub fn collect(library: &str, missing: std::collections::BTreeSet<&str>) -> Self {
        let count = missing.len();
        let mut size = 0;
        let symbols = missing
            .into_iter()
            .take(Self::MAX_COUNT)
            .take_while(|name| {
                size += name.len();
                !name.is_empty() && name.len() <= 4096 && size <= Self::MAX_BYTES
            })
            .map(str::to_owned)
            .collect();
        Self {
            library: library.to_owned(),
            count,
            symbols,
        }
    }
    #[allow(dead_code)]
    pub fn write(&self, out: &mut impl Write) -> Result<()> {
        let mut bytes = Vec::new();
        send(&mut bytes, &self.library)?;
        put(&mut bytes, self.count.try_into()?)?;
        put(&mut bytes, self.symbols.len().try_into()?)?;
        for name in &self.symbols {
            send(&mut bytes, name)?;
        }
        out.write_all(&bytes)?;
        Ok(())
    }
    #[allow(dead_code)]
    pub fn read(input: &mut impl Read, root: &str) -> Result<Self> {
        let mut library = text(input)?;
        if library.is_empty() {
            library = root.to_owned();
        }
        ensure!(
            library.len() <= 128
                && library.ends_with(".so")
                && library
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"._+-".contains(&c)),
            "無效的原生庫名稱"
        );
        let count = word(input)? as usize;
        let n = word(input)? as usize;
        ensure!(
            (1..=100_000).contains(&count) && n <= count.min(Self::MAX_COUNT),
            "缺少符號回報數量錯誤"
        );
        let mut size = 0;
        let mut symbols = Vec::with_capacity(n);
        for _ in 0..n {
            let name = text(input)?;
            size += name.len();
            ensure!(
                !name.is_empty()
                    && size <= Self::MAX_BYTES
                    && symbols.last().is_none_or(|s| s < &name),
                "缺少符號回報格式錯誤"
            );
            symbols.push(name);
        }
        Ok(Self {
            library,
            count,
            symbols,
        })
    }
}

#[cfg(test)]
#[test]
fn missing_symbols() -> Result<()> {
    let sample = Missing::collect("", ["z", "a", "a"].into_iter().collect());
    let mut bytes = Vec::new();
    sample.write(&mut bytes)?;
    let reply = Missing::read(&mut bytes.as_slice(), "libroot.so")?;
    assert_eq!(reply.library, "libroot.so");
    assert_eq!(reply.symbols, ["a", "z"]);
    assert_eq!(reply.count, 2);
    assert!(Missing::read(&mut &bytes[..bytes.len() - 1], "libroot.so").is_err());
    let mut invalid = bytes.clone();
    invalid[8..12].copy_from_slice(&u32::MAX.to_le_bytes());
    assert!(Missing::read(&mut invalid.as_slice(), "libroot.so").is_err());
    Ok(())
}

pub const MAX_BYTES: usize = 4 * 1024 * 1024;
// 同一次 JNI 呼叫可以分批讀入許多小陣列，資料總量另受傳輸配額約束。
// 參照索引落在 ARRAY 與其他 JNI 控制代碼之間的獨立區段。
pub const MAX_ARRAYS: usize = 4096;
#[cfg(test)]
#[test]
fn reference_signatures() -> Result<()> {
    let sig = Signature::parse("([B[Ljava/lang/Object;[B)Ljava/lang/Object;")?;
    assert_eq!(sig.arrays(&[5, 7, 5])?, [(5, b'B')]);
    assert_eq!(sig.objects, [(1, "[Ljava/lang/Object;".to_owned())]);
    assert_eq!(sig.arrays(&[0, 0, 5])?, [(5, b'B')]);
    let typed_array = Signature::parse("([B[B[I[Ljava/lang/Runnable;J)J")?;
    assert_eq!(typed_array.words, 6);
    assert_eq!(Signature::parse("(JI[B)[B")?.ret, b'L');
    assert!(Signature::parse("()[V").is_err());
    assert_eq!(
        Signature::parse("(J[J[D[J)[J")?.arrays(&[1, 2, 3, 4, 3])?,
        [(3, b'J'), (4, b'D')]
    );
    assert_eq!(
        typed_array.objects,
        [(3, "[Ljava/lang/Runnable;".to_owned())]
    );
    assert!(Signature::parse("([Lmalformed//name;)V").is_err());
    let typed = Signature::parse("(JLjava/lang/Runnable;Ljava/lang/Object;)Ljava/util/List;")?;
    assert_eq!(
        typed.objects,
        vec![
            (2, "Ljava/lang/Runnable;".to_owned()),
            (3, "Ljava/lang/Object;".to_owned())
        ]
    );
    assert_eq!(typed.ret, b'L');
    for bad in [
        "(L;)V",
        "(Lfoo//bar;)V",
        "()Lfoo;Lbar;",
        "()Ljava.lang.Object;",
        "()L[y;",
    ] {
        assert!(Signature::parse(bad).is_err());
    }
    assert!(Signature::parse("([Ljava/lang/Object)V").is_err());
    assert!(Signature::parse("([Ljava/lang/Object;)Ljava/lang/Object;I").is_err());
    Ok(())
}

// JNI 回呼以方法原型重建 DEX 暫存器。參照須另外檢查來源，禁止將原生指標當成編號。
#[cfg(any(target_pointer_width = "64", test))]
pub struct Callback<'a> {
    pub kinds: Vec<u8>,
    pub longs: Vec<usize>,
    pub words: usize,
    pub objects: Vec<(usize, &'a str)>,
    pub ret: &'a str,
}
#[cfg(any(target_pointer_width = "64", test))]
pub fn callback(sig: &str) -> Result<Callback<'_>> {
    let (mut params, ret) = sig
        .strip_prefix('(')
        .and_then(|s| s.split_once(')'))
        .context("JNI 回呼原型錯誤")?;
    ensure!(
        reference_descriptor(ret) || (ret.len() == 1 && b"VZBCSIJFD".contains(&ret.as_bytes()[0])),
        "回傳型別尚未支援 {sig}"
    );
    let mut call = Callback {
        kinds: Vec::new(),
        longs: Vec::new(),
        words: 0,
        objects: Vec::new(),
        ret,
    };
    while !params.is_empty() {
        let mut ty = params.as_bytes()[0];
        if ty == b'[' {
            let n = array_prefix(params)?;
            call.objects.push((call.words, &params[..n]));
            params = &params[n..];
            ty = b'L';
        } else if ty == b'L' {
            let n = params.find(';').context("物件參數缺少結尾")? + 1;
            ensure!(object_descriptor(&params[..n]), "JNI 回呼物件型別不符");
            call.objects.push((call.words, &params[..n]));
            params = &params[n..];
        } else {
            ensure!(b"ZBCSIJFD".contains(&ty), "JNI 回呼參數型別尚未支援 {sig}");
            params = &params[1..];
        }
        if ty == b'J' {
            call.longs.push(call.words);
        }
        call.kinds.push(ty);
        call.words += if matches!(ty, b'J' | b'D') { 2 } else { 1 };
        ensure!(call.words <= 32, "JNI 回呼參數過多");
    }
    Ok(call)
}
#[test]
fn signature_slots() {
    assert_eq!(
        Signature::parse(&format!("(J{})I", "I".repeat(30)))
            .unwrap()
            .words,
        32
    );
    assert!(Signature::parse(&format!("(J{})I", "I".repeat(31))).is_err());
}
#[test]
fn callback_types() {
    let c = callback("(ZJDF)I").unwrap();
    assert_eq!(callback("(IJ[J[JDZJ)I").unwrap().longs, [1, 8]);
    assert_eq!(
        (c.kinds.as_slice(), c.ret, c.words),
        (b"ZJDF".as_slice(), "I", 6)
    );
    let c = callback("(JLjava/lang/Object;F)Ljava/lang/String;").unwrap();
    assert_eq!(c.objects, [(2, "Ljava/lang/Object;")]);
    assert_eq!(c.words, 4);
    assert_eq!(
        callback("()[Ljava/lang/String;").unwrap().ret,
        "[Ljava/lang/String;"
    );
    assert!(callback("()[Ljava/lang/String").is_err());
    assert!(callback("()[V").is_err());
    for &kind in PRIMITIVES {
        let ty = format!("[{}", kind as char);
        let sig = format!("(J{ty}D{ty}){ty}");
        let c = callback(&sig).unwrap();
        assert_eq!(c.ret, ty);
        assert_eq!(c.objects, [(2, ty.as_str()), (5, ty.as_str())]);
        assert_eq!(
            Signature::parse(&sig)
                .unwrap()
                .arrays(&[0, 0, 7, 0, 0, 7])
                .unwrap(),
            [(7, kind)]
        );
    }
    for bad in ["()[", "()[I;", "()[X", "([Q)I", "([V)[I", "([I)[IX"] {
        assert!(callback(bad).is_err() && Signature::parse(bad).is_err());
    }
    let nested = "(J[[B[[[Ljava/lang/String;I)[[B";
    let sig = Signature::parse(nested).unwrap();
    assert_eq!(sig.ret, b'L');
    assert_eq!(
        sig.objects,
        [
            (2, "[[B".to_owned()),
            (3, "[[[Ljava/lang/String;".to_owned())
        ]
    );
    assert_eq!(
        callback(nested).unwrap().objects,
        [(2, "[[B"), (3, "[[[Ljava/lang/String;")]
    );
    for bad in [
        "()[[V",
        "()[[BI",
        "([[I;)[[I",
        "([[L;)V",
        &format!("(){}B", "[".repeat(256)),
    ] {
        assert!(callback(bad).is_err() && Signature::parse(bad).is_err());
    }
    let arrays = callback("(J[B[Ljava/lang/Object;Z)V").unwrap();
    assert_eq!(arrays.objects, [(2, "[B"), (3, "[Ljava/lang/Object;")]);
    assert_eq!(arrays.kinds, b"JLLZ");
    for sig in [
        "(Ljava/lang/Object)I",
        "([V)Z",
        "(V)V",
        "()IV",
        "V",
        "(JJJJJJJJJJJJJJJJJ)V",
    ] {
        assert!(callback(sig).is_err());
    }
}
