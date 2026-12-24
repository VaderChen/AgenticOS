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

// 僅接受明確指定對象的子句，避免計算結果依賴執行程序的 umask。
fn relative(mut mode: u16, directory: bool, expression: &str) -> Result<u16> {
    ensure!(expression.len() <= 256, "相對權限最多 256 字元");
    for (index, clause) in expression.split(',').enumerate() {
        let invalid = || anyhow::anyhow!("第 {} 組相對權限無效，例如 u+x、g=u 或 o=", index + 1);
        let pos = clause.find(['+', '-', '=']).ok_or_else(invalid)?;
        let (who, action) = clause.split_at(pos);
        let (op, value) = action.split_at(1);
        let mut mask = 0u16;
        for group in who.bytes() {
            mask |= match group {
                b'u' => 0o4700,
                b'g' => 0o2070,
                b'o' => 0o1007,
                b'a' => 0o7777,
                _ => return Err(invalid()),
            };
        }
        if mask == 0 || (value.is_empty() && op != "=") {
            return Err(invalid());
        }
        let bits = match value {
            "u" => ((mode >> 6) & 7) * 0o111,
            "g" => ((mode >> 3) & 7) * 0o111,
            "o" => (mode & 7) * 0o111,
            _ => {
                let mut flags = 0;
                for flag in value.bytes() {
                    flags |= match flag {
                        b'r' => 0o444,
                        b'w' => 0o222,
                        b'x' => 0o111,
                        b'X' if directory || mode & 0o111 != 0 => 0o111,
                        b'X' => 0,
                        b's' if mask & 0o6000 != 0 => 0o6000,
                        b't' if mask & 0o1000 != 0 => 0o1000,
                        _ => return Err(invalid()),
                    };
                }
                flags
            }
        } & mask;
        mode = match op {
            "+" => mode | bits,
            "-" => mode & !bits,
            _ => (mode & !mask) | bits,
        };
    }
    Ok(mode)
}

pub(crate) fn compare(before: &str, after: &str) -> Result<Value> {
    let directory = before.trim().starts_with('d');
    let before = parse(before)?;
    let after = match after.trim().as_bytes().first() {
        Some(b'u' | b'g' | b'o' | b'a') => relative(before, directory, after.trim())?,
        _ => parse(after)?,
    };
    Ok(json!({
        "before": describe(before), "after": describe(after),
        "changed": before != after,
        "added": describe(after & !before), "removed": describe(before & !after)
    }))
}

fn parse_mask(mask: &str) -> Result<u16> {
    let mask = octal(mask.trim())?;
    ensure!(mask <= 0o777, "umask 的範圍為 000 至 777");
    Ok(mask)
}

pub(crate) fn apply_mask(mode: &str, mask: &str) -> Result<Value> {
    let requested = parse(mode)?;
    let mask = parse_mask(mask)?;
    Ok(json!({
        "umask": format!("{mask:03o}"),
        "requested": describe(requested),
        "removed": describe(requested & mask),
        "result": describe(requested & !mask)
    }))
}

pub(crate) fn defaults(mask: &str) -> Result<Value> {
    let mask = parse_mask(mask)?;
    Ok(json!({"umask":format!("{mask:03o}"),
        "file":describe(0o666 & !mask), "directory":describe(0o777 & !mask)}))
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --permissions 八進位、九位權限符號或 ls -l 第一欄\nagenticos --permissions --compare 原權限 新權限或相對調整（例如 u+x,g=u,o=，目錄用 ls -l 的 d 欄位）\nagenticos --permissions --umask 遮罩 [建立權限]\n只換算權限，例如 0644、rwxr-xr-x、drwxr-xr-x+ 或 --umask 027。";
    match args {
        [flag] if matches!(flag.as_str(), "--help" | "-h") => println!("{HELP}"),
        [flag, before, after] if flag == "--compare" => println!("{}", compare(before, after)?),
        [mode] => println!("{}", convert(mode)?),
        [flag, mask] if flag == "--umask" => println!("{}", defaults(mask)?),
        [flag, mask, mode] if flag == "--umask" => println!("{}", apply_mask(mode, mask)?),
        _ => bail!("{HELP}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn compare_modes() -> Result<()> {
        for bit in 0..12 {
            let octal = format!("{:04o}", 1 << bit);
            let diff = compare("0000", &octal)?;
            assert_eq!(diff["added"]["octal"], octal);
            assert_eq!(diff["removed"]["octal"], "0000");
            assert_eq!(compare(&octal, "000")?["removed"], diff["added"]);
        }
        assert_eq!(compare("drwxr-sr-x+", "2755")?["changed"], false);
        assert!(compare("888", "644").is_err());
        Ok(())
    }
    #[test]
    fn relative_changes() -> Result<()> {
        for mode in 0..=0o7777 {
            assert_eq!(
                relative(mode, false, "g=u,o=g")?,
                (mode & 0o4700) | ((mode >> 6) & 7) * 0o11
            );
            assert_eq!(relative(mode, true, "a+X")?, mode | 0o111);
            assert_eq!(relative(mode, false, "a-rwx")?, mode & 0o7000);
        }
        for bad in [
            "+x", "o+s", "u+t", "u+rw,", "g=ur", "a+x;ls", "u-", "g", "a=Ω",
        ] {
            assert!(compare("0644", bad).is_err());
        }
        assert!(compare("644", &"a+x,".repeat(65)).is_err());
        Ok(())
    }
    #[test]
    fn round_trip_permissions() -> Result<()> {
        for mode in 0..=0o7777 {
            let out = describe(mode);
            for key in ["octal", "symbolic"] {
                assert_eq!(parse(out[key].as_str().unwrap())?, mode);
            }
        }
        for mask in 0..=0o777 {
            let preview = apply_mask("6754", &format!("{mask:03o}"))?;
            let result = parse(preview["result"]["symbolic"].as_str().unwrap())?;
            let removed = parse(preview["removed"]["symbolic"].as_str().unwrap())?;
            assert_eq!(result | removed, 0o6754);
            assert_eq!(result & mask, 0);
            assert_eq!(removed & !mask, 0);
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
