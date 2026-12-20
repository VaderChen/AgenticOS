//! 非負定點數的輸入與顯示，整數部分預設至多九位。
use anyhow::{Result, ensure};
pub(crate) fn decimal(value: &str, places: u32) -> Result<u128> {
    decimal_with_digits(value, places, 9)
}

pub(crate) fn decimal_with_digits(value: &str, places: u32, digits: usize) -> Result<u128> {
    ensure!(digits + places as usize <= 38, "定點數位數超出範圍");
    let value = value.trim();
    let (whole, part) = value.split_once('.').unwrap_or((value, ""));
    ensure!(
        !whole.is_empty()
            && whole.len() <= digits
            && !value.ends_with('.')
            && part.len() <= places as usize
            && whole
                .bytes()
                .chain(part.bytes())
                .all(|b| b.is_ascii_digit()),
        "請輸入最多 {digits} 位整數與 {places} 位小數"
    );
    Ok(whole.parse::<u128>()? * 10u128.pow(places)
        + part.parse::<u128>().unwrap_or(0) * 10u128.pow(places - part.len() as u32))
}

pub(crate) fn fixed(value: u128, places: usize) -> String {
    let scale = 10u128.pow(places as u32);
    format!("{}.{:0places$}", value / scale, value % scale)
}
