//! 視窗管理器、命令列與本機工具共用的名稱驗證。空字串代表回復系統名稱。
pub const MAX_BYTES: usize = 96;

pub fn valid(bytes: &[u8]) -> bool {
    bytes.len() <= MAX_BYTES
        && crate::single_line::valid(bytes, |code, edge| {
            !edge
                || !matches!(
                    code,
                    0x20 | 0xa0 | 0x1680 | 0x2000..=0x200a | 0x202f | 0x205f | 0x3000
                )
        })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn label_contract() {
        for name in ["", "寫作", "Team 2", "개발", "企画", "🧑‍💻"] {
            assert!(valid(name.as_bytes()));
        }
        assert!(valid("案".repeat(32).as_bytes()));
        assert!(!valid("案".repeat(33).as_bytes()));
        assert!(!valid(&[0xc0, 0x80]));
        for name in [
            " ",
            " 讀書",
            "專案　",
            "a\nb",
            "a\tb",
            "a\rb",
            "a\0b",
            "a\u{202e}3",
            "a\u{85}b",
            "a\u{2028}b",
        ] {
            assert!(!valid(name.as_bytes()));
        }
    }
}
