//! Java DataInput / DataOutput 的多位元組值按高位在前存放。
//! writeUTF 以 UTF-16 碼元逐一編碼，長度欄位為無號位元組數。
use super::*;
const INPUT: &str = "Ljava/io/DataInputStream;";
const OBJECT_OUT: &str = "Ljava/io/ObjectOutputStream;";
const OUTPUT: &str = "Ljava/io/DataOutputStream;";
const UTF_ERROR: &str = "Ljava/io/UTFDataFormatException;";
pub(super) fn handles(m: &Member) -> bool {
    matches!(m.owner.as_str(), INPUT | OUTPUT | OBJECT_OUT)
        && !matches!(
            m.name.as_str(),
            "equals" | "hashCode" | "toString" | "getClass"
        )
}
fn modified_utf(bytes: &[u8]) -> Option<Vec<u16>> {
    let mut result = Vec::with_capacity(bytes.len());
    let mut iter = bytes.iter().copied();
    while let Some(b) = iter.next() {
        let (mut value, len) = match b {
            0..=127 => (b as u16, 0),
            192..=223 => ((b & 31) as u16, 1),
            224..=239 => ((b & 15) as u16, 2),
            _ => return None,
        };
        for _ in 0..len {
            let c = iter.next()?;
            if c & 192 != 128 {
                return None;
            }
            value = (value << 6) | u16::from(c & 63);
        }
        result.push(value);
    }
    Some(result)
}
impl App {
    fn data_read(&mut self, id: u32, target: u32, mut off: u32, mut len: u32) -> Result<()> {
        if target == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少陣列");
        }
        let array = self.obj(target)?;
        ensure!(array.ty == "[B", "輸入目標不是位元組陣列");
        if off as u64 + len as u64 > array.bytes.len() as u64 {
            return self.exception("Ljava/lang/IndexOutOfBoundsException;", "輸入範圍越界");
        }
        let read = Member::new(INPUT, "read", "([BII)I");
        while len > 0 {
            let got = self.invoke(&read, &[id, target, off, len], 0x6e)? as i32;
            if got < 0 {
                return self.exception("Ljava/io/EOFException;", "資料不足");
            }
            ensure!(got != 0 && got as u32 <= len, "輸入串流回傳無效長度");
            off += got as u32;
            len -= got as u32;
        }
        Ok(())
    }
    fn data_buffer(&mut self, id: u32) -> Result<u32> {
        let mut buf = self.obj(id)?.listener;
        if buf == 0 {
            buf = self.array("[B", 8)?;
            self.obj_mut(id)?.listener = buf
        }
        Ok(buf)
    }
    pub(super) fn data_stream(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, a) = args.split_first().context("缺少資料串流")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let input = m.owner == INPUT;
        if m.owner == OBJECT_OUT {
            match (name, sig, a) {
                ("<init>", "(Ljava/io/OutputStream;)V", [out]) => {
                    if *out == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "未提供物件串流目的地");
                    }
                    self.obj_mut(id)?.listener = *out;
                    return self.object_bytes(id, &[0xac, 0xed, 0, 5]);
                }
                ("enableReplaceObject", "(Z)Z", [enabled]) => {
                    let old = std::mem::replace(&mut self.obj_mut(id)?.id, *enabled);
                    return Ok(old.into());
                }
                ("replaceObject", "(Ljava/lang/Object;)Ljava/lang/Object;", [value]) => {
                    return Ok((*value).into());
                }
                ("reset", "()V", []) => {
                    self.obj_mut(id)?.items.clear();
                    return self.object_bytes(id, &[0x79]);
                }
                ("close" | "flush", "()V", []) => {
                    let out = self.obj(id)?.listener;
                    return self.invoke(&Member::new(streams::OUT, name, sig), &[out], 0x6e);
                }
                ("writeObject", "(Ljava/lang/Object;)V", [value]) => {
                    return self.write_serial_object(id, *value);
                }
                _ => (),
            }
        }
        let delegate = Member::new(
            if input {
                streams::FILTER_IN
            } else {
                streams::FILTER_OUT
            },
            name,
            sig,
        );
        if matches!(
            name,
            "<init>"
                | "read"
                | "skip"
                | "available"
                | "mark"
                | "markSupported"
                | "reset"
                | "close"
                | "flush"
        ) {
            return self.filter_stream(&delegate, args);
        }
        if input {
            if name == "readFully" {
                let (buf, off, len) = match (sig, a) {
                    ("([B)V", [b]) if *b == 0 => {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少陣列");
                    }
                    ("([B)V", [b]) => (*b, 0, self.obj(*b)?.bytes.len() as u32),
                    ("([BII)V", [b, i, n]) => (*b, *i, *n),
                    _ => bail!("缺少讀取範圍"),
                };
                self.data_read(id, buf, off, len)?;
                return Ok(0);
            }
            let len = match (name, sig) {
                ("readBoolean", "()Z") | ("readByte", "()B") | ("readUnsignedByte", "()I") => 1,
                ("readShort", "()S")
                | ("readChar", "()C")
                | ("readUnsignedShort", "()I")
                | ("readUTF", "()Ljava/lang/String;") => 2,
                ("readInt", "()I") | ("readFloat", "()F") => 4,
                ("readLong", "()J") | ("readDouble", "()D") => 8,
                _ => bail!("不支援的資料讀取操作"),
            };
            let buf = self.data_buffer(id)?;
            self.data_read(id, buf, 0, len)?;
            let value = self.obj(buf)?.bytes[..len as usize]
                .iter()
                .fold(0u64, |n, &b| n << 8 | u64::from(b));
            return Ok(match name {
                "readBoolean" => u64::from(value != 0),
                "readByte" => (value as i8 as u32).into(),
                "readShort" => (value as i16 as u32).into(),
                "readUTF" => {
                    let data = self.array("[B", value as usize)?;
                    self.data_read(id, data, 0, value as u32)?;
                    let Some(words) = modified_utf(&self.obj(data)?.bytes) else {
                        return self.exception(UTF_ERROR, "無效的 Modified UTF-8");
                    };
                    let text = self.string(&String::from_utf16_lossy(&words))?;
                    self.charge(40 + words.capacity() * 2)?;
                    self.string_units.insert(text, Some(words));
                    text.into()
                }
                _ => value,
            });
        }
        if (name, sig) == ("size", "()I") {
            return Ok(self.obj(id)?.scalar);
        }
        let (data, start, n) = match (name, sig, a) {
            ("write", "([BII)V", [b, i, n]) => (*b, *i, *n),
            ("write", "([B)V", [b]) if *b != 0 => (*b, 0, self.obj(*b)?.bytes.len() as u32),
            (_, _, [0]) if sig == "(Ljava/lang/String;)V" || sig == "([B)V" => {
                return self.exception("Ljava/lang/NullPointerException;", "缺少寫入資料");
            }
            ("writeUTF" | "writeBytes" | "writeChars", "(Ljava/lang/String;)V", [s]) => {
                let units = if let Some(Some(s)) = self.string_units.get(s) {
                    s.clone()
                } else {
                    self.obj(*s)?.text.encode_utf16().collect()
                };
                let mut bytes = vec![];
                match name {
                    "writeBytes" => bytes.extend(units.into_iter().map(|c| c as u8)),
                    "writeChars" => bytes.extend(units.into_iter().flat_map(u16::to_be_bytes)),
                    _ => {
                        bytes = self.encode_utf_block(units)?;
                    }
                }
                let n = bytes.len();
                let data = self.array("[B", n)?;
                self.obj_mut(data)?.bytes = bytes;
                (data, 0, n as u32)
            }
            _ => {
                let (bits, n) = match (name, sig, a) {
                    ("writeBoolean", "(Z)V", [b]) => (u64::from(*b != 0), 1),
                    ("write" | "writeByte", "(I)V", [b]) => (u64::from(*b), 1),
                    ("writeChar" | "writeShort", "(I)V", [v]) => (u64::from(*v), 2),
                    ("writeInt", "(I)V", [v]) => (u64::from(*v), 4),
                    ("writeFloat", "(F)V", [v]) => (
                        u64::from(if f32::from_bits(*v).is_nan() {
                            0x7fc00000
                        } else {
                            *v
                        }),
                        4,
                    ),
                    ("writeLong", "(J)V", [_, _]) => (api::pair(a, 0)?, 8),
                    ("writeDouble", "(D)V", [_, _]) => {
                        let v = api::pair(a, 0)?;
                        (
                            if f64::from_bits(v).is_nan() {
                                0x7ff8000000000000
                            } else {
                                v
                            },
                            8,
                        )
                    }
                    _ => bail!("不支援的資料寫入操作"),
                };
                let b = self.data_buffer(id)?;
                self.obj_mut(b)?.bytes.copy_from_slice(&bits.to_be_bytes());
                (b, 8 - n, n)
            }
        };
        if m.owner == OBJECT_OUT {
            let bytes = self
                .obj(data)?
                .bytes
                .get(start as usize..start as usize + n as usize)
                .context("無效的資料區塊")?
                .to_vec();
            for part in bytes.chunks(1024) {
                let len = part.len();
                let mut block = if len <= 255 {
                    vec![0x77, len as u8]
                } else {
                    let mut b = vec![0x7a];
                    b.extend((len as u32).to_be_bytes());
                    b
                };
                block.extend(part);
                self.object_bytes(id, &block)?;
            }
            return Ok(0);
        }
        let out = self
            .obj(id)?
            .fields
            .get(&Member::new(streams::FILTER_OUT, "out", streams::OUT))
            .copied()
            .unwrap_or_default() as u32;
        self.invoke(
            &Member::new(streams::OUT, "write", "([BII)V"),
            &[out, data, start, n],
            0x6e,
        )?;
        self.obj_mut(id)?.scalar = (self.obj(id)?.scalar + n as u64).min(i32::MAX as u64);
        Ok(0)
    }
}

