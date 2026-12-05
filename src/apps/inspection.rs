//! 桌面、終端機與 Agent 共用的應用程式套件檢查。
use super::{Category, Labels, MANIFEST_LIMIT, parse};
use crate::file_checksum::read_unchanged;
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{
    ffi::OsStr,
    io::{self, ErrorKind, Read},
    path::Path,
};

#[derive(Serialize)]
pub struct PackageSummary {
    pub id: String,
    pub name: Labels,
    pub revision: u32,
    pub category: Category,
    pub file: String,
    pub size: usize,
    pub sha256: String,
}
pub struct Inspection {
    pub summary: PackageSummary,
    pub bytes: Vec<u8>,
}

pub fn matches(path: &Path) -> bool {
    path.extension()
        .and_then(OsStr::to_str)
        .is_some_and(|ext| ext.eq_ignore_ascii_case("aosapp"))
}

pub fn inspect(path: &Path) -> io::Result<Inspection> {
    if !matches(path) {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "請提供 .aosapp 套件路徑",
        ));
    }
    let bytes = read_unchanged(path, None, |file, before| {
        if before.len() > MANIFEST_LIMIT as u64 {
            return Err(ErrorKind::FileTooLarge.into());
        }
        let mut bytes = Vec::with_capacity(before.len() as usize);
        file.take((MANIFEST_LIMIT + 1) as u64)
            .read_to_end(&mut bytes)?;
        if bytes.len() > MANIFEST_LIMIT {
            return Err(ErrorKind::FileTooLarge.into());
        }
        Ok(bytes)
    })?;
    let text = std::str::from_utf8(&bytes)
        .map_err(|_| io::Error::new(ErrorKind::InvalidData, "套件內容必須是 UTF-8"))?;
    let manifest =
        parse(text).map_err(|err| io::Error::new(ErrorKind::InvalidData, err.to_string()))?;
    let category = manifest.category();
    let file = path
        .file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .chars()
        .map(|ch| if ch.is_control() { '�' } else { ch })
        .collect();
    let summary = PackageSummary {
        id: manifest.id,
        name: manifest.name,
        revision: manifest.revision,
        category,
        file,
        size: bytes.len(),
        sha256: format!("{:x}", Sha256::digest(&bytes)),
    };
    Ok(Inspection { summary, bytes })
}
