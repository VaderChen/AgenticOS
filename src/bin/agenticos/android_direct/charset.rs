//! Java 標準字集直接轉為位元組陣列，保留 UTF-16 位元組順序及 ISO-8859-1 的 C1 區段。
use super::*;
pub(super) const CHAR_BUFFER: &str = "Ljava/nio/CharBuffer;";
pub(super) const CHARSET: &str = "Ljava/nio/charset/Charset;";
pub(super) const ENCODER: &str = "Ljava/nio/charset/CharsetEncoder;";

fn canonical(name: &str) -> Option<&'static str> {
    let name = name.to_ascii_uppercase().replace('_', "-");
    Some(match name.as_str() {
        "UTF8" | "UTF-8" => "UTF-8",
        "ISO-8859-1" | "ISO8859-1" | "ISO8859-1:1987" | "LATIN1" => "ISO-8859-1",
        "US-ASCII" | "ASCII" => "US-ASCII",
        "UTF-16" | "UTF16" => "UTF-16",
        "UTF-16LE" | "UTF16LE" => "UTF-16LE",
        "UTF-16BE" | "UTF16BE" => "UTF-16BE",
        "SHIFT-JIS" | "SJIS" => "Shift_JIS",
        "BIG5" => "Big5",
        "GB2312" | "GBK" => "GBK",
        "GB18030" => "GB18030",
        "EUC-KR" => "EUC-KR",
        "EUC-JP" => "EUC-JP",
        _ => return None,
    })
}

