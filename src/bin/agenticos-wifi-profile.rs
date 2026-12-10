//! 透過管線讀取 SSID 與密碼，產生 wpa_supplicant 可用的設定。
use anyhow::{Context, Result, bail, ensure};
use ring::pbkdf2::{self, PBKDF2_HMAC_SHA1};
use std::{
    collections::HashSet,
    env, fs,
    io::{self, Read, Write},
    num::NonZeroU32,
    ops::Range,
    path::Path,
    thread,
    time::{Duration, Instant},
};

const CONFIG: &str = "/etc/agenticos/wifi.conf";
const STATE: &str = "/run/agenticos-wifi";

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn request_fields(request: &[u8]) -> Result<(&[u8], &[u8], bool)> {
    let mut lines = request.split(|b| *b == b'\n');
    let (Some(ssid), Some(pass)) = (lines.next(), lines.next()) else {
        bail!("網路設定格式錯誤");
    };
    let automatic = match (lines.next(), lines.next(), lines.next()) {
        (Some([]), None, None) => true,
        (Some(b"0"), Some([]), None) => false,
        _ => bail!("網路設定格式錯誤"),
    };
    ensure!(
        (1..=32).contains(&ssid.len()) && !ssid.contains(&0),
        "無效的網路名稱"
    );
    Ok((ssid, pass, automatic))
}

fn network_block(ssid: &[u8], pass: &[u8], automatic: bool) -> Result<String> {
    let authentication = match pass.len() {
        0 => "key_mgmt=NONE".to_owned(),
        8..=63 => {
            let mut key = [0u8; 32];
            pbkdf2::derive(
                PBKDF2_HMAC_SHA1,
                NonZeroU32::new(4096).unwrap(),
                ssid,
                pass,
                &mut key,
            );
            format!("psk={}", hex(&key))
        }
        64 if pass.iter().all(u8::is_ascii_hexdigit) => {
            format!("psk={}", std::str::from_utf8(pass)?)
        }
        _ => bail!("無效的 Wi-Fi 密碼長度"),
    };
    let disabled = if automatic { "" } else { " disabled=1\n" };
    Ok(format!(
        "network={{\n ssid={}\n scan_ssid=1\n {authentication}\n{disabled}}}\n",
        hex(ssid)
    ))
}

fn profile(request: &[u8]) -> Result<String> {
    let (ssid, pass, automatic) = request_fields(request)?;
    Ok(format!(
        "ctrl_interface=/run/wpa_supplicant\n{}",
        network_block(ssid, pass, automatic)?
    ))
}

fn unhex(text: &str) -> Option<Vec<u8>> {
    if text.is_empty()
        || text.len() > 64
        || !text.len().is_multiple_of(2)
        || !text.bytes().all(|byte| byte.is_ascii_hexdigit())
    {
        return None;
    }
    (0..text.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&text[i..i + 2], 16).ok())
        .collect()
}

fn unescape(text: &str) -> Option<Vec<u8>> {
    let mut bytes = text.bytes();
    let mut out = Vec::new();
    while let Some(next) = bytes.next() {
        let byte = if next == b'\\' {
            match bytes.next()? {
                b'\\' => b'\\',
                b'"' => b'"',
                b'n' => b'\n',
                b't' => b'\t',
                b'r' => b'\r',
                b'e' => 27,
                b'x' => {
                    (bytes.next()? as char).to_digit(16)? as u8 * 16
                        + (bytes.next()? as char).to_digit(16)? as u8
                }
                _ => return None,
            }
        } else {
            next
        };
        out.push(byte);
    }
    (1..=32).contains(&out.len()).then_some(out)
}

fn configured_ssid(text: &str) -> Option<Vec<u8>> {
    let value = text.trim();
    if let Some(inner) = value.strip_prefix("P\"").and_then(|s| s.strip_suffix('"')) {
        unescape(inner)
    } else if let Some(inner) = value.strip_prefix('"').and_then(|s| s.strip_suffix('"')) {
        (1..=32)
            .contains(&inner.len())
            .then(|| inner.as_bytes().to_vec())
    } else {
        unhex(value)
    }
}

fn ssid_value(text: &str) -> &str {
    let prefix = if text.starts_with("P\"") {
        2
    } else if text.starts_with('"') {
        1
    } else {
        return text.split('#').next().unwrap_or("");
    };
    let mut escaped = false;
    for (offset, byte) in text.as_bytes()[prefix..].iter().copied().enumerate() {
        if byte == b'"' && !escaped {
            return &text[..=prefix + offset];
        }
        escaped = !escaped && prefix == 2 && byte == b'\\';
    }
    text
}

