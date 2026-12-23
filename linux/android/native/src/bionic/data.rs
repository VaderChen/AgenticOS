//! Android 平台的資料符號。媒體鍵是指標變數，ELF 需要取得指標本身的位址。
//! 字串值對照 AOSP frameworks/av/media/ndk/NdkMediaFormat.cpp。
use std::ffi::c_char;

#[repr(transparent)]
struct Key(*const c_char);
// 所有指標均指向編譯期常值，助手不改寫指標或字串。
unsafe impl Sync for Key {}
macro_rules! keys {
    ($($name:ident => $text:literal),+ $(,)?) => {
        $(static $name: Key = Key($text.as_ptr());)+
        pub(super) const NAMES:&[&str]=&[$(stringify!($name),)+];
        pub(super) fn media(name:&str)->Option<*const ()>{
            Some(match name {
                $(stringify!($name) => std::ptr::addr_of!($name).cast(),)+
                _ => return None,
            })
        }
    }
}

keys! {
    AMEDIAFORMAT_KEY_AAC_PROFILE => c"aac-profile",
    AMEDIAFORMAT_KEY_BITRATE_MODE => c"bitrate-mode",
    AMEDIAFORMAT_KEY_BIT_RATE => c"bitrate",
    AMEDIAFORMAT_KEY_CHANNEL_COUNT => c"channel-count",
    AMEDIAFORMAT_KEY_CHANNEL_MASK => c"channel-mask",
    AMEDIAFORMAT_KEY_COLOR_FORMAT => c"color-format",
    AMEDIAFORMAT_KEY_COLOR_RANGE => c"color-range",
    AMEDIAFORMAT_KEY_COLOR_STANDARD => c"color-standard",
    AMEDIAFORMAT_KEY_COLOR_TRANSFER => c"color-transfer",
    AMEDIAFORMAT_KEY_CSD_0 => c"csd-0",
    AMEDIAFORMAT_KEY_CSD_1 => c"csd-1",
    AMEDIAFORMAT_KEY_CSD_2 => c"csd-2",
    AMEDIAFORMAT_KEY_DURATION => c"durationUs",
    AMEDIAFORMAT_KEY_FRAME_RATE => c"frame-rate",
    AMEDIAFORMAT_KEY_HEIGHT => c"height",
    AMEDIAFORMAT_KEY_IS_ADTS => c"is-adts",
    AMEDIAFORMAT_KEY_I_FRAME_INTERVAL => c"i-frame-interval",
    AMEDIAFORMAT_KEY_LATENCY => c"latency",
    AMEDIAFORMAT_KEY_MAX_INPUT_SIZE => c"max-input-size",
    AMEDIAFORMAT_KEY_MIME => c"mime",
    AMEDIAFORMAT_KEY_PCM_ENCODING => c"pcm-encoding",
    AMEDIAFORMAT_KEY_ROTATION => c"rotation-degrees",
    AMEDIAFORMAT_KEY_SAMPLE_RATE => c"sample-rate",
    AMEDIAFORMAT_KEY_STRIDE => c"stride",
    AMEDIAFORMAT_KEY_WIDTH => c"width",
}

// 在啟用沙箱前複製系統時區資料。只讓 ELF 取得助手內的副本，
// 不轉交主機 libc 的可寫全域變數、字串或時區設定介面。
pub(super) struct Zone {
    pub(super) west: libc::c_long,
    pub(super) daylight: libc::c_int,
    pub(super) names: [usize; 2],
}
pub(super) fn zone() -> &'static Zone {
    static ZONE: std::sync::OnceLock<Zone> = std::sync::OnceLock::new();
    ZONE.get_or_init(|| {
        unsafe extern "C" {
            fn tzset();
            static timezone: libc::c_long;
            static daylight: libc::c_int;
            static tzname: [*const c_char; 2];
        }
        unsafe {
            tzset();
            let names = tzname.map(|p| {
                let s = if p.is_null() {
                    c"UTC"
                } else {
                    std::ffi::CStr::from_ptr(p)
                };
                s.to_owned().into_raw() as usize
            });
            Zone {
                west: timezone,
                daylight,
                names,
            }
        }
    })
}

// 工作階段的環境字串表為空。絕不向 APK 公開主機的 environ。
static EMPTY: [usize; 1] = [0];
static ENV: Key = Key(EMPTY.as_ptr().cast());
pub(super) fn environment() -> *const () {
    std::ptr::addr_of!(ENV).cast()
}
pub(super) extern "C" fn getenv(_: *const c_char) -> *mut c_char {
    std::ptr::null_mut()
}
pub(super) static ANY: [u32; 4] = [0; 4];
pub(super) static LOOPBACK: [u32; 4] = [0, 0, 0, 1u32.to_be()];

#[cfg(test)]
#[test]
fn data_indirection() {
    let ptr = media("AMEDIAFORMAT_KEY_DURATION")
        .unwrap()
        .cast::<*const c_char>();
    unsafe {
        assert_eq!(std::ffi::CStr::from_ptr(*ptr), c"durationUs");
        assert!((**environment().cast::<*const *const c_char>()).is_null());
    }
    assert_eq!(LOOPBACK[3].to_ne_bytes(), [0, 0, 0, 1]);
}