fn encode(text: &str, charset: &str) -> Result<(Vec<u8>, bool)> {
    Ok(match charset {
        "UTF-8" => (text.as_bytes().to_vec(), true),
        "UTF-16" | "UTF-16BE" | "UTF-16LE" => {
            let mut bytes = vec![];
            if charset == "UTF-16" && !text.is_empty() {
                bytes.extend([0xfe, 0xff]);
            }
            for unit in text.encode_utf16() {
                bytes.extend(if charset == "UTF-16LE" {
                    unit.to_le_bytes()
                } else {
                    unit.to_be_bytes()
                });
            }
            (bytes, true)
        }
        "US-ASCII" | "ISO-8859-1" => {
            let max = if charset == "US-ASCII" { 127 } else { 255 };
            let mut exact = true;
            let bytes = text
                .chars()
                .map(|c| {
                    if c as u32 <= max {
                        c as u8
                    } else {
                        exact = false;
                        b'?'
                    }
                })
                .collect();
            (bytes, exact)
        }
        _ => {
            let codec = encoding_rs::Encoding::for_label_no_replacement(charset.as_bytes())
                .context("未知的編碼")?;
            let (encoded, _, loss) = codec.encode(text);
            if !loss {
                (encoded.into_owned(), true)
            } else {
                // Java 以問號取代無法編碼的字元。不能傳回網頁用的數字實體。
                let mut bytes = vec![];
                for ch in text.chars() {
                    let mut temp = [0; 4];
                    let (data, _, err) = codec.encode(ch.encode_utf8(&mut temp));
                    if err {
                        bytes.push(b'?');
                    } else {
                        bytes.extend(data.iter().copied());
                    }
                }
                (bytes, false)
            }
        }
    })
}
pub(super) fn decode(bytes: &[u8], charset: &str) -> Result<String> {
    Ok(match charset {
        "ISO-8859-1" => bytes.iter().copied().map(char::from).collect(),
        "US-ASCII" => bytes
            .iter()
            .map(|&b| {
                if b.is_ascii() {
                    char::from(b)
                } else {
                    char::REPLACEMENT_CHARACTER
                }
            })
            .collect(),
        "UTF-16" => {
            let (codec, bytes) = match bytes {
                [0xff, 0xfe, rest @ ..] => (encoding_rs::UTF_16LE, rest),
                [0xfe, 0xff, rest @ ..] => (encoding_rs::UTF_16BE, rest),
                _ => (encoding_rs::UTF_16BE, bytes),
            };
            codec.decode_without_bom_handling(bytes).0.into_owned()
        }
        _ => encoding_rs::Encoding::for_label_no_replacement(charset.as_bytes())
            .context("未知的編碼")?
            .decode_without_bom_handling(bytes)
            .0
            .into_owned(),
    })
}
pub(super) fn encode_chunk(
    input: &[u8],
    flags: u32,
    mut column: usize,
    finish: bool,
) -> (Vec<u8>, usize) {
    use base64::{Engine, engine::general_purpose::*};
    let engine = match flags & 9 {
        0 => STANDARD,
        1 => STANDARD_NO_PAD,
        8 => URL_SAFE,
        _ => URL_SAFE_NO_PAD,
    };
    let raw = engine.encode(input).into_bytes();
    if flags & 2 != 0 {
        return (raw, 0);
    }
    let newline: &[u8] = if flags & 4 != 0 { b"\r\n" } else { b"\n" };
    let mut out = Vec::with_capacity(raw.len() + raw.len().div_ceil(76) * 2 + 2);
    let mut rest = raw.as_slice();
    while !rest.is_empty() {
        let n = (76 - column).min(rest.len());
        out.extend_from_slice(&rest[..n]);
        rest = &rest[n..];
        column += n;
        if column == 76 {
            out.extend_from_slice(newline);
            column = 0;
        }
    }
    if finish && column != 0 {
        out.extend_from_slice(newline);
        column = 0;
    }
    (out, column)
}
impl App {
    pub(super) fn android_base64(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        use base64::{
            Engine, alphabet,
            engine::{DecodePaddingMode, GeneralPurpose, GeneralPurposeConfig},
        };
        let (&src, params) = args.split_first().context("缺少 Base64 輸入")?;
        if src == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "Base64");
        }
        let input = self.obj(src)?;
        let bytes = match input.ty.as_str() {
            "Ljava/lang/String;" if m.name == "decode" => input.text.as_bytes(),
            "[B" => &input.bytes,
            _ => bail!("Base64 輸入型別不符"),
        };
        let (input, flags) = match (params, m.sig.as_str()) {
            ([flags], "([BI)[B" | "([BI)Ljava/lang/String;" | "(Ljava/lang/String;I)[B") => {
                (bytes, *flags)
            }
            ([offset, len, flags], "([BIII)[B" | "([BIII)Ljava/lang/String;") => {
                let start = *offset as usize;
                let Some(slice) = bytes.get(start..start.saturating_add(*len as usize)) else {
                    return self.exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "Base64");
                };
                (slice, *flags)
            }
            _ => bail!("未知 Base64 方法簽章"),
        };
        let url = flags & 8 != 0;
        let config = GeneralPurposeConfig::new()
            .with_encode_padding(flags & 1 == 0)
            .with_decode_allow_trailing_bits(true)
            .with_decode_padding_mode(if input.contains(&b'=') {
                DecodePaddingMode::RequireCanonical
            } else {
                DecodePaddingMode::RequireNone
            });
        let engine = GeneralPurpose::new(
            if url {
                &alphabet::URL_SAFE
            } else {
                &alphabet::STANDARD
            },
            config,
        );
        let out = if m.name == "decode" {
            let special = if url { b"-_=" } else { b"+/=" };
            let clean = input
                .iter()
                .filter(|b| b.is_ascii_alphanumeric() || special.contains(b))
                .copied()
                .collect::<Vec<_>>();
            let Ok(decoded) = engine.decode(clean) else {
                return self.exception("Ljava/lang/IllegalArgumentException;", "Base64 格式錯誤");
            };
            decoded
        } else {
            encode_chunk(input, flags, 0, true).0
        };
        if m.name == "encodeToString" {
            return self.string(std::str::from_utf8(&out)?);
        }
        let id = self.array("[B", out.len())?;
        self.obj_mut(id)?.bytes = out;
        Ok(id)
    }
    // 切在代理對中間時保留原始碼元，供 charAt、getChars、再次切片與比較使用。
    pub(super) fn sequence_slice(
        &mut self,
        id: u32,
        begin: u32,
        limit: Option<u32>,
    ) -> Result<u32> {
        let text = &self.obj(id)?.text;
        let uncached;
        let units = if let Some(Some(units)) = self.string_units.get(&id) {
            units
        } else {
            uncached = text.encode_utf16().collect::<Vec<_>>();
            &uncached
        };
        let end = limit.map_or(units.len(), |n| n as usize);
        let Some(slice) = units.get(begin as usize..end) else {
            return self.exception(
                "Ljava/lang/StringIndexOutOfBoundsException;",
                "字串範圍越界",
            );
        };
        if begin == 0 && end == units.len() && self.obj(id)?.ty == "Ljava/lang/String;" {
            return Ok(id);
        }
        if let Ok(s) = String::from_utf16(slice) {
            return self.string(&s);
        }
        let raw = slice.to_vec();
        self.raw_utf16_string(raw)
    }
    // Java 以 UTF-16 碼元定址。只有位於查詢範圍內且方向正確的代理對才合併。
    pub(super) fn sequence_codepoint(
        &mut self,
        op: &str,
        id: u32,
        index: u32,
        extra: Option<u32>,
    ) -> Result<u32> {
        const SEQ: &str = "Ljava/lang/CharSequence;";
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少字元序列");
        }
        let direct = matches!(
            self.obj(id)?.ty.as_str(),
            "Ljava/lang/String;" | "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;"
        );
        let n = if direct {
            self.string_unit(id, None)?
        } else {
            self.invoke(&Member::new(SEQ, "length", "()I"), &[id], 0x72)? as u32
        };
        let err = if self.obj(id)?.ty == "Ljava/lang/String;" {
            "Ljava/lang/StringIndexOutOfBoundsException;"
        } else {
            "Ljava/lang/IndexOutOfBoundsException;"
        };
        let mut read = |at: u32| -> Result<u32> {
            if direct {
                self.string_unit(id, Some(at as usize))
            } else {
                Ok(self.invoke(&Member::new(SEQ, "charAt", "(I)C"), &[id, at], 0x72)? as u32)
            }
        };
        let high = |c: u32| (0xd800..=0xdbff).contains(&c);
        let low = |c: u32| (0xdc00..=0xdfff).contains(&c);
        let pair = |a: u32, b: u32| 0x10000 + ((a - 0xd800) << 10) + (b - 0xdc00);
        match op {
            "codePointAt" if index < n => {
                let a = read(index)?;
                if high(a) && index + 1 < n {
                    let b = read(index + 1)?;
                    if low(b) {
                        return Ok(pair(a, b));
                    }
                }
                Ok(a)
            }
            "codePointBefore" if index > 0 && index <= n => {
                let b = read(index - 1)?;
                if low(b) && index >= 2 {
                    let a = read(index - 2)?;
                    if high(a) {
                        return Ok(pair(a, b));
                    }
                }
                Ok(b)
            }
            "codePointCount" | "offsetByCodePoints" if index <= n => {
                let value = extra.context("缺少碼點範圍")?;
                let count = op == "codePointCount";
                if count && (value < index || value > n) {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "字串範圍越界");
                }
                let end = if count { value } else { n };
                let rev = !count && (value as i32) < 0;
                let limit = if count {
                    end - index
                } else {
                    (value as i32).unsigned_abs()
                };
                let mut at = index;
                let mut steps = 0;
                while steps < limit {
                    if rev {
                        if at == 0 {
                            break;
                        }
                        at -= 1;
                        if low(read(at)?) && at > 0 && high(read(at - 1)?) {
                            at -= 1
                        }
                    } else {
                        if at >= end {
                            break;
                        }
                        let c = read(at)?;
                        at += 1;
                        if high(c) && at < end && low(read(at)?) {
                            at += 1
                        }
                    }
                    steps += 1;
                }
                if count {
                    Ok(steps)
                } else if steps == limit {
                    Ok(at)
                } else {
                    self.exception("Ljava/lang/IndexOutOfBoundsException;", "碼點位移越界")
                }
            }
            _ => self.exception(err, "字串位置越界"),
        }
    }
    pub(super) fn sequence_units(&self, id: u32) -> Result<Vec<u16>> {
        if let Some(Some(raw)) = self.string_units.get(&id) {
            return Ok(raw.clone());
        }
        Ok(self.text(id)?.encode_utf16().collect())
    }
    pub(super) fn store_builder(&mut self, id: u32, raw: Vec<u16>) -> Result<()> {
        ensure!(raw.len() <= 65536, "字串過長");
        let decoded = String::from_utf16(&raw);
        let invalid = decoded.is_err();
        let text = decoded.unwrap_or_else(|_| String::from_utf16_lossy(&raw));
        ensure!(text.len() <= 65536, "字串過長");
        self.charge(text.len().saturating_sub(self.obj(id)?.text.len()))?;
        let old = self.string_units.remove(&id).flatten();
        if invalid {
            self.charge(
                (40 + raw.capacity() * 2).saturating_sub(old.map_or(0, |v| 40 + v.capacity() * 2)),
            )?;
            self.string_units.insert(id, Some(raw));
        }
        self.obj_mut(id)?.text = text;
        Ok(())
    }
    pub(super) fn builder_edit(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        const BAD: &str = "Ljava/lang/StringIndexOutOfBoundsException;";
        let (&id, tail) = args.split_first().context("缺少字串建構器")?;
        let mut raw = self.sequence_units(id)?;
        let n = raw.len();
        let op = m.name.as_str();
        let sig = m.sig.split_once(')').context("字串簽名無效")?.0;
        match (op, sig, tail) {
            ("ensureCapacity", "(I", [size]) => {
                ensure!((*size as i32) <= 65536, "字串容量過大");
                return Ok(0);
            }
            ("setLength", "(I", [len]) => {
                if (*len as i32) < 0 {
                    return self.exception(BAD, "長度不可為負");
                }
                ensure!(*len <= 65536, "字串過長");
                raw.resize(*len as usize, 0)
            }
            ("setCharAt", "(IC", [at, c]) => {
                let Some(slot) = raw.get_mut(*at as usize) else {
                    return self.exception(BAD, "字元索引越界");
                };
                *slot = *c as u16;
            }
            ("deleteCharAt", "(I", [at]) => {
                if *at as usize >= n {
                    return self.exception(BAD, "字元索引越界");
                }
                raw.remove(*at as usize);
            }
            ("delete", "(II", [start, end])
            | ("replace", "(IILjava/lang/String;", [start, end, _]) => {
                let lo = *start as usize;
                let hi = (*end as usize).min(n);
                if lo > hi || (*end as i32) < 0 {
                    return self.exception(BAD, "字串區間越界");
                }
                let replacement = if let Some(&s) = tail.get(2) {
                    if s == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少替代字串");
                    }
                    self.sequence_units(s)?
                } else {
                    Vec::new()
                };
                raw.splice(lo..hi, replacement);
            }
            ("insert", "(IC" | "(II" | "(IJ" | "(ILjava/lang/String;", [at, value, ..]) => {
                let i = *at as usize;
                if i > n {
                    return self.exception(BAD, "插入位置越界");
                }
                let extra = match sig {
                    "(IC" => vec![*value as u16],
                    "(II" => (*value as i32).to_string().encode_utf16().collect(),
                    "(IJ" => (api::pair(tail, 1)? as i64)
                        .to_string()
                        .encode_utf16()
                        .collect(),
                    _ => self.sequence_units(*value)?,
                };
                raw.splice(i..i, extra);
            }
            _ => bail!("尚未支援此字串編輯方式"),
        }
        self.store_builder(id, raw)?;
        Ok(if m.sig.ends_with(")V") { 0 } else { id })
    }
    pub(super) fn raw_utf16_string(&mut self, raw: Vec<u16>) -> Result<u32> {
        self.charge(40 + 2 * raw.len())?;
        let result = self.string(&String::from_utf16_lossy(&raw))?;
        self.string_units.insert(result, Some(raw));
        Ok(result)
    }
    pub(super) fn string_unit(&mut self, id: u32, index: Option<usize>) -> Result<u32> {
        let text = &self.obj(id)?.text;
        if text.len() < 64 && !self.string_units.contains_key(&id) {
            return match index {
                None => Ok(text.encode_utf16().count() as u32),
                Some(n) => match text.encode_utf16().nth(n) {
                    Some(v) => Ok(v.into()),
                    None => self.exception(
                        "Ljava/lang/StringIndexOutOfBoundsException;",
                        "字串位置越界",
                    ),
                },
            };
        }
        if !self.string_units.contains_key(&id) {
            // 長字串先量長度再編碼。兩輪各有一次 charAt 與一次回跳。每個字串只在
            // 首次建立索引時計入，單次事件最多 1 MiB，仍共用同一個截止時間。
            let bytes = text.len();
            let units = (!text.is_ascii()).then(|| text.encode_utf16().collect::<Vec<_>>());
            self.charge(40 + units.as_ref().map_or(0, |s| s.capacity() * 2))?;
            self.string_units.insert(id, units);
            if bytes >= 4096 {
                let extra = bytes.min(STREAM_TEXT_LIMIT - self.string_work);
                self.string_work += extra;
                self.budget += extra * 4;
            }
        }
        let value = if let Some(units) = &self.string_units[&id] {
            match index {
                Some(n) => units.get(n).copied().map(u32::from),
                None => Some(units.len() as u32),
            }
        } else {
            let bytes = self.obj(id)?.text.as_bytes();
            match index {
                Some(n) => bytes.get(n).copied().map(u32::from),
                None => Some(bytes.len() as u32),
            }
        };
        match value {
            Some(v) => Ok(v),
            None => self.exception(
                "Ljava/lang/StringIndexOutOfBoundsException;",
                "字串位置越界",
            ),
        }
    }

    fn charset(&mut self, name: &str) -> Result<u32> {
        let key = Member::new(CHARSET, name, CHARSET);
        if let Some(&v) = self.statics.get(&key) {
            return Ok(v as u32);
        }
        let id = self.named(CHARSET, name)?;
        self.statics.insert(key, id.into());
        Ok(id)
    }
    pub(super) fn standard_charset(&mut self, name: &str) -> Result<u64> {
        Ok(self
            .charset(canonical(name).context("未知的標準字集")?)?
            .into())
    }
    // 解碼後的 CharBuffer 由 Java char[] 提供儲存。位置與上限皆以 UTF-16 單位計算。
    fn decoded_buffer(&mut self, text: &str) -> Result<u32> {
        let len = text.encode_utf16().count();
        let array = self.array("[C", len)?;
        self.obj_mut(array)?.items = text.encode_utf16().map(u32::from).collect();
        let id = self.named(CHAR_BUFFER, "")?;
        let b = self.obj_mut(id)?;
        b.listener = array;
        b.scalar = len as u64;
        Ok(id)
    }
    pub(super) fn char_buffer(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少字元緩衝區")?;
        let b = self.obj(id)?;
        let (array, pos, end) = (b.listener, b.id as usize, b.scalar as usize);
        let data = self.obj(array)?;
        ensure!(
            data.ty == "[C" && pos <= end && end <= data.items.len(),
            "字元緩衝範圍錯誤"
        );
        let capacity = data.items.len();
        match (m.name.as_str(), params) {
            ("position", []) => Ok(pos as u32),
            ("limit", []) => Ok(end as u32),
            ("capacity", []) => Ok(capacity as u32),
            ("length" | "remaining", []) => Ok((end - pos) as u32),
            ("isDirect" | "isReadOnly" | "arrayOffset", []) => Ok(0),
            ("hasArray", []) => Ok(1),
            ("array", []) => Ok(array),
            ("hasRemaining", []) => Ok((pos < end).into()),
            ("position" | "limit", [n]) => {
                let limit = m.name == "limit";
                if *n as usize > if limit { capacity } else { end } {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "字元緩衝範圍越界");
                }
                let b = self.obj_mut(id)?;
                if limit {
                    b.scalar = (*n).into();
                    b.id = b.id.min(*n)
                } else {
                    b.id = *n
                }
                Ok(id)
            }
            ("rewind" | "clear" | "flip", []) => {
                let b = self.obj_mut(id)?;
                if m.name == "clear" {
                    b.scalar = capacity as u64
                }
                if m.name == "flip" {
                    b.scalar = pos as u64
                }
                b.id = 0;
                Ok(id)
            }
            ("get", []) => {
                if pos == end {
                    return self.exception("Ljava/nio/BufferUnderflowException;", "沒有剩餘字元");
                }
                let ch = data.items[pos];
                self.obj_mut(id)?.id += 1;
                Ok(ch)
            }
            ("get" | "charAt", [i]) if matches!(m.sig.as_str(), "(I)C") => {
                let index = if m.name == "charAt" { pos } else { 0 } + *i as usize;
                if index >= end {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "字元索引越界");
                }
                Ok(data.items[index])
            }
            ("toString", []) => {
                self.raw_utf16_string(data.items[pos..end].iter().map(|&x| x as u16).collect())
            }
            _ => bail!("未支援此字元緩衝區操作"),
        }
    }
    pub(super) fn charset_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (
                "Ljava/lang/String;",
                "<init>",
                sig @ ("([B)V"
                | "([BII)V"
                | "([BLjava/lang/String;)V"
                | "([BIILjava/lang/String;)V"
                | "([BLjava/nio/charset/Charset;)V"
                | "([BIILjava/nio/charset/Charset;)V"),
                [id, src, tail @ ..],
            ) => {
                if *src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "位元組陣列為空");
                }
                let arr = self.obj(*src)?;
                ensure!(arr.ty == "[B", "需要位元組陣列");
                let (start, len, encoding) = if sig.starts_with("([BII") {
                    let [start, len, rest @ ..] = tail else {
                        bail!("缺少字串範圍")
                    };
                    (*start as usize, *len as usize, rest)
                } else {
                    (0, arr.bytes.len(), tail)
                };
                let Some(slice) = arr.bytes.get(start..start.saturating_add(len)) else {
                    return self.exception(
                        "Ljava/lang/StringIndexOutOfBoundsException;",
                        "位元組範圍越界",
                    );
                };
                let charset = match encoding {
                    [] => "UTF-8",
                    [0] => return self.exception("Ljava/lang/NullPointerException;", "缺少字集"),
                    [arg] => {
                        let name = &self.obj(*arg)?.text;
                        let Some(cs) = canonical(name) else {
                            return self.exception(
                                "Ljava/io/UnsupportedEncodingException;",
                                &name.clone(),
                            );
                        };
                        cs
                    }
                    _ => bail!("無效的字集參數"),
                };
                let text = decode(slice, charset)?;
                ensure!(text.len() <= 65536, "字串過長");
                self.charge(text.len())?;
                self.obj_mut(*id)?.text = text;
                Ok(0)
            }
            (
                CHARSET,
                "<init>",
                "(Ljava/lang/String;[Ljava/lang/String;)V",
                [id, name, aliases],
            ) => {
                let values = if *aliases == 0 {
                    Vec::new()
                } else {
                    self.obj(*aliases)?.items.clone()
                };
                for &value in std::iter::once(name).chain(values.iter()) {
                    if value == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "字集名稱不可為空");
                    }
                    let label = &self.obj(value)?.text;
                    if label.is_empty()
                        || !label.bytes().enumerate().all(|(i, c)| {
                            c.is_ascii_alphanumeric() || i > 0 && b"+-.:_".contains(&c)
                        })
                    {
                        return self.exception(
                            "Ljava/nio/charset/IllegalCharsetNameException;",
                            &label.clone(),
                        );
                    }
                }
                let label = self.obj(*name)?.text.clone();
                self.charge(label.len() + values.len() * 4)?;
                let target = self.obj_mut(*id)?;
                target.text = label;
                target.items = values;
                Ok(0)
            }
            (CHARSET, "aliases", "()Ljava/util/Set;", [id]) => {
                let set = self.named("Ljava/util/LinkedHashSet;", "")?;
                let values = self.obj(*id)?.items.clone();
                let add = Member::new("Ljava/util/LinkedHashSet;", "add", "(Ljava/lang/Object;)Z");
                for key in values {
                    self.api(&add, &[set, key])?;
                }
                self.api(
                    &Member::new(
                        "Ljava/util/Collections;",
                        "unmodifiableSet",
                        "(Ljava/util/Set;)Ljava/util/Set;",
                    ),
                    &[set],
                )
            }
            (CHARSET, "hashCode", "()I", [id]) => Ok(services::string_hash(&self.obj(*id)?.text)),
            (CHARSET, "defaultCharset", "()Ljava/nio/charset/Charset;", []) => {
                self.charset("UTF-8")
            }
            (CHARSET, "isSupported" | "forName", _, [name]) => {
                let name = self.obj(*name)?.text.clone();
                let cs = canonical(&name);
                if m.name == "isSupported" {
                    return Ok(cs.is_some().into());
                }
                if let Some(c) = cs {
                    self.charset(c)
                } else {
                    self.exception("Ljava/nio/charset/UnsupportedCharsetException;", &name)
                }
            }
            (CHARSET, "name" | "displayName" | "toString", "()Ljava/lang/String;", [id]) => {
                self.string(&self.obj(*id)?.text.clone())
            }
            (CHARSET, "equals", "(Ljava/lang/Object;)Z", [id, other]) => Ok((*id == *other
                || *other != 0
                    && self.is_type(*other, CHARSET)?
                    && self.obj(*id)?.text == self.obj(*other)?.text)
                .into()),
            (CHARSET, "decode", "(Ljava/nio/ByteBuffer;)Ljava/nio/CharBuffer;", [id, buffer]) => {
                let bytes = self.consume_bytes(*buffer, STREAM_TEXT_LIMIT)?;
                let text = decode(&bytes, &self.obj(*id)?.text)?;
                self.decoded_buffer(&text)
            }
            (
                CHARSET,
                "encode",
                "(Ljava/nio/CharBuffer;)Ljava/nio/ByteBuffer;"
                | "(Ljava/lang/String;)Ljava/nio/ByteBuffer;",
                [id, input],
            ) => {
                if *input == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少編碼文字");
                }
                let string = if self.obj(*input)?.ty == CHAR_BUFFER {
                    let value = self.char_buffer(
                        &Member::new(CHAR_BUFFER, "toString", "()Ljava/lang/String;"),
                        &[*input],
                    )?;
                    let b = self.obj_mut(*input)?;
                    b.id = b.scalar as u32;
                    value
                } else {
                    *input
                };
                let bytes = encode(&self.obj(string)?.text, &self.obj(*id)?.text)?.0;
                let arr = self.array("[B", bytes.len())?;
                self.obj_mut(arr)?.bytes = bytes;
                Ok(self.byte_buffer(
                    &Member::new(byte_buffer::TYPE, "wrap", "([B)Ljava/nio/ByteBuffer;"),
                    &[arr],
                )? as u32)
            }
            (CHARSET, "newEncoder", "()Ljava/nio/charset/CharsetEncoder;", [id]) => {
                let encoder = self.named(ENCODER, "")?;
                self.obj_mut(encoder)?.listener = *id;
                Ok(encoder)
            }
            (ENCODER, "charset", "()Ljava/nio/charset/Charset;", [id]) => {
                Ok(self.obj(*id)?.listener)
            }
            (ENCODER, "canEncode", sig, [id, v])
                if matches!(sig, "(C)Z" | "(Ljava/lang/CharSequence;)Z") =>
            {
                let cs = &self.obj(self.obj(*id)?.listener)?.text;
                let text = if sig == "(C)Z" {
                    let Some(c) = char::from_u32(*v) else {
                        return Ok(0);
                    };
                    c.to_string()
                } else {
                    self.obj(*v)?.text.clone()
                };
                Ok(encode(&text, cs)?.1.into())
            }
            (
                "Ljava/lang/String;",
                "getBytes",
                "()[B" | "(Ljava/nio/charset/Charset;)[B" | "(Ljava/lang/String;)[B",
                [id, tail @ ..],
            ) => {
                let cs = if let Some(&arg) = tail.first() {
                    let name = self.obj(arg)?.text.clone();
                    let Some(n) = canonical(&name) else {
                        return self.exception("Ljava/io/UnsupportedEncodingException;", &name);
                    };
                    n
                } else {
                    "UTF-8"
                };
                let bytes = encode(&self.obj(*id)?.text, cs)?.0;
                let arr = self.array("[B", bytes.len())?;
                self.obj_mut(arr)?.bytes = bytes;
                Ok(arr)
            }
            _ => bail!("尚未支援此字集操作"),
        }
    }
}