struct Network {
    bytes: Range<usize>,
    ssid: Option<Vec<u8>>,
}

fn networks(config: &str) -> Result<Vec<Network>> {
    let mut rows = Vec::new();
    let mut block: Option<Network> = None;
    let mut offset = 0;
    for line in config.split_inclusive('\n') {
        let trimmed = line.trim();
        let assignment = trimmed
            .split_once('=')
            .map(|(key, value)| (key.trim(), value.trim()));
        if matches!(assignment, Some(("network", value)) if value.split('#').next().unwrap_or("").trim() == "{")
        {
            ensure!(block.is_none(), "無法辨識既有 Wi-Fi 設定段落");
            block = Some(Network {
                bytes: offset..offset,
                ssid: None,
            });
        } else if let Some(current) = &mut block {
            if trimmed.split('#').next().unwrap_or("").trim() == "}" {
                current.bytes.end = offset + line.len();
                rows.push(block.take().unwrap());
            } else if let Some(("ssid", value)) = assignment {
                // 引號內的 # 是 SSID 的一部分。其餘設定整段原樣保留。
                current.ssid = configured_ssid(ssid_value(value));
            }
        }
        offset += line.len();
    }
    ensure!(block.is_none(), "Wi-Fi 設定有未完成的網路段落");
    Ok(rows)
}

fn rewrite(config: &str, ssid: &[u8], replacement: Option<&str>) -> Result<String> {
    let mut result = String::with_capacity(config.len());
    let mut start = 0;
    for row in networks(config)?
        .into_iter()
        .filter(|row| row.ssid.as_deref() == Some(ssid))
    {
        result.push_str(&config[start..row.bytes.start]);
        start = row.bytes.end;
    }
    ensure!(start > 0 || replacement.is_some(), "找不到已儲存的網路");
    result.push_str(&config[start..]);
    if let Some(block) = replacement {
        if !result.is_empty() && !result.ends_with('\n') {
            result.push('\n');
        }
        result.push_str(block);
    }
    Ok(result)
}

fn saved(config: &str, mut out: impl Write, json: bool) -> Result<()> {
    let mut seen = HashSet::new();
    let mut rows = Vec::new();
    for row in networks(config)? {
        let Some(ssid) = row.ssid.filter(|ssid| seen.insert(ssid.clone())) else {
            continue;
        };
        let name: String = String::from_utf8_lossy(&ssid)
            .chars()
            .map(|ch| if ch.is_control() { '\u{fffd}' } else { ch })
            .collect();
        if json {
            rows.push(serde_json::json!({"id":hex(&ssid),"name":name}));
        } else {
            writeln!(out, "{}\t{name}", hex(&ssid))?;
        }
    }
    if json {
        serde_json::to_writer(&mut out, &rows)?;
        writeln!(out)?;
    }
    Ok(())
}

fn runtime_id(response: &str, ssid: &[u8]) -> Option<u32> {
    response.lines().skip(1).find_map(|line| {
        let (id, tail) = line.split_once('\t')?;
        let (name, _) = tail.split_once('\t')?;
        (unescape(name)?.as_slice() == ssid)
            .then(|| id.parse().ok())
            .flatten()
    })
}

fn read_stdin(maximum: usize) -> Result<Vec<u8>> {
    let mut raw = Vec::new();
    io::stdin().take(maximum as u64 + 1).read_to_end(&mut raw)?;
    ensure!(raw.len() <= maximum, "Wi-Fi 控制資料過長");
    Ok(raw)
}

fn submit(action: &str, ssid: &str) -> Result<()> {
    ensure!((1..=32).contains(&ssid.len()), "無效的網路名稱");
    let state = Path::new(STATE);
    let id = uuid::Uuid::new_v4().simple().to_string();
    let mut tmp = tempfile::NamedTempFile::new_in(state)?;
    writeln!(tmp, "{action} {} {id}", hex(ssid.as_bytes()))?;
    tmp.as_file().sync_all()?;
    tmp.persist_noclobber(state.join("manage"))
        .context("已有一個 Wi-Fi 操作待處理，或服務無法使用")?;
    let deadline = Instant::now() + Duration::from_secs(12);
    let reply = state.join(format!("reply-{id}"));
    loop {
        match fs::read_to_string(&reply) {
            Ok(status) => {
                fs::remove_file(&reply)?;
                ensure!(status.trim() == "ok", "Wi-Fi 操作失敗");
                println!("Wi-Fi 設定已套用");
                return Ok(());
            }
            Err(err) if err.kind() == io::ErrorKind::NotFound => {}
            Err(err) => return Err(err.into()),
        }
        ensure!(Instant::now() < deadline, "Wi-Fi 服務回覆逾時");
        thread::sleep(Duration::from_millis(100));
    }
}

