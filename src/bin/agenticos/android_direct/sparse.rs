//! Android 稀疏陣列按帶符號鍵排序，物件值用參照身分比對，保留 long 的高位元。
use super::*;

const WIDE_KEYS: &str = "Landroid/util/LongSparseArray;";
const WIDE_VALUES: &str = "Landroid/util/SparseLongArray;";

pub(super) fn supports(owner: &str) -> bool {
    matches!(
        owner,
        WIDE_KEYS
            | WIDE_VALUES
            | "Landroid/util/SparseBooleanArray;"
            | "Landroid/util/SparseIntArray;"
            | "Landroid/util/SparseArray;"
    )
}

impl App {
    pub(super) fn sparse_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        ensure!(
            types::methods(&m.owner).any(|(n, s, _)| n == m.name && s == m.sig),
            "此版本沒有這個稀疏陣列操作"
        );
        let arg = |i: usize| args.get(i).copied().context("稀疏陣列參數不足");
        let id = arg(0)?;
        self.obj(id)?;
        let name = m.name.as_str();
        if name == "<init>" {
            if m.sig == "(I)V" && (arg(1)? as i32) < 0 {
                return self.exception("Ljava/lang/NegativeArraySizeException;", "初始容量為負數");
            }
            self.sparse.insert(id, Vec::new());
            return Ok(0);
        }
        if m.owner == "Landroid/util/SparseBooleanArray;" {
            match name {
                "equals" => {
                    let other = arg(1)?;
                    if id == other {
                        return Ok(1);
                    }
                    if other == 0 || !self.is_type(other, &m.owner)? {
                        return Ok(0);
                    }
                    let rows = self.sparse.get(&id).context("稀疏陣列未初始化")?;
                    return Ok((self.sparse.get(&other) == Some(rows)).into());
                }
                "hashCode" => {
                    let rows = self.sparse.get(&id).context("稀疏陣列未初始化")?;
                    let hash = rows.iter().fold(rows.len() as u32, |acc, &(key, v)| {
                        acc.wrapping_mul(31).wrapping_add(key as u32) | u32::from(v != 0)
                    });
                    return Ok(hash.into());
                }
                _ => (),
            }
        }
        let rows = self.sparse.get_mut(&id).context("稀疏陣列未初始化")?;
        let wide = m.owner == WIDE_KEYS;
        let value = |at| {
            if m.owner == WIDE_VALUES {
                api::pair(args, at)
            } else {
                arg(at).map(u64::from)
            }
        };
        match name {
            "size" => return Ok(rows.len() as u64),
            "clear" => rows.clear(),
            "clone" => {
                let copy = rows.clone();
                self.charge(copy.len() * 16)?;
                let instance = self.named(&m.owner, "")?;
                self.sparse.insert(instance, copy);
                return Ok(instance.into());
            }
            "indexOfValue" => {
                let needle = value(1)?;
                return Ok(rows
                    .iter()
                    .position(|p| p.1 == needle)
                    .map_or(u32::MAX, |i| i as u32)
                    .into());
            }
            "keyAt" | "valueAt" | "setValueAt" | "removeAt" | "removeAtRange" => {
                let i = arg(1)? as usize;
                if name == "removeAtRange" {
                    let end = i
                        .saturating_add((arg(2)? as i32).max(0) as usize)
                        .min(rows.len());
                    if i < end {
                        rows.drain(i..end);
                    }
                    return Ok(0);
                }
                let Some((k, v)) = rows.get_mut(i) else {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "稀疏陣列索引超出範圍",
                    );
                };
                match name {
                    "keyAt" => return Ok(if wide { *k as u64 } else { *k as u32 as u64 }),
                    "valueAt" => return Ok(*v),
                    "setValueAt" => *v = value(2)?,
                    _ => {
                        rows.remove(i);
                    }
                }
            }
            "get" | "put" | "append" | "indexOfKey" | "delete" | "remove" => {
                let key = if wide {
                    api::pair(args, 1)? as i64
                } else {
                    arg(1)? as i32 as i64
                };
                let at = if wide { 3 } else { 2 };
                let pos = rows.binary_search_by_key(&key, |e| e.0);
                match name {
                    "get" => {
                        return match pos {
                            Ok(i) => Ok(rows[i].1),
                            Err(_) if args.len() > at => value(at),
                            Err(_) => Ok(0),
                        };
                    }
                    "indexOfKey" => {
                        return Ok(pos.map_or_else(|i| !(i as u32), |i| i as u32).into());
                    }
                    "delete" | "remove" => {
                        if let Ok(i) = pos {
                            rows.remove(i);
                        }
                    }
                    _ => {
                        let v = value(at)?;
                        match pos {
                            Ok(i) => rows[i].1 = v,
                            Err(i) => {
                                self.charge(16)?;
                                self.sparse.get_mut(&id).unwrap().insert(i, (key, v));
                            }
                        }
                    }
                }
            }
            _ => bail!("尚未支援此稀疏陣列操作"),
        }
        Ok(0)
    }
}