impl App {
    fn encode_utf_block(&mut self, units: Vec<u16>) -> Result<Vec<u8>> {
        let mut bytes = vec![];
        bytes.extend([0, 0]);
        for c in units {
            match c {
                1..=127 => bytes.push(c as u8),
                0..=0x7ff => bytes.extend([192 | (c >> 6) as u8, 128 | (c & 63) as u8]),
                _ => bytes.extend([
                    224 | (c >> 12) as u8,
                    128 | ((c >> 6) & 63) as u8,
                    128 | (c & 63) as u8,
                ]),
            }
            if bytes.len() > 65537 {
                return self.exception(UTF_ERROR, "字串超過 Modified UTF-8 長度限制");
            }
        }
        let n = (bytes.len() - 2) as u16;
        bytes[..2].copy_from_slice(&n.to_be_bytes());
        Ok(bytes)
    }
    fn object_bytes(&mut self, id: u32, bytes: &[u8]) -> Result<u64> {
        let out = self.obj(id)?.listener;
        let write = Member::new(streams::OUT, "write", "([BII)V");
        for chunk in bytes.chunks(65536) {
            let buf = self.array("[B", chunk.len())?;
            self.obj_mut(buf)?.bytes.copy_from_slice(chunk);
            self.invoke(&write, &[out, buf, 0, chunk.len() as u32], 0x6e)?;
        }
        Ok(0)
    }
    // Java 物件串流只支援可確定線上格式的型別。未支援的物件圖交由應用程式處理例外。
    fn write_serial_object(&mut self, id: u32, mut value: u32) -> Result<u64> {
        ensure!(self.platform_depth < 32, "物件串流巢狀過深");
        if value != 0 && self.obj(id)?.id != 0 {
            value = self.invoke(
                &Member::new(
                    OBJECT_OUT,
                    "replaceObject",
                    "(Ljava/lang/Object;)Ljava/lang/Object;",
                ),
                &[id, value],
                0x6e,
            )? as u32;
        }
        if value == 0 {
            return self.object_bytes(id, &[0x70]);
        }
        let handles = &self.obj(id)?.items;
        ensure!(handles.len() < 65535, "物件串流參照過多");
        if let Some(index) = handles.iter().position(|x| *x == value) {
            let mut bytes = vec![0x71];
            bytes.extend((0x7e0000u32 + index as u32).to_be_bytes());
            return self.object_bytes(id, &bytes);
        }
        let mut bytes = Vec::new();
        match self.obj(value)?.ty.as_str() {
            "Ljava/lang/String;" => {
                bytes.push(0x74);
                let units = self.sequence_units(value)?;
                bytes.extend(self.encode_utf_block(units)?);
            }
            "[B" => {
                // [B 的 serialVersionUID 與欄位宣告取自 JDK ObjectStreamClass。
                bytes.extend([
                    0x75, 0x72, 0, 2, 91, 66, 0xac, 0xf3, 0x17, 0xf8, 6, 8, 0x54, 0xe0, 2, 0, 0,
                    0x78, 0x70,
                ]);
                self.obj_mut(id)?.items.push(0);
                let data = &self.obj(value)?.bytes;
                ensure!(data.len() <= 4 * 1024 * 1024, "物件串流陣列過長");
                bytes.extend((data.len() as u32).to_be_bytes());
                bytes.extend(data);
            }
            _ => {
                let ty = self.obj(value)?.ty.clone();
                return self.exception("Ljava/io/NotSerializableException;", &ty);
            }
        }
        self.charge(8)?;
        self.obj_mut(id)?.items.push(value);
        self.object_bytes(id, &bytes)
    }
}
