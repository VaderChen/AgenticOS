//! Java 壓縮串流只透過 APK 指定的 InputStream 或 OutputStream 交換資料。
use super::*;
use flate2::{
    Compression,
    write::{GzEncoder, ZlibEncoder},
};
use std::io::Write;

pub(super) const GZ: &str = "Ljava/util/zip/GZIPOutputStream;";
pub(super) const OUT: &str = "Ljava/util/zip/DeflaterOutputStream;";
const IO: &str = "Ljava/io/IOException;";
pub(super) enum Writer {
    Gzip(GzEncoder<Vec<u8>>),
    Zlib(ZlibEncoder<Vec<u8>>),
}
impl Writer {
    fn encode(&mut self, input: &[u8], flush: bool) -> Result<Vec<u8>> {
        match self {
            Self::Gzip(enc) => {
                enc.write_all(input)?;
                if flush {
                    enc.flush()?;
                }
                Ok(std::mem::take(enc.get_mut()))
            }
            Self::Zlib(enc) => {
                enc.write_all(input)?;
                if flush {
                    enc.flush()?;
                }
                Ok(std::mem::take(enc.get_mut()))
            }
        }
    }
    fn finish(self) -> Result<Vec<u8>> {
        Ok(match self {
            Self::Gzip(enc) => enc.finish()?,
            Self::Zlib(enc) => enc.finish()?,
        })
    }
}

impl App {
    fn send_compressed(&mut self, dest: u32, output: Vec<u8>) -> Result<()> {
        let write = Member::new(streams::OUT, "write", "([BII)V");
        for part in output.chunks(65536) {
            let array = self.array("[B", part.len())?;
            self.obj_mut(array)?.bytes.copy_from_slice(part);
            self.invoke(&write, &[dest, array, 0, part.len() as u32], 0x6e)?;
        }
        Ok(())
    }
    pub(super) fn zip_output(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少壓縮串流")?;
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        ensure!(self.platform_depth < 32, "壓縮輸出巢狀過深");
        if op == "<init>" {
            let (out, size, sync) = match (sig, tail) {
                ("(Ljava/io/OutputStream;)V", [o]) => (*o, 512, 0),
                ("(Ljava/io/OutputStream;Z)V", [o, b]) => (*o, 512, *b),
                ("(Ljava/io/OutputStream;I)V", [o, n]) => (*o, *n, 0),
                ("(Ljava/io/OutputStream;IZ)V", [o, n, b]) => (*o, *n, *b),
                _ => bail!("尚未支援此壓縮輸出建構子"),
            };
            if out == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少壓縮輸出目標");
            }
            if size as i32 <= 0 {
                return self.exception("Ljava/lang/IllegalArgumentException;", "緩衝區大小無效");
            }
            ensure!(
                self.encoders.len() < 32 && !self.encoders.contains_key(&id),
                "同時開啟的壓縮串流過多"
            );
            self.charge(256 * 1024)?;
            self.put_instance_field(
                id,
                &Member::new(streams::FILTER_OUT, "out", streams::OUT),
                u64::from(out),
            )?;
            let writer = if m.owner == GZ {
                Writer::Gzip(GzEncoder::new(Vec::new(), Compression::default()))
            } else {
                Writer::Zlib(ZlibEncoder::new(Vec::new(), Compression::default()))
            };
            self.encoders.insert(id, writer);
            let obj = self.obj_mut(id)?;
            obj.listener = out;
            obj.scalar = u64::from(sync);
            if m.owner == GZ {
                let header = self.encoders.get_mut(&id).unwrap().encode(&[], false)?;
                self.send_compressed(out, header)?;
            }
            return Ok(0);
        }
        let stream = self.obj(id)?;
        let out = stream.listener;
        let sync = stream.scalar != 0;
        if stream.id != 0 {
            if matches!(op, "close" | "finish") {
                return Ok(0);
            }
            return self.exception(IO, "壓縮輸出已關閉");
        }
        match (op, sig, tail) {
            ("finish" | "close", "()V", []) => {
                if op == "close" {
                    self.obj_mut(id)?.id = 1;
                }
                let result = if let Some(writer) = self.encoders.remove(&id) {
                    writer
                        .finish()
                        .and_then(|bytes| self.send_compressed(out, bytes))
                } else {
                    Ok(())
                };
                if op == "close" {
                    let close =
                        self.invoke(&Member::new(streams::OUT, "close", "()V"), &[out], 0x6e);
                    return result.and(close);
                }
                result?;
            }
            ("flush", "()V", []) => {
                if sync && let Some(writer) = self.encoders.get_mut(&id) {
                    let data = writer.encode(&[], true)?;
                    self.send_compressed(out, data)?;
                }
                return self.invoke(&Member::new(streams::OUT, "flush", "()V"), &[out], 0x6e);
            }
            ("write", "(I)V", [_]) | ("write", "([B)V", [_]) | ("write", "([BII)V", [_, _, _]) => {
                if !self.encoders.contains_key(&id) {
                    return self.exception(IO, "壓縮輸出已完成");
                }
                let single = [tail[0] as u8];
                let data = if sig == "(I)V" {
                    single.as_slice()
                } else {
                    if tail[0] == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "未提供輸入資料");
                    }
                    let bytes = &self.obj(tail[0])?.bytes;
                    let (off, n) = if tail.len() == 1 {
                        (0, bytes.len())
                    } else {
                        (tail[1] as usize, tail[2] as usize)
                    };
                    let Some(chunk) = bytes.get(off..off.saturating_add(n)) else {
                        return self.exception(
                            "Ljava/lang/IndexOutOfBoundsException;",
                            "壓縮資料範圍錯誤",
                        );
                    };
                    chunk
                };
                let chunk = data.to_vec();
                let bytes = self.encoders.get_mut(&id).unwrap().encode(&chunk, false)?;
                self.send_compressed(out, bytes)?;
            }
            _ => bail!("尚未支援的壓縮輸出操作"),
        }
        Ok(0)
    }
}
const INPUT: &str = "Ljava/io/InputStream;";
pub(super) const GZ_IN: &str = "Ljava/util/zip/GZIPInputStream;";
pub(super) const IN: &str = "Ljava/util/zip/InflaterInputStream;";
const LIMIT: usize = 4 * 1024 * 1024;
pub(super) const ZIP_IN: &str = "Ljava/util/zip/ZipInputStream;";
pub(super) struct Entries {
    zip: zip::ZipArchive<std::io::Cursor<Vec<u8>>>,
    next: usize,
    decoded: usize,
}

