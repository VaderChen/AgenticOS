//! ByteBuffer 的切片與複本共用 APK 位元組陣列或工作階段檔案，位置各自獨立。
use super::*;
pub(super) const ORDER: &str = "Ljava/nio/ByteOrder;";
pub(super) const TYPE: &str = "Ljava/nio/ByteBuffer;";
pub(super) const MAPPED: &str = "Ljava/nio/MappedByteBuffer;";
type Content = Rc<std::cell::RefCell<files::Content>>;
#[derive(Clone)]
enum Storage {
    Array(u32),
    File(Content),
}
#[derive(Clone)]
pub(super) struct Buffer {
    storage: Storage,
    direct: bool,
    base: usize,
    capacity: usize,
    position: usize,
    limit: usize,
    mark: Option<usize>,
    readonly: bool,
    little: bool,
}
impl App {
    // JNI 僅能讀寫已授權的 ByteBuffer 自身範圍。切片共用儲存，位置不隨交換改變。
    pub(super) fn jni_buffer(&mut self, id: u32, write: Option<&[u8]>) -> Result<Option<Vec<u8>>> {
        let Some(b) = self.buffers.get(&id).filter(|v| v.direct).cloned() else {
            return Ok(None);
        };
        ensure!(b.capacity <= jni::MAX_BUFFER, "JNI 直接緩衝區太大");
        if let Some(data) = write {
            ensure!(data.len() == b.capacity, "JNI 緩衝區長度不符");
        }
        let transfer = |bytes: &mut [u8]| -> Result<Vec<u8>> {
            let dst = bytes
                .get_mut(b.base..b.base + b.capacity)
                .context("JNI 緩衝區長度已改變")?;
            if let Some(data) = write {
                if b.readonly {
                    ensure!(dst == data, "JNI 不可修改唯讀緩衝區");
                } else {
                    dst.copy_from_slice(data);
                }
                Ok(Vec::new())
            } else {
                Ok(dst.to_vec())
            }
        };
        Ok(Some(match b.storage {
            Storage::Array(array) => transfer(&mut self.obj_mut(array)?.bytes)?,
            Storage::File(file) => {
                let mut f = file.borrow_mut();
                let data = transfer(&mut f.bytes)?;
                if write.is_some() && !b.readonly {
                    f.modified = files::timestamp()?;
                }
                data
            }
        }))
    }
    pub(super) fn byte_order(&mut self, little: bool) -> Result<u32> {
        Ok(self.static_field(&Member::new(
            ORDER,
            if little {
                "LITTLE_ENDIAN"
            } else {
                "BIG_ENDIAN"
            },
            ORDER,
        ))? as u32)
    }
    pub(super) fn mapped_buffer(
        &mut self,
        file: Content,
        base: usize,
        len: usize,
        readonly: bool,
    ) -> Result<u32> {
        self.new_buffer(Buffer {
            storage: Storage::File(file),
            direct: true,
            base,
            capacity: len,
            position: 0,
            limit: len,
            mark: None,
            readonly,
            little: false,
        })
    }
    fn with_remaining<T>(
        &self,
        b: &Buffer,
        use_bytes: impl FnOnce(&[u8]) -> Result<T>,
    ) -> Result<T> {
        let range = b.base + b.position..b.base + b.limit;
        match &b.storage {
            Storage::Array(a) => {
                use_bytes(self.obj(*a)?.bytes.get(range).context("無效的緩衝區範圍")?)
            }
            Storage::File(f) => use_bytes(f.borrow().bytes.get(range).context("映射檔案已截短")?),
        }
    }
    pub(super) fn cronet_read_buffer(
        &mut self,
        id: u32,
        stream: u32,
        offset: usize,
    ) -> Result<usize> {
        let Some(buf) = self.buffers.get_mut(&id) else {
            return self.exception("Ljava/lang/IllegalArgumentException;", "缺少傳輸緩衝區");
        };
        if !buf.direct || buf.readonly || buf.limit == buf.position {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "需要可寫入的直接緩衝區",
            );
        }
        let Storage::Array(array) = buf.storage else {
            bail!("需要陣列支援的直接緩衝區");
        };
        let src = self.objects[stream as usize]
            .bytes
            .get(offset..)
            .context("傳輸位置已超出回應")?;
        let n = (buf.limit - buf.position).min(src.len()).min(65536);
        let data = src[..n].to_vec();
        let start = buf.base + buf.position;
        buf.position += n;
        self.obj_mut(array)?
            .bytes
            .get_mut(start..start + n)
            .context("緩衝區過小")?
            .copy_from_slice(&data);
        Ok(n)
    }
    pub(super) fn pcm_bytes(
        &mut self,
        id: u32,
        requested: usize,
        limit: usize,
        stride: usize,
    ) -> Result<Option<Vec<u8>>> {
        let Some(buf) = self.buffers.get(&id) else {
            return Ok(None);
        };
        if requested > buf.limit - buf.position {
            return Ok(None);
        }
        let count = requested.min(limit) / stride * stride;
        let bytes = self.with_remaining(buf, |data| Ok(data[..count].to_vec()))?;
        self.buffers.get_mut(&id).unwrap().position += count;
        Ok(Some(bytes))
    }
    pub(super) fn codec_bytes(&self, id: u32, range: Option<(u32, u32)>) -> Result<Vec<u8>> {
        let mut buf = self.buffers.get(&id).context("缺少媒體緩衝區")?.clone();
        if let Some((start, len)) = range {
            buf.position = start as usize;
            buf.limit = buf
                .position
                .checked_add(len as usize)
                .context("媒體封包過大")?;
            ensure!(buf.limit <= buf.capacity, "封包超過媒體緩衝區");
        }
        self.with_remaining(&buf, |src| {
            ensure!(src.len() <= 4194304, "媒體封包過大");
            Ok(src.to_vec())
        })
    }
    pub(super) fn codec_buffer(&mut self, id: u32, output: Option<&[u8]>) -> Result<()> {
        let buf = self.buffers.get_mut(&id).context("缺少媒體緩衝區")?;
        let Storage::Array(array) = buf.storage else {
            bail!("媒體緩衝區類型不符");
        };
        ensure!(buf.base == 0 && buf.direct, "解碼需要直接緩衝區");
        buf.position = 0;
        buf.mark = None;
        buf.limit = output.map_or(buf.capacity, <[u8]>::len);
        ensure!(buf.limit <= buf.capacity, "解碼輸出過大");
        buf.readonly = output.is_some();
        buf.little = true;
        if let Some(bytes) = output {
            self.obj_mut(array)?.bytes[..bytes.len()].copy_from_slice(bytes);
        }
        Ok(())
    }
    pub(super) fn consume_bytes(&mut self, id: u32, limit: usize) -> Result<Vec<u8>> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少緩衝區");
        }
        let buffer = self.buffers.get(&id).context("需要位元組緩衝區")?;
        let data = self.with_remaining(buffer, |remaining| {
            ensure!(remaining.len() <= limit, "緩衝區資料超限");
            Ok(remaining.to_vec())
        })?;
        let buffer = self.buffers.get_mut(&id).unwrap();
        buffer.position = buffer.limit;
        Ok(data)
    }
    fn new_buffer(&mut self, b: Buffer) -> Result<u32> {
        self.charge(size_of::<Buffer>() + 16)?;
        let id = self.named(
            if matches!(b.storage, Storage::File(_)) {
                MAPPED
            } else {
                TYPE
            },
            "",
        )?;
        self.buffers.insert(id, b);
        Ok(id)
    }
    pub(super) fn byte_buffer(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        if matches!(name, "wrap" | "allocate" | "allocateDirect") {
            let array = match (name, m.sig.as_str(), args) {
                ("allocate" | "allocateDirect", "(I)Ljava/nio/ByteBuffer;", [size]) => {
                    if (*size as i32) < 0 {
                        return self.exception("Ljava/lang/IllegalArgumentException;", "負容量");
                    }
                    self.array("[B", *size as usize)?
                }
                ("wrap", "([B)Ljava/nio/ByteBuffer;", [array])
                | ("wrap", "([BII)Ljava/nio/ByteBuffer;", [array, _, _]) => *array,
                _ => bail!("不支援此緩衝區建構方式"),
            };
            if array == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少位元組陣列");
            }
            let obj = self.obj(array)?;
            ensure!(obj.ty == "[B", "需要位元組陣列");
            let capacity = obj.bytes.len();
            let (position, limit) = if let [_, start, len] = args {
                let end = (*start as usize).saturating_add(*len as usize);
                if end > capacity {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "緩衝區範圍越界");
                }
                (*start as usize, end)
            } else {
                (0, capacity)
            };
            return self
                .new_buffer(Buffer {
                    // 直接緩衝區由同一段固定長度的連續位元組承載，複本不複製資料。
                    // DEX 只能使用工作階段物件，不暴露主機位址。
                    storage: Storage::Array(array),
                    direct: name == "allocateDirect",
                    base: 0,
                    capacity,
                    position,
                    limit,
                    mark: None,
                    readonly: false,
                    little: false,
                })
                .map(u64::from);
        }
        let (&id, params) = args.split_first().context("缺少緩衝區")?;
        let mut b = self.buffers.get(&id).context("未知的位元組緩衝區")?.clone();
        let mapped = matches!(b.storage, Storage::File(_));
        let remaining = b.limit - b.position;
        let result = match (name, params) {
            // Java 只比較 position 到 limit，與容量、位元組順序和儲存形式無關。
            ("equals" | "compareTo", [other]) => {
                let Some(rhs) = self.buffers.get(other) else {
                    if name == "equals" {
                        return Ok(0);
                    }
                    let ty = if *other == 0 {
                        "Ljava/lang/NullPointerException;"
                    } else {
                        "Ljava/lang/ClassCastException;"
                    };
                    return self.exception(ty, "需要位元組緩衝區");
                };
                self.with_remaining(&b, |a| {
                    self.with_remaining(rhs, |z| {
                        if name == "equals" {
                            return Ok(u32::from(a == z));
                        }
                        for (&x, &y) in a.iter().zip(z) {
                            if x != y {
                                return Ok((x as i8 as i32 - y as i8 as i32) as u32);
                            }
                        }
                        Ok((a.len() as i32 - z.len() as i32) as u32)
                    })
                })?
            }
            ("hashCode", []) => self.with_remaining(&b, |data| {
                Ok(data.iter().rev().fold(1u32, |hash, &v| {
                    hash.wrapping_mul(31).wrapping_add(v as i8 as u32)
                }))
            })?,
            ("order", []) => self.byte_order(b.little)?,
            ("order", [order]) => {
                b.little = *order != self.byte_order(false)?;
                id
            }
            ("isDirect", []) => b.direct.into(),
            ("force" | "load", []) if mapped => id,
            ("isLoaded", []) if mapped => 1,
            ("isReadOnly", []) => b.readonly as u32,
            ("hasArray", []) => (!mapped && !b.readonly) as u32,
            ("array" | "arrayOffset", []) if mapped => {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "映射緩衝區沒有陣列",
                );
            }
            ("array" | "arrayOffset", []) if b.readonly => {
                return self.exception("Ljava/nio/ReadOnlyBufferException;", "唯讀緩衝區");
            }
            ("array", []) => match b.storage {
                Storage::Array(array) => array,
                _ => bail!("缺少陣列"),
            },
            ("arrayOffset", []) => b.base as u32,
            ("capacity", []) => b.capacity as u32,
            ("position", []) => b.position as u32,
            ("limit", []) => b.limit as u32,
            ("remaining", []) => remaining as u32,
            ("hasRemaining", []) => (remaining != 0) as u32,
            ("slice", []) => {
                return self
                    .new_buffer(Buffer {
                        base: b.base + b.position,
                        capacity: remaining,
                        position: 0,
                        limit: remaining,
                        mark: None,
                        little: false,
                        ..b
                    })
                    .map(u64::from);
            }
            ("duplicate", []) => {
                return self
                    .new_buffer(Buffer { little: false, ..b })
                    .map(u64::from);
            }
            ("asReadOnlyBuffer", []) => {
                return self
                    .new_buffer(Buffer {
                        readonly: true,
                        little: false,
                        ..b
                    })
                    .map(u64::from);
            }
            ("position" | "limit", [n]) => {
                let n = *n as usize;
                if name == "position" && n > b.limit || n > b.capacity {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "緩衝區位置越界");
                }
                if name == "limit" {
                    b.limit = n;
                    b.position = b.position.min(n);
                } else {
                    b.position = n;
                }
                b.mark = b.mark.filter(|&mark| mark <= b.position);
                id
            }
            ("mark", []) => {
                b.mark = Some(b.position);
                id
            }
            ("reset", []) => {
                let Some(mark) = b.mark else {
                    return self.exception("Ljava/nio/InvalidMarkException;", "尚未設定標記");
                };
                b.position = mark;
                id
            }
            ("flip" | "rewind" | "clear", []) => {
                if name == "flip" {
                    b.limit = b.position;
                } else if name == "clear" {
                    b.limit = b.capacity;
                }
                b.position = 0;
                b.mark = None;
                id
            }
            ("put" | "compact", _) if b.readonly => {
                return self.exception("Ljava/nio/ReadOnlyBufferException;", "唯讀緩衝區");
            }
            ("compact", []) if m.sig == "()Ljava/nio/ByteBuffer;" => {
                let from = b.base + b.position;
                match &b.storage {
                    Storage::Array(a) => self
                        .obj_mut(*a)?
                        .bytes
                        .copy_within(from..from + remaining, b.base),
                    Storage::File(data) => {
                        let mut file = data.borrow_mut();
                        ensure!(from + remaining <= file.bytes.len(), "映射檔案已截短");
                        file.bytes.copy_within(from..from + remaining, b.base);
                        if remaining != 0 {
                            file.modified = files::timestamp()?;
                        }
                    }
                }
                b.position = remaining;
                b.limit = b.capacity;
                b.mark = None;
                id
            }
            ("put", [source]) if m.sig == "(Ljava/nio/ByteBuffer;)Ljava/nio/ByteBuffer;" => {
                if *source == id {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "來源和目的不能為同一緩衝區",
                    );
                }
                if *source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少來源緩衝區");
                }
                let src = self.buffers.get(source).context("無效的來源緩衝區")?;
                let len = src.limit - src.position;
                if len > remaining {
                    return self
                        .exception("Ljava/nio/BufferOverflowException;", "目的緩衝區空間不足");
                }
                let start = src.base + src.position;
                let dest = b.base + b.position;
                // 允許切片共用同一儲存區，使用快照處理重疊與檔案映射。
                let range = start..start + len;
                let bytes = match &src.storage {
                    Storage::Array(a) => self.obj(*a)?.bytes[range].to_vec(),
                    Storage::File(data) => data
                        .borrow()
                        .bytes
                        .get(range)
                        .context("來源映射已截短")?
                        .to_vec(),
                };
                match &b.storage {
                    Storage::Array(a) => {
                        self.obj_mut(*a)?.bytes[dest..dest + len].copy_from_slice(&bytes)
                    }
                    Storage::File(data) => {
                        let mut file = data.borrow_mut();
                        file.bytes
                            .get_mut(dest..dest + len)
                            .context("目的映射已截短")?
                            .copy_from_slice(&bytes);
                        if len > 0 {
                            file.modified = files::timestamp()?;
                        }
                    }
                }
                self.buffers.get_mut(source).unwrap().position += len;
                b.position += len;
                id
            }
            ("get" | "put", [array, rest @ ..])
                if matches!(
                    (m.sig.as_str(), rest),
                    ("([B)Ljava/nio/ByteBuffer;", []) | ("([BII)Ljava/nio/ByteBuffer;", [_, _])
                ) =>
            {
                if *array == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少位元組陣列");
                }
                let obj = self.obj(*array)?;
                ensure!(obj.ty == "[B", "需要位元組陣列");
                let (offset, len) = match rest {
                    [off, len] => (*off as usize, *len as usize),
                    _ => (0, obj.bytes.len()),
                };
                if offset.saturating_add(len) > obj.bytes.len() {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "陣列範圍越界");
                }
                let put = name == "put";
                if len > remaining {
                    return self.exception(
                        if put {
                            "Ljava/nio/BufferOverflowException;"
                        } else {
                            "Ljava/nio/BufferUnderflowException;"
                        },
                        "緩衝區剩餘空間不足",
                    );
                }
                let at = b.base + b.position;
                let transfer = |storage: &mut [u8], bytes: &mut [u8]| -> Result<()> {
                    let part = storage.get_mut(at..at + len).context("儲存區已截短")?;
                    let external = &mut bytes[offset..offset + len];
                    if put {
                        part.copy_from_slice(external);
                    } else {
                        external.copy_from_slice(part);
                    }
                    Ok(())
                };
                match &b.storage {
                    Storage::Array(a) if a == array => {
                        let (src, dst) = if put { (offset, at) } else { (at, offset) };
                        self.obj_mut(*array)?.bytes.copy_within(src..src + len, dst);
                    }
                    Storage::Array(a) => {
                        let [storage, external] = self
                            .objects
                            .get_disjoint_mut([*a as usize, *array as usize])
                            .context("緩衝區陣列無效")?;
                        transfer(&mut storage.bytes, &mut external.bytes)?;
                    }
                    Storage::File(data) => {
                        let mut content = data.borrow_mut();
                        transfer(&mut content.bytes, &mut self.obj_mut(*array)?.bytes)?;
                        if put && len > 0 {
                            content.modified = files::timestamp()?;
                        }
                    }
                }
                b.position += len;
                id
            }
            _ if name.starts_with("get") || name.starts_with("put") => {
                let put = name.starts_with("put");
                let (width, ty) = match &name[3..] {
                    "" => (1, "B"),
                    "Short" => (2, "S"),
                    "Char" => (2, "C"),
                    "Int" => (4, "I"),
                    "Float" => (4, "F"),
                    "Long" => (8, "J"),
                    "Double" => (8, "D"),
                    _ => bail!("尚未支援此緩衝區資料格式"),
                };
                let relative = if put {
                    format!("({ty}){TYPE}")
                } else {
                    format!("(){ty}")
                };
                let indexed = if put {
                    format!("(I{ty}){TYPE}")
                } else {
                    format!("(I){ty}")
                };
                ensure!(m.sig == relative || m.sig == indexed, "緩衝區原型不符");
                if b.readonly && put {
                    return self.exception("Ljava/nio/ReadOnlyBufferException;", "唯讀緩衝區");
                }
                let absolute = m.sig == indexed;
                let index = if absolute {
                    *params.first().context("缺少索引")? as usize
                } else {
                    b.position
                };
                if index.saturating_add(width) > b.limit {
                    return self.exception(
                        if absolute {
                            "Ljava/lang/IndexOutOfBoundsException;"
                        } else if put {
                            "Ljava/nio/BufferOverflowException;"
                        } else {
                            "Ljava/nio/BufferUnderflowException;"
                        },
                        "緩衝區範圍越界",
                    );
                }
                let at = b.base + index;
                let mut bytes = [0u8; 8];
                if put {
                    let first = usize::from(absolute);
                    let bits = if width == 8 {
                        api::pair(params, first)?
                    } else {
                        u64::from(*params.get(first).context("缺少寫入值")?)
                    };
                    bytes = bits.to_le_bytes();
                    if !b.little {
                        bytes[..width].reverse();
                    }
                }
                match &b.storage {
                    Storage::Array(a) => {
                        let dst = self
                            .obj_mut(*a)?
                            .bytes
                            .get_mut(at..at + width)
                            .context("陣列範圍錯誤")?;
                        if put {
                            dst.copy_from_slice(&bytes[..width]);
                        } else {
                            bytes[..width].copy_from_slice(dst);
                        }
                    }
                    Storage::File(data) => {
                        let mut content = data.borrow_mut();
                        let dst = content
                            .bytes
                            .get_mut(at..at + width)
                            .context("映射檔案已截短")?;
                        if put {
                            dst.copy_from_slice(&bytes[..width]);
                            content.modified = files::timestamp()?;
                        } else {
                            bytes[..width].copy_from_slice(dst);
                        }
                    }
                }
                if !absolute {
                    b.position += width;
                }
                if !put {
                    if !b.little {
                        bytes[..width].reverse();
                    }
                    let bits = u64::from_le_bytes(bytes);
                    self.buffers.insert(id, b);
                    return Ok(match ty {
                        "B" => u64::from(bits as i8 as u32),
                        "S" => u64::from(bits as i16 as u32),
                        _ => bits,
                    });
                }
                id
            }
            _ => bail!("尚未支援此位元組緩衝區操作"),
        };
        self.buffers.insert(id, b);
        Ok(result.into())
    }
}
pub(super) const READER: &str = "Ljava/nio/channels/ReadableByteChannel;";
pub(super) const WRITER: &str = "Ljava/nio/channels/WritableByteChannel;";
pub(super) const CHANNELS: &str = "Ljava/nio/channels/Channels;";
impl App {
    pub(super) fn stream_channel(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少通道參數")?;
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少串流或通道");
        }
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        if m.owner == CHANNELS && op == "newChannel" {
            let ty = match sig {
                "(Ljava/io/InputStream;)Ljava/nio/channels/ReadableByteChannel;" => READER,
                "(Ljava/io/OutputStream;)Ljava/nio/channels/WritableByteChannel;" => WRITER,
                _ => bail!("未知的串流通道"),
            };
            let channel = self.named(ty, "")?;
            self.obj_mut(channel)?.listener = id;
            return Ok(channel);
        }
        let obj = self.obj(id)?;
        let stream = obj.listener;
        let output = obj.ty == WRITER;
        ensure!(matches!(obj.ty.as_str(), WRITER | READER), "需要串流通道");
        if op == "isOpen" {
            return Ok((stream != 0).into());
        }
        if op == "close" {
            if stream != 0 {
                self.obj_mut(id)?.listener = 0;
                self.invoke(
                    &Member::new(
                        if output {
                            streams::OUT
                        } else {
                            "Ljava/io/InputStream;"
                        },
                        "close",
                        "()V",
                    ),
                    &[stream],
                    0x6e,
                )?;
            }
            return Ok(0);
        }
        if stream == 0 {
            return self.exception(
                "Ljava/nio/channels/ClosedChannelException;",
                "串流通道已關閉",
            );
        }
        ensure!(
            op == if output { "write" } else { "read" } && sig == "(Ljava/nio/ByteBuffer;)I",
            "尚未支援此通道操作"
        );
        let buf = *tail.first().context("缺少通道緩衝區")?;
        if buf == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少緩衝區");
        }
        let b = self.buffers.get(&buf).context("無效的通道緩衝區")?.clone();
        let n = (b.limit - b.position).min(64 * 1024);
        if n == 0 {
            return Ok(0);
        }
        if !output && b.readonly {
            return self.exception("Ljava/nio/ReadOnlyBufferException;", "唯讀緩衝區");
        }
        let bytes = self.array("[B", n)?;
        if output {
            let first = b.base + b.position;
            let slice = first..first + n;
            match b.storage {
                Storage::Array(a) => {
                    let [src, dst] = self
                        .objects
                        .get_disjoint_mut([a as usize, bytes as usize])
                        .map_err(|_| anyhow::anyhow!("通道陣列別名"))?;
                    dst.bytes
                        .copy_from_slice(src.bytes.get(slice).context("無效的緩衝區範圍")?)
                }
                Storage::File(ref data) => self
                    .obj_mut(bytes)?
                    .bytes
                    .copy_from_slice(data.borrow().bytes.get(slice).context("映射檔案已截短")?),
            }
            self.invoke(
                &Member::new(streams::OUT, "write", "([BII)V"),
                &[stream, bytes, 0, n as u32],
                0x6e,
            )?;
            let state = self.buffers.get_mut(&buf).context("已釋放的來源緩衝區")?;
            ensure!(
                state.position == b.position && state.limit == b.limit,
                "寫入時緩衝區被修改"
            );
            state.position += n;
            Ok(n as u32)
        } else {
            let count = self.invoke(
                &Member::new("Ljava/io/InputStream;", "read", "([BII)I"),
                &[stream, bytes, 0, n as u32],
                0x6e,
            )? as u32;
            if count == u32::MAX || count == 0 {
                return Ok(count);
            }
            ensure!(count <= n as u32, "輸入串流回報長度過大");
            self.byte_buffer(
                &Member::new(TYPE, "put", "([BII)Ljava/nio/ByteBuffer;"),
                &[buf, bytes, 0, count],
            )?;
            Ok(count)
        }
    }
}
