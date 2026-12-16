//! 依 Android ResourceTypes.h 讀取二進位 XML 的套件資訊，不解析資源參照。
//! 只處理根節點和直接子節點，遇到未知格式時不推測版本。
use serde_json::{Value, json};

fn word(data: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_le_bytes(data.get(at..at + 2)?.try_into().ok()?))
}
fn number(data: &[u8], at: usize) -> Option<usize> {
    Some(u32::from_le_bytes(data.get(at..at + 4)?.try_into().ok()?) as usize)
}
fn length(data: &mut &[u8], utf8: bool) -> Option<usize> {
    let mut unit = || {
        let n = if utf8 {
            *data.first()? as usize
        } else {
            word(data, 0)? as usize
        };
        *data = data.get(if utf8 { 1 } else { 2 }..)?;
        Some(n)
    };
    let bits = if utf8 { 8 } else { 16 };
    let flag = 1 << (bits - 1);
    let n = unit()?;
    Some(if n & flag == 0 {
        n
    } else {
        ((n - flag) << bits) | unit()?
    })
}
fn string(pool: &[u8], index: usize) -> Option<String> {
    let header = word(pool, 2)? as usize;
    let count = number(pool, 8)?;
    let start = number(pool, 20)?;
    if header < 28
        || index >= count
        || count > pool.len() / 4
        || start < header + count * 4
        || start >= pool.len()
    {
        return None;
    }
    let offset = number(pool, header + index * 4)?;
    let mut data = pool.get(start.checked_add(offset)?..)?;
    let utf8 = number(pool, 16)? & 0x100 != 0;
    let n = length(&mut data, utf8)?;
    if n > 512 {
        return None;
    }
    if utf8 {
        let bytes = length(&mut data, true)?;
        if bytes > 1536 || *data.get(bytes)? != 0 {
            return None;
        }
        let text = std::str::from_utf8(data.get(..bytes)?).ok()?;
        (text.encode_utf16().count() == n).then(|| text.to_owned())
    } else {
        if word(data, n * 2)? != 0 {
            return None;
        }
        let units = data
            .get(..n * 2)?
            .chunks_exact(2)
            .map(|b| u16::from_le_bytes([b[0], b[1]]))
            .collect::<Vec<_>>();
        String::from_utf16(&units).ok()
    }
}

pub(super) fn metadata(xml: &[u8]) -> Option<Value> {
    let mut rest = xml.get(8..)?;
    let mut pool = &[][..];
    let mut result = json!({});
    let mut depth = 0usize;
    let mut budget = 4096usize;
    while !rest.is_empty() {
        let header = word(rest, 2)? as usize;
        let size = number(rest, 4)?;
        if header < 8 || size < header {
            return None;
        }
        let chunk = rest.get(..size)?;
        rest = rest.get(size..)?;
        match word(chunk, 0)? {
            1 if depth == 0 && pool.is_empty() => pool = chunk,
            0x103 => {
                depth = depth.checked_sub(1)?;
                if depth == 0 {
                    break;
                }
            }
            0x102 => {
                depth += 1;
                if depth > 2 {
                    continue;
                }
                budget = budget.checked_sub(1)?;
                let ext = chunk.get(header..)?;
                let tag = string(pool, number(ext, 4)?)?;
                if depth == 1 && tag != "manifest" {
                    return None;
                }
                if depth == 2 && tag != "uses-sdk" {
                    continue;
                }
                let start = word(ext, 8)? as usize;
                let stride = word(ext, 10)? as usize;
                let count = word(ext, 12)? as usize;
                budget = budget.checked_sub(count)?;
                if start < 20 || stride < 20 {
                    return None;
                }
                for a in ext
                    .get(start..)?
                    .get(..stride.checked_mul(count)?)?
                    .chunks_exact(stride)
                {
                    let key = string(pool, number(a, 4)?)?;
                    let ns = number(a, 0)?;
                    let field = match (depth, key.as_str()) {
                        (1, "package") if ns == u32::MAX as usize => "package",
                        (1, "versionName") => "version_name",
                        (1, "versionCode") => "version_code",
                        (2, "minSdkVersion") => "min_sdk",
                        (2, "targetSdkVersion") => "target_sdk",
                        _ => continue,
                    };
                    if field != "package"
                        && string(pool, ns).as_deref()
                            != Some("http://schemas.android.com/apk/res/android")
                    {
                        continue;
                    }
                    let value = number(a, 16)?;
                    match a[15] {
                        3 => {
                            let text = string(pool, value)?;
                            if text.len() <= 256 && !text.chars().any(char::is_control) {
                                result[field] = json!(text)
                            }
                        }
                        16 | 17 if field != "package" => result[field] = json!(value),
                        _ => (),
                    }
                }
            }
            _ => (),
        }
    }
    (depth == 0 && result["package"].is_string()).then_some(result)
}
