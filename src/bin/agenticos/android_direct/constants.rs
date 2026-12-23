//! RustyDroid 的 Android 常數，授權與來源見 assets/RustyDroid-MIT.txt 與 assets/NOTICE.txt。
//! 以完整型別簽章查表。只有常數值，無權限、服務回覆或方法實作。
use super::*;

type Entry = ((&'static str, &'static str, &'static str), &'static str);
fn entries() -> &'static [Entry] {
    static INDEX: std::sync::OnceLock<Vec<Entry>> = std::sync::OnceLock::new();
    INDEX.get_or_init(|| {
        include_str!("../../../../assets/android-constants.tsv")
            .lines()
            .map(|line| {
                let mut f = line.splitn(4, '\t');
                (
                    (f.next().unwrap(), f.next().unwrap(), f.next().unwrap()),
                    f.next().unwrap(),
                )
            })
            .collect()
    })
}
fn lookup(key: &Member) -> Option<&'static str> {
    let tuple = (key.owner.as_str(), key.name.as_str(), key.sig.as_str());
    let rows = entries();
    let i = rows.binary_search_by(|(k, _)| k.cmp(&tuple)).ok()?;
    Some(rows[i].1)
}
fn enums() -> &'static [(&'static str, &'static str)] {
    static INDEX: std::sync::OnceLock<Vec<(&str, &str)>> = std::sync::OnceLock::new();
    INDEX.get_or_init(|| {
        include_str!("../../../../assets/android-enums.tsv")
            .lines()
            .map(|line| line.split_once('\t').unwrap())
            .collect()
    })
}
// SDK 公開表按名稱排列。只有和 Android 原始碼比對過的型別才提供宣告順序，
// 包含 Layout.Alignment 和 TextUtils.TruncateAt 的非公開尾端成員。
pub(super) fn enum_order(ty: &str) -> Option<&'static [&'static str]> {
    Some(match ty {
        "Landroid/net/NetworkInfo$State;" => &[
            "CONNECTING",
            "CONNECTED",
            "SUSPENDED",
            "DISCONNECTING",
            "DISCONNECTED",
            "UNKNOWN",
        ],
        "Landroid/net/NetworkInfo$DetailedState;" => &[
            "IDLE",
            "SCANNING",
            "CONNECTING",
            "AUTHENTICATING",
            "OBTAINING_IPADDR",
            "CONNECTED",
            "SUSPENDED",
            "DISCONNECTING",
            "DISCONNECTED",
            "FAILED",
            "BLOCKED",
            "VERIFYING_POOR_LINK",
            "CAPTIVE_PORTAL_CHECK",
        ],
        // Android 9 graphics/java/android/graphics，列舉索引與 Bitmap 的 nativeInt 不同。
        "Landroid/graphics/Bitmap$Config;" => &[
            "ALPHA_8",
            "RGB_565",
            "ARGB_4444",
            "ARGB_8888",
            "RGBA_F16",
            "HARDWARE",
        ],
        "Landroid/graphics/ColorSpace$Named;" => &[
            "SRGB",
            "LINEAR_SRGB",
            "EXTENDED_SRGB",
            "LINEAR_EXTENDED_SRGB",
            "BT709",
            "BT2020",
            "DCI_P3",
            "DISPLAY_P3",
            "NTSC_1953",
            "SMPTE_C",
            "ADOBE_RGB",
            "PRO_PHOTO_RGB",
            "ACES",
            "ACESCG",
            "CIE_XYZ",
            "CIE_LAB",
        ],
        "Landroid/widget/ImageView$ScaleType;" => &[
            "MATRIX",
            "FIT_XY",
            "FIT_START",
            "FIT_CENTER",
            "FIT_END",
            "CENTER",
            "CENTER_CROP",
            "CENTER_INSIDE",
        ],
        "Ljava/math/RoundingMode;" => &[
            "UP",
            "DOWN",
            "CEILING",
            "FLOOR",
            "HALF_UP",
            "HALF_DOWN",
            "HALF_EVEN",
            "UNNECESSARY",
        ],
        "Ljava/util/concurrent/TimeUnit;" => &[
            "NANOSECONDS",
            "MICROSECONDS",
            "MILLISECONDS",
            "SECONDS",
            "MINUTES",
            "HOURS",
            "DAYS",
        ],
        "Landroid/text/Layout$Alignment;" => &[
            "ALIGN_NORMAL",
            "ALIGN_OPPOSITE",
            "ALIGN_CENTER",
            "ALIGN_LEFT",
            "ALIGN_RIGHT",
        ],
        "Landroid/text/TextUtils$TruncateAt;" => {
            &["START", "MIDDLE", "END", "MARQUEE", "END_SMALL"]
        }
        "Landroid/graphics/BlurMaskFilter$Blur;" => &["NORMAL", "SOLID", "OUTER", "INNER"],
        "Landroid/graphics/Paint$Cap;" => &["BUTT", "ROUND", "SQUARE"],
        "Landroid/graphics/Paint$Join;" => &["MITER", "ROUND", "BEVEL"],
        "Landroid/graphics/Path$Direction;" => &["CW", "CCW"],
        // Android 10 的 BlendMode 枚舉順序，另於繪圖層依名稱對應。
        "Landroid/graphics/BlendMode;" => &[
            "CLEAR",
            "SRC",
            "DST",
            "SRC_OVER",
            "DST_OVER",
            "SRC_IN",
            "DST_IN",
            "SRC_OUT",
            "DST_OUT",
            "SRC_ATOP",
            "DST_ATOP",
            "XOR",
            "PLUS",
            "MODULATE",
            "SCREEN",
            "OVERLAY",
            "DARKEN",
            "LIGHTEN",
            "COLOR_DODGE",
            "COLOR_BURN",
            "HARD_LIGHT",
            "SOFT_LIGHT",
            "DIFFERENCE",
            "EXCLUSION",
            "MULTIPLY",
            "HUE",
            "SATURATION",
            "COLOR",
            "LUMINOSITY",
        ],
        // Java 序號依宣告順序，從 DARKEN 起和原生混色編號不同。
        "Landroid/graphics/PorterDuff$Mode;" => &[
            "CLEAR", "SRC", "DST", "SRC_OVER", "DST_OVER", "SRC_IN", "DST_IN", "SRC_OUT",
            "DST_OUT", "SRC_ATOP", "DST_ATOP", "XOR", "DARKEN", "LIGHTEN", "MULTIPLY", "SCREEN",
            "ADD", "OVERLAY",
        ],
        "Landroid/graphics/Paint$Style;" => &["FILL", "STROKE", "FILL_AND_STROKE"],
        "Landroid/graphics/Paint$Align;" => &["LEFT", "CENTER", "RIGHT"],
        "Landroid/graphics/Path$FillType;" => {
            &["WINDING", "EVEN_ODD", "INVERSE_WINDING", "INVERSE_EVEN_ODD"]
        }
        "Landroid/graphics/Region$Op;" => &[
            "DIFFERENCE",
            "INTERSECT",
            "UNION",
            "XOR",
            "REVERSE_DIFFERENCE",
            "REPLACE",
        ],
        _ => return None,
    })
}
pub(super) fn enum_name(ty: &str, name: &str) -> bool {
    if let Some(order) = enum_order(ty) {
        return order.contains(&name);
    }
    enums().binary_search(&(ty, name)).is_ok()
}
pub(super) fn enum_type(ty: &str) -> bool {
    enum_order(ty).is_some() || enums().binary_search_by_key(&ty, |e| e.0).is_ok()
}
impl App {
    pub fn android_constant(&mut self, key: &Member) -> Result<Option<u64>> {
        let Some(value) = lookup(key) else {
            return Ok(None);
        };
        let bits = match key.sig.as_str() {
            "I" => value.parse::<i32>()? as u32 as u64,
            "J" => value.parse::<i64>()? as u64,
            "F" => value.parse::<u32>()?.into(),
            "Ljava/lang/String;" => self.intern(value, None)?.into(),
            _ => bail!("常數型別錯誤"),
        };
        self.statics.insert(key.clone(), bits);
        Ok(Some(bits))
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn sdk_enums() {
        assert!(enums().windows(2).all(|p| p[0] < p[1]));
        for &(owner, name) in enums() {
            assert!(enum_type(owner) && enum_name(owner, name));
            assert!(types::parents(owner).any(|t| t == "Ljava/lang/Enum;"));
        }
        assert!(!enum_name("Landroid/graphics/PorterDuff$Mode;", "UNKNOWN"));
    }
    #[test]
    fn typed_constants() {
        let table = entries();
        assert!(table.len() > 600);
        assert!(table.windows(2).all(|p| p[0].0 < p[1].0));
        for &((owner, field, sig), value) in table {
            assert_eq!(lookup(&Member::new(owner, field, sig)), Some(value));
            match sig {
                "I" => assert!(value.parse::<i32>().is_ok()),
                "J" => assert!(value.parse::<i64>().is_ok()),
                "F" => assert!(value.parse::<u32>().is_ok()),
                "Ljava/lang/String;" => assert!(!value.contains('\t')),
                _ => panic!("常數型別錯誤"),
            }
        }
        let get = |sig| {
            lookup(&Member::new(
                "Landroid/animation/Animator;",
                "DURATION_INFINITE",
                sig,
            ))
        };
        assert_eq!(get("J"), Some("-1"));
        assert_eq!(get("I"), None);
    }
}