impl App {
    fn compressed_bytes(&mut self, id: u32, source: u32) -> Result<Vec<u8>> {
        let read = Member::new(INPUT, "read", "([BII)I");
        let buffer = self.array("[B", 16384)?;
        let mut input = Vec::new();
        self.obj_mut(id)?.id = 3;
        loop {
            self.tick()?;
            let n = self.invoke(&read, &[source, buffer, 0, 16384], 0x6e)? as i32;
            if n == -1 {
                break;
            }
            if !(1..=16384).contains(&n) {
                return self.exception(IO, "壓縮來源長度無效");
            }
            ensure!(input.len() + n as usize <= LIMIT, "壓縮串流超限");
            input.extend_from_slice(&self.obj(buffer)?.bytes[..n as usize]);
        }
        Ok(input)
    }
    // 僅在記憶體讀取 ZIP，項目名稱作為字串回傳，絕不對應到主機路徑。
    fn next_zip_entry(&mut self, id: u32, source: u32) -> Result<u64> {
        use std::io::Read;
        const ERROR: &str = "Ljava/util/zip/ZipException;";
        if !self.zip_readers.contains_key(&id) {
            let input = self.compressed_bytes(id, source)?;
            self.charge(input.len())?;
            let Ok(zip) = zip::ZipArchive::new(std::io::Cursor::new(input)) else {
                return self.exception(ERROR, "無效的 ZIP 串流");
            };
            ensure!(
                zip.len() <= 4096 && self.zip_readers.len() < 128,
                "ZIP 索引或串流數量超限"
            );
            self.charge(zip.len() * 512)?;
            self.zip_readers.insert(
                id,
                Entries {
                    zip,
                    next: 0,
                    decoded: 0,
                },
            );
        }
        let state = self.obj_mut(id)?;
        state.id = 1;
        state.scalar = 0;
        state.bytes = vec![];
        let reader = self.zip_readers.get_mut(&id).context("缺少 ZIP 目錄")?;
        if reader.next >= reader.zip.len() {
            return Ok(0);
        }
        let index = reader.next;
        reader.next += 1;
        let mut bytes = vec![];
        let entry = (|| -> Result<_> {
            let file = reader.zip.by_index(index)?;
            let name = file.name().to_owned();
            let size = file.size();
            ensure!(
                size <= LIMIT as u64 && size + reader.decoded as u64 <= (LIMIT * 4) as u64,
                "ZIP 解壓資料超限"
            );
            file.take(size + 1).read_to_end(&mut bytes)?;
            ensure!(size == bytes.len() as u64, "ZIP 項目長度不符");
            Ok((name, size))
        })();
        let Ok((name, size)) = entry else {
            return self.exception(ERROR, "無法讀取 ZIP 項目");
        };
        reader.decoded += bytes.len();
        self.charge(bytes.len())?;
        self.obj_mut(id)?.bytes = bytes;
        let entry = self.named("Ljava/util/zip/ZipEntry;", &name)?;
        self.obj_mut(entry)?.scalar = size;
        Ok(entry.into())
    }
    // 只把有界串流的解壓結果交給 APK。讀到尾端時 flate2 會核對壓縮格式的檢查碼。
    fn read_compressed(&mut self, id: u32, source: u32, gzip: bool) -> Result<()> {
        use std::io::Read;
        let input = self.compressed_bytes(id, source)?;
        let mut bytes = Vec::new();
        let result = if gzip {
            flate2::read::MultiGzDecoder::new(input.as_slice())
                .take(LIMIT as u64 + 1)
                .read_to_end(&mut bytes)
        } else {
            flate2::read::ZlibDecoder::new(input.as_slice())
                .take(LIMIT as u64 + 1)
                .read_to_end(&mut bytes)
        };
        if result.is_err() {
            return self.exception("Ljava/util/zip/ZipException;", "無效或損毀的壓縮串流");
        }
        ensure!(bytes.len() <= LIMIT, "解壓串流超限");
        self.charge(bytes.len())?;
        let obj = self.obj_mut(id)?;
        obj.id = 1;
        obj.bytes = bytes;
        Ok(())
    }
    pub(super) fn zip_input(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少壓縮輸入串流")?;
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        ensure!(self.platform_depth < 32, "壓縮輸入巢狀過深");
        if op == "<init>" {
            let source = match (sig, tail) {
                ("(Ljava/io/InputStream;)V", [source]) => *source,
                ("(Ljava/io/InputStream;I)V", [source, size]) if m.owner == GZ_IN => {
                    if *size as i32 <= 0 {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "無效的緩衝區大小");
                    }
                    *source
                }
                _ => bail!("尚未支援此壓縮輸入建構子"),
            };
            if source == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "未提供壓縮來源");
            }
            self.put_instance_field(
                id,
                &Member::new(streams::FILTER_IN, "in", INPUT),
                u64::from(source),
            )?;
            self.obj_mut(id)?.listener = source;
            return Ok(0);
        }
        let state = self.obj(id)?;
        let source = state.listener;
        let gzip = state.ty == GZ_IN || m.owner == GZ_IN;
        let zip = state.ty == ZIP_IN || m.owner == ZIP_IN;
        match (op, sig, tail) {
            ("close", "()V", []) => {
                if state.id == 2 {
                    return Ok(0);
                }
                self.zip_readers.remove(&id);
                self.obj_mut(id)?.id = 2;
                self.obj_mut(id)?.bytes = Vec::new();
                return self.invoke(&Member::new(INPUT, "close", "()V"), &[source], 0x6e);
            }
            ("markSupported", "()Z", []) | ("mark", "(I)V", [_]) => return Ok(0),
            ("reset", "()V", []) => return self.exception(IO, "不支援重設壓縮串流"),
            _ => (),
        }
        match state.id {
            0 | 1 if zip => match (op, sig, tail) {
                ("getNextEntry", "()Ljava/util/zip/ZipEntry;", []) => {
                    return self.next_zip_entry(id, source);
                }
                ("closeEntry", "()V", []) => {
                    let stream = self.obj_mut(id)?;
                    stream.scalar = 0;
                    stream.bytes.clear();
                    return Ok(0);
                }
                _ => (),
            },
            0 => self.read_compressed(id, source, gzip)?,
            1 => (),
            _ => return self.exception(IO, "壓縮輸入已關閉或失效"),
        }
        match (op, sig) {
            ("available", "()I") => Ok(u64::from(
                (self.obj(id)?.scalar as usize) < self.obj(id)?.bytes.len(),
            )),
            ("skip", "(J)J") => {
                let n = api::pair(tail, 0)?;
                if (n as i64) < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "略過數量不可為負");
                }
                let src = self.obj_mut(id)?;
                let count = n.min(src.bytes.len() as u64 - src.scalar);
                src.scalar += count;
                Ok(count)
            }
            ("read", _) => Ok(self.read_entry(op, sig, args)? as u64),
            _ => bail!("尚未支援此壓縮輸入操作"),
        }
    }
}

