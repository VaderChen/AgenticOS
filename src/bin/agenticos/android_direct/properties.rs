//! Java Properties 的 InputStream 使用 ISO-8859-1，Unicode 逸出以 UTF-16 碼元表示。
use super::*;

fn space(b: u8) -> bool {
    matches!(b, b' ' | b'\t' | 0x0c)
}

fn unescape(s: &[u8]) -> Option<Vec<u16>> {
    let mut chars = s.iter().copied();
    let mut result = Vec::new();
    while let Some(c) = chars.next() {
        if c != b'\\' {
            result.push(c.into());
            continue;
        }
        let value = match chars.next()? {
            b't' => 9,
            b'r' => 13,
            b'n' => 10,
            b'f' => 12,
            b'u' => {
                let mut n = 0;
                for _ in 0..4 {
                    n = n * 16 + char::from(chars.next()?).to_digit(16)? as u16;
                }
                n
            }
            v => v.into(),
        };
        result.push(value);
    }
    Some(result)
}

fn pair(s: &[u8]) -> Option<(Vec<u16>, Vec<u16>)> {
    let mut end = 0;
    while let Some(&c) = s.get(end) {
        if space(c) || matches!(c, b'=' | b':') {
            break;
        }
        end += if c == b'\\' { 2 } else { 1 };
    }
    let mut pos = end;
    while s.get(pos).is_some_and(|&b| space(b)) {
        pos += 1;
    }
    if matches!(s.get(pos), Some(b'=' | b':')) {
        pos += 1;
    }
    while s.get(pos).is_some_and(|&b| space(b)) {
        pos += 1;
    }
    Some((unescape(s.get(..end)?)?, unescape(s.get(pos..)?)?))
}

impl App {
    pub(super) fn load_properties(&mut self, table: u32, stream: u32) -> Result<u32> {
        if stream == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少屬性串流");
        }
        let read = Member::new("Ljava/io/InputStream;", "read", "([BII)I");
        let buffer = self.array("[B", 8192)?;
        let mut data = Vec::new();
        loop {
            self.tick()?;
            let n = self.invoke(&read, &[stream, buffer, 0, 8192], 0x6e)? as i32;
            if n == -1 {
                break;
            }
            if !(1..=8192).contains(&n) || data.len() + n as usize > 1024 * 1024 {
                return self.exception("Ljava/io/IOException;", "屬性檔長度不符或超限");
            }
            data.extend_from_slice(&self.obj(buffer)?.bytes[..n as usize]);
        }
        let put = Member::new(
            "Ljava/util/Hashtable;",
            "put",
            "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
        );
        let mut line = Vec::new();
        let mut index = 0;
        let mut count = 0;
        let mut continuing = false;
        while index < data.len() {
            let at = index;
            while index < data.len() && !matches!(data[index], b'\r' | b'\n') {
                index += 1;
            }
            let mut part = &data[at..index];
            if index < data.len() {
                let cr = data[index] == b'\r';
                index += 1;
                if cr && data.get(index) == Some(&b'\n') {
                    index += 1;
                }
            }
            while part.first().is_some_and(|&b| space(b)) {
                part = &part[1..];
            }
            if !continuing && matches!(part.first(), None | Some(b'#' | b'!')) {
                continue;
            }
            line.extend_from_slice(part);
            continuing = part.iter().rev().take_while(|&&c| c == b'\\').count() % 2 == 1;
            if continuing {
                line.pop();
                if index < data.len() {
                    continue;
                }
            }
            self.tick()?;
            count += 1;
            ensure!(count <= 4096, "屬性數量過多");
            let Some((k, v)) = pair(&line) else {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "屬性檔 Unicode 逸出無效",
                );
            };
            let key = self.raw_utf16_string(k)?;
            let value = self.raw_utf16_string(v)?;
            self.api(&put, &[table, key, value])?;
            line.clear();
        }
        Ok(0)
    }
}

#[test]
fn property_characters() {
    assert_eq!(
        pair(br"a\ b\=c : \u53f0\u5317"),
        Some((
            "a b=c".encode_utf16().collect(),
            "台北".encode_utf16().collect()
        ))
    );
    assert_eq!(pair(b"a=\xe9"), Some((vec![97], vec![233])));
    assert_eq!(pair(br"a=\u12g4"), None);
}

fn escape(dst: &mut Vec<u8>, units: &[u16], key: bool, comment: bool) -> Result<()> {
    for (i, &unit) in units.iter().enumerate() {
        if unit > if comment { 255 } else { 126 }
            || (!comment && unit < 32 && !matches!(unit, 9 | 10 | 12 | 13))
        {
            dst.extend_from_slice(format!("\\u{unit:04X}").as_bytes());
        } else if comment {
            dst.push(unit as u8);
            if matches!(unit, 10 | 13) {
                dst.push(b'#');
            }
        } else {
            match unit as u8 {
                b'\t' => dst.extend_from_slice(br"\t"),
                b'\n' => dst.extend_from_slice(br"\n"),
                12 => dst.extend_from_slice(br"\f"),
                b'\r' => dst.extend_from_slice(br"\r"),
                c => {
                    if matches!(c, b'=' | b':' | b'#' | b'!' | b'\\')
                        || c == b' ' && (key || i == 0)
                    {
                        dst.push(b'\\');
                    }
                    dst.push(c);
                }
            }
        }
        ensure!(dst.len() <= 1024 * 1024, "屬性檔過大");
    }
    Ok(())
}
impl App {
    pub(super) fn store_properties(
        &mut self,
        table: u32,
        stream: u32,
        comment: u32,
    ) -> Result<u32> {
        if stream == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "未指定屬性輸出串流");
        }
        let mut out = vec![];
        if comment != 0 {
            out.push(b'#');
            escape(&mut out, &self.sequence_units(comment)?, false, true)?;
            out.push(b'\n');
        }
        out.extend_from_slice(
            chrono::Utc::now()
                .format("#%a %b %d %H:%M:%S UTC %Y\n")
                .to_string()
                .as_bytes(),
        );
        let entries = &self.obj(table)?.items;
        ensure!(entries.len() <= 8192, "屬性數量過多");
        for entry in entries.chunks_exact(2) {
            if entry
                .iter()
                .any(|&v| !self.obj(v).is_ok_and(|o| o.ty == "Ljava/lang/String;"))
            {
                return self.exception("Ljava/lang/ClassCastException;", "屬性鍵和值必須為字串");
            }
            escape(&mut out, &self.sequence_units(entry[0])?, true, false)?;
            out.push(b'=');
            escape(&mut out, &self.sequence_units(entry[1])?, false, false)?;
            out.push(b'\n');
        }
        ensure!(out.len() <= 1024 * 1024, "屬性檔過大");
        let n = out.len();
        let bytes = self.array("[B", n)?;
        self.obj_mut(bytes)?.bytes = out;
        self.invoke(
            &Member::new(streams::OUT, "write", "([BII)V"),
            &[stream, bytes, 0, n as u32],
            0x6e,
        )?;
        self.invoke(&Member::new(streams::OUT, "flush", "()V"), &[stream], 0x6e)?;
        Ok(0)
    }
}
