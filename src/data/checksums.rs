//! 以相同的位元組串流計算兩種校驗碼。輸入編碼的解析沿用編解碼工具。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{
    io::{self, Read},
    path::Path,
};

pub(crate) const FORMATS: [&str; 10] = [
    "utf8",
    "hex",
    "base64",
    "base64url",
    "base32",
    "base32hex",
    "base58",
    "ascii85",
    "base85",
    "z85",
];
const HELP: &str = "agenticos --checksums [--from raw|utf8|hex|base64|base64url|base32|base32hex|base58|ascii85|base85|z85] [--check 預期校驗碼 | --manifest 清單檔] [--json] [檔案|-]
預設以原始位元組串流讀取檔案或標準輸入。指定編碼時輸入最多 1 MiB。
以 64 位十六進位數字核對 SHA-256，或 8 位核對 CRC-32。也可貼上單行 SHA256SUMS 或 SHA256 (檔名) = 值，只比對內容，不開啟行內檔名。不符時傳回非零狀態。
--manifest SHA256SUMS 檔案 只讀取指定的檔案與清單。依檔名精確核對，忽略清單中的目錄。無符合項、同名多筆或格式錯誤時停止。清單上限 1 MiB。";

#[derive(Serialize)]
struct Report {
    bytes: u64,
    sha256: String,
    crc32: String,
    matches: Option<bool>,
}

// 只解析標籤，清單中的路徑不會用來開啟檔案。
fn entry(line: &str) -> Result<(&str, &str)> {
    let prefix = line.split_once(" (").filter(|(tag, _)| {
        tag.eq_ignore_ascii_case("SHA256") || tag.eq_ignore_ascii_case("SHA-256")
    });
    let (name, hash) = if let Some((_, rest)) = prefix {
        rest.rsplit_once(") = ").context("SHA256 格式錯誤")?
    } else {
        let (hash, rest) = line.split_once(' ').context("SHA256SUMS 格式錯誤")?;
        (
            rest.strip_prefix([' ', '*'])
                .context("SHA256SUMS 格式錯誤")?,
            hash,
        )
    };
    ensure!(
        !name.is_empty()
            && !name.contains(['\r', '\0'])
            && hash.len() == 64
            && hash.bytes().all(|c| c.is_ascii_hexdigit()),
        "SHA256SUMS 格式錯誤"
    );
    Ok((name, hash))
}

fn expected_digest(line: &str) -> Result<&str> {
    let line = line.trim();
    ensure!(!line.contains(['\n', '\r']), "一次只能核對一筆校驗碼");
    if line.contains(' ') {
        return Ok(entry(line)?.1);
    }
    ensure!(
        matches!(line.len(), 0 | 8 | 64) && line.bytes().all(|c| c.is_ascii_hexdigit()),
        "請輸入 8 或 64 位十六進位校驗碼"
    );
    Ok(line)
}

const MAX_LIST: usize = 1024 * 1024;

fn lookup<'a>(manifest: &'a str, filename: &str) -> Result<&'a str> {
    ensure!(manifest.len() <= MAX_LIST, "清單上限為 1 MiB");
    ensure!(
        !matches!(filename, "" | "." | "..") && !filename.contains(['/', '\r', '\n', '\0']),
        "請提供不含路徑的檔名"
    );
    let mut found = None;
    for line in manifest.lines().filter(|s| !s.trim().is_empty()) {
        let (name, hash) = entry(line)?;
        if name.rsplit('/').next() == Some(filename) {
            ensure!(found.is_none(), "清單有多筆同名檔案");
            found = Some(hash);
        }
    }
    found.context("清單找不到指定檔名")
}

pub(crate) fn verify_entry(
    text: &str,
    from: &str,
    manifest: &str,
    filename: &str,
) -> Result<serde_json::Value> {
    tool(text, from, lookup(manifest, filename)?)
}

fn digest(mut reader: impl Read, expected: &str) -> io::Result<Report> {
    let mut sha = Sha256::new();
    let mut crc = crc32fast::Hasher::new();
    let mut bytes = 0u64;
    let mut buf = [0u8; 32768];
    loop {
        let n = match reader.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => n,
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        };
        sha.update(&buf[..n]);
        crc.update(&buf[..n]);
        bytes += n as u64;
    }
    let sha256 = format!("{:x}", sha.finalize());
    let crc32 = format!("{:08x}", crc.finalize());
    let matches = match expected.len() {
        0 => None,
        8 => Some(crc32.eq_ignore_ascii_case(expected)),
        _ => Some(sha256.eq_ignore_ascii_case(expected)),
    };
    Ok(Report {
        bytes,
        sha256,
        crc32,
        matches,
    })
}

