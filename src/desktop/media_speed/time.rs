//! 桌面、命令列與本機工具共用的播放時間碼。
pub fn parse_timecode_bytes(text: &[u8]) -> Option<u32> {
    if text.len() > 16 {
        return None;
    }
    fn number(s: &[u8]) -> Option<u32> {
        if s.is_empty() {
            return None;
        }
        let mut value = 0u32;
        for &c in s {
            if !c.is_ascii_digit() {
                return None;
            }
            value = value.checked_mul(10)?.checked_add((c - b'0') as u32)?;
        }
        Some(value)
    }
    fn pair(s: &[u8]) -> Option<u32> {
        number(s).filter(|&n| s.len() == 2 && n < 60)
    }
    let mut parts = text.split(|&c| c == b'.');
    let mut clock = parts.next()?.rsplit(|&c| c == b':');
    let millis = match parts.next() {
        Some(fraction) if (1..=3).contains(&fraction.len()) && parts.next().is_none() => {
            number(fraction)? * 10u32.pow(3 - fraction.len() as u32)
        }
        Some(_) => return None,
        None => 0,
    };
    let seconds = pair(clock.next()?)?;
    let minutes = clock.next()?;
    let minutes = match clock.next() {
        Some(h) if clock.next().is_none() => {
            number(h)?.checked_mul(60)?.checked_add(pair(minutes)?)?
        }
        Some(_) => return None,
        None => number(minutes)?,
    };
    minutes
        .checked_mul(60_000)?
        .checked_add(seconds * 1000 + millis)
}

#[test]
fn timecode_boundaries() {
    for (text, ms) in [
        ("0:00", 0),
        ("83:05.04", 4985040),
        ("1:23:05.040", 4985040),
        ("1:02:03.5", 3723500),
        ("1193:02:47.295", u32::MAX),
    ] {
        assert_eq!(parse_timecode_bytes(text.as_bytes()), Some(ms));
    }
    for text in [
        "",
        ":43",
        "1:2",
        "1:60",
        "0:60:00",
        "0:00.",
        "0:00.0000",
        "+1:02",
        "1:02 ",
        "1:02:03:04",
        "1193:02:47.296",
        "4294967295:00",
    ] {
        assert_eq!(parse_timecode_bytes(text.as_bytes()), None, "{text}");
    }
}
