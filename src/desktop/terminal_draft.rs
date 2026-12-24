//! CLI、MCP 與原生桌面共用。空字串代表空白分頁。
pub fn valid(bytes: &[u8]) -> bool {
    bytes.len() <= 1024
        && super::single_line::valid(bytes, |code, _| !matches!(code, 0x200c..=0x200d))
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