fn encoded(data: &[u8], from: &str, expected: &str) -> Result<Report> {
    ensure!(FORMATS.contains(&from), "不支援的輸入格式");
    let data = crate::data::codec::convert(data, from, "raw")?;
    Ok(digest(data.as_slice(), expected)?)
}

pub(crate) fn tool(text: &str, from: &str, expected: &str) -> Result<serde_json::Value> {
    let expected = expected_digest(expected)?;
    Ok(serde_json::to_value(encoded(
        text.as_bytes(),
        from,
        expected,
    )?)?)
}

pub fn cli(args: &[String]) -> Result<()> {
    if args == ["--help"] || args == ["-h"] {
        println!("{HELP}");
        return Ok(());
    }
    let mut from = None;
    let mut check = None;
    let mut manifest = None;
    let mut path = None;
    let mut json = false;
    let mut iter = args.iter().map(String::as_str);
    while let Some(arg) = iter.next() {
        match arg {
            "--json" if !json => json = true,
            "--from" if from.is_none() => from = Some(iter.next().context(HELP)?),
            "--manifest" if manifest.is_none() && check.is_none() => {
                manifest = Some(iter.next().context(HELP)?)
            }
            "--check" if check.is_none() && manifest.is_none() => {
                check = Some(iter.next().context(HELP)?.trim())
            }
            name if path.is_none() && (name == "-" || !name.starts_with('-')) => path = Some(name),
            _ => anyhow::bail!(HELP),
        }
    }
    ensure!(check != Some(""), "請提供預期校驗碼");
    let mut list = String::new();
    let expected = if let Some(name) = manifest {
        let filename = path
            .filter(|p| *p != "-")
            .and_then(|p| Path::new(p).file_name())
            .and_then(|p| p.to_str())
            .context("--manifest 需要指定要核對的檔案")?;
        crate::files::file_checksum::read_unchanged(Path::new(name), None, |file, _| {
            file.take(MAX_LIST as u64 + 1).read_to_string(&mut list)
        })?;
        lookup(&list, filename)?
    } else {
        expected_digest(check.unwrap_or(""))?
    };
    let format = from.unwrap_or("raw");
    ensure!(format == "raw" || FORMATS.contains(&format), "{HELP}");
    let read = |reader: &mut dyn Read| -> io::Result<Report> {
        if format == "raw" {
            return digest(reader, expected);
        }
        let mut input = Vec::new();
        reader.take(1024 * 1024 + 1).read_to_end(&mut input)?;
        encoded(&input, format, expected)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e.to_string()))
    };
    let report = match path {
        None | Some("-") => read(&mut io::stdin().lock())?,
        Some(path) => {
            crate::files::file_checksum::read_unchanged(Path::new(path), None, |file, _| {
                read(file)
            })?
        }
    };
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        println!(
            "SHA-256  {}\nCRC-32   {}\n位元組   {}",
            report.sha256, report.crc32, report.bytes
        );
        if report.matches == Some(true) {
            println!("校驗碼相符");
        }
    }
    ensure!(report.matches != Some(false), "校驗碼不符");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn checksum_bytes_and_comparison() -> Result<()> {
        let a = tool("123456789", "utf8", "CBF43926")?;
        assert_eq!(a["matches"], true);
        assert_eq!(
            a["sha256"],
            "15e2b0d3c33891ebb0f1ef609ec419420c20e320ce94c65fbc8c3312448eb225"
        );
        assert_eq!(tool("MTIzNDU2Nzg5", "base64", "cbf43926")?, a);
        assert_eq!(tool("", "hex", "")?["crc32"], "00000000");
        assert_eq!(tool("00 ff", "hex", "00000000")?["matches"], false);
        assert!(tool("x", "hex", "").is_err());
        assert!(tool("x", "raw", "").is_err());
        assert!(tool("", "utf8", "xyz").is_err());
        Ok(())
    }
}
