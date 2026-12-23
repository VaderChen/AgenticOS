//! Character 的單一碼元操作允許未成對的代理碼元，不會在中途轉成替代字元。
use super::*;
use unicode_properties::{
    GeneralCategory as Category, GeneralCategoryGroup, UnicodeGeneralCategory,
};

fn category(code: u32) -> Category {
    if (0xd800..=0xdfff).contains(&code) {
        return Category::Surrogate;
    }
    char::from_u32(code).map_or(Category::Unassigned, |c| c.general_category())
}
fn category_id(category: Category) -> u32 {
    use Category::*;
    match category {
        UppercaseLetter => 1,
        LowercaseLetter => 2,
        TitlecaseLetter => 3,
        ModifierLetter => 4,
        OtherLetter => 5,
        NonspacingMark => 6,
        EnclosingMark => 7,
        SpacingMark => 8,
        DecimalNumber => 9,
        LetterNumber => 10,
        OtherNumber => 11,
        SpaceSeparator => 12,
        LineSeparator => 13,
        ParagraphSeparator => 14,
        Control => 15,
        Format => 16,
        PrivateUse => 18,
        Surrogate => 19,
        DashPunctuation => 20,
        OpenPunctuation => 21,
        ClosePunctuation => 22,
        ConnectorPunctuation => 23,
        OtherPunctuation => 24,
        MathSymbol => 25,
        CurrencySymbol => 26,
        ModifierSymbol => 27,
        OtherSymbol => 28,
        InitialPunctuation => 29,
        FinalPunctuation => 30,
        _ => 0,
    }
}
pub(super) fn digit(c: u32, radix: u32) -> u32 {
    if !(2..=36).contains(&radix) {
        return u32::MAX;
    }
    let value = match c {
        65..=90 => c - 55,
        97..=122 => c - 87,
        0xff21..=0xff3a => c - 0xff21 + 10,
        0xff41..=0xff5a => c - 0xff41 + 10,
        48..=57 => c - 48,
        _ if category(c) == Category::DecimalNumber => {
            // Unicode 的十進位碼位按 0 到 9 連續排列，數組可能相連。
            let mut first = c;
            while first > 0 && category(first - 1) == Category::DecimalNumber {
                first -= 1;
            }
            (c - first) % 10
        }
        _ => return u32::MAX,
    };
    if value < radix { value } else { u32::MAX }
}
impl App {
    pub(super) fn character(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&c, rest) = args.split_first().context("缺少字元參數")?;
        let op = m.name.as_str();
        let ch = char::from_u32(c);
        let high = |v| (0xd800..=0xdbff).contains(&v);
        let low = |v| (0xdc00..=0xdfff).contains(&v);
        let letter =
            || ch.is_some_and(|ch| ch.general_category_group() == GeneralCategoryGroup::Letter);
        let v = match (op, m.sig.as_str(), rest) {
            ("forDigit", "(II)C", [r]) => {
                if (2..=36).contains(r) {
                    char::from_digit(c, *r).map_or(0, u32::from)
                } else {
                    0
                }
            }
            ("digit", "(II)I" | "(CI)I", [r]) => digit(c, *r),
            ("compare", "(CC)I", [b]) => c.wrapping_sub(*b),
            ("getType", "(I)I" | "(C)I", []) => category_id(category(c)),
            ("getDirectionality", "(C)B" | "(I)B", []) => {
                use unicode_bidi::BidiClass::*;
                // Java 的常數順序不同於 Unicode 資料表的列舉順序。
                if high(c) || low(c) {
                    0
                } else if let Some(value) =
                    ch.filter(|x| x.general_category() != Category::Unassigned)
                {
                    match unicode_bidi::bidi_class(value) {
                        L => 0,
                        R => 1,
                        AL => 2,
                        EN => 3,
                        ES => 4,
                        ET => 5,
                        AN => 6,
                        CS => 7,
                        NSM => 8,
                        BN => 9,
                        B => 10,
                        S => 11,
                        WS => 12,
                        ON => 13,
                        LRE => 14,
                        LRO => 15,
                        RLE => 16,
                        RLO => 17,
                        PDF => 18,
                        LRI => 19,
                        RLI => 20,
                        FSI => 21,
                        PDI => 22,
                    }
                } else {
                    u32::MAX
                }
            }
            ("isLetter", "(I)Z" | "(C)Z", []) => letter().into(),
            ("isDigit", "(I)Z" | "(C)Z", []) => (category(c) == Category::DecimalNumber).into(),
            ("isLetterOrDigit", "(I)Z" | "(C)Z", []) => {
                (letter() || category(c) == Category::DecimalNumber).into()
            }
            ("isUpperCase", "(I)Z" | "(C)Z", []) => ch.is_some_and(char::is_uppercase).into(),
            ("isLowerCase", "(I)Z" | "(C)Z", []) => ch.is_some_and(char::is_lowercase).into(),
            ("isISOControl", "(I)Z" | "(C)Z", []) => ch.is_some_and(char::is_control).into(),
            ("isHighSurrogate", "(C)Z", []) => high(c).into(),
            ("isLowSurrogate", "(C)Z", []) => low(c).into(),
            ("isSurrogate", "(C)Z", []) => (high(c) || low(c)).into(),
            ("isSurrogatePair", "(CC)Z", [b]) => (high(c) && low(*b)).into(),
            ("isValidCodePoint", "(I)Z", []) => (c <= 0x10ffff).into(),
            ("isSupplementaryCodePoint", "(I)Z", []) => (0x10000..=0x10ffff).contains(&c).into(),
            ("charCount", "(I)I", []) => 1 + u32::from((c as i32) >= 65536),
            ("toCodePoint", "(CC)I", [b]) => (c << 10)
                .wrapping_add(*b)
                .wrapping_sub((0xd800 << 10) + 0xdc00 - 0x10000),
            ("toUpperCase" | "toLowerCase", "(C)C" | "(I)I", []) => {
                let Some(ch) = ch else { return Ok(c) };
                fn simple(mut chars: impl Iterator<Item = char>, original: u32) -> u32 {
                    match (chars.next(), chars.next()) {
                        (Some(one), None) => one as u32,
                        _ => original,
                    }
                }
                if op == "toUpperCase" {
                    simple(ch.to_uppercase(), c)
                } else if c == 0x130 {
                    u32::from('i')
                } else {
                    simple(ch.to_lowercase(), c)
                }
            }
            ("toChars", "(I)[C", []) | ("toChars", "(I[CI)I", [_, _]) => {
                if c > 0x10ffff {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "無效碼位");
                }
                let n = if c < 65536 { 1 } else { 2 };
                let (id, i) = if rest.is_empty() {
                    (self.array("[C", n)?, 0)
                } else {
                    (rest[0], rest[1] as usize)
                };
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字元陣列");
                }
                let a = self.obj_mut(id)?;
                ensure!(a.ty == "[C", "需要字元陣列");
                let Some(out) = a.items.get_mut(i..i.saturating_add(n)) else {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "字元範圍越界");
                };
                if n == 1 {
                    out[0] = c
                } else {
                    out[0] = 0xd800 + ((c - 65536) >> 10);
                    out[1] = 0xdc00 + (c & 1023)
                }
                if rest.is_empty() { id } else { n as u32 }
            }
            _ => bail!("未支援此 Character 方法"),
        };
        Ok(v)
    }
}