pub(super) fn handles_codec(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        "Ljava/util/zip/Inflater;" | "Ljava/util/zip/Deflater;"
    ) && matches!(
        m.name.as_str(),
        "<init>"
            | "end"
            | "finish"
            | "reset"
            | "setStrategy"
            | "setInput"
            | "inflate"
            | "deflate"
            | "finished"
            | "needsDictionary"
            | "needsInput"
            | "getRemaining"
            | "getBytesRead"
            | "getTotalIn"
            | "getTotalOut"
            | "getBytesWritten"
    )
}
enum Engine {
    Inflate(flate2::Decompress),
    Deflate(flate2::Compress),
}
impl Engine {
    fn counts(&self) -> (u64, u64) {
        match self {
            Self::Inflate(z) => (z.total_in(), z.total_out()),
            Self::Deflate(z) => (z.total_in(), z.total_out()),
        }
    }
}
// 分段處理時保留 Java 陣列參照。輸出只覆寫呼叫者指定的範圍。
pub(super) struct Codec {
    engine: Engine,
    finishing: bool,
    header: bool,
    input: u32,
    at: usize,
    end: usize,
    finished: bool,
    dictionary: bool,
}
impl App {
    pub(super) fn zlib_bytes(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少壓縮編解碼器")?;
        let op = m.name.as_str();
        match (op, m.sig.as_str(), tail) {
            ("<init>", _, _) => {
                let (header, engine) = if m.owner == "Ljava/util/zip/Deflater;" {
                    let (level, header) = match tail {
                        [] => (-1, true),
                        [l] => (*l as i32, true),
                        [l, nowrap] => (*l as i32, *nowrap == 0),
                        _ => bail!("無效的壓縮建構子"),
                    };
                    let level = match level {
                        -1 => Compression::default(),
                        0..=9 => Compression::new(level as u32),
                        _ => {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "壓縮等級超出範圍",
                            );
                        }
                    };
                    self.charge(384 * 1024)?;
                    (
                        header,
                        Engine::Deflate(flate2::Compress::new(level, header)),
                    )
                } else {
                    self.charge(65536)?;
                    let header = tail.first().copied().unwrap_or(0) == 0;
                    (header, Engine::Inflate(flate2::Decompress::new(header)))
                };
                ensure!(self.zlib.len() < 256, "壓縮編解碼器數量超限");
                self.zlib.insert(
                    id,
                    Codec {
                        engine,
                        finishing: false,
                        header,
                        input: 0,
                        at: 0,
                        end: 0,
                        finished: false,
                        dictionary: false,
                    },
                );
                return Ok(0);
            }
            ("end", "()V", []) => {
                self.zlib.remove(&id);
                return Ok(0);
            }
            _ => (),
        }
        let Some(z) = self.zlib.get_mut(&id) else {
            return self.exception("Ljava/lang/NullPointerException;", "壓縮編解碼器已關閉");
        };
        match (op, m.sig.as_str(), tail) {
            ("reset", "()V", []) => {
                match &mut z.engine {
                    Engine::Inflate(d) => d.reset(z.header),
                    Engine::Deflate(c) => c.reset(),
                }
                z.finishing = false;
                z.input = 0;
                z.at = 0;
                z.end = 0;
                z.finished = false;
                z.dictionary = false;
                return Ok(0);
            }
            ("finished", "()Z", []) => return Ok(u64::from(z.finished)),
            ("finish", "()V", []) => {
                z.finishing = true;
                return Ok(0);
            }
            ("setStrategy", "(I)V", [0]) => return Ok(0),
            ("deflate", "([B)I" | "([BII)I" | "([BIII)I", _) => (),
            ("needsInput", "()Z", []) => return Ok(u64::from(z.end == z.at)),
            ("needsDictionary", "()Z", []) => return Ok(u64::from(z.dictionary)),
            ("getRemaining", "()I", []) => return Ok((z.end - z.at) as u64),
            ("getBytesRead", "()J", []) | ("getTotalIn", "()I", []) => {
                return Ok(z.engine.counts().0);
            }
            ("getBytesWritten", "()J", []) | ("getTotalOut", "()I", []) => {
                return Ok(z.engine.counts().1);
            }
            ("setInput", "([B)V" | "([BII)V", _) | ("inflate", "([B)I" | "([BII)I", _) => (),
            _ => bail!("尚未支援此壓縮編解碼器操作"),
        }
        let (&array, range) = tail.split_first().context("缺少壓縮陣列")?;
        if array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "壓縮陣列為空");
        }
        let a = self.obj(array)?;
        ensure!(a.ty == "[B", "解壓必須使用位元組陣列");
        let (range, flush) = match range {
            [_, _, mode] if op == "deflate" => (&range[..2], *mode),
            _ => (range, 0),
        };
        let (off, size) = match range {
            [] => (0, a.bytes.len()),
            [i, n] => (*i as usize, *n as usize),
            _ => bail!("無效的壓縮範圍"),
        };
        if off > a.bytes.len() || size > a.bytes.len() - off {
            return self.exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "壓縮範圍越界");
        }
        ensure!(size <= LIMIT, "單次解壓區段超限");
        let z = self.zlib.get_mut(&id).context("壓縮編解碼器已關閉")?;
        if op == "setInput" {
            z.input = array;
            z.at = off;
            z.end = off + size;
            return Ok(0);
        }
        if z.finished || z.dictionary || size == 0 {
            return Ok(0);
        }

        let before = z.engine.counts();
        let input = self.objects[z.input as usize]
            .bytes
            .get(z.at..z.end)
            .context("壓縮輸入範圍失效")?;
        let mut buf = vec![0u8; size.min(65536)];
        match &mut z.engine {
            Engine::Deflate(c) => {
                use flate2::FlushCompress;
                let mode = match flush {
                    _ if z.finishing => FlushCompress::Finish,
                    0 => FlushCompress::None,
                    2 => FlushCompress::Sync,
                    3 => FlushCompress::Full,
                    _ => {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "無效的壓縮排出模式",
                        );
                    }
                };
                z.finished = c.compress(input, &mut buf, mode)? == flate2::Status::StreamEnd;
            }
            Engine::Inflate(d) => {
                match d.decompress(input, &mut buf, flate2::FlushDecompress::None) {
                    Ok(status) => z.finished = status == flate2::Status::StreamEnd,
                    Err(e) if e.needs_dictionary().is_some() => z.dictionary = true,
                    Err(_) => {
                        return self
                            .exception("Ljava/util/zip/DataFormatException;", "無效的壓縮資料");
                    }
                }
            }
        }
        let (read, written) = z.engine.counts();
        z.at += (read - before.0) as usize;
        let n = (written - before.1) as usize;
        ensure!(
            read <= LIMIT as u64 && written <= (LIMIT * 4) as u64,
            "壓縮串流超限"
        );
        self.obj_mut(array)?.bytes[off..off + n].copy_from_slice(&buf[..n]);
        Ok(n as u64)
    }
}

