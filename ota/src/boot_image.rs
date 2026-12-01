use crate::package::{MAX_IMAGE, regular, save};
use anyhow::{Result, ensure};
use ring::digest::{Context, SHA1_FOR_LEGACY_USE_ONLY};
use ring::{
    rand::SystemRandom,
    signature::{RSA_PKCS1_SHA256, RsaKeyPair},
};
use std::path::Path;

// 傳統 boot v1 的識別欄位由元件及各自的小端長度計算，與 OTA 的 Ed25519 簽章分開處理。
struct V1<'a> {
    header: &'a [u8],
    parts: [&'a [u8]; 4],
    id: String,
}
fn component_id(parts: &[&[u8]; 4]) -> [u8; 20] {
    let mut hash = Context::new(&SHA1_FOR_LEGACY_USE_ONLY);
    for p in parts {
        hash.update(p);
        hash.update(&(p.len() as u32).to_le_bytes());
    }
    hash.finish()
        .as_ref()
        .try_into()
        .expect("SHA-1 固定為 20 位元組")
}
fn decode(data: &[u8]) -> Result<V1<'_>> {
    crate::package::android_boot(data)?;
    let word = |pos| u32::from_le_bytes(data[pos..][..4].try_into().unwrap()) as usize;
    ensure!(
        word(40) == 1 && word(1644) == 1648,
        "需要完整的 Android boot v1 表頭"
    );
    let page = word(36);
    let mut at = page;
    let mut parts = [&[][..]; 4];
    for (part, pos) in parts.iter_mut().zip([8, 16, 24, 1632]) {
        let size = word(pos);
        *part = data
            .get(at..at + size)
            .ok_or_else(|| anyhow::anyhow!("映像元件截斷"))?;
        at += size.next_multiple_of(page);
    }
    let hash = component_id(&parts);
    ensure!(data[576..596] == hash, "原廠映像的元件與表頭識別值不符");
    let id = data[576..608].iter().map(|b| format!("{b:02x}")).collect();
    Ok(V1 {
        header: &data[..page],
        parts,
        id,
    })
}
fn der(tag: u8, value: &[u8]) -> Vec<u8> {
    let len = value.len().to_be_bytes();
    let mut out = vec![tag];
    if value.len() < 128 {
        out.push(value.len() as u8);
    } else {
        let pos = len.iter().position(|b| *b != 0).expect("非零長度");
        out.push(0x80 | (len.len() - pos) as u8);
        out.extend_from_slice(&len[pos..]);
    }
    out.extend_from_slice(value);
    out
}
pub fn sign(boot: &Path, private: &Path, cert: &Path, out: &Path) -> Result<()> {
    let mut image = regular(boot, MAX_IMAGE)?;
    let parsed = decode(&image)?;
    let page = parsed.header.len();
    let used = page
        + parsed
            .parts
            .iter()
            .map(|p| p.len().next_multiple_of(page))
            .sum::<usize>();
    ensure!(used == image.len(), "需提供未簽署的完整開機映像");
    let key = RsaKeyPair::from_pkcs8(&regular(private, 16384)?)
        .map_err(|_| anyhow::anyhow!("無效的擁有者 RSA 私鑰"))?;
    let certificate = regular(cert, 16384)?;
    let size = (image.len() as u64).to_be_bytes();
    let first = size.iter().position(|v| *v != 0).unwrap_or(7);
    let start = if size[first] & 0x80 != 0 {
        first - 1
    } else {
        first
    };
    let attrs = der(
        0x30,
        &[der(0x13, b"/boot"), der(2, &size[start..])].concat(),
    );
    image.extend_from_slice(&attrs);
    let mut signature = vec![0; key.public().modulus_len()];
    key.sign(
        &RSA_PKCS1_SHA256,
        &SystemRandom::new(),
        &image,
        &mut signature,
    )
    .map_err(|_| anyhow::anyhow!("簽署開機映像失敗"))?;
    image.truncate(used);
    let algorithm = der(
        0x30,
        &[6, 9, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 0x0b],
    );
    image.extend_from_slice(&der(
        0x30,
        &[
            der(2, &[1]),
            certificate,
            algorithm,
            attrs,
            der(4, &signature),
        ]
        .concat(),
    ));
    save(out, &image, false)
}
pub fn repack(
    boot: &Path,
    recovery: &Path,
    device_id: &str,
    ramdisk: &Path,
    out: &Path,
) -> Result<()> {
    let boot = regular(boot, MAX_IMAGE)?;
    let recovery = regular(recovery, MAX_IMAGE)?;
    let base = decode(&boot)?;
    let trusted = decode(&recovery)?;
    ensure!(
        device_id
            .trim()
            .trim_start_matches("0x")
            .eq_ignore_ascii_case(&trusted.id),
        "recovery 識別值與實機不符"
    );
    ensure!(
        base.parts[0] == trusted.parts[0]
            && base.parts[2] == trusted.parts[2]
            && base.parts[3] == trusted.parts[3],
        "兩份原廠映像的核心或其他板級元件不一致"
    );
    let ramdisk = regular(ramdisk, MAX_IMAGE)?;
    ensure!(
        ramdisk.starts_with(&[0x1f, 0x8b, 8]),
        "Linux initramfs 需要 gzip 格式"
    );
    let mut parts = base.parts;
    parts[1] = &ramdisk;
    let mut image = base.header.to_vec();
    let page = image.len();
    image[16..20].copy_from_slice(&(ramdisk.len() as u32).to_le_bytes());
    image[576..608].fill(0);
    image[576..596].copy_from_slice(&component_id(&parts));
    if !parts[3].is_empty() {
        let dtbo = page
            + parts[..3]
                .iter()
                .map(|p| p.len().next_multiple_of(page))
                .sum::<usize>();
        image[1636..1644].copy_from_slice(&(dtbo as u64).to_le_bytes());
    }
    for part in parts {
        image.extend_from_slice(part);
        image.resize(image.len().next_multiple_of(page), 0);
    }
    decode(&image)?;
    save(out, &image, false)
}
