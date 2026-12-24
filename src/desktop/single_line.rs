//! 原生桌面直接連結 no_std 物件。逐碼驗證 UTF-8、控制字元與方向標記，
//! 由呼叫端決定額外限制。第二個參數表示是否位在行首或行尾。
pub(crate) fn valid(bytes: &[u8], accept: impl Fn(u32, bool) -> bool) -> bool {
    let mut iter = bytes.iter().copied();
    let mut first_char = true;
    while let Some(first) = iter.next() {
        let (mut code, count, minimum) = match first {
            0x20..=0x7e => (u32::from(first), 0, 0),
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
            || matches!(code, 0x80..=0x9f | 0x61c | 0x200b | 0x200e..=0x200f | 0x2028..=0x202e |
                0x2060..=0x206f | 0xfeff)
            || !accept(code, first_char || iter.len() == 0)
        {
            return false;
        }
        first_char = false;
    }
    true
}
