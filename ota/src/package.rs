use anyhow::{Context, Result, ensure};
use ring::{
    rand::SystemRandom,
    signature::{ED25519, Ed25519KeyPair, KeyPair, UnparsedPublicKey},
};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File},
    io::{self, Read, Write},
    os::unix::fs::DirBuilderExt,
    path::Path,
};
use tempfile::NamedTempFile;

const MAGIC: &[u8; 8] = b"AOSOTA01";
const DOMAIN: &[u8] = b"AgenticOS boot update v1\0";
const MAX_META: usize = 2048;
pub const MAX_IMAGE: u64 = 128 << 20;

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Manifest {
    pub board: String,
    pub version: u64,
    pub length: u64,
    pub sha256: String,
}
pub struct Package {
    pub manifest: Manifest,
    pub image: Vec<u8>,
}
impl Package {
    pub fn partition_digest(&self, capacity: u64) -> Result<String> {
        let padding = capacity
            .checked_sub(self.manifest.length)
            .context("映像過大")?;
        let mut sha = Sha256::new();
        sha.update(&self.image);
        io::copy(&mut io::repeat(0).take(padding), &mut sha)?;
        Ok(format!("{:x}", sha.finalize()))
    }
}
pub fn sha(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}

pub fn regular(path: &Path, limit: u64) -> Result<Vec<u8>> {
    let f = File::open(path)?;
    let m = f.metadata()?;
    ensure!(
        m.is_file() && m.len() <= limit,
        "檔案類型或長度不符：{}",
        path.display()
    );
    let mut data = Vec::with_capacity(m.len() as usize);
    f.take(limit + 1).read_to_end(&mut data)?;
    ensure!(data.len() as u64 <= limit, "檔案過大");
    Ok(data)
}
pub fn directory(path: &Path) -> &Path {
    path.parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."))
}
pub fn persist(tmp: NamedTempFile, path: &Path, replace: bool) -> Result<()> {
    tmp.as_file().sync_all()?;
    if replace {
        tmp.persist(path)?;
    } else {
        tmp.persist_noclobber(path)?;
    }
    File::open(directory(path))?.sync_all()?;
    Ok(())
}
pub fn save(path: &Path, bytes: &[u8], replace: bool) -> Result<()> {
    let mut tmp = NamedTempFile::new_in(directory(path))?;
    tmp.write_all(bytes)?;
    persist(tmp, path, replace)
}
pub fn keygen(dir: &Path) -> Result<()> {
    let der = Ed25519KeyPair::generate_pkcs8(&SystemRandom::new())
        .map_err(|_| anyhow::anyhow!("產生金鑰失敗"))?;
    let key =
        Ed25519KeyPair::from_pkcs8(der.as_ref()).map_err(|_| anyhow::anyhow!("無效的簽章金鑰"))?;
    fs::DirBuilder::new().mode(0o700).create(dir)?;
    save(&dir.join("release.pk8"), der.as_ref(), false)?;
    save(&dir.join("release.pub"), key.public_key().as_ref(), false)
}
fn signed(meta: &[u8]) -> Vec<u8> {
    [DOMAIN, meta].concat()
}
fn valid(m: &Manifest, limit: u64) -> Result<()> {
    ensure!(
        !m.board.is_empty()
            && m.board.len() <= 64
            && m.board
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b)),
        "無效的板型名稱"
    );
    ensure!(
        m.version > 0 && m.length > 0 && m.length <= limit.min(MAX_IMAGE),
        "版本或映像容量不符"
    );
    ensure!(
        m.sha256.len() == 64
            && m.sha256
                .bytes()
                .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)),
        "雜湊格式不符"
    );
    Ok(())
}
// 本版目標是傳統 Android boot image。先檢查表頭和核心疆界，擋下 EFI 磁碟或截斷的檔案。
pub fn android_boot(data: &[u8]) -> Result<()> {
    ensure!(
        data.len() >= 608 && &data[..8] == b"ANDROID!",
        "需要裝置專用的 Android boot 映像"
    );
    let word = |i| u32::from_le_bytes(data[i..i + 4].try_into().expect("欄位長度已檢查")) as u64;
    let page = word(36);
    ensure!(
        (2048..=65536).contains(&page) && page.is_power_of_two(),
        "不支援的 boot 表頭或分頁大小"
    );
    let kernel = word(8);
    ensure!(kernel > 0, "映像缺少核心");
    let mut need = page;
    for size in [kernel, word(16), word(24)] {
        need += size.next_multiple_of(page);
    }
    let version = word(40);
    if version > 2 {
        // 舊版廠商表頭在這個位置記錄額外的裝置樹長度。
        need += version;
    } else if version > 0 {
        ensure!(data.len() >= 1660, "boot 表頭不完整");
        let recovery_size = word(1632);
        if recovery_size != 0 {
            let offset = u64::from_le_bytes(data[1636..1644].try_into()?);
            ensure!(offset == need, "recovery DTBO 位移不符");
            need += recovery_size.next_multiple_of(page);
        }
        if version == 2 {
            need += word(1648);
        }
    }
    ensure!(need <= data.len() as u64, "boot 映像已截斷");
    Ok(())
}
pub fn pack(key: &Path, board: &str, version: u64, source: &Path, out: &Path) -> Result<()> {
    let image = regular(source, MAX_IMAGE)?;
    android_boot(&image)?;
    let m = Manifest {
        board: board.into(),
        version,
        length: image.len() as u64,
        sha256: sha(&image),
    };
    valid(&m, MAX_IMAGE)?;
    let meta = serde_json::to_vec(&m)?;
    let key = Ed25519KeyPair::from_pkcs8(&regular(key, 1024)?)
        .map_err(|_| anyhow::anyhow!("無效的 Ed25519 私鑰"))?;
    let mut tmp = NamedTempFile::new_in(directory(out))?;
    for bytes in [
        MAGIC.as_slice(),
        &(meta.len() as u32).to_le_bytes(),
        &meta,
        key.sign(&signed(&meta)).as_ref(),
        &image,
    ] {
        tmp.write_all(bytes)?;
    }
    persist(tmp, out, false)
}
pub fn receive(mut input: impl Read, key: &[u8], board: &str, capacity: u64) -> Result<Package> {
    let mut head = [0; 12];
    input.read_exact(&mut head)?;
    ensure!(&head[..8] == MAGIC, "無效的更新套件");
    let len = u32::from_le_bytes(head[8..].try_into()?) as usize;
    ensure!((1..=MAX_META).contains(&len), "更新清單過大");
    let mut meta = vec![0; len];
    let mut signature = [0; 64];
    input.read_exact(&mut meta)?;
    input.read_exact(&mut signature)?;
    UnparsedPublicKey::new(&ED25519, key)
        .verify(&signed(&meta), &signature)
        .map_err(|_| anyhow::anyhow!("更新簽章驗證失敗"))?;
    let m: Manifest = serde_json::from_slice(&meta)?;
    valid(&m, capacity)?;
    ensure!(m.board == board, "套件板型 {} 與目標 {board} 不符", m.board);
    let mut image = Vec::with_capacity(m.length as usize);
    input
        .take(m.length + 1)
        .read_to_end(&mut image)
        .context("接收映像中斷")?;
    ensure!(
        image.len() as u64 == m.length && sha(&image) == m.sha256,
        "映像長度或 SHA-256 不符"
    );
    android_boot(&image)?;
    Ok(Package { manifest: m, image })
}
