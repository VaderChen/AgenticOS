//! 一次解碼一個方法。所有暫存器位移和分支標籤都在發布機器碼前檢查。
use super::*;
use dex::Dex;
use native::{Emitter, Method, RESULT, TEMP};

use rd_dex::code::{Kind, Payload as Data};

// 一般呼叫最多五個字，range 則直接借用呼叫端的暫存器，不配置參數向量。
enum Arguments {
    Short([u8; 5], usize),
    Range(std::ops::Range<usize>),
}
impl Arguments {
    fn read<'a>(&self, r: &'a [u32], tmp: &'a mut [u32; 5]) -> &'a [u32] {
        match self {
            Self::Short(indices, n) => {
                for i in 0..*n {
                    tmp[i] = r[indices[i] as usize];
                }
                &tmp[..*n]
            }
            Self::Range(range) => &r[range.clone()],
        }
    }
}

pub fn compile(dex: &Dex, offset: usize) -> Result<Method> {
    let code = dex.code(offset)?;
    let (regs, ins) = (code.registers_size as usize, code.ins_size as usize);
    let mut out = Emitter::new()?;
    let mut cases = 0;
    for &(pc, ref instruction) in &code.instructions {
        // rd-dex 已驗證暫存器及指令長度，這裡直接用其運算元，並且驗證資料區邊界。
        let op = instruction.opcode;
        let payload = |rel: i32| -> Result<&Data> {
            let pos = pc
                .checked_add_signed(rel as isize)
                .context("DEX 資料位置無效")?;
            let i = code
                .instructions
                .binary_search_by_key(&pos, |(at, _)| *at)
                .map_err(|_| anyhow::anyhow!("DEX 資料位置錯誤"))?;
            code.instructions[i]
                .1
                .kind
                .payload()
                .context("缺少 DEX 資料區")
        };
        use Kind::*;
        if instruction.kind.payload().is_some() {
            out.helper(|_| bail!("方法落入 DEX 資料區"));
            continue;
        }
        out.mark(pc)?;
        match (op, &instruction.kind) {
            (0, Plain) => (),
            (1..=9, Regs(..) | RegReg16(..) | RegReg32(..)) => {
                let (d, s) = match instruction.kind {
                    Regs(a, b) => (a as usize, b as usize),
                    RegReg16(a, b) => (a as usize, b as usize),
                    RegReg32(a, b) => (a as usize, b as usize),
                    _ => unreachable!(),
                };
                if matches!(op, 4..=6) {
                    // 重疊的寬暫存器需要先取出會被覆寫的一半。
                    if d > s {
                        out.copy(d + 1, s + 1);
                        out.copy(d, s);
                    } else {
                        out.copy(d, s);
                        out.copy(d + 1, s + 1);
                    }
                } else {
                    out.copy(d, s);
                }
            }
            (0x0b, &Reg(d)) => {
                out.copy(d as usize, RESULT);
                out.copy(d as usize + 1, RESULT + 1);
            }
            (0x10, &Reg(s)) => {
                out.helper(move |f| {
                    f.return_high(s as usize);
                    Ok(())
                });
                out.ret(s as usize)
            }
            (0x0a | 0x0c | 0x0d, &Reg(d)) => out.copy(d as usize, RESULT),
            (0x0e, Plain) => {
                out.constant(RESULT, 0);
                out.ret(RESULT)
            }
            (0x0f | 0x11, &Reg(s)) => out.ret(s as usize),
            (0x12, &RegLit4(d, v)) => out.constant(d as usize, v as u32),
            (0x13, &RegLit16(d, v)) => out.constant(d as usize, v as u32),
            (0x14, &RegLit32(d, v)) => out.constant(d as usize, v as u32),
            (0x15, &RegHigh16(d, v)) => out.constant(d as usize, (v as u32) << 16),
            (0x16..=0x19, _) => {
                let (d, v) = match instruction.kind {
                    RegLit16(d, v) => (d, v as u64),
                    RegLit32(d, v) => (d, v as u64),
                    Lit64(d, v) => (d, v as u64),
                    RegHigh16(d, v) => (d, (v as u64) << 48),
                    _ => bail!("DEX 寬常數格式錯誤"),
                };
                out.constant(d as usize, v as u32);
                out.constant(d as usize + 1, (v >> 32) as u32);
            }
            (0x1a..=0x1c | 0x22, _) => {
                let (d, value) = match instruction.kind {
                    RegIndex(d, i) if op == 0x1a => (d as usize, dex.text(i as usize)?),
                    RegIndex32(d, i) => (d as usize, dex.text(i as usize)?),
                    RegIndex(d, i) => (d as usize, dex.ty(i as usize)?),
                    _ => bail!("DEX 索引格式錯誤"),
                };
                match op {
                    0x22 => out.helper(move |f| {
                        f.r[d] = f.app.instance(&value)?;
                        Ok(())
                    }),
                    0x1c => out.helper(move |f| {
                        f.r[d] = f.app.class_value(&value)?;
                        Ok(())
                    }),
                    _ => out.helper(move |f| {
                        f.r[d] = f.app.intern(&value, None)?;
                        Ok(())
                    }),
                }
            }
            (0x1d | 0x1e, &Reg(aa)) => {
                let s = aa as usize;
                if op == 0x1e {
                    exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                        f.app.monitor(f.r[s], false)
                    })?;
                } else {
                    let site = out.checkpoint(pc);
                    exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                        // 被喚醒後從 monitor-enter 重新取鎖，不重跑前一個方法。
                        if let Some(result) = f.returned.take() {
                            result?;
                        }
                        if let Err(mut err) = f.app.monitor(f.r[s], true) {
                            if let Some(wait) = err.downcast_mut::<concurrent::Waiting>() {
                                wait.save(f, site)?;
                            }
                            return Err(err);
                        }
                        Ok(())
                    })?;
                }
            }
            (0x1f, &RegIndex(r, i)) => {
                let ty = dex.ty(i as usize)?;
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    let id = f.r[r as usize];
                    if id != 0 && !f.app.is_type(id, &ty)? {
                        let reason = format!("{} 無法轉為 {ty}", f.app.obj(id)?.ty);
                        return f.app.exception("Ljava/lang/ClassCastException;", &reason);
                    }
                    Ok(())
                })?;
            }
            (0x20, &RegRegIndex(d, s, i)) => {
                let ty = dex.ty(i as usize)?;
                out.helper(move |f| {
                    let id = f.r[s as usize];
                    f.r[d as usize] = u32::from(id != 0 && f.app.is_type(id, &ty)?);
                    Ok(())
                });
            }
            (0x21, &Regs(d, s)) => {
                let (d, s) = (d as usize, s as usize);
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    if f.r[s] == 0 {
                        return f
                            .app
                            .exception("Ljava/lang/NullPointerException;", "讀取空陣列長度");
                    }
                    f.r[d] = f.app.obj(f.r[s])?.array_len() as u32;
                    Ok(())
                })?;
            }
            (0x23, &RegRegIndex(d, s, i)) => {
                let (d, s, ty) = (d as usize, s as usize, dex.ty(i as usize)?);
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    if (f.r[s] as i32) < 0 {
                        return f.app.exception(
                            "Ljava/lang/NegativeArraySizeException;",
                            "陣列長度不可為負",
                        );
                    }
                    f.r[d] = f.app.array(&ty, f.r[s] as usize)?;
                    Ok(())
                })?;
            }
            (0x26, &RegBranch32(d, rel)) => {
                let Data::ArrayData {
                    element_width,
                    element_count,
                    data,
                } = payload(rel)?
                else {
                    bail!("DEX 陣列格式無效")
                };
                let (d, size, count) =
                    (d as usize, *element_width as usize, *element_count as usize);
                ensure!(
                    matches!(size, 1 | 2 | 4 | 8) && count <= 32768 && data.len() >= size * count,
                    "DEX 陣列格式無效"
                );
                let bytes = data.clone();
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    if f.r[d] == 0 {
                        return f
                            .app
                            .exception("Ljava/lang/NullPointerException;", "填入空陣列");
                    }
                    let array = f.app.obj_mut(f.r[d])?;
                    let width = match array.ty.as_str() {
                        "[B" | "[Z" => 1,
                        "[S" | "[C" => 2,
                        "[F" | "[I" => 4,
                        "[J" | "[D" => 8,
                        _ => bail!("DEX 資料只能寫入基本型別陣列"),
                    };
                    ensure!(
                        width == size && array.array_len() >= count,
                        "陣列寬度或長度不符"
                    );
                    if array.ty == "[B" {
                        array.bytes[..count].copy_from_slice(&bytes[..count]);
                        return Ok(());
                    }
                    for (i, v) in bytes.chunks_exact(size).take(count).enumerate() {
                        let mut b = [0; 8];
                        b[..size].copy_from_slice(v);
                        let value = u64::from_le_bytes(b);
                        array.items[i] = value as u32;
                        if width == 8 {
                            array.high_words[i] = (value >> 32) as u32;
                        }
                    }
                    Ok(())
                })?;
            }
            (0x27, &Reg(s)) => {
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    if f.r[s as usize] == 0 {
                        return f
                            .app
                            .exception("Ljava/lang/NullPointerException;", "不能拋出空參照");
                    }
                    f.app.throw(f.r[s as usize])
                })?;
            }
            (0x28, &Branch8(rel)) => out.jump(pc, rel.into(), None)?,
            (0x29, &Branch16(rel)) => out.jump(pc, rel.into(), None)?,
            (0x2a, &Branch32(rel)) => out.jump(pc, rel, None)?,
            (0x2b | 0x2c, &RegBranch32(s, rel)) => {
                let table = payload(rel)?;
                let targets = match (op, table) {
                    (0x2b, Data::PackedSwitch { targets, .. })
                    | (0x2c, Data::SparseSwitch { targets, .. }) => targets,
                    _ => bail!("DEX 分支表格式錯誤"),
                };
                cases += targets.len();
                ensure!(cases <= 2048, "過大的 DEX 分支表");
                for (i, &target) in targets.iter().enumerate() {
                    let key = match table {
                        Data::PackedSwitch { first_key, .. } => first_key.wrapping_add(i as i32),
                        Data::SparseSwitch { keys, .. } => keys[i],
                        _ => unreachable!(),
                    };
                    out.constant(TEMP, key as u32);
                    out.jump(pc, target, Some((0, s as usize, TEMP)))?;
                }
            }
            (0x2f | 0x30, &RegRegReg(d, x, y)) => {
                let (d, x, y) = (d as usize, x as usize, y as usize);
                out.helper(move |f| {
                    let ord = f64::from_bits(f.wide(x)).partial_cmp(&f64::from_bits(f.wide(y)));
                    f.r[d] = ord
                        .map(|o| o as i32)
                        .unwrap_or(if op == 0x2f { -1 } else { 1 })
                        as u32;
                    Ok(())
                })
            }
            (0x2d | 0x2e, &RegRegReg(d, x, y)) => {
                let (d, x, y) = (d as usize, x as usize, y as usize);
                out.helper(move |f| {
                    let ord = f32::from_bits(f.r[x]).partial_cmp(&f32::from_bits(f.r[y]));
                    f.r[d] = ord
                        .map(|o| o as i32)
                        .unwrap_or(if op == 0x2d { -1 } else { 1 })
                        as u32;
                    Ok(())
                })
            }
            (0x32..=0x37, &RegRegBranch16(x, y, rel)) => {
                out.jump(pc, rel.into(), Some((op - 0x32, x as usize, y as usize)))?
            }
            (0x38..=0x3d, &RegBranch16(x, rel)) => {
                out.constant(TEMP, 0);
                out.jump(pc, rel.into(), Some((op - 0x38, x as usize, TEMP)))?;
            }
            (0x44..=0x51, &RegRegReg(d, x, y)) => {
                let kind = (op - 0x44) % 7;
                let (d, x, y) = (d as usize, x as usize, y as usize);
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    let index = f.r[y] as usize;
                    if f.r[x] == 0 {
                        return f.app.exception("Ljava/lang/NullPointerException;", "陣列");
                    }
                    let array = f.app.obj(f.r[x])?;
                    if index >= array.array_len() {
                        return f.app.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "陣列索引越界",
                        );
                    }
                    if op == 0x4d && f.r[d] != 0 {
                        let component = array.ty.strip_prefix('[').context("需要陣列")?.to_owned();
                        if !f.app.is_type(f.r[d], &component)? {
                            return f
                                .app
                                .exception("Ljava/lang/ArrayStoreException;", &component);
                        }
                    }
                    let array = f.app.obj_mut(f.r[x])?;
                    ensure!(
                        array.ty.starts_with('[')
                            && (kind == 1) == matches!(array.ty.as_str(), "[J" | "[D"),
                        "陣列元素型別不符"
                    );
                    if array.ty == "[B" {
                        ensure!(kind == 4, "位元組陣列指令型別不符");
                        let slot = array.bytes.get_mut(index).context("陣列索引越界")?;
                        if op < 0x4b {
                            f.r[d] = *slot as i8 as u32;
                        } else {
                            *slot = f.r[d] as u8;
                        }
                        return Ok(());
                    }
                    let slot = array.items.get_mut(index).context("陣列索引越界")?;
                    if op < 0x4b {
                        f.r[d] = match kind {
                            3 => *slot & 1,
                            4 => *slot as i8 as u32,
                            5 => *slot & 65535,
                            6 => *slot as i16 as u32,
                            _ => *slot,
                        };
                        if kind == 1 {
                            f.r[d + 1] = array.high_words[index];
                        }
                    } else {
                        *slot = f.r[d];
                        if kind == 1 {
                            array.high_words[index] = f.r[d + 1];
                        }
                    }
                    Ok(())
                })?;
            }
            (0x52..=0x6d, _) => {
                let (d, s, index) = match instruction.kind {
                    RegRegIndex(d, s, i) => (d as usize, s as usize, i),
                    RegIndex(d, i) => (d as usize, 0, i),
                    _ => bail!("DEX 欄位格式錯誤"),
                };
                let reference = dex.member(index as usize, false)?;
                let wide = (op - 0x52) % 7 == 1;
                let is_static = op >= 0x60;
                let read = if is_static { op < 0x67 } else { op < 0x59 };
                // 每個存取點第一次真正執行時才解析。未走到的分支不會載入額外 DEX。
                let resolved = std::cell::OnceCell::<Member>::new();
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    let key = if let Some(key) = resolved.get() {
                        key
                    } else {
                        let key = f.app.resolve_dex_field(&reference, is_static)?;
                        resolved.get_or_init(|| key)
                    };
                    if !is_static && f.r[s] == 0 {
                        return f.app.exception(
                            "Ljava/lang/NullPointerException;",
                            &format!("空參照存取 {}.{}", key.owner, key.name),
                        );
                    }
                    if read {
                        let v = if is_static {
                            f.app.static_field(key)?
                        } else {
                            *f.app.obj(f.r[s])?.fields.get(key).unwrap_or(&0)
                        };
                        if wide {
                            f.store(d, v)
                        } else {
                            f.r[d] = v as u32
                        }
                    } else {
                        let value = if wide { f.wide(d) } else { u64::from(f.r[d]) };
                        if is_static {
                            f.app.initialize(&key.owner)?;
                            f.app.statics.insert(key.clone(), value);
                        } else {
                            f.app.put_instance_field(f.r[s], key, value)?;
                        }
                    }
                    Ok(())
                })?;
            }
            (0x24 | 0x25 | 0x6e..=0x72 | 0x74..=0x78, _) => {
                let (args, index) = match instruction.kind {
                    Invoke35c { count, idx, regs } => (Arguments::Short(regs, count as usize), idx),
                    InvokeRange3rc { count, idx, start } => {
                        let range = start as usize..start as usize + count as usize;
                        ensure!(range.end <= regs, "DEX 呼叫範圍越界");
                        (Arguments::Range(range), idx)
                    }
                    _ => bail!("DEX 呼叫格式錯誤"),
                };
                if op == 0x24 || op == 0x25 {
                    let ty = dex.ty(index as usize)?;
                    ensure!(
                        !matches!(ty.as_str(), "[J" | "[D"),
                        "寬陣列不可使用 filled-new-array"
                    );
                    out.helper(move |f| {
                        let mut tmp = [0; 5];
                        let values = args.read(&f.r, &mut tmp);
                        let id = f.app.array(&ty, values.len())?;
                        let array = f.app.obj_mut(id)?;
                        if ty == "[B" {
                            for (slot, &word) in array.bytes.iter_mut().zip(values) {
                                *slot = word as u8;
                            }
                        } else {
                            array.items.copy_from_slice(values);
                        }
                        f.r[RESULT] = id;
                        Ok(())
                    });
                    continue;
                }
                let m = dex.member(index as usize, true)?;
                let kind = if op >= 0x74 { op - 6 } else { op };
                let site = out.checkpoint(pc);
                exceptions::guarded(&mut out, dex, &code, pc, &mut cases, move |f| {
                    // 恢復時把子方法的返回值或例外交回同一個 try 區域，不重跑呼叫。
                    let result = if let Some(result) = f.returned.take() {
                        result?
                    } else {
                        let mut tmp = [0; 5];
                        let params = args.read(&f.r, &mut tmp);
                        match f.app.invoke(&m, params, kind) {
                            Ok(value) => value,
                            Err(mut error) => {
                                if let Some(wait) = error.downcast_mut::<concurrent::Waiting>() {
                                    wait.save(f, site)?;
                                }
                                return Err(error);
                            }
                        }
                    };
                    f.store(RESULT, result);
                    Ok(())
                })?;
            }
            (0x7b..=0x80, &Regs(d, s)) => {
                let (d, s) = (d as usize, s as usize);
                out.helper(move |f| {
                    match op {
                        0x7b => f.r[d] = f.r[s].wrapping_neg(),
                        0x7c => f.r[d] = !f.r[s],
                        0x7d => f.store(d, f.wide(s).wrapping_neg()),
                        0x7e => f.store(d, !f.wide(s)),
                        0x7f => f.r[d] = f.r[s] ^ (1 << 31),
                        _ => f.store(d, f.wide(s) ^ (1 << 63)),
                    }
                    Ok(())
                })
            }
            (0x81..=0x8f, &Regs(d, s)) => {
                let (d, s) = (d as usize, s as usize);
                out.helper(move |f| {
                    let x = f.r[s];
                    match op {
                        0x81 => f.store(d, x as i32 as u64),
                        0x82 => f.r[d] = (x as i32 as f32).to_bits(),
                        0x83 => f.store(d, (x as i32 as f64).to_bits()),
                        0x84 => f.r[d] = x,
                        0x85 => f.r[d] = (f.wide(s) as i64 as f32).to_bits(),
                        0x86 => f.store(d, (f.wide(s) as i64 as f64).to_bits()),
                        0x87 => f.r[d] = f32::from_bits(x) as i32 as u32,
                        0x88 => f.store(d, f32::from_bits(x) as i64 as u64),
                        0x89 => f.store(d, (f32::from_bits(x) as f64).to_bits()),
                        0x8a => f.r[d] = f64::from_bits(f.wide(s)) as i32 as u32,
                        0x8b => f.store(d, f64::from_bits(f.wide(s)) as i64 as u64),
                        0x8c => f.r[d] = (f64::from_bits(f.wide(s)) as f32).to_bits(),
                        0x8d => f.r[d] = x as i8 as u32,
                        0x8e => f.r[d] = x as u16 as u32,
                        _ => f.r[d] = x as i16 as u32,
                    }
                    Ok(())
                })
            }
            (0x31 | 0x9b..=0xa5 | 0xab..=0xaf | 0xbb..=0xc5 | 0xcb..=0xcf, _) => {
                let (d, x, y, kind) = match instruction.kind {
                    RegRegReg(d, x, y) => (d as usize, x as usize, y as usize, op),
                    Regs(d, s) => (d as usize, d as usize, s as usize, op - 32),
                    _ => bail!("DEX 寬算術格式錯誤"),
                };
                out.helper(move |f| {
                    let a = f.wide(x);
                    let b = if matches!(kind, 0xa3..=0xa5) {
                        u64::from(f.r[y])
                    } else {
                        f.wide(y)
                    };
                    if kind == 0x31 {
                        f.r[d] = (a as i64).cmp(&(b as i64)) as i32 as u32;
                        return Ok(());
                    }
                    ensure!(!matches!(kind, 0x9e | 0x9f) || b != 0, "整數除以零");
                    let value = match kind {
                        0x9b => a.wrapping_add(b),
                        0x9c => a.wrapping_sub(b),
                        0x9d => a.wrapping_mul(b),
                        0x9e => (a as i64).wrapping_div(b as i64) as u64,
                        0x9f => (a as i64).wrapping_rem(b as i64) as u64,
                        0xa0 => a & b,
                        0xa1 => a | b,
                        0xa2 => a ^ b,
                        0xa3 => a.wrapping_shl(b as u32),
                        0xa4 => (a as i64).wrapping_shr(b as u32) as u64,
                        0xa5 => a.wrapping_shr(b as u32),
                        0xab => (f64::from_bits(a) + f64::from_bits(b)).to_bits(),
                        0xac => (f64::from_bits(a) - f64::from_bits(b)).to_bits(),
                        0xad => (f64::from_bits(a) * f64::from_bits(b)).to_bits(),
                        0xae => (f64::from_bits(a) / f64::from_bits(b)).to_bits(),
                        _ => (f64::from_bits(a) % f64::from_bits(b)).to_bits(),
                    };
                    f.store(d, value);
                    Ok(())
                })
            }
            (0x90..=0x9a | 0xa6..=0xaa | 0xb0..=0xba | 0xc6..=0xca | 0xd0..=0xe2, _) => {
                let (d, x, y, kind) = match instruction.kind {
                    RegRegReg(d, x, y) => (d as usize, x as usize, y as usize, op - 0x90),
                    Regs(d, s) => (d as usize, d as usize, s as usize, op - 0xb0),
                    RegRegLit16(d, s, v) => {
                        out.constant(TEMP, v as u32);
                        (d as usize, s as usize, TEMP, op - 0xd0)
                    }
                    RegRegLit8(d, s, v) => {
                        out.constant(TEMP, v as u32);
                        (d as usize, s as usize, TEMP, op - 0xd8)
                    }
                    _ => bail!("DEX 算術格式錯誤"),
                };
                let (x, y) = if kind == 1 && op >= 0xd0 {
                    (y, x)
                } else {
                    (x, y)
                };
                let fun: fn(u32, u32) -> u32 = match kind {
                    0..=2 | 5..=10 => {
                        out.integer(kind, d, x, y)?;
                        continue;
                    }
                    3 => |a, b| (a as i32).wrapping_div(b as i32) as u32,
                    4 => |a, b| (a as i32).wrapping_rem(b as i32) as u32,
                    22 => |a, b| (f32::from_bits(a) + f32::from_bits(b)).to_bits(),
                    23 => |a, b| (f32::from_bits(a) - f32::from_bits(b)).to_bits(),
                    24 => |a, b| (f32::from_bits(a) * f32::from_bits(b)).to_bits(),
                    25 => |a, b| (f32::from_bits(a) / f32::from_bits(b)).to_bits(),
                    26 => |a, b| (f32::from_bits(a) % f32::from_bits(b)).to_bits(),
                    _ => bail!("算術指令無效"),
                };
                out.helper(move |f| {
                    ensure!(!matches!(kind, 3 | 4) || f.r[y] != 0, "整數除以零");
                    f.r[d] = fun(f.r[x], f.r[y]);
                    Ok(())
                })
            }
            _ => bail!("尚未支援 DEX 指令 0x{op:02x} @ {pc:#x}"),
        }
    }
    out.finish(regs, ins)
}
