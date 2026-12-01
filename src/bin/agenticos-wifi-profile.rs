//! 透過管線讀取 SSID 與密碼，產生 wpa_supplicant 可用的設定。
use anyhow::{Result, bail, ensure};
use ring::pbkdf2::{self, PBKDF2_HMAC_SHA1};
use std::{
    io::{self, Read, Write},
    num::NonZeroU32,
};

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn profile(request: &[u8]) -> Result<String> {
    let mut lines = request.split(|b| *b == b'\n');
    let (Some(ssid), Some(pass), Some([]), None) =
        (lines.next(), lines.next(), lines.next(), lines.next())
    else {
        bail!("網路設定格式錯誤");
    };
    ensure!(
        (1..=32).contains(&ssid.len()) && !ssid.contains(&0),
        "無效的網路名稱"
    );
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
    Ok(format!(
        "ctrl_interface=/run/wpa_supplicant\nnetwork={{\n ssid={}\n scan_ssid=1\n {authentication}\n}}\n",
        hex(ssid)
    ))
}

fn main() -> Result<()> {
    let mut raw = Vec::new();
    io::stdin().take(100).read_to_end(&mut raw)?;
    io::stdout().write_all(profile(&raw)?.as_bytes())?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::profile;

    #[test]
    fn personal_network_profile_accepts_pipe_input() {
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
}
