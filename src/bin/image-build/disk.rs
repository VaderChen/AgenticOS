//! 產生有主備 GPT 與 FAT32 EFI 系統分割區的稀疏磁碟。
use anyhow::{Context, Result, ensure};
use std::{
    fs::{File, Permissions},
    os::unix::fs::{FileExt, PermissionsExt},
    path::Path,
};
use tempfile::NamedTempFile;
use uuid::Uuid;

const BLOCK: usize = 512;
const SECTORS: usize = 131072;
const FIRST: usize = 2048;
const LAST: usize = SECTORS - 2049;
fn u16_at(b: &mut [u8], offset: usize, v: u16) {
    b[offset..offset + 2].copy_from_slice(&v.to_le_bytes())
}
fn u32_at(b: &mut [u8], offset: usize, v: u32) {
    b[offset..offset + 4].copy_from_slice(&v.to_le_bytes())
}
fn u64_at(b: &mut [u8], offset: usize, v: u64) {
    b[offset..offset + 8].copy_from_slice(&v.to_le_bytes())
}
fn header(current: usize, alt: usize, table: usize, parts: &[u8], id: &[u8; 16]) -> [u8; 92] {
    let mut b = [0; 92];
    b[..8].copy_from_slice(b"EFI PART");
    u32_at(&mut b, 8, 0x10000);
    u32_at(&mut b, 12, 92);
    for (i, n) in [current, alt, 34, SECTORS - 34].into_iter().enumerate() {
        u64_at(&mut b, 24 + i * 8, n as u64);
    }
    b[56..72].copy_from_slice(id);
    u64_at(&mut b, 72, table as u64);
    u32_at(&mut b, 80, 128);
    u32_at(&mut b, 84, 128);
    u32_at(&mut b, 88, crc32fast::hash(parts));
    let crc = crc32fast::hash(&b);
    u32_at(&mut b, 16, crc);
    b
}
fn entry(name: &str, cluster: usize, size: usize, dir: bool) -> [u8; 32] {
    let mut b = [0; 32];
    b[..11].fill(b' ');
    b[..name.len()].copy_from_slice(name.as_bytes());
    b[11] = if dir { 0x10 } else { 0x20 };
    u16_at(&mut b, 20, (cluster >> 16) as u16);
    u16_at(&mut b, 26, cluster as u16);
    u32_at(&mut b, 28, size as u32);
    b
}
fn put(file: &File, lba: usize, data: &[u8]) -> Result<()> {
    Ok(file.write_all_at(data, (lba * BLOCK) as u64)?)
}
pub fn write(path: &Path, short: &str, exe: &[u8], notice: &[u8]) -> Result<()> {
    const SIZE: usize = LAST - FIRST + 1;
    const FAT: usize = (SIZE * 4).div_ceil(BLOCK);
    const DATA: usize = FIRST + 32 + 2 * FAT;
    let n = exe.len().div_ceil(BLOCK);
    let extra = notice.len().div_ceil(BLOCK);
    ensure!(
        n > 0 && extra > 0 && DATA + 3 + n + extra <= LAST + 1,
        "映像檔空間不足"
    );
    let tmp = NamedTempFile::new_in(path.parent().context("磁碟路徑缺少目錄")?)?;
    let f = tmp.as_file();
    f.set_len((SECTORS * BLOCK) as u64)?;
    let id = Uuid::new_v4().to_bytes_le();
    let mut parts = [0; 16384];
    parts[..16].copy_from_slice(&[
        0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b,
    ]);
    parts[16..32].copy_from_slice(&Uuid::new_v4().to_bytes_le());
    u64_at(&mut parts, 32, FIRST as u64);
    u64_at(&mut parts, 40, LAST as u64);
    for (i, c) in "AgenticOS".encode_utf16().enumerate() {
        u16_at(&mut parts, 56 + i * 2, c);
    }
    let mut mbr = [0; BLOCK];
    mbr[446..454].copy_from_slice(&[0, 0, 2, 0, 0xee, 255, 255, 255]);
    u32_at(&mut mbr, 454, 1);
    u32_at(&mut mbr, 458, (SECTORS - 1) as u32);
    mbr[510..].copy_from_slice(&[85, 170]);
    put(f, 0, &mbr)?;
    put(f, 1, &header(1, SECTORS - 1, 2, &parts, &id))?;
    put(f, 2, &parts)?;
    put(f, SECTORS - 33, &parts)?;
    put(
        f,
        SECTORS - 1,
        &header(SECTORS - 1, 1, SECTORS - 33, &parts, &id),
    )?;
    let mut boot = [0; BLOCK];
    boot[..3].copy_from_slice(&[0xeb, 0x58, 0x90]);
    boot[3..11].copy_from_slice(b"AGENTOS ");
    u16_at(&mut boot, 11, 512);
    boot[13] = 1;
    u16_at(&mut boot, 14, 32);
    boot[16] = 2;
    boot[21] = 0xf8;
    u16_at(&mut boot, 24, 63);
    u16_at(&mut boot, 26, 255);
    u32_at(&mut boot, 28, FIRST as u32);
    u32_at(&mut boot, 32, SIZE as u32);
    u32_at(&mut boot, 36, FAT as u32);
    u32_at(&mut boot, 44, 2);
    u16_at(&mut boot, 48, 1);
    u16_at(&mut boot, 50, 6);
    boot[64] = 128;
    boot[66] = 41;
    boot[67..71].copy_from_slice(&id[..4]);
    boot[71..90].copy_from_slice(b"AGENTICOS  FAT32   ");
    boot[510..].copy_from_slice(&[85, 170]);
    let mut info = [0; BLOCK];
    for (o, v) in [
        (0, 0x41615252),
        (484, 0x61417272),
        (488, u32::MAX),
        (492, u32::MAX),
    ] {
        u32_at(&mut info, o, v);
    }
    info[510..].copy_from_slice(&[85, 170]);
    for base in [FIRST, FIRST + 6] {
        put(f, base, &boot)?;
        put(f, base + 1, &info)?;
    }
    let mut fat = vec![0; FAT * BLOCK];
    for i in 0..5 + n + extra {
        let v = if i == 0 {
            0xffffff8
        } else if i >= 5 && i != 4 + n && i < 4 + n + extra {
            (i + 1) as u32
        } else {
            0xfffffff
        };
        u32_at(&mut fat, 4 * i, v);
    }
    put(f, FIRST + 32, &fat)?;
    put(f, FIRST + 32 + FAT, &fat)?;
    put(
        f,
        DATA,
        &[
            entry("EFI", 3, 0, true),
            entry("NOTICE  TXT", 5 + n, notice.len(), false),
        ]
        .concat(),
    )?;
    put(
        f,
        DATA + 1,
        &[
            entry(".", 3, 0, true),
            entry("..", 0, 0, true),
            entry("BOOT", 4, 0, true),
        ]
        .concat(),
    )?;
    put(
        f,
        DATA + 2,
        &[
            entry(".", 4, 0, true),
            entry("..", 3, 0, true),
            entry(short, 5, exe.len(), false),
        ]
        .concat(),
    )?;
    put(f, DATA + 3, exe)?;
    put(f, DATA + 3 + n, notice)?;
    f.set_permissions(Permissions::from_mode(0o644))?;
    f.sync_all()?;
    tmp.persist(path)?;
    Ok(())
}
