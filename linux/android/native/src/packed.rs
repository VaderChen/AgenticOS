//! 依照 ELF RELR 與 Android APS2 的欄位順序，一次只交付一筆重定位。
//! 資料取自 ELF 檔案的唯讀切片，寫入只能經過 Image 的權限與範圍檢查。
use anyhow::{Context, Result, bail, ensure};
use object::{Object, ObjectSegment, read::elf::ElfFile64};

#[derive(Default)]
pub struct Packed {
    pub addr: usize,
    pub len: usize,
}
impl Packed {
    pub fn data<'a>(&self, file: &ElfFile64<'a>) -> Result<&'a [u8]> {
        if self.addr == 0 && self.len == 0 {
            return Ok(&[]);
        }
        ensure!(
            self.addr != 0 && (1..=8 * 1024 * 1024).contains(&self.len),
            "壓縮重定位表長度錯誤"
        );
        for seg in file.segments() {
            if let Some(bytes) = seg.data_range(self.addr as u64, self.len as u64)? {
                return Ok(bytes);
            }
        }
        bail!("壓縮重定位表超出 ELF 檔案")
    }
}
fn signed(data: &mut &[u8]) -> Result<i64> {
    let mut value = 0u64;
    for shift in (0..64).step_by(7) {
        let (&byte, rest) = data.split_first().context("APS2 整數截斷")?;
        *data = rest;
        ensure!(shift != 63 || matches!(byte, 0 | 127), "APS2 整數溢位");
        value |= u64::from(byte & 127) << shift;
        if byte & 128 == 0 {
            if byte & 64 != 0 && shift < 63 {
                value |= u64::MAX << (shift + 7);
            }
            return Ok(value as i64);
        }
    }
    bail!("APS2 整數過長")
}
pub fn aps2(
    data: &[u8],
    mut apply: impl FnMut(usize, u32, usize, i64) -> Result<()>,
) -> Result<()> {
    if data.is_empty() {
        return Ok(());
    }
    let mut rest = data
        .strip_prefix(b"APS2")
        .context("Android 重定位檔頭錯誤")?;
    let mut remaining = signed(&mut rest)?;
    ensure!((0..=524288).contains(&remaining), "Android 重定位數量無效");
    let mut slot = signed(&mut rest)?;
    let mut addend = 0i64;
    while remaining > 0 {
        let count = signed(&mut rest)?;
        let flags = signed(&mut rest)?;
        ensure!(
            count > 0 && count <= remaining && (0..16).contains(&flags) && flags & 12 != 4,
            "APS2 群組無效"
        );
        let grouped_delta = if flags & 2 != 0 {
            Some(signed(&mut rest)?)
        } else {
            None
        };
        let grouped_info = if flags & 1 != 0 {
            Some(signed(&mut rest)?)
        } else {
            None
        };
        match flags & 12 {
            12 => {
                addend = addend
                    .checked_add(signed(&mut rest)?)
                    .context("APS2 加數溢位")?
            }
            0 => addend = 0,
            _ => (),
        }
        for _ in 0..count {
            let delta = if let Some(d) = grouped_delta {
                d
            } else {
                signed(&mut rest)?
            };
            slot = slot.checked_add(delta).context("APS2 位置溢位")?;
            let info = if let Some(i) = grouped_info {
                i
            } else {
                signed(&mut rest)?
            };
            if flags & 12 == 8 {
                addend = addend
                    .checked_add(signed(&mut rest)?)
                    .context("APS2 加數溢位")?
            }
            ensure!(slot >= 0 && info >= 0, "APS2 位置或符號無效");
            apply(slot as usize, info as u32, (info >> 32) as usize, addend)?;
        }
        remaining -= count;
    }
    // LLD 在版面重新收斂時保留舊區段大小，剩餘空間會補零。
    ensure!(rest.iter().all(|&v| v == 0), "多餘的 APS2 資料");
    Ok(())
}
pub fn relr(data: &[u8], mut write: impl FnMut(usize) -> Result<()>) -> Result<()> {
    ensure!(data.len().is_multiple_of(8), "RELR 表截斷");
    let mut next = None;
    let mut count = 0usize;
    for chunk in data.chunks_exact(8) {
        let word = usize::from_le_bytes(chunk.try_into()?);
        if word & 1 == 0 {
            ensure!(next.is_none_or(|n| n <= word), "RELR 重複或倒序");
            next = Some(word.checked_add(8).context("RELR 位址溢位")?);
            count += 1;
            write(word)?;
        } else {
            let base = next.context("RELR 缺少起始位置")?;
            next = Some(base.checked_add(63 * 8).context("RELR 點陣溢位")?);
            let mut bits = word >> 1;
            count += bits.count_ones() as usize;
            while bits != 0 {
                write(base + bits.trailing_zeros() as usize * 8)?;
                bits &= bits - 1;
            }
        }
        ensure!(count <= 524288, "RELR 數量超限");
    }
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn mixed_groups() {
        let mut got = vec![];
        aps2(
            b"APS2\x03\x00\x02\x0f\x08\x01\x05\x01\x08\x78\x02\x7e",
            |s, t, i, a| {
                got.push((s, t, i, a));
                Ok(())
            },
        )
        .unwrap();
        assert_eq!(got, [(8, 1, 0, 5), (16, 1, 0, 5), (8, 2, 0, 3)]);
        for data in [
            &b"APS2\x01\x00\x00\x0f"[..],
            b"APS2\x01\x00\x02\x01",
            b"APS2\x80",
            b"APS2\xff",
            b"bad",
        ] {
            assert!(aps2(data, |_, _, _, _| Ok(())).is_err());
        }
    }
    #[test]
    fn aps2_zero_padding() {
        let mut n = 0;
        aps2(b"APS2\x01\x00\x01\x03\x08\x01\0\0\0\0\0", |_, _, _, _| {
            n += 1;
            Ok(())
        })
        .unwrap();
        assert_eq!(n, 1);
        assert!(aps2(b"APS2\x01\x00\x01\x03\x08\x01\0\0\x01", |_, _, _, _| Ok(())).is_err());
    }
    #[test]
    fn bitmap_and_bounds() {
        let data = [0x400usize, 0b1011, 3].map(usize::to_le_bytes);
        let mut got = vec![];
        relr(data.as_flattened(), |v| {
            got.push(v);
            Ok(())
        })
        .unwrap();
        assert_eq!(got, [0x400, 0x408, 0x418, 0x600]);
        assert!(relr(&[0; 7], |_| Ok(())).is_err());
        assert!(relr(&3usize.to_le_bytes(), |_| Ok(())).is_err());
        assert!(relr(&(usize::MAX - 1).to_le_bytes(), |_| Ok(())).is_err());
    }
}
