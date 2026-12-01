pub fn image(marker: u8, size: usize) -> Vec<u8> {
    // 只有測試資料，絕不含可在硬體上執行的指令。
    let mut b = vec![0; size];
    b[..8].copy_from_slice(b"ANDROID!");
    b[8..12].copy_from_slice(&128u32.to_le_bytes());
    b[36..40].copy_from_slice(&2048u32.to_le_bytes());
    b[2048..2176].fill(marker);
    b
}
