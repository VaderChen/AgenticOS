//! 桌面、終端機與 Agent 共用的應用程式套件檢查。
use super::{Category, Labels, MANIFEST_LIMIT, parse};
use crate::files::file_checksum::read_unchanged;
use serde::{Deserialize, Serialize};
use serde_json::value::RawValue;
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

// 只在讀取摘要時借用大型網頁字串。安裝和雜湊都使用原始位元組。
// RawValue 檢查 JSON 字串語法，但不檢查 UTF-16 代理對，遇到 Unicode
// 跳脫一律交給完整解析器。其餘跳脫不會產生 NUL，也不會增加位元組數。
fn compact_metadata(text: &str) -> Option<String> {
    const MIN_BYTES: usize = 32 * 1024;
    #[derive(Deserialize)]
    struct Envelope<'a> {
        #[serde(borrow)]
        view: Web<'a>,
    }
    #[derive(Deserialize)]
    struct Web<'a> {
        #[serde(rename = "type")]
        kind: &'a str,
        #[serde(borrow)]
        html: &'a RawValue,
        #[serde(borrow)]
        script: Option<&'a RawValue>,
    }

    // 在切出欄位前就分流，避免 Unicode 跳脫密集的輸入掃描兩次。
    if text.len() < MIN_BYTES || !text.trim_start().starts_with('{') || text.contains("\\u") {
        return None;
    }
    let Web { kind, html, script } = serde_json::from_str::<Envelope>(text).ok()?.view;
    if kind != "web" {
        return None;
    }
    // 只略過已確認不影響 AppView::validate 的字串。HTML 還須確定非空白。
    let eligible = |field: &RawValue, require_content: bool| {
        let raw = field.get();
        if raw.len() < MIN_BYTES || !raw.starts_with('"') {
            return None;
        }
        if require_content {
            let first = raw[1..raw.len() - 1].trim_start().chars().next()?;
            if first == '\\' {
                return None;
            }
        }
        // RawValue 從同一份輸入借用，範圍僅涵蓋引號內的內容。
        let start = (raw.as_ptr() as usize).checked_sub(text.as_ptr() as usize)?;
        Some(start + 1..start + raw.len() - 1)
    };
    let mut fields = [
        eligible(html, true),
        script.and_then(|s| eligible(s, false)),
    ];
    let saved: usize = fields.iter().flatten().map(|r| r.len() - 1).sum();
    if saved < text.len() / 2 {
        return None;
    }
    // 保留所有鍵、型別、重複欄位與其餘內容，仍由原解析器檢查套件結構。
    fields.sort_unstable_by_key(|r| r.as_ref().map(|r| r.start));
    let mut result = String::with_capacity(text.len() - saved);
    let mut offset = 0;
    for range in fields.into_iter().flatten() {
        result.push_str(text.get(offset..range.start)?);
        result.push('x');
        offset = range.end;
    }
    result.push_str(text.get(offset..)?);
    Some(result)
}

// 套件庫和檔案檢視器共用同一個上限。先看大小，再限制實際讀取量，
// 避免檔案在檢查後成長或檔案系統未提供長度時無限制配置。
pub(super) fn read_package(path: &Path) -> io::Result<String> {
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
    String::from_utf8(bytes)
        .map_err(|_| io::Error::new(ErrorKind::InvalidData, "套件內容必須是 UTF-8"))
}

pub fn inspect(path: &Path) -> io::Result<Inspection> {
    let text = read_package(path)?;
    let compact = compact_metadata(&text);
    let manifest = parse(compact.as_deref().unwrap_or(&text))
        .map_err(|err| io::Error::new(ErrorKind::InvalidData, err.to_string()))?;
    let bytes = text.into_bytes();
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

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn library_and_inspection_reject_oversized_files_before_parsing() -> anyhow::Result<()> {
        let root = tempfile::tempdir()?;
        let apps = root.path().join("apps");
        std::fs::create_dir(&apps)?;
        let path = apps.join("oversized.aosapp");
        std::fs::File::create(&path)?.set_len(MANIFEST_LIMIT as u64 + 1)?;
        assert_eq!(
            read_package(&path).unwrap_err().kind(),
            ErrorKind::FileTooLarge
        );
        let mut out = Vec::new();
        let error = crate::apps::catalog::export_bundled(root.path(), &mut out).unwrap_err();
        assert!(out.is_empty());
        assert_eq!(error.to_string(), "invalid_manifest");
        Ok(())
    }

    fn document(view: &str) -> String {
        format!(
            r#"{{"format":1,"id":"office.example","revision":3,"fields":[],"actions":[],
                "name":{{"en":"Example","zh-TW":"範例"}},"view":{view}}}"#
        )
    }

    #[test]
    fn inspection_keeps_install_bytes_and_metadata() -> anyhow::Result<()> {
        let root = tempfile::tempdir()?;
        let path = root.path().join("測試.AOSAPP");
        let html = serde_json::to_string(&"<h1>測試</h1>\n".repeat(4096))?;
        let script = serde_json::to_string(&"let x = \"圖\";\n".repeat(4096))?;
        for view in [
            format!(r#"{{"html":{html},"type":"web"}}"#),
            format!(r#"{{"script":{script},"type":"web","html":{html}}}"#),
            format!(r#"{{"type":"web","html":{html},"script":{script}}}"#),
        ] {
            let raw = document(&view);
            assert!(compact_metadata(&raw).is_some_and(|s| s.len() < 512));
            std::fs::write(&path, &raw)?;
            let inspected = inspect(&path)?;
            assert_eq!(inspected.bytes, raw.as_bytes());
            let manifest = parse(&raw)?;
            assert_eq!(
                serde_json::to_value(inspected.summary)?,
                json!({"id":manifest.id,"revision":manifest.revision,"name":manifest.name,
                    "category":manifest.category(),"file":"測試.AOSAPP","size":raw.len(),
                    "sha256":format!("{:x}",Sha256::digest(raw.as_bytes()))})
            );
        }
        Ok(())
    }

    #[test]
    fn summary_and_installer_accept_the_same_web_values() {
        let large = "測試".repeat(8192);
        let spaces = " ".repeat(40_000);
        for value in [
            format!(r#""{large}""#),
            format!(r#""{spaces}""#),
            format!(r#""{spaces}\r\n\t""#),
            format!(r#""\n{large}""#),
            format!(r#""{large}\u0000""#),
            format!(r#""{large}\uD800""#),
            format!(r#""{large}\uDC00""#),
            format!(r#""{large}\uD83D\uDE03""#),
            format!(r#""{large}\z""#),
            "null".into(),
            "123".into(),
        ] {
            for view in [
                format!(r#"{{"type":"web","html":{value},"script":"{large}"}}"#),
                format!(r#"{{"type":"web","html":"{large}","script":{value}}}"#),
                format!(r#"{{"type":"web","html":"{large}","html":{value}}}"#),
                format!(r#"{{"type":"web","html":"{large}","extra":{value}}}"#),
                format!(r#"{{"type":"system","html":"{large}","script":{value}}}"#),
            ] {
                let raw = document(&view);
                let compact = compact_metadata(&raw);
                let expected = parse(&raw).map_err(|e| e.to_string());
                let actual = parse(compact.as_deref().unwrap_or(&raw)).map_err(|e| e.to_string());
                assert_eq!(actual.err(), expected.err());
            }
        }
    }
}