impl App {
    pub(super) fn update_crc32(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, params) = args.split_first().context("缺少 CRC32 物件")?;
        ensure!(
            self.obj(id)?.ty == "Ljava/util/zip/CRC32;",
            "不支援的串流校驗類型"
        );
        let mut crc = crc32fast::Hasher::new_with_initial(self.obj(id)?.scalar as u32);
        match (m.name.as_str(), m.sig.as_str(), params) {
            ("<init>" | "reset", "()V", []) => crc.reset(),
            ("getValue", "()J", []) => return Ok(self.obj(id)?.scalar),
            ("update", "(I)V", [v]) => crc.update(&[*v as u8]),
            ("update", "(Ljava/nio/ByteBuffer;)V", [buf]) => {
                crc.update(&self.consume_bytes(*buf, 16 * 1024 * 1024)?)
            }
            ("update", "([B)V", [data]) | ("update", "([BII)V", [data, _, _]) => {
                if *data == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少校驗資料");
                }
                let bytes = &self.obj(*data)?.bytes;
                let range = if params.len() == 3 {
                    let start = params[1] as usize;
                    start..start + params[2] as usize
                } else {
                    0..bytes.len()
                };
                let Some(source) = bytes.get(range) else {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "校驗資料範圍超限",
                    );
                };
                crc.update(source);
            }
            _ => bail!("未支援此 CRC32 操作"),
        }
        self.obj_mut(id)?.scalar = crc.finalize().into();
        Ok(0)
    }
}
