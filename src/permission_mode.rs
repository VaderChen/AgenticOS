//! 在記憶體中換算 Unix 權限。不讀取路徑、不變更檔案或程序遮罩。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};

pub(crate) const ID: &str = "development.permissions";
const LETTERS: &[u8; 9] = b"rwxrwxrwx";

fn octal(text: &str) -> Result<u16> {
    ensure!(
        matches!(text.len(), 3 | 4) && text.bytes().all(|b| matches!(b, b'0'..=b'7')),
        "請輸入三或四位八進位數字"
    );
    Ok(u16::from_str_radix(text, 8)?)
}

fn parse(text: &str) -> Result<u16> {
    let text = text.trim();
    // ls -l 第一欄的檔案類型與尾端標記不屬於模式位元。
    let text = if matches!(
        text.as_bytes().first(),
        Some(b'-' | b'd' | b'l' | b'b' | b'c' | b'p' | b's')
    ) && (text.len() == 10
        || (text.len() == 11 && matches!(text.as_bytes()[10], b'+' | b'@' | b'.')))
    {
        &text[1..10]
    } else {
        text
    };
    if text.len() != 9 {
        return octal(text);
    }
    let mut mode = 0;
    for (i, c) in text.bytes().enumerate() {
        let special = if i == 8 { b't' } else { b's' };
        let flag = i % 3 == 2 && c.to_ascii_lowercase() == special;
        ensure!(
            c == b'-' || c == LETTERS[i] || flag,
            "權限符號第 {} 位不正確",
            i + 1
        );
        if flag {
            mode |= 0o4000 >> (i / 3);
        }
        if c.is_ascii_lowercase() {
            mode |= 0o400 >> i;
        }
    }
    Ok(mode)
}

fn describe(mode: u16) -> Value {
    let mut symbolic = String::new();
    for (i, &letter) in LETTERS.iter().enumerate() {
        let enabled = mode & (0o400 >> i) != 0;
        let ch = if i % 3 == 2 && mode & (0o4000 >> (i / 3)) != 0 {
            let special = if i == 8 { b't' } else { b's' };
            if enabled {
                special
            } else {
                special.to_ascii_uppercase()
            }
        } else if enabled {
            letter
        } else {
            b'-'
        };
        symbolic.push(char::from(ch));
    }
    let access =
        |bits: u16| json!({"read":bits & 4 != 0,"write":bits & 2 != 0,"execute":bits & 1 != 0});
    json!({
        "octal": format!("{mode:04o}"), "symbolic": symbolic,
        "owner": access(mode >> 6), "group": access(mode >> 3), "others": access(mode),
        "setuid": mode & 0o4000 != 0, "setgid": mode & 0o2000 != 0, "sticky": mode & 0o1000 != 0
    })
}

pub(crate) fn convert(mode: &str) -> Result<Value> {
    Ok(describe(parse(mode)?))
}

pub(crate) fn defaults(mask: &str) -> Result<Value> {
    let mask = octal(mask.trim())?;
    ensure!(mask <= 0o777, "umask 的範圍為 000 至 777");
    Ok(json!({"umask":format!("{mask:03o}"),
        "file":describe(0o666 & !mask), "directory":describe(0o777 & !mask)}))
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --permissions 八進位、九位權限符號或 ls -l 第一欄\nagenticos --permissions --umask 遮罩\n只換算權限，例如 0644、rwxr-xr-x、drwxr-xr-x+ 或 --umask 027。";
    match args {
        [flag] if matches!(flag.as_str(), "--help" | "-h") => println!("{HELP}"),
        [mode] => println!("{}", convert(mode)?),
        [flag, mask] if flag == "--umask" => println!("{}", defaults(mask)?),
        _ => bail!("{HELP}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn round_trip_permissions() -> Result<()> {
        for mode in 0..=0o7777 {
            let out = describe(mode);
            for key in ["octal", "symbolic"] {
                assert_eq!(parse(out[key].as_str().unwrap())?, mode);
            }
        }
        for mask in 0..=0o777 {
            let value = defaults(&format!("{mask:03o}"))?;
            for (key, base) in [("file", 0o666), ("directory", 0o777)] {
                assert_eq!(
                    parse(value[key]["symbolic"].as_str().unwrap())?,
                    base & !mask
                );
            }
        }
        Ok(())
    }
}
