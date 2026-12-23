//! 公開 NDK 函式若尚未實作，首次呼叫時明確終止。終止入口不讀 APK 參數，
//! 永不回傳結果，不列入 --symbols 的能力清單，也不會經由 dlsym 取得。
use std::collections::HashMap;
use std::sync::LazyLock;

const LIBS: &str = include_str!("../../../../../assets/android-ndk-libraries.txt");
const TABLE: &str = include_str!("../../../../../assets/android-ndk-functions.tsv");
static INDEX: LazyLock<HashMap<&'static str, (usize, u32)>> = LazyLock::new(|| {
    TABLE
        .lines()
        .enumerate()
        .map(|(i, line)| {
            let mut fields = line.split('\t');
            let name = fields.next().unwrap();
            let mask = fields
                .nth(usize::from(cfg!(target_arch = "x86_64")))
                .unwrap();
            (name, (i, u32::from_str_radix(mask, 16).unwrap()))
        })
        .collect()
});

pub(super) fn libraries(system: &[String]) -> u32 {
    LIBS.lines()
        .enumerate()
        .filter(|(_, s)| system.iter().any(|lib| lib == s))
        .fold(0, |acc, (i, _)| acc | (1u32 << i))
}
pub(super) fn entry(name: &str, libs: u32) -> Option<usize> {
    let &(i, providers) = INDEX.get(name)?;
    if providers & libs == 0 || i >= 4096 {
        return None;
    }
    Some(bank as *const () as usize + i * STRIDE)
}

extern "C" fn report(index: usize) -> ! {
    if let Some((name, _)) = TABLE.lines().nth(index).and_then(|l| l.split_once('\t')) {
        let msg = format!("尚未支援 NDK 函式 {name}");
        let mut packet = b"FAIL".to_vec();
        packet.extend((msg.len() as u32).to_le_bytes());
        packet.extend(msg.as_bytes());
        unsafe {
            libc::write(0, packet.as_ptr().cast(), packet.len());
        }
    }
    unsafe { libc::_exit(126) }
}

// 固定長度的直接尾跳轉。由組譯器靜態產生，執行期間不配置可寫的程式碼。
#[cfg(target_arch = "aarch64")]
const STRIDE: usize = 8;
#[cfg(target_arch = "x86_64")]
const STRIDE: usize = 10;
#[unsafe(naked)]
unsafe extern "C" fn bank() -> ! {
    #[cfg(target_arch = "aarch64")]
    core::arch::naked_asm!(
        ".set LndkIdx, 0", ".rept 4096",
        "movz w0, #LndkIdx", "b {report}",
        ".set LndkIdx, LndkIdx+1", ".endr", report=sym report
    );
    #[cfg(target_arch = "x86_64")]
    core::arch::naked_asm!(
        ".set LndkIdx, 0", ".rept 4096",
        ".byte 0xbf", ".long LndkIdx", // mov edi, imm32
        ".byte 0xe9", ".long {report} - . - 4", // jmp rel32
        ".set LndkIdx, LndkIdx+1", ".endr", report=sym report
    );
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn only_declared_functions() {
        let c = libraries(&["libc.so".into()]);
        assert!(entry("mmap", c).is_some());
        assert!(entry("mmap", libraries(&["libEGL.so".into()])).is_none());
        assert!(entry("add", c).is_none());
        assert!(entry("environ", c).is_none());
        assert_eq!(TABLE.lines().count(), INDEX.len());
        assert!(INDEX.len() <= 4096);
    }
    #[test]
    fn slot_numbers() {
        for i in 0..4096 {
            let ptr = (bank as *const u8).wrapping_add(i * STRIDE);
            #[cfg(target_arch = "aarch64")]
            unsafe {
                assert_eq!(
                    ptr.cast::<u32>().read_unaligned(),
                    0x52800000 | (i as u32) << 5
                );
                assert_eq!(ptr.add(4).cast::<u32>().read_unaligned() >> 26, 5);
            }
            #[cfg(target_arch = "x86_64")]
            unsafe {
                assert_eq!(*ptr, 0xbf);
                assert_eq!(ptr.add(1).cast::<u32>().read_unaligned(), i as u32);
                assert_eq!(*ptr.add(5), 0xe9);
            }
        }
    }
}