fn main() -> Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    match args
        .iter()
        .map(String::as_str)
        .collect::<Vec<_>>()
        .as_slice()
    {
        [] => io::stdout().write_all(profile(&read_stdin(102)?)?.as_bytes())?,
        ["--merge", path] => {
            let request = read_stdin(102)?;
            let (ssid, pass, automatic) = request_fields(&request)?;
            let block = network_block(ssid, pass, automatic)?;
            print!(
                "{}",
                rewrite(&fs::read_to_string(path)?, ssid, Some(&block))?
            );
        }
        ["--request-id"] => println!("{}", hex(request_fields(&read_stdin(102)?)?.0)),
        ["--resolve", id] => println!(
            "{}",
            runtime_id(
                &String::from_utf8(read_stdin(64 * 1024)?)?,
                &unhex(id).context("SSID 識別碼無效")?
            )
            .context("找不到此網路")?
        ),
        ["--remove-from", path, id] => print!(
            "{}",
            rewrite(
                &fs::read_to_string(path)?,
                &unhex(id).context("SSID 識別碼無效")?,
                None
            )?
        ),
        ["--list-from", path] => saved(&fs::read_to_string(path)?, io::stdout().lock(), false)?,
        ["--saved"] | ["--saved", "--json"] => saved(
            &fs::read_to_string(CONFIG)?,
            io::stdout().lock(),
            args.len() == 2,
        )?,
        ["--connect-saved", ssid] => submit("connect", ssid)?,
        ["--forget-saved", ssid, "--yes"] => submit("forget", ssid)?,
        ["--help"] => println!(
            "agenticos-wifi-profile --saved [--json]\nagenticos-wifi-profile --connect-saved SSID\nagenticos-wifi-profile --forget-saved SSID --yes"
        ),
        _ => bail!("請用 agenticos-wifi-profile --help 查閱用法"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn personal_network_profile_accepts_pipe_input() {
        assert!(profile(b"manual\npassword\n0\n").unwrap().contains(" disabled=1\n"));
        let s = profile(b"IEEE\npassword\n").unwrap();
        assert!(s.contains("ssid=49454545\n"));
        assert!(
            s.contains("psk=f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e\n")
        );
        assert!(!s.contains("password"));
        assert!(
            profile("測試\n\n".as_bytes())
                .unwrap()
                .contains("key_mgmt=NONE")
        );
        assert!(profile(b"foo\nshort\n").is_err());
    }

    #[test]
    fn merge_and_forget_preserve_unrelated_profiles_and_never_list_keys() -> Result<()> {
        let legacy = profile(b"IEEE\npassword\n")?;
        let mixed = format!(
            "{legacy}\n# 保留原設定\nnetwork={{\n ssid=\"Lab #1\" # description \"quoted\"\n priority=42\n password=\"not-for-listing\"\n}}\nnetwork={{\n ssid=P\"Guest\\x09Lab\"\n key_mgmt=NONE\n}}\n"
        );
        let wifi = network_block("測試".as_bytes(), b"", true)?;
        let added = rewrite(&mixed, "測試".as_bytes(), Some(&wifi))?;
        assert!(added.starts_with(&mixed));
        let replacement = network_block(b"IEEE", b"new test pass", true)?;
        let updated = rewrite(&added, b"IEEE", Some(&replacement))?;
        assert_eq!(networks(&updated)?.len(), 4);
        assert!(!updated.contains("f42c6fc5"));
        let removed = rewrite(&updated, b"Lab #1", None)?;
        assert!(removed.contains("# 保留原設定") && !removed.contains("not-for-listing"));
        let mut list = Vec::new();
        saved(&removed, &mut list, true)?;
        let report = String::from_utf8(list)?;
        assert!(report.contains("IEEE") && report.contains("測試") && report.contains("Guest�Lab"));
        assert!(!report.contains("psk") && !report.contains("pass"));
        assert!(rewrite("network={\n ssid=4162", b"Ab", Some(&replacement)).is_err());
        assert!(rewrite(&removed, b"missing", None).is_err());
        let runtime =
            "network id / ssid / bssid / flags\n0\tIEEE\tany\t\n4\tGuest\\tLab\tany\t[DISABLED]\n";
        assert_eq!(runtime_id(runtime, b"Guest\tLab"), Some(4));
        Ok(())
    }
}