// 大型資產的預設 UTF-8 逐行讀取沿用分頁路徑。其他字集先在上限內收齊位元組，
// 以免多位元組字元或 BOM 橫跨兩次 read。Java 的位置用 UTF-16 碼元計數。
impl App {
    pub(super) fn read_characters(&mut self, reader: u32, name: &str, args: &[u32]) -> Result<u32> {
        if reader == 0 || self.obj(reader)?.listener == 0 {
            return self.exception("Ljava/io/IOException;", "讀取器已關閉");
        }
        let mut stream = self.obj(reader)?.listener;
        for _ in 0..32 {
            if self.obj(stream)?.ty != "Ljava/io/BufferedInputStream;" || self.obj(stream)?.id != 0
            {
                break;
            }
            stream = self.obj(stream)?.listener;
            if stream == 0 {
                return self.exception("Ljava/io/IOException;", "串流已關閉");
            }
        }
        if self.obj(reader)?.id == 0 {
            let charset = self.obj(reader)?.text.clone();
            let cs = if charset.is_empty() {
                "UTF-8"
            } else if let Some(cs) = canonical(&charset) {
                cs
            } else {
                return self.exception("Ljava/io/UnsupportedEncodingException;", &charset);
            };
            if name == "readLine"
                && cs == "UTF-8"
                && matches!(
                    self.obj(stream)?.ty.as_str(),
                    archive::ASSET_STREAM | "Ljava/io/ByteArrayInputStream;"
                )
            {
                return self.read_text_line(stream);
            }
            let buffer = self.array("[B", 8192)?;
            let read = Member::new("Ljava/io/InputStream;", "read", "([BII)I");
            let mut data = vec![];
            loop {
                let n = self.invoke(&read, &[stream, buffer, 0, 8192], 0x6e)? as i32;
                if n == -1 {
                    break;
                }
                ensure!(
                    (1..=8192).contains(&n) && data.len() + n as usize <= STREAM_TEXT_LIMIT,
                    "文字串流過長或回傳長度無效"
                );
                data.extend_from_slice(&self.obj(buffer)?.bytes[..n as usize]);
            }
            let units: Vec<u32> = decode(&data, cs)?.encode_utf16().map(u32::from).collect();
            self.charge(units.len() * 4)?;
            let obj = self.obj_mut(reader)?;
            obj.items = units;
            obj.id = 1;
        }
        let obj = self.obj(reader)?;
        let pos = obj.scalar as usize;
        let remaining = obj.items.get(pos..).context("文字串流位置無效")?;
        if name == "readLine" {
            if remaining.is_empty() {
                return Ok(0);
            }
            let len = remaining
                .iter()
                .position(|&v| v == 10 || v == 13)
                .unwrap_or(remaining.len());
            ensure!(len <= 65536, "文字行過長");
            let end = if remaining[len..].starts_with(&[13, 10]) {
                len + 2
            } else {
                len + usize::from(len < remaining.len())
            };
            let units: Vec<_> = remaining[..len].iter().map(|&v| v as u16).collect();
            self.obj_mut(reader)?.scalar += end as u64;
            return self.string(&String::from_utf16_lossy(&units));
        }
        let (count, result) = match args {
            [] => {
                if let Some(&v) = remaining.first() {
                    (1, v)
                } else {
                    (0, u32::MAX)
                }
            }
            [dst] | [dst, _, _] => {
                if *dst == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字元陣列");
                }
                let array = self.obj(*dst)?;
                ensure!(array.ty == "[C", "需要字元陣列");
                let (start, len) = if args.len() == 3 {
                    (args[1] as usize, args[2] as usize)
                } else {
                    (0, array.items.len())
                };
                if start.saturating_add(len) > array.items.len() {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "字元陣列範圍越界");
                }
                if len == 0 {
                    return Ok(0);
                }
                if remaining.is_empty() {
                    return Ok(u32::MAX);
                }
                let n = remaining.len().min(len);
                let part = remaining[..n].to_vec();
                self.obj_mut(*dst)?.items[start..start + n].copy_from_slice(&part);
                (n, n as u32)
            }
            _ => bail!("尚未支援此字元串流操作"),
        };
        self.obj_mut(reader)?.scalar += count as u64;
        Ok(result)
    }
}

