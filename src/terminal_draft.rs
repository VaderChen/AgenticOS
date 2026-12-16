//! CLI、MCP 與原生桌面共用。空字串代表空白分頁。
//! 桌面直接連結 no_std 物件，因此逐碼解讀，避免引入 Rust 執行庫。
pub fn valid(bytes: &[u8]) -> bool {
    if bytes.len() > 1024 {
        return false;
    }
    let mut iter = bytes.iter().copied();
    while let Some(first) = iter.next() {
        let (mut code, count, minimum) = match first {
            0x20..=0x7e => continue,
            0xc2..=0xdf => (u32::from(first & 31), 1, 0x80),
            0xe0..=0xef => (u32::from(first & 15), 2, 0x800),
            0xf0..=0xf4 => (u32::from(first & 7), 3, 0x10000),
            _ => return false,
        };
        for _ in 0..count {
            let Some(next @ 0x80..=0xbf) = iter.next() else {
                return false;
            };
            code = code << 6 | u32::from(next & 63);
        }
        if code < minimum
            || char::from_u32(code).is_none()
            || matches!(code, 0x80..=0x9f | 0x61c | 0x200b..=0x200f | 0x2028..=0x202e |
                0x2060..=0x206f | 0xfeff)
        {
            return false;
        }
    }
    true
}

#[test]
fn single_line() {
    assert!(valid("echo 測試😀".as_bytes()));
    assert!(valid(&[b'x'; 1024]));
    assert!(!valid(&[b'x'; 1025]));
    for bad in [
        b"\n".as_slice(),
        b"\r",
        b"\x1b",
        b"\xc0\x8a",
        b"\xed\xa0\x80",
        b"\xf5",
        b"\xe2\x80\xa8",
    ] {
        assert!(!valid(bad));
    }
}
