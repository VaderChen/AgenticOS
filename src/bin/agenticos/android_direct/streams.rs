//! 工作階段的 Java 串流。保護欄位與 DEX 子類別共用，委派必須通過虛擬呼叫。
use super::*;
pub(super) const FILTER_IN: &str = "Ljava/io/FilterInputStream;";
pub(super) const FILTER_OUT: &str = "Ljava/io/FilterOutputStream;";
pub(super) const BUFFER: &str = "Ljava/io/BufferedOutputStream;";
pub(super) const BYTES: &str = "Ljava/io/ByteArrayOutputStream;";
pub(super) const OUT: &str = "Ljava/io/OutputStream;";
const B64: &str = "Landroid/util/Base64OutputStream;";
const BYTE_IN: &str = "Ljava/io/ByteArrayInputStream;";
const IN: &str = "Ljava/io/InputStream;";

pub(super) fn handles(m: &Member) -> bool {
    matches!(
        (m.owner.as_str(), m.name.as_str()),
        (BYTE_IN, "<init>" | "skip")
            | (IN, "skip" | "read")
            | (
                "Ljava/io/BufferedInputStream;" | "Ljava/io/FileInputStream;",
                "skip"
            )
            | (
                FILTER_IN,
                "<init>"
                    | "read"
                    | "skip"
                    | "available"
                    | "mark"
                    | "reset"
                    | "markSupported"
                    | "close"
            )
            | (
                FILTER_OUT | BUFFER | B64,
                "<init>" | "write" | "flush" | "close"
            )
            | (
                BYTES,
                "<init>"
                    | "write"
                    | "flush"
                    | "close"
                    | "writeTo"
                    | "toByteArray"
                    | "size"
                    | "reset"
                    | "toString"
            )
            | (OUT, "write")
    )
}
impl App {
    fn stream_field(&self, id: u32, owner: &str, name: &str, sig: &str) -> Result<u32> {
        Ok(self
            .obj(id)?
            .fields
            .get(&Member::new(owner, name, sig))
            .copied()
            .unwrap_or_default() as u32)
    }
    fn send_bytes(&mut self, out: u32, buf: u32, off: u32, len: u32) -> Result<u64> {
        self.invoke(
            &Member::new(OUT, "write", "([BII)V"),
            &[out, buf, off, len],
            0x6e,
        )
    }
    fn drain_buffer(&mut self, id: u32, out: u32) -> Result<()> {
        let n = self.stream_field(id, BUFFER, "count", "I")?;
        if n != 0 {
            let buf = self.stream_field(id, BUFFER, "buf", "[B")?;
            self.send_bytes(out, buf, 0, n)?;
            self.put_instance_field(id, &Member::new(BUFFER, "count", "I"), 0)?;
        }
        Ok(())
    }
    fn encode_to_stream(&mut self, id: u32, out: u32, block: &[u8], finish: bool) -> Result<()> {
        let obj = self.obj(id)?;
        let (flags, column) = (obj.scalar as u32, (obj.scalar >> 32) as usize);
        let mut input = std::mem::take(&mut self.obj_mut(id)?.bytes);
        input.extend_from_slice(block);
        let n = if finish {
            input.len()
        } else {
            input.len() / 3 * 3
        };
        let (encoded, next) = charset::encode_chunk(&input[..n], flags, column, finish);
        let state = self.obj_mut(id)?;
        state.bytes.extend_from_slice(&input[n..]);
        state.scalar = u64::from(flags) | ((next as u64) << 32);
        for chunk in encoded.chunks(65536) {
            let array = self.array("[B", chunk.len())?;
            self.obj_mut(array)?.bytes.copy_from_slice(chunk);
            self.send_bytes(out, array, 0, chunk.len() as u32)?;
        }
        Ok(())
    }
    fn base64_stream(&mut self, id: u32, op: &str, sig: &str, rest: &[u32]) -> Result<u64> {
        if let ("<init>", "(Ljava/io/OutputStream;I)V", [out, flags]) = (op, sig, rest) {
            if *out == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少輸出串流");
            }
            self.put_instance_field(id, &Member::new(FILTER_OUT, "out", OUT), u64::from(*out))?;
            self.obj_mut(id)?.scalar = u64::from(*flags);
            self.charge(1026)?;
            return Ok(0);
        }
        let out = self.stream_field(id, FILTER_OUT, "out", OUT)?;
        if self.obj(id)?.id != 0 {
            if op == "close" {
                return Ok(0);
            }
            return self.exception("Ljava/io/IOException;", "Base64 串流已關閉");
        }
        match (op, sig, rest) {
            ("write", "(I)V", [v]) => {
                self.obj_mut(id)?.bytes.push(*v as u8);
                if self.obj(id)?.bytes.len() >= 1024 {
                    self.encode_to_stream(id, out, &[], false)?;
                }
            }
            ("write", "([B)V", [a]) | ("write", "([BII)V", [a, _, _]) => {
                if *a == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少輸出資料");
                }
                let data = &self.obj(*a)?.bytes;
                let (start, n) = if rest.len() == 1 {
                    (0, data.len())
                } else {
                    (rest[1] as usize, rest[2] as usize)
                };
                if start.saturating_add(n) > data.len() {
                    return self.exception(
                        "Ljava/lang/IndexOutOfBoundsException;",
                        "Base64 輸出範圍無效",
                    );
                }
                if n != 0 {
                    let bytes = data[start..start + n].to_vec();
                    self.encode_to_stream(id, out, &bytes, false)?;
                }
            }
            ("flush", "()V", []) => {
                return self.invoke(&Member::new(OUT, "flush", "()V"), &[out], 0x6e);
            }
            ("close", "()V", []) => {
                self.obj_mut(id)?.id = 1;
                let encoded = self.encode_to_stream(id, out, &[], true);
                let end = if self.obj(id)?.scalar & 16 == 0 {
                    "close"
                } else {
                    "flush"
                };
                let closed = self.invoke(&Member::new(OUT, end, "()V"), &[out], 0x6e);
                return encoded.and(closed);
            }
            _ => bail!("尚未支援此 Base64 串流操作"),
        }
        Ok(0)
    }
    pub(super) fn filter_stream(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        ensure!(self.platform_depth < 32, "串流巢狀過深");
        let (&id, rest) = args.split_first().context("缺少串流")?;
        let (ty, op, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        if ty == B64 {
            return self.base64_stream(id, op, sig, rest);
        }
        let field = |n, s| Member::new(ty, n, s);
        if op == "skip" && sig == "(J)J" && ty != BYTE_IN && ty != FILTER_IN {
            let count = (api::pair(rest, 0)? as i64).max(0) as u64;
            if count == 0 {
                return Ok(0);
            }
            let block = count.min(2048);
            let buffer = self.array("[B", block as usize)?;
            let read = Member::new(IN, "read", "([BII)I");
            let mut done = 0;
            while done < count {
                let length = (count - done).min(block) as u32;
                let n = self.invoke(&read, &[id, buffer, 0, length], 0x6e)? as i32;
                if n <= 0 {
                    break;
                }
                ensure!(n as u32 <= length, "輸入串流超出請求長度");
                done += n as u64;
            }
            return Ok(done);
        }
        if ty == IN {
            let (buf, off, len) = match (sig, rest) {
                ("([B)I", [b]) | ("([BII)I", [b, _, _]) if *b == 0 => {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少讀取陣列");
                }
                ("([B)I", [b]) => {
                    let len = self.obj(*b)?.bytes.len() as u32;
                    return self.invoke(
                        &Member::new(IN, "read", "([BII)I"),
                        &[id, *b, 0, len],
                        0x6e,
                    );
                }
                ("([BII)I", [b, o, l]) => (*b, *o as usize, *l as usize),
                _ => bail!("沒有單一位元組讀取實作"),
            };
            let a = self.obj(buf)?;
            ensure!(a.ty == "[B", "輸入陣列型別錯誤");
            if off > a.bytes.len() || len > a.bytes.len() - off {
                return self.exception("Ljava/lang/IndexOutOfBoundsException;", "讀取範圍錯誤");
            }
            let read = Member::new(IN, "read", "()I");
            for i in 0..len {
                let n = match self.invoke(&read, &[id], 0x6e) {
                    Ok(n) => n as i32,
                    Err(e) => {
                        if i > 0
                            && let Some(cause) = exceptions::thrown_id(&e)
                            && self.is_type(cause, "Ljava/io/IOException;")?
                        {
                            return Ok(i as u64);
                        }
                        return Err(e);
                    }
                };
                if n == -1 {
                    return Ok(if i == 0 {
                        u64::from(u32::MAX)
                    } else {
                        i as u64
                    });
                }
                self.obj_mut(buf)?.bytes[off + i] = n as u8;
            }
            return Ok(len as u64);
        }
        if ty == BYTE_IN {
            match (op, sig, rest) {
                ("<init>", "([B)V", [buf]) | ("<init>", "([BII)V", [buf, _, _]) => {
                    if *buf == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少輸入資料");
                    }
                    let array = self.obj(*buf)?;
                    ensure!(array.ty == "[B", "輸入資料型別錯誤");
                    let size = array.bytes.len();
                    let off = rest.get(1).copied().unwrap_or(0) as usize;
                    let len = rest.get(2).copied().unwrap_or(size as u32) as usize;
                    if off > size || len > i32::MAX as usize {
                        return self
                            .exception("Ljava/lang/IndexOutOfBoundsException;", "輸入範圍無效");
                    }
                    let src = self.obj_mut(id)?;
                    src.id = off as u32;
                    src.scalar = off as u64;
                    src.listener = *buf;
                    src.items = vec![(off + len).min(size) as u32];
                    return Ok(0);
                }
                ("skip", "(J)J", [_, _]) => {
                    let n = (api::pair(rest, 0)? as i64).max(0) as u64;
                    let left = self.read_entry("available", "()I", &[id])? as u64;
                    self.obj_mut(id)?.scalar += n.min(left);
                    return Ok(n.min(left));
                }
                _ => bail!("位元組輸入操作未知"),
            }
        }
        if ty == FILTER_IN {
            if let ("<init>", "(Ljava/io/InputStream;)V", [source]) = (op, sig, rest) {
                self.put_instance_field(id, &field("in", IN), u64::from(*source))?;
                return Ok(0);
            }
            if let ("read", "([B)I", [b]) = (op, sig, rest) {
                if *b == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未提供陣列");
                }
                let len = self.obj(*b)?.bytes.len() as u32;
                return self.invoke(&Member::new(IN, op, "([BII)I"), &[id, *b, 0, len], 0x6e);
            }
            let mut forwarded = args.to_vec();
            forwarded[0] = self.stream_field(id, FILTER_IN, "in", IN)?;
            return self.invoke(&Member::new(IN, op, sig), &forwarded, 0x6e);
        }
        if op == "<init>" {
            let size = match (ty, sig, rest) {
                (BYTES, "()V", []) => 32,
                (BYTES, "(I)V", [size]) => *size as i32,
                (BUFFER | FILTER_OUT, "(Ljava/io/OutputStream;)V", [out])
                | (BUFFER, "(Ljava/io/OutputStream;I)V", [out, _]) => {
                    self.put_instance_field(
                        id,
                        &Member::new(FILTER_OUT, "out", OUT),
                        u64::from(*out),
                    )?;
                    if ty == FILTER_OUT {
                        return Ok(0);
                    }
                    rest.get(1).copied().unwrap_or(8192) as i32
                }
                _ => bail!("未知的串流建構子"),
            };
            if size < 0 || ty == BUFFER && size == 0 {
                return self.exception("Ljava/lang/IllegalArgumentException;", "緩衝區大小無效");
            }
            let buf = self.array("[B", size as usize)?;
            self.put_instance_field(id, &field("buf", "[B"), u64::from(buf))?;
            return Ok(0);
        }
        let out = self.stream_field(id, FILTER_OUT, "out", OUT)?;
        if matches!(op, "close" | "flush") && sig == "()V" {
            if ty == BYTES {
                return Ok(0);
            }
            if op == "close" {
                if self.obj(id)?.id != 0 {
                    return Ok(0);
                }
                self.obj_mut(id)?.id = 1;
                let flushed = self.invoke(&Member::new(OUT, "flush", "()V"), &[id], 0x6e);
                let closed = self.invoke(&Member::new(OUT, "close", "()V"), &[out], 0x6e);
                return flushed.and(closed);
            }
            if ty == BUFFER {
                self.drain_buffer(id, out)?
            }
            return self.invoke(&Member::new(OUT, op, sig), &[out], 0x6e);
        }
        let mut buf = self.stream_field(id, ty, "buf", "[B")?;
        let mut count = self.stream_field(id, ty, "count", "I")? as usize;
        if ty == BYTES && op != "write" {
            ensure!(count <= self.obj(buf)?.bytes.len(), "位元組計數錯誤");
            return match (op, sig, rest) {
                ("reset", "()V", []) => {
                    self.put_instance_field(id, &field("count", "I"), 0)?;
                    Ok(0)
                }
                ("size", "()I", []) => Ok(count as u64),
                ("writeTo", "(Ljava/io/OutputStream;)V", [dest]) => {
                    self.send_bytes(*dest, buf, 0, count as u32)
                }
                ("toByteArray", "()[B", []) => {
                    self.copy_array(buf, 0, count as i32, false).map(u64::from)
                }
                ("toString", "()Ljava/lang/String;", [])
                | ("toString", "(Ljava/lang/String;)Ljava/lang/String;", [_]) => {
                    let charset = if rest.is_empty() {
                        "UTF-8"
                    } else {
                        &self.obj(rest[0])?.text
                    };
                    let Ok(s) = charset::decode(&self.obj(buf)?.bytes[..count], charset) else {
                        return self.exception(
                            "Ljava/io/UnsupportedEncodingException;",
                            charset.to_owned().as_str(),
                        );
                    };
                    self.string(&s).map(u64::from)
                }
                _ => bail!("尚未支援此位元組串流操作"),
            };
        }
        let (source, offset, len) = match (op, sig, rest) {
            ("write", "(I)V", [byte]) => {
                if ty == FILTER_OUT {
                    return self.invoke(&Member::new(OUT, op, sig), &[out, *byte], 0x6e);
                }
                ensure!(ty != OUT, "未實作單一位元組寫入");
                (0, 0, 1)
            }
            ("write", "([B)V", [array]) | ("write", "([BII)V", [array, _, _]) => {
                if *array == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未提供位元組陣列");
                }
                let src = self.obj(*array)?;
                ensure!(src.ty == "[B", "需要位元組陣列");
                if rest.len() == 1 {
                    return self.send_bytes(id, *array, 0, src.bytes.len() as u32);
                }
                let (off, n) = (rest[1] as usize, rest[2] as usize);
                if off.saturating_add(n) > src.bytes.len() {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "輸出範圍越界");
                }
                if matches!(ty, OUT | FILTER_OUT) {
                    let method = Member::new(OUT, "write", "(I)V");
                    for i in off..off + n {
                        let byte = self.obj(*array)?.bytes[i] as i8 as u32;
                        self.invoke(&method, &[id, byte], 0x6e)?;
                    }
                    return Ok(0);
                }
                (*array, off, n)
            }
            _ => bail!("尚未支援此串流操作"),
        };
        let capacity = self.obj(buf)?.bytes.len();
        ensure!(count <= capacity, "位元組計數錯誤");
        if ty == BUFFER {
            if source != 0 && len >= capacity {
                self.drain_buffer(id, out)?;
                return self.send_bytes(out, source, offset as u32, len as u32);
            }
            if len > capacity - count {
                self.drain_buffer(id, out)?;
                count = 0;
            }
        } else if len > capacity - count {
            let next = self.array("[B", (capacity * 2).min(4 * 1024 * 1024).max(count + len))?;
            let old = self.obj(buf)?.bytes[..count].to_vec();
            self.obj_mut(next)?.bytes[..count].copy_from_slice(&old);
            buf = next;
            self.put_instance_field(id, &field("buf", "[B"), u64::from(buf))?;
        }
        ensure!(count + len <= self.obj(buf)?.bytes.len(), "輸出緩衝區過小");
        if source == 0 {
            self.obj_mut(buf)?.bytes[count] = rest[0] as u8
        } else {
            let bytes = self.obj(source)?.bytes[offset..offset + len].to_vec();
            self.obj_mut(buf)?.bytes[count..count + len].copy_from_slice(&bytes);
        }
        self.put_instance_field(id, &field("count", "I"), (count + len) as u64)?;
        Ok(0)
    }
}