impl App {
    // 轉碼一次最多保留一個未配對的高代理碼元。BufferedWriter 則以 UTF-16 計算緩衝長度。
    pub(super) fn append_writer(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少文字寫入器")?;
        let (params, ret) = m.sig.split_once(')').context("append 簽章錯誤")?;
        ensure!(
            ret == m.owner || matches!(ret, "Ljava/io/Writer;" | "Ljava/lang/Appendable;"),
            "append 回傳型別錯誤"
        );
        let writer = "Ljava/io/Writer;";
        match (params, tail) {
            ("(C", [unit]) => {
                self.invoke(&Member::new(writer, "write", "(I)V"), &[id, *unit], 0x6e)?;
            }
            ("(Ljava/lang/CharSequence;", [seq]) | ("(Ljava/lang/CharSequence;II", [seq, _, _]) => {
                let s = if *seq == 0 {
                    self.intern("null", None)?
                } else if self.obj(*seq)?.ty == "Ljava/lang/String;" {
                    *seq
                } else {
                    self.invoke(
                        &Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;"),
                        &[*seq],
                        0x6e,
                    )? as u32
                };
                if let [_, start, end] = tail {
                    let n = self
                        .string_units
                        .get(&s)
                        .and_then(Option::as_ref)
                        .map_or_else(
                            || self.obj(s).map(|o| o.text.encode_utf16().count()),
                            |u| Ok(u.len()),
                        )?;
                    if start > end || *end as usize > n {
                        return self.exception(
                            "Ljava/lang/IndexOutOfBoundsException;",
                            "附加字串超出範圍",
                        );
                    }
                    self.invoke(
                        &Member::new(writer, "write", "(Ljava/lang/String;II)V"),
                        &[id, s, *start, end - start],
                        0x6e,
                    )?;
                } else {
                    self.invoke(
                        &Member::new(writer, "write", "(Ljava/lang/String;)V"),
                        &[id, s],
                        0x6e,
                    )?;
                }
            }
            _ => bail!("尚未支援此文字附加方法"),
        }
        Ok(id)
    }
    pub(super) fn file_writer(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少文字寫入器")?;
        let (name, sig, owner) = (m.name.as_str(), m.sig.as_str(), m.owner.as_str());
        let buffered = owner == "Ljava/io/BufferedWriter;";
        if name == "<init>" {
            let mut encoding = "UTF-8";
            let stream = match (owner, sig, tail) {
                (
                    "Ljava/io/FileWriter;",
                    "(Ljava/io/File;)V"
                    | "(Ljava/lang/String;)V"
                    | "(Ljava/io/File;Z)V"
                    | "(Ljava/lang/String;Z)V",
                    [path, more @ ..],
                ) => {
                    let out = self.named("Ljava/io/FileOutputStream;", "")?;
                    self.open_stream(out, *path, true, more.first().copied().unwrap_or(0) != 0)?;
                    out
                }
                (
                    "Ljava/io/BufferedWriter;",
                    "(Ljava/io/Writer;)V" | "(Ljava/io/Writer;I)V",
                    [writer, more @ ..],
                ) => {
                    let size = more.first().copied().unwrap_or(8192);
                    if (size as i32) <= 0 {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "寫入緩衝區長度無效",
                        );
                    }
                    self.obj_mut(id)?.scalar = u64::from(size.min(65536));
                    *writer
                }
                (
                    "Ljava/io/OutputStreamWriter;",
                    "(Ljava/io/OutputStream;)V"
                    | "(Ljava/io/OutputStream;Ljava/lang/String;)V"
                    | "(Ljava/io/OutputStream;Ljava/nio/charset/Charset;)V",
                    [out, more @ ..],
                ) => {
                    if let Some(&key) = more.first() {
                        if key == 0 {
                            return self.exception("Ljava/lang/NullPointerException;", "缺少字集");
                        }
                        let Some(cs) = canonical(&self.obj(key)?.text) else {
                            return self.exception(
                                "Ljava/io/UnsupportedEncodingException;",
                                "不支援的字集",
                            );
                        };
                        encoding = cs;
                    }
                    *out
                }
                _ => bail!("未支援此文字寫入器建構子"),
            };
            if stream == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少輸出串流");
            }
            self.obj_mut(id)?.text = encoding.into();
            self.obj_mut(id)?.listener = stream;
            return Ok(0);
        }
        let stream = self.obj(id)?.listener;
        if name == "getEncoding" {
            return if stream == 0 {
                Ok(0)
            } else {
                self.string(&self.obj(id)?.text.clone())
            };
        }
        if stream == 0 {
            if name == "close" {
                return Ok(0);
            }
            return self.exception("Ljava/io/IOException;", "文字寫入器已關閉");
        }
        ensure!(self.platform_depth < 32, "文字輸出層級過深");
        let finish = matches!(name, "flush" | "close");
        let units = if finish {
            vec![]
        } else if name == "newLine" && buffered {
            vec![10]
        } else {
            self.writer_units(m, tail)?
        };
        let dest = if buffered {
            "Ljava/io/Writer;"
        } else {
            "Ljava/io/OutputStream;"
        };
        if buffered {
            let size = self.obj(id)?.scalar as usize;
            ensure!(size > 0 && size <= 65536, "無效的寫入緩衝區");
            let mut pending = std::mem::take(&mut self.obj_mut(id)?.items);
            let mut start = 0;
            loop {
                let take = (size - pending.len()).min(units.len() - start);
                self.charge(take * 4)?;
                pending.extend(units[start..start + take].iter().map(|&c| u32::from(c)));
                start += take;
                if (finish || pending.len() == size) && !pending.is_empty() {
                    let len = pending.len();
                    let chars = self.array("[C", len)?;
                    self.obj_mut(chars)?.items = std::mem::take(&mut pending);
                    self.allocated -= 4 * len;
                    self.invoke(
                        &Member::new(dest, "write", "([CII)V"),
                        &[stream, chars, 0, len as u32],
                        0x6e,
                    )?;
                }
                if start == units.len() {
                    break;
                }
            }
            self.obj_mut(id)?.items = pending;
        } else {
            let mut words = units;
            if let Some(prev) = self.obj_mut(id)?.items.pop() {
                words.insert(0, prev as u16)
            }
            if name != "close" && words.last().is_some_and(|c| (0xd800..=0xdbff).contains(c)) {
                self.obj_mut(id)?.items.push(words.pop().unwrap() as u32);
            }
            if !words.is_empty() {
                let obj = self.obj(id)?;
                let cs = if obj.text == "UTF-16" && obj.scalar != 0 {
                    "UTF-16BE"
                } else {
                    obj.text.as_str()
                };
                let s: String = char::decode_utf16(words)
                    .map(|c| {
                        c.unwrap_or(if cs.starts_with("UTF-16") {
                            '\u{fffd}'
                        } else {
                            '?'
                        })
                    })
                    .collect();
                let (bytes, _) = encode(&s, cs)?;
                let len = bytes.len();
                let array = self.array("[B", len)?;
                self.obj_mut(array)?.bytes = bytes;
                self.invoke(
                    &Member::new(dest, "write", "([BII)V"),
                    &[stream, array, 0, len as u32],
                    0x6e,
                )?;
                self.obj_mut(id)?.scalar = 1;
            }
        }
        if finish {
            if name == "close" {
                self.obj_mut(id)?.listener = 0;
            }
            self.invoke(&Member::new(dest, name, "()V"), &[stream], 0x6e)?;
        }
        Ok(0)
    }
    fn writer_units(&mut self, m: &Member, params: &[u32]) -> Result<Vec<u16>> {
        Ok(match (m.name.as_str(), m.sig.as_str(), params) {
            ("write", "(I)V", [c]) => vec![*c as u16],
            ("write", "([C)V", [a]) | ("write", "([CII)V", [a, _, _]) => {
                if *a == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字元陣列");
                }
                let src = self.obj(*a)?;
                ensure!(src.ty == "[C", "需要字元陣列");
                let (start, len) = if params.len() == 3 {
                    (params[1] as usize, params[2] as usize)
                } else {
                    (0, src.items.len())
                };
                let Some(units) = src.items.get(start..start.saturating_add(len)) else {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "字元範圍越界");
                };
                units.iter().map(|&v| v as u16).collect()
            }
            ("write", "(Ljava/lang/String;)V", [s])
            | ("write", "(Ljava/lang/String;II)V", [s, _, _]) => {
                if *s == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少文字");
                }
                let chars = if let Some(Some(raw)) = self.string_units.get(s) {
                    raw.clone()
                } else {
                    self.obj(*s)?.text.encode_utf16().collect::<Vec<_>>()
                };
                if params.len() == 1 {
                    chars
                } else {
                    let (start, len) = (params[1] as usize, params[2] as usize);
                    let Some(slice) = chars.get(start..start.saturating_add(len)) else {
                        return self
                            .exception("Ljava/lang/IndexOutOfBoundsException;", "文字範圍越界");
                    };
                    slice.to_vec()
                }
            }
            _ => bail!("尚未支援此字串寫入操作"),
        })
    }
    pub(super) fn string_writer(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少字串寫入器")?;
        let buffer = self.obj(id)?.listener;
        let chars = m.owner == "Ljava/io/CharArrayWriter;";
        let value = match (m.name.as_str(), m.sig.as_str(), params) {
            ("<init>", "()V", []) | ("<init>", "(I)V", [_]) => {
                if params.first().is_some_and(|&n| (n as i32) < 0) {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "容量不能為負數");
                }
                if chars {
                    return Ok(0);
                }
                let target = self.named("Ljava/lang/StringBuffer;", "")?;
                self.obj_mut(id)?.listener = target;
                return Ok(0);
            }
            ("toCharArray", "()[C", []) if chars => {
                let out = self.array("[C", self.obj(id)?.items.len())?;
                self.obj_mut(out)?.items = self.obj(id)?.items.clone();
                return Ok(out);
            }
            ("size", "()I", []) if chars => return Ok(self.obj(id)?.items.len() as u32),
            ("reset", "()V", []) if chars => {
                self.obj_mut(id)?.items.clear();
                return Ok(0);
            }
            ("toString", "()Ljava/lang/String;", []) if chars => {
                let units: Vec<_> = self.obj(id)?.items.iter().map(|&v| v as u16).collect();
                return self.string(&String::from_utf16_lossy(&units));
            }
            ("toString", "()Ljava/lang/String;", []) => {
                return self.string(&self.obj(buffer)?.text.clone());
            }
            ("getBuffer", "()Ljava/lang/StringBuffer;", []) => return Ok(buffer),
            ("flush" | "close", "()V", []) => return Ok(0),
            _ => self.writer_units(m, params)?,
        };
        if chars {
            let len = self.obj(id)?.items.len() + value.len();
            ensure!(len <= 65536, "字元寫入器容量超限");
            let previous = self.obj(id)?.scalar as usize;
            if len > previous {
                self.charge((len - previous) * 4)?;
                self.obj_mut(id)?.scalar = len as u64;
            }
            self.obj_mut(id)?
                .items
                .extend(value.into_iter().map(u32::from));
            return Ok(0);
        }
        let text = String::from_utf16_lossy(&value);
        ensure!(
            self.obj(buffer)?.text.len() + text.len() <= STREAM_TEXT_LIMIT,
            "字串過長"
        );
        self.charge(text.len())?;
        self.obj_mut(buffer)?.text.push_str(&text);
        Ok(0)
    }
}

