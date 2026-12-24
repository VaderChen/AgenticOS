//! Base58btc 以整段位元組為一個整數。限制長度以控制進位轉換的平方成本。
use anyhow::{Context, Result, ensure};

const ALPHABET: &[u8; 58] = b"123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
const MAX_BYTES: usize = 4096;
const MAX_DIGITS: usize = 5594;

fn convert(input: &[u8], encode: bool) -> Result<Vec<u8>> {
    let (source, target, limit) = if encode {
        (256, 58, MAX_DIGITS)
    } else {
        (58, 256, MAX_BYTES)
    };
    ensure!(
        input.len() <= if encode { MAX_BYTES } else { MAX_DIGITS },
        "Base58 最多處理 4096 位元組"
    );
    let zero = if encode { 0 } else { ALPHABET[0] };
    let zeros = input.iter().take_while(|&&byte| byte == zero).count();
    ensure!(zeros <= limit, "Base58 解碼超過 4096 位元組");
    let mut digits = Vec::<u8>::with_capacity(limit);
    for &byte in &input[zeros..] {
        let mut carry = if encode {
            u32::from(byte)
        } else {
            ALPHABET
                .iter()
                .position(|&b| b == byte)
                .context("Base58 字元無效")? as u32
        };
        for d in &mut digits {
            carry += u32::from(*d) * source;
            *d = (carry % target) as u8;
            carry /= target;
        }
        while carry > 0 {
            ensure!(zeros + digits.len() < limit, "Base58 解碼超過 4096 位元組");
            digits.push((carry % target) as u8);
            carry /= target;
        }
    }
    digits.resize(digits.len() + zeros, 0);
    digits.reverse();
    if encode {
        for d in &mut digits {
            *d = ALPHABET[*d as usize];
        }
    }
    Ok(digits)
}

pub(super) fn encode(bytes: &[u8]) -> Result<Vec<u8>> {
    convert(bytes, true)
}
pub(super) fn decode(text: &[u8]) -> Result<Vec<u8>> {
    convert(text, false)
}