// StringTokenizer 的分隔字元集合以 Unicode 碼點為單位。查詢與計數不移動游標。
pub(super) const TOKENIZER: &str = "Ljava/util/StringTokenizer;";
impl App {
    pub(super) fn tokenize(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少字串分割器")?;
        let op = m.name.as_str();
        if op == "<init>" {
            let &input = tail.first().context("缺少文字")?;
            if input == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少文字");
            }
            let delimiter = if tail.len() > 1 {
                tail[1]
            } else {
                self.intern(" \t\n\r\u{c}", None)?
            };
            let obj = self.obj_mut(id)?;
            obj.listener = input;
            obj.id = delimiter;
            if tail.get(2).is_some_and(|v| *v != 0) {
                obj.items.push(1)
            }
            return Ok(0);
        }
        if op == "nextToken" && tail.len() == 1 {
            self.obj_mut(id)?.id = tail[0]
        }
        let object = self.obj(id)?;
        if object.id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少分隔字元");
        }
        let s = &self.obj(object.listener)?.text;
        let sep = &self.obj(object.id)?.text;
        let delimiters = sep.chars().collect::<std::collections::HashSet<_>>();
        let include = !object.items.is_empty();
        let mut at = object.scalar as usize;
        let mut next = || -> Option<&str> {
            let rest = s.get(at..)?;
            let rest = if include {
                rest
            } else {
                rest.trim_start_matches(|v| delimiters.contains(&v))
            };
            let first = rest.chars().next()?;
            let len = if delimiters.contains(&first) {
                first.len_utf8()
            } else {
                rest.find(|v| delimiters.contains(&v)).unwrap_or(rest.len())
            };
            at = s.len() - rest.len() + len;
            Some(&rest[..len])
        };
        match op {
            "countTokens" => Ok(std::iter::from_fn(next).count() as u32),
            "hasMoreTokens" | "hasMoreElements" => Ok(next().is_some().into()),
            "nextToken" | "nextElement" => {
                let Some(v) = next() else {
                    return self.exception("Ljava/util/NoSuchElementException;", "已無可用片段");
                };
                let value = v.to_owned();
                self.obj_mut(id)?.scalar = at as u64;
                self.string(&value)
            }
            _ => bail!("不支援此字串分割操作"),
        }
    }
}
