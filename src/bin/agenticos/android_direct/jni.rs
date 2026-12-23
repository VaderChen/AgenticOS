//! 單一套件只選一種原生 ABI。私有 socket 傳遞方法原型、物件編號與純量資料。
use super::*;
use std::{
    os::fd::OwnedFd,
    process::{Child, Stdio},
    time::Duration,
};

pub(super) const MAX_BUFFER: usize = wire::MAX_BYTES;
pub(super) const MEMORY: &str = "Llibcore/io/Memory;";

// 只有已授權且符合原型的基本型別陣列可以跨越助手邊界。長度以元素為單位。
fn array_size(obj: &Object, kind: u8) -> Result<usize> {
    ensure!(
        wire::primitive_array(&obj.ty) == Some(kind),
        "JNI 陣列型別不符"
    );
    let len = obj.array_len();
    ensure!(
        len <= if kind == b'B' { wire::MAX_BYTES } else { 65536 },
        "JNI 陣列長度超限"
    );
    let wide = matches!(kind, b'J' | b'D');
    ensure!(!wide || obj.high_words.len() == len, "JNI 寬陣列長度不一致");
    Ok(len
        * if kind == b'B' {
            1
        } else if wide {
            8
        } else {
            4
        })
}
fn send_array(io: &mut impl Write, obj: &Object, kind: u8) -> Result<()> {
    array_size(obj, kind)?;
    put(io, obj.array_len() as u32)?;
    if kind == b'B' {
        io.write_all(&obj.bytes)?;
    } else {
        write_words(io, &obj.items)?;
        if matches!(kind, b'J' | b'D') {
            write_words(io, &obj.high_words)?;
        }
    }
    Ok(())
}

fn library_id(scope: u32, name: &str) -> String {
    if scope == 0 {
        name.to_owned()
    } else {
        format!("@{scope}/{name}")
    }
}
fn signature_types(mut raw: &str, scope: u32, local: bool) -> Result<String> {
    if scope == 0 {
        ensure!(!raw.contains("L@"), "不允許指定內部載入器編號");
        return Ok(raw.to_owned());
    }
    let mut result = String::new();
    while let Some(at) = raw.find('L') {
        result.push_str(&raw[..at]);
        raw = &raw[at..];
        let end = raw.find(';').context("JNI 類別型別不完整")? + 1;
        let name = &raw[..end];
        if local {
            ensure!(!name.starts_with("L@"), "不允許指定內部載入器編號");
            result += &dex::qualified(name, scope);
        } else {
            ensure!(
                matches!(dex::scope(name), 0) || dex::scope(name) == scope,
                "JNI 型別跨載入器"
            );
            result += &dex::unqualified(name);
        }
        raw = &raw[end..];
    }
    result.push_str(raw);
    Ok(result)
}

// 同一配置經過多條路徑時保留原本較長的有效期。只有直接回傳可寫入。
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
enum Access {
    Returned,
    Linked,
    Callback(usize),
}
type Region = (u64, u64, u64);
pub struct Library {
    scope: u32,
    // 起點對應結尾、此次配置的編號及存取權。
    grants: std::collections::BTreeMap<u64, (u64, u64, Access)>,
    child: Rc<std::cell::RefCell<Child>>,
    level: usize,
    channel: UnixStream,
    stage: &'static str,
    root: String,
    pub registered: u32,
    asset_manager: u32,
    locals: std::collections::HashSet<u32>,
    // 只接受本次呼叫實際拋出的例外，助手僅持有這份清單的索引。
    raised: Vec<u32>,
    globals: HashMap<u32, u32>,
}
impl Drop for Library {
    fn drop(&mut self) {
        if let Some(c) = Rc::get_mut(&mut self.child) {
            let _ = c.get_mut().kill();
            let _ = c.get_mut().wait();
        }
    }
}
#[path = "../../../../linux/android/native/src/wire.rs"]
mod wire;
pub(super) use wire::OBJECT_LIMIT;
use wire::{Key, Signature, put, read_words, word, write_words};

impl Library {
    fn start(
        exe: &Path,
        data: &[u8],
        app: &mut App,
        abi: &str,
        root: String,
        scope: u32,
    ) -> Result<Self> {
        ensure!(
            cfg!(any(
                target_os = "linux",
                all(target_os = "macos", target_arch = "aarch64")
            )),
            "沒有同架構原生助手"
        );
        let (channel, peer) = UnixStream::pair()?;
        let timeout = Some(Duration::from_secs(3));
        channel.set_read_timeout(timeout)?;
        channel.set_write_timeout(timeout)?;
        let child = Command::new(exe)
            .arg("--library")
            .arg(&root)
            .arg(
                app.package.metadata["package"]
                    .as_str()
                    .context("缺少套件名稱")?,
            )
            .env_clear()
            .current_dir("/")
            .stdin(Stdio::from(OwnedFd::from(peer)))
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .with_context(|| format!("無法啟動原生助手 {}", exe.display()))?;
        let mut lib = Self {
            scope,
            grants: Default::default(),
            child: Rc::new(std::cell::RefCell::new(child)),
            level: 0,
            channel,
            root,
            stage: "ELF 載入",
            registered: 0,
            asset_manager: 0,
            locals: Default::default(),
            raised: Vec::new(),
            globals: Default::default(),
        };
        lib.channel.write_all(b"AOS2")?;
        put(&mut lib.channel, data.len() as u32)?;
        lib.channel.write_all(data)?;
        let mut transferred = data.len();
        for _ in 0..8 {
            match &lib.reply(app, None)? {
                b"JN14" => {
                    lib.registered = word(&mut lib.channel)?;
                    ensure!(lib.registered <= 4096, "JNI 註冊數量過多");
                    lib.stage = "執行原生方法";
                    return Ok(lib);
                }
                b"NEED" => {}
                _ => bail!("JNI 工作程序版本不符"),
            }
            let filename = wire::text(&mut lib.channel)?;
            ensure!(
                (4..=128).contains(&filename.len())
                    && filename.ends_with(".so")
                    && filename
                        .bytes()
                        .all(|c| c.is_ascii_alphanumeric() || b"_.+-".contains(&c)),
                "相依庫名稱不合法"
            );
            let bytes = app.library_bytes(abi, &filename, scope)?;
            transferred += bytes.len();
            ensure!(transferred <= 96 * 1024 * 1024, "JNI 相依庫合計過大");
            put(&mut lib.channel, bytes.len() as u32)?;
            lib.channel.write_all(&bytes)?;
        }
        bail!("相依庫數量超限")
    }
    fn try_callback(
        &mut self,
        app: &mut App,
        key: &Member,
        args: &[u32],
        kind: u8,
        loans: &[(u64, Region)],
    ) -> Result<Option<u64>> {
        match self.callback(app, key, args, kind, loans) {
            Ok(v) => Ok(Some(v)),
            Err(err) => {
                let Some(id) = exceptions::thrown_id(&err) else {
                    return Err(err.context(format!("JNI 回呼 {}.{}", key.owner, key.name)));
                };
                ensure!(self.raised.len() < 256, "JNI 回呼例外過多");
                self.channel.write_all(b"RAIS")?;
                put(&mut self.channel, self.raised.len() as u32)?;
                self.raised.push(id);
                put(&mut self.channel, 0)?;
                if kind != 0x70 {
                    put(&mut self.channel, 0)?;
                }
                Ok(None)
            }
        }
    }
    fn callback(
        &mut self,
        app: &mut App,
        key: &Member,
        args: &[u32],
        kind: u8,
        loans: &[(u64, Region)],
    ) -> Result<u64> {
        let name = self
            .root
            .strip_prefix("lib")
            .and_then(|s| s.strip_suffix(".so"))
            .context("JNI 根庫名稱不符")?
            .to_owned();
        let name = library_id(self.scope, &name);
        // 載入期間尚未加入搜尋順序。已註冊的同庫純量呼叫仍由助手直接處理。
        if !app.native_order.contains(&name) {
            return app.invoke(key, args, kind);
        }
        ensure!(
            self.level < 16 && !app.native.contains_key(&name),
            "無效的 JNI 巢狀呼叫"
        );
        let inner = Self {
            channel: self.channel.try_clone()?,
            child: self.child.clone(),
            stage: self.stage,
            root: self.root.clone(),
            scope: self.scope,
            registered: self.registered,
            level: self.level + 1,
            asset_manager: self.asset_manager,
            locals: Default::default(),
            raised: Vec::new(),
            globals: std::mem::take(&mut self.globals),
            grants: std::mem::take(&mut self.grants),
        };
        let mut inner = inner;
        for &(value, region) in loans {
            inner.record_grant(value, region, Access::Callback(inner.level))?;
        }
        app.native_active.remove(&name);
        app.native.insert(name.clone(), inner);
        let result = app.invoke(key, args, kind);
        let mut inner = app.native.remove(&name).context("巢狀 JNI 通道遺失")?;
        app.native_active.insert(name);
        self.globals = std::mem::take(&mut inner.globals);
        // 連同本層借用位置讀出的間接參照一起撤銷，例外路徑亦同。
        if !loans.is_empty() {
            let level = inner.level;
            inner
                .grants
                .retain(|_, (_, _, mode)| !matches!(mode,Access::Callback(n) if *n>=level));
        }
        self.grants = std::mem::take(&mut inner.grants);
        self.asset_manager = inner.asset_manager;
        result
    }
    fn reply(&mut self, app: &mut App, mut arrays: Option<&mut Vec<(u32, u8)>>) -> Result<[u8; 4]> {
        let io = &mut self.channel.try_clone()?;
        let mut transferred = 0usize;
        // 每層只追蹤新增的編號，外層參照與全域參照仍可使用。
        let mut frames = Vec::<Vec<u32>>::new();
        // 一列資源可包含多個欄位與陣列回呼。除了訊息數，各分支仍檢查事件額度與傳輸量。
        const MAX_MESSAGES: usize = 65_536;
        for _ in 0..MAX_MESSAGES {
            let mut tag = [0; 4];
            if let Err(err) = io.read_exact(&mut tag) {
                if matches!(
                    err.kind(),
                    std::io::ErrorKind::TimedOut | std::io::ErrorKind::WouldBlock
                ) {
                    bail!("{} {} 回應逾時", self.root, self.stage);
                }
                // socket 關閉與程序退出之間可能有短暫間隔。只給予有限等待，避免程序關閉後卡住。
                for _ in 0..12 {
                    if let Some(code) = self.child.borrow_mut().try_wait()? {
                        bail!("{} {}時原生助手退出（{code}）", self.root, self.stage);
                    }
                    std::thread::sleep(Duration::from_millis(2));
                }
                bail!("{} {}時原生助手通道中斷（{err}）", self.root, self.stage);
            }
            match &tag {
                b"OARR" => {
                    app.tick()?;
                    let class = wire::text(io)?;
                    let len = word(io)? as usize;
                    let value = word(io)?;
                    ensure!(
                        len <= 65536 && class.len() <= 512 && !class.is_empty() && arrays.is_some(),
                        "JNI 物件陣列長度或呼叫階段無效"
                    );
                    let item = if class.starts_with('[') {
                        class
                    } else {
                        format!("L{class};")
                    };
                    let base = item.trim_start_matches('[');
                    ensure!(
                        item.len() - base.len() < 255 && !base.starts_with("L@"),
                        "JNI 陣列類別無效"
                    );
                    let ty = dex::qualified(&item, self.scope);
                    let base = ty.trim_start_matches('[');
                    if let Some(name) = base.strip_prefix('L').and_then(|s| s.strip_suffix(';')) {
                        ensure!(
                            !name.is_empty()
                                && !name.contains(['[', ';', '.'])
                                && (super::types::lookup(base).is_some()
                                    || app.optional_class(base)
                                    || app.find_class(base)?.is_some()),
                            "JNI 陣列類別不存在"
                        );
                    } else {
                        ensure!(
                            base.len() == 1 && "ZBCSIJFD".contains(base) && ty.starts_with('['),
                            "JNI 陣列元素型別不符"
                        );
                    }
                    if value != 0 {
                        ensure!(
                            self.locals.contains(&value) || self.globals.contains_key(&value),
                            "JNI 物件陣列初值未授權"
                        );
                        if !app.is_type(value, &ty)? {
                            put(io, 0)?;
                            continue;
                        }
                    }
                    transferred += len * 4;
                    ensure!(transferred <= 16 * 1024 * 1024, "JNI 陣列傳輸超限");
                    let id = app.array(&format!("[{ty}"), len)?;
                    if value != 0 {
                        app.obj_mut(id)?.items.fill(value);
                    }
                    self.locals.insert(id);
                    if let Some(frame) = frames.last_mut() {
                        frame.push(id);
                    }
                    put(io, id)?;
                }
                b"ANEW" => {
                    app.tick()?;
                    let kind = u8::try_from(word(io)?)?;
                    let n = word(io)? as usize;
                    ensure!(wire::PRIMITIVES.contains(&kind), "不支援的 JNI 陣列型別");
                    let ty = format!("[{}", kind as char);
                    let arrays = arrays.as_deref_mut().context("載入中不能配置 JNI 陣列")?;
                    ensure!(
                        arrays.len() < wire::MAX_ARRAYS
                            && n <= if kind == b'B' { wire::MAX_BYTES } else { 65536 },
                        "JNI 建立陣列超限"
                    );
                    transferred += n * match kind {
                        b'B' => 1,
                        b'J' | b'D' => 8,
                        _ => 4,
                    };
                    ensure!(transferred <= 16 * 1024 * 1024, "JNI 陣列傳輸超限");
                    let id = app.array(&ty, n)?;
                    arrays.push((id, kind));
                    self.locals.insert(id);
                    if let Some(frame) = frames.last_mut() {
                        frame.push(id);
                    }
                    put(io, id)?;
                }
                b"ARWR" | b"ARRD" | b"BYWR" | b"BYRD" => {
                    app.tick()?;
                    let id = word(io)?;
                    let kind = arrays
                        .as_ref()
                        .and_then(|a| a.iter().find(|&&(obj, _)| obj == id))
                        .map(|&(_, k)| k)
                        .context("JNI 回呼陣列未授權")?;
                    let obj = app.obj_mut(id)?;
                    let len = obj.array_len();
                    let wide = matches!(kind, b'J' | b'D');
                    transferred += array_size(obj, kind)?;
                    ensure!(transferred <= 16 * 1024 * 1024, "JNI 回呼陣列傳輸超限");
                    ensure!(
                        (kind == b'B') == matches!(&tag, b"BYWR" | b"BYRD"),
                        "JNI 陣列封包型別不符"
                    );
                    if matches!(&tag, b"ARWR" | b"BYWR") {
                        ensure!(word(io)? as usize == len, "JNI 回呼陣列長度不符");
                        if kind == b'B' {
                            io.read_exact(&mut obj.bytes)?;
                        } else {
                            let items = read_words(io, len)?;
                            if wide {
                                obj.high_words = read_words(io, len)?;
                            }
                            obj.items = items;
                        }
                    } else {
                        send_array(io, obj, kind)?;
                    }
                }
                b"DBUF" => {
                    app.tick()?;
                    let len = word(io)? as usize;
                    ensure!(
                        len <= wire::MAX_BYTES && arrays.is_some(),
                        "JNI 直接緩衝區長度或呼叫階段無效"
                    );
                    transferred += len;
                    ensure!(transferred <= 64 * 1024 * 1024, "JNI 直接緩衝區傳輸超限");
                    let mut data = vec![0u8; len];
                    io.read_exact(&mut data)?;
                    let id = app.byte_buffer(
                        &Member::new(
                            byte_buffer::TYPE,
                            "allocateDirect",
                            "(I)Ljava/nio/ByteBuffer;",
                        ),
                        &[len as u32],
                    )? as u32;
                    app.jni_buffer(id, Some(&data))?
                        .context("無法建立直接緩衝區")?;
                    self.locals.insert(id);
                    if let Some(frame) = frames.last_mut() {
                        frame.push(id)
                    }
                    put(io, id)?;
                }
                b"EXOB" => {
                    app.tick()?;
                    let id = word(io)?;
                    ensure!(
                        id != 0
                            && (self.locals.contains(&id) || self.globals.contains_key(&id))
                            && app.is_type(id, "Ljava/lang/Throwable;")?,
                        "JNI 拋出的物件不是已授權的例外"
                    );
                    ensure!(self.raised.len() < 256, "JNI 回呼例外過多");
                    put(io, self.raised.len() as u32)?;
                    self.raised.push(id);
                }
                b"DBRD" | b"DBWR" => {
                    app.tick()?;
                    let id = word(io)?;
                    ensure!(
                        id != 0 && (self.locals.contains(&id) || self.globals.contains_key(&id)),
                        "未授權的 JNI 緩衝區"
                    );
                    if &tag == b"DBRD" {
                        if let Some(bytes) = app.jni_buffer(id, None)? {
                            transferred += bytes.len();
                            ensure!(transferred <= 64 * 1024 * 1024, "JNI 直接緩衝區傳輸超限");
                            put(io, bytes.len() as u32)?;
                            io.write_all(&bytes)?;
                        } else {
                            put(io, u32::MAX)?;
                        }
                    } else {
                        let len = word(io)? as usize;
                        transferred += len;
                        ensure!(
                            len <= wire::MAX_BYTES && transferred <= 64 * 1024 * 1024,
                            "JNI 直接緩衝區回寫超限"
                        );
                        let mut data = vec![0; len];
                        io.read_exact(&mut data)?;
                        app.jni_buffer(id, Some(&data))?.context("非直接緩衝區")?;
                    }
                }
                b"SNEW" => {
                    app.tick()?;
                    let len = word(io)? as usize;
                    ensure!(len <= wire::MAX_STRING_UNITS, "JNI 字串過長");
                    transferred += len * 2;
                    ensure!(transferred <= 64 * 1024 * 1024, "單次 JNI 傳輸超限");
                    let mut bytes = vec![0; len * 2];
                    io.read_exact(&mut bytes)?;
                    let units: Vec<u16> = bytes
                        .chunks_exact(2)
                        .map(|p| u16::from_le_bytes([p[0], p[1]]))
                        .collect();
                    let id = match String::from_utf16(&units) {
                        Ok(s) => app.string(&s)?,
                        Err(_) => app.raw_utf16_string(units)?,
                    };
                    self.locals.insert(id);
                    if let Some(frame) = frames.last_mut() {
                        frame.push(id);
                    }
                    put(io, id)?;
                }
                b"PUSH" => {
                    ensure!(frames.len() < 64, "JNI 區域框架過深");
                    frames.push(Vec::new());
                }
                b"POP!" => {
                    let keep = word(io)?;
                    ensure!(
                        keep == 0
                            || self.locals.contains(&keep)
                            || self.globals.contains_key(&keep),
                        "無效的 JNI 框架回傳物件"
                    );
                    for id in frames.pop().context("未配對的 JNI 區域框架")? {
                        self.locals.remove(&id);
                    }
                    if keep != 0
                        && self.locals.insert(keep)
                        && let Some(parent) = frames.last_mut()
                    {
                        parent.push(keep);
                    }
                }
                b"JCLS" | b"CLAS" | b"KEEP" | b"DROP" | b"STR?" | b"ABUF" | b"ALEN" | b"AELT"
                | b"ASET" => {
                    let id = word(io)?;
                    ensure!(
                        id != 0 && (self.locals.contains(&id) || self.globals.contains_key(&id)),
                        "JNI 物件參照未授權"
                    );
                    match &tag {
                        b"ALEN" => {
                            let a = app.obj(id)?;
                            ensure!(a.ty.starts_with('['), "JNI 長度查詢需要陣列");
                            put(io, u32::try_from(a.array_len())?)?;
                        }
                        b"ASET" => {
                            app.tick()?;
                            let index = word(io)? as usize;
                            let value = word(io)?;
                            let arr = app.obj(id)?;
                            ensure!(
                                arr.ty.starts_with("[L") || arr.ty.starts_with("[["),
                                "JNI 需要物件陣列"
                            );
                            ensure!(
                                value == 0
                                    || self.locals.contains(&value)
                                    || self.globals.contains_key(&value),
                                "JNI 物件陣列元素未授權"
                            );
                            if index >= arr.items.len() {
                                put(io, 1)?;
                                continue;
                            }
                            let ty = arr.ty[1..].to_owned();
                            if value != 0 && !app.is_type(value, &ty)? {
                                put(io, 2)?;
                                continue;
                            }
                            app.obj_mut(id)?.items[index] = value;
                            put(io, 0)?;
                        }
                        b"AELT" => {
                            let index = word(io)? as usize;
                            let a = app.obj(id)?;
                            ensure!(
                                a.ty.starts_with("[L") || a.ty.starts_with("[["),
                                "JNI 需要物件陣列"
                            );
                            let Some(&v) = a.items.get(index) else {
                                put(io, u32::MAX)?;
                                continue;
                            };
                            if v != 0 {
                                let ty = a.ty[1..].to_owned();
                                ensure!(app.is_type(v, &ty)?, "JNI 陣列元素型別不符");
                                if self.locals.insert(v)
                                    && let Some(frame) = frames.last_mut()
                                {
                                    frame.push(v)
                                }
                            }
                            put(io, v)?;
                        }
                        b"ABUF" => {
                            let obj = app.obj(id)?;
                            let arrays =
                                arrays.as_deref_mut().context("載入中不能取得 JNI 陣列")?;
                            let kind = u8::try_from(word(io)?)?;
                            ensure!(
                                wire::PRIMITIVES.contains(&kind)
                                    && obj.ty.as_bytes() == [b'[', kind]
                                    && arrays.len() < wire::MAX_ARRAYS
                                    && !arrays.iter().any(|a| a.0 == id),
                                "JNI 陣列參照不符"
                            );
                            transferred += array_size(obj, kind)?;
                            ensure!(transferred <= 16 * 1024 * 1024, "JNI 陣列傳輸超限");
                            arrays.push((id, kind));
                            send_array(io, obj, kind)?;
                        }
                        b"STR?" => {
                            app.tick()?;
                            let source = app.obj(id)?;
                            ensure!(source.ty == "Ljava/lang/String;", "JNI 字串物件型別不符");
                            let data: Vec<u8> = if let Some(Some(raw)) = app.string_units.get(&id) {
                                raw.iter().flat_map(|c| c.to_le_bytes()).collect()
                            } else {
                                source
                                    .text
                                    .encode_utf16()
                                    .flat_map(u16::to_le_bytes)
                                    .collect()
                            };
                            transferred += data.len();
                            ensure!(
                                data.len() <= 2 * wire::MAX_STRING_UNITS
                                    && transferred <= 64 * 1024 * 1024,
                                "JNI 字串傳輸超限"
                            );
                            put(io, (data.len() / 2) as u32)?;
                            io.write_all(&data)?;
                        }
                        b"JCLS" | b"CLAS" => {
                            let obj = app.obj(id)?;
                            let raw = if &tag == b"JCLS" {
                                ensure!(
                                    obj.ty == "Ljava/lang/Class;"
                                        && app.class_values.get(&obj.text) == Some(&id),
                                    "需要已登記的類別參照"
                                );
                                &obj.text
                            } else {
                                &obj.ty
                            };
                            ensure!(
                                dex::scope(raw) == 0 || dex::scope(raw) == self.scope,
                                "JNI 無法以其他載入器解析類別"
                            );
                            let ty = &dex::unqualified(raw);
                            let name = ty
                                .strip_prefix('L')
                                .and_then(|s| s.strip_suffix(';'))
                                .unwrap_or(ty);
                            wire::send(io, name)?;
                        }
                        b"KEEP" => {
                            ensure!(
                                self.globals.len() < 8192 || self.globals.contains_key(&id),
                                "JNI 全域參照過多"
                            );
                            let n = self.globals.entry(id).or_default();
                            *n = n.checked_add(1).context("JNI 全域參照次數溢位")?;
                        }
                        _ => {
                            let n = self.globals.get_mut(&id).context("未保留此 JNI 全域參照")?;
                            *n -= 1;
                            if *n == 0 {
                                self.globals.remove(&id);
                            }
                        }
                    }
                }
                b"ASOP" | b"ASLS" => {
                    ensure!(
                        self.asset_manager != 0 && self.asset_manager == app.asset_manager,
                        "未授權的資產管理器"
                    );
                    app.tick()?;
                    let path = wire::text(io)?;
                    if &tag == b"ASOP" {
                        if let Some(asset) = app.asset_file(&path)? {
                            transferred += asset.len;
                            ensure!(transferred <= 64 * 1024 * 1024, "單次 JNI 資產傳輸過大");
                            put(io, if asset.stored { 2 } else { 1 })?;
                            put(io, asset.len as u32)?;
                            app.send_asset(asset, io)?;
                        } else {
                            put(io, 0)?;
                        }
                    } else {
                        let names = app.asset_names(&path, true)?;
                        transferred += names.iter().map(|n| n.len() + 4).sum::<usize>();
                        ensure!(transferred <= 64 * 1024 * 1024, "單次 JNI 資產傳輸過大");
                        put(io, names.len() as u32)?;
                        for name in names {
                            wire::send(io, &name)?;
                        }
                    }
                }
                b"CTOR" => self.stage = "執行 ELF 建構子",
                b"LOAD" => self.stage = "JNI_OnLoad",
                b"LOG!" => {
                    app.tick()?;
                    let message = wire::text(io)?;
                    if app.diagnostics.len() < 128 {
                        app.charge(self.root.len() + message.len() + 8)?;
                        app.diagnostics.push(format!("{}  {}", self.root, message));
                    }
                }
                b"MISS" => return Err(wire::Missing::read(io, &self.root)?.into()),
                b"FAIL" if self.stage == "ELF 載入" => {
                    let reason = format!(
                        "{} {}失敗，{}",
                        self.root,
                        self.stage,
                        wire::text(io)?.escape_debug()
                    );
                    return app.exception("Ljava/lang/UnsatisfiedLinkError;", &reason);
                }
                b"FAIL" => bail!(
                    "{} {}失敗，{}",
                    self.root,
                    self.stage,
                    wire::text(io)?.escape_debug()
                ),
                b"SCAL" | b"NEW!" | b"VIRT" | b"LOAN" => {
                    app.tick()?;
                    let mut raw_regions = Vec::new();
                    if &tag == b"LOAN" {
                        let count = word(io)?;
                        ensure!((1..=16).contains(&count), "JNI 回呼借用範圍過多");
                        for _ in 0..count {
                            let pos = word(io)? as usize;
                            ensure!(
                                raw_regions.last().is_none_or(|&(p, _)| pos > p),
                                "JNI 借用位置順序錯誤"
                            );
                            raw_regions
                                .push((pos, (wire::wide(io)?, wire::wide(io)?, wire::wide(io)?)));
                        }
                        io.read_exact(&mut tag)?;
                        ensure!(
                            matches!(&tag, b"SCAL" | b"VIRT" | b"NEW!"),
                            "JNI 借用缺少對應回呼"
                        );
                    }
                    let q = Key::read(io)?;
                    ensure!(
                        !q.class.is_empty()
                            && !q.class.trim_start_matches('[').starts_with("L@")
                            && !q.class.starts_with('@')
                            && q.class.len() <= 512
                            && !q.class.contains(['.', ';', '[']),
                        "JNI 回呼類別無效"
                    );
                    let owner = dex::qualified(&format!("L{};", q.class), self.scope);
                    let q = Key {
                        sig: signature_types(&q.sig, self.scope, true)?,
                        ..q
                    };
                    let signature = wire::callback(&q.sig)?;
                    let ret = signature.ret.as_bytes()[0];
                    let construct = &tag == b"NEW!";
                    let virtual_call = &tag == b"VIRT";
                    let receiver = if virtual_call { word(io)? } else { 0 };
                    if virtual_call {
                        ensure!(
                            receiver != 0
                                && (self.locals.contains(&receiver)
                                    || self.globals.contains_key(&receiver))
                                && app.is_type(receiver, &owner)?,
                            "JNI 實例方法接收者未授權 {owner}.{}",
                            q.name
                        );
                    }
                    ensure!(
                        construct || !q.name.starts_with('<'),
                        "JNI 回呼方法名稱錯誤"
                    );
                    let mut args = read_words(io, signature.words)?;
                    let mut loans = Vec::new();
                    for (pos, region) in raw_regions {
                        ensure!(signature.longs.contains(&pos), "JNI 借用來源不是 long 引數");
                        loans.push((api::pair(&args, pos)?, region));
                    }
                    for (pos, ty) in signature.objects {
                        let id = args[pos];
                        ensure!(
                            id == 0
                                || (self.locals.contains(&id)
                                    || self.globals.contains_key(&id)
                                    || arrays
                                        .as_ref()
                                        .is_some_and(|list| list.iter().any(|&(n, _)| n == id)))
                                    && app.is_type(id, ty)?,
                            "JNI 回呼參數未授權 {ty}"
                        );
                    }
                    if construct {
                        ensure!(
                            q.name == "<init>"
                                && ret == b'V'
                                && if app.provided(&owner) {
                                    types::class_flags(&owner).is_some_and(|f| f & 0x600 == 0)
                                } else {
                                    app.class(&owner)?.1.flags & 0x600 == 0
                                },
                            "不允許建立此 JNI 類別 {owner}"
                        );
                    }
                    let (key, flags) = app
                        .lookup_method(
                            &owner,
                            &q.name,
                            &q.sig,
                            super::reflection::MethodQuery::Jni {
                                is_static: !construct && !virtual_call,
                            },
                        )?
                        .with_context(|| {
                            format!("找不到 JNI 回呼方法 {owner}.{}{}", q.name, q.sig)
                        })?;
                    ensure!(
                        flags & 0x100 == 0 || app.provided(&key.owner),
                        "JNI 回呼需要尚未註冊的原生方法 {owner}.{}{}",
                        q.name,
                        q.sig
                    );
                    if construct {
                        ensure!(
                            key.owner == owner && flags & 0x108 == 0,
                            "JNI 建構子宣告不符"
                        );
                        let id = app.instance(&owner)?;
                        args.insert(0, id);
                        if self.try_callback(app, &key, &args, 0x70, &loans)?.is_none() {
                            continue;
                        }
                        if self.locals.insert(id)
                            && let Some(frame) = frames.last_mut()
                        {
                            frame.push(id);
                        }
                        io.write_all(b"RETN")?;
                        put(io, id)?;
                        continue;
                    }
                    if virtual_call {
                        args.insert(0, receiver);
                    }
                    let Some(value) = self.try_callback(
                        app,
                        &key,
                        &args,
                        if virtual_call { 0x6e } else { 0x71 },
                        &loans,
                    )?
                    else {
                        continue;
                    };
                    if matches!(ret, b'L' | b'[') && value != 0 {
                        let id = u32::try_from(value)?;
                        ensure!(app.is_type(id, signature.ret)?, "JNI 回呼回傳型別錯誤");
                        if self.locals.insert(id)
                            && let Some(frame) = frames.last_mut()
                        {
                            frame.push(id);
                        }
                    }
                    io.write_all(b"RETN")?;
                    put(io, value as u32)?;
                    put(io, (value >> 32) as u32)?;
                }
                b"ASGN" => {
                    app.tick()?;
                    let descriptor = |raw: String| -> Result<String> {
                        let array = raw.starts_with('[');
                        let item = raw.trim_start_matches('[');
                        let simple = if array {
                            item.strip_prefix('L')
                                .and_then(|s| s.strip_suffix(';'))
                                .unwrap_or("")
                        } else {
                            item
                        };
                        ensure!(
                            raw.len() <= 512
                                && raw.len() - item.len() <= 255
                                && ((array && item.len() == 1 && "ZBCSIJFD".contains(item))
                                    || (!simple.is_empty()
                                        && !simple.starts_with('@')
                                        && !simple.contains(['.', ';', '[']))),
                            "JNI 類別名稱無效"
                        );
                        let ty = if array { raw } else { format!("L{raw};") };
                        Ok(dex::qualified(&ty, self.scope))
                    };
                    let source = descriptor(wire::text(io)?)?;
                    let target = descriptor(wire::text(io)?)?;
                    put(io, app.subtype(source, &target)?.into())?;
                }
                b"TYPE" | b"SUPR" | b"BIND" | b"SETI" | b"GETI" | b"FLD?" | b"SFD?" | b"GETS"
                | b"MTH?" | b"STM?" => {
                    app.tick()?;
                    let q = Key::read(io)?;
                    ensure!(
                        !q.class.trim_start_matches('[').starts_with("L@"),
                        "不允許指定內部載入器編號"
                    );
                    if matches!(&tag, b"TYPE" | b"SUPR") && q.class.starts_with('[') {
                        // FindClass 的陣列名稱使用完整描述符，不在外層再加 L 和分號。
                        let local_array = dex::qualified(&q.class, self.scope);
                        let component = local_array.trim_start_matches('[');
                        let shape =
                            q.class.len() <= 512 && local_array.len() - component.len() <= 255;
                        let found = if !shape {
                            false
                        } else if component.len() == 1 {
                            "ZBCSIJFD".contains(component)
                        } else if let Some(name) = component
                            .strip_prefix('L')
                            .and_then(|s| s.strip_suffix(';'))
                            && !name.is_empty()
                            && !name.contains(['.', ';', '['])
                        {
                            (super::types::lookup(component).is_some()
                                || app.optional_class(component))
                                || app.find_class(component)?.is_some()
                        } else {
                            false
                        };
                        put(io, found as u32)?;
                        if found && &tag == b"SUPR" {
                            wire::send(io, "java/lang/Object")?;
                        }
                        continue;
                    }
                    ensure!(
                        !q.class.is_empty()
                            && !q.class.starts_with('@')
                            && q.class.len() <= 512
                            && !q.class.contains(['.', ';', '[']),
                        "JNI 類別名稱無效 {}",
                        q.class.escape_debug()
                    );
                    let owner = dex::qualified(&format!("L{};", q.class), self.scope);
                    let q = Key {
                        sig: signature_types(&q.sig, self.scope, true)?,
                        ..q
                    };
                    let answer = if matches!(&tag, b"MTH?" | b"STM?") {
                        let query = super::reflection::MethodQuery::Jni {
                            is_static: &tag == b"STM?",
                        };
                        app.lookup_method(&owner, &q.name, &q.sig, query)?.is_some()
                    } else if matches!(&tag, b"FLD?" | b"SFD?" | b"GETS" | b"GETI" | b"SETI") {
                        // Android 程式庫在 OnLoad 快取隱藏欄位。只提供助手可用的值，
                        // 不得將母程序的描述符或指標當成助手的資源。
                        let hidden = matches!(&tag, b"FLD?" | b"GETI")
                            && matches!(
                                (q.class.as_str(), q.name.as_str(), q.sig.as_str()),
                                ("android/graphics/Path", "mNativePath", "J")
                                    | ("java/io/FileDescriptor", "descriptor", "I")
                                    | ("java/nio/Buffer", "address", "J")
                            );
                        if hidden && &tag == b"GETI" {
                            let receiver = word(io)?;
                            ensure!(
                                (self.locals.contains(&receiver)
                                    || self.globals.contains_key(&receiver))
                                    && app.is_type(receiver, &owner)?,
                                "JNI 欄位接收物件未授權"
                            );
                            let value = if q.name == "descriptor" { u32::MAX } else { 0 };
                            put(io, value)?;
                            put(io, 0)?;
                            continue;
                        }
                        let field =
                            app.lookup_field(&owner, &q.name, false, true)?
                                .filter(|(key, f)| {
                                    key.sig == q.sig
                                        && (f & 8 != 0) == matches!(&tag, b"SFD?" | b"GETS")
                                });
                        if &tag == b"SETI" {
                            let (key, _) = field.context("JNI 寫入欄位宣告不符")?;
                            let receiver = word(io)?;
                            let bits = wire::wide(io)?;
                            ensure!(
                                !app.provided(&key.owner)
                                    && (self.locals.contains(&receiver)
                                        || self.globals.contains_key(&receiver))
                                    && app.is_type(receiver, &owner)?,
                                "JNI 欄位寫入接收物件未授權"
                            );
                            let valid = match key.sig.as_str() {
                                "J" | "D" => true,
                                "F" | "I" => u32::try_from(bits).is_ok(),
                                "Z" => bits <= 1,
                                "C" => u16::try_from(bits).is_ok(),
                                "B" => bits == bits as i8 as i32 as u32 as u64,
                                "S" => bits == bits as i16 as i32 as u32 as u64,
                                sig if sig.starts_with(['L', '[']) => {
                                    let id = u32::try_from(bits)?;
                                    id == 0
                                        || (self.locals.contains(&id)
                                            || self.globals.contains_key(&id)
                                            || arrays
                                                .as_ref()
                                                .is_some_and(|a| a.iter().any(|e| e.0 == id)))
                                            && app.is_type(id, sig)?
                                }
                                _ => false,
                            };
                            if valid {
                                app.put_instance_field(receiver, &key, bits)?;
                            }
                            put(io, u32::from(valid))?;
                            continue;
                        }
                        if matches!(&tag, b"GETI" | b"GETS") {
                            let (key, _) = field.context("JNI 欄位宣告不符")?;
                            let n = if &tag == b"GETI" {
                                let receiver = word(io)?;
                                ensure!(
                                    (self.locals.contains(&receiver)
                                        || self.globals.contains_key(&receiver))
                                        && app.is_type(receiver, &owner)?,
                                    "JNI 欄位接收物件未授權"
                                );
                                app.obj(receiver)?.fields.get(&key).copied().unwrap_or(0)
                            } else {
                                app.initialize(&key.owner)?;
                                app.static_field(&key)?
                            };
                            if key.sig.starts_with(['L', '[']) {
                                if n != 0 {
                                    let value = u32::try_from(n)?;
                                    ensure!(app.is_type(value, &key.sig)?, "JNI 欄位參照型別不符");
                                    if self.locals.insert(value)
                                        && let Some(frame) = frames.last_mut()
                                    {
                                        frame.push(value);
                                    }
                                }
                            } else {
                                ensure!(
                                    key.sig.len() == 1
                                        && b"ZBCSIJFD".contains(&key.sig.as_bytes()[0]),
                                    "尚未支援此欄位型別"
                                );
                            }
                            put(io, n as u32)?;
                            put(io, (n >> 32) as u32)?;
                            continue;
                        }
                        hidden || field.is_some()
                    } else if app.provided(&owner) {
                        matches!(&tag, b"TYPE" | b"SUPR")
                            && (super::types::lookup(&owner).is_some()
                                || app.optional_class(&owner))
                    } else if let Some((_, class)) = app.find_class(&owner)? {
                        matches!(&tag, b"TYPE" | b"SUPR")
                            || class
                                .native
                                .contains_key(&Member::new(&owner, &q.name, &q.sig))
                    } else {
                        false
                    };
                    put(io, answer as u32)?;
                    if answer && &tag == b"SUPR" {
                        let parent = app.reflected_parent(&owner, false)?;
                        if parent == 0 {
                            wire::send(io, "")?;
                        } else {
                            let ty = &app.obj(parent)?.text;
                            ensure!(
                                dex::scope(ty) == 0 || dex::scope(ty) == self.scope,
                                "JNI 父類別載入器不符"
                            );
                            let plain = dex::unqualified(ty);
                            wire::send(
                                io,
                                plain
                                    .strip_prefix('L')
                                    .and_then(|n| n.strip_suffix(';'))
                                    .context("JNI 父類別無效")?,
                            )?;
                        }
                    }
                }
                _ => return Ok(tag),
            }
        }
        bail!("單次 JNI 回應超過 {MAX_MESSAGES} 則訊息")
    }
    fn record_grant(
        &mut self,
        value: u64,
        (base, len, generation): Region,
        access: Access,
    ) -> Result<()> {
        let end = base.checked_add(len).context("原生資料大小溢位")?;
        ensure!(
            base != 0 && generation != 0 && len <= 64 * 1024 * 1024 && (base..end).contains(&value),
            "JNI 回傳範圍無效"
        );
        if let Some((old, serial, write)) = self.grants.get_mut(&base)
            && *serial == generation
        {
            ensure!(*old == end, "JNI 回傳相同配置編號但範圍不同");
            *write = (*write).min(access);
            return Ok(());
        }
        let mut start = base;
        if let Some((&earlier, &(until, _, _))) = self.grants.range(..base).next_back()
            && until > base
        {
            start = earlier;
        }
        let replaced: Vec<_> = self
            .grants
            .range(start..end)
            .map(|(&addr, _)| addr)
            .collect();
        for old in replaced {
            self.grants.remove(&old);
        }
        ensure!(self.grants.len() < 32768, "JNI 回傳的配置數目超限");
        self.grants.insert(base, (end, generation, access));
        Ok(())
    }
    fn call(
        &mut self,
        app: &mut App,
        key: &Key,
        signature: &Signature,
        receiver: u32,
        args: &[u32],
    ) -> Result<Option<u64>> {
        let mut arrays = signature.arrays(args)?;
        self.locals.clear();
        self.raised.clear();
        if receiver != 0 {
            ensure!(
                app.is_type(
                    receiver,
                    &dex::qualified(&format!("L{};", key.class), self.scope)
                )?,
                "JNI 接收物件型別不符"
            );
            self.locals.insert(receiver);
        }
        for (pos, ty) in &signature.objects {
            let id = args[*pos];
            if id != 0 {
                ensure!(
                    app.is_type(id, &dex::qualified(ty, self.scope))?,
                    "JNI 物件參數型別不符 {ty}"
                );
                self.locals.insert(id);
            }
        }
        for &pos in &signature.managers {
            let id = args[pos];
            if id != 0 {
                ensure!(
                    id == app.asset_manager && app.obj(id)?.ty == archive::ASSET_MANAGER,
                    "JNI 資產管理器參照不符"
                );
                self.asset_manager = id;
            }
        }
        let mut packet = Vec::new();
        if self.level != 0 {
            packet.extend_from_slice(b"CALL");
        }
        key.write(&mut packet)?;
        put(&mut packet, receiver)?;
        write_words(&mut packet, args)?;
        for &(id, kind) in &arrays {
            send_array(&mut packet, app.obj(id)?, kind)?;
        }
        self.channel.write_all(&packet)?;
        let mut thrown = None;
        let mut raised = None;
        let mut regions = None;
        let grant = match &self.reply(app, Some(&mut arrays))? {
            b"RTHR" => {
                let slot = word(&mut self.channel)? as usize;
                raised = Some(*self.raised.get(slot).context("JNI 回呼例外編號無效")?);
                None
            }
            b"THRW" => {
                let class = wire::text(&mut self.channel)?;
                ensure!(
                    !class.is_empty() && class.len() <= 512 && !class.contains(['.', ';', '[']),
                    "JNI 例外類別名稱無效"
                );
                let ty = format!("L{class};");
                ensure!(
                    app.subtype(ty.clone(), "Ljava/lang/Throwable;")?,
                    "JNI 例外型別無效 {ty}"
                );
                let n = word(&mut self.channel)? as usize;
                ensure!(n <= 4096, "JNI 例外訊息過長");
                let mut bytes = vec![0; n * 2];
                self.channel.read_exact(&mut bytes)?;
                let chars = bytes
                    .chunks_exact(2)
                    .map(|p| u16::from_le_bytes([p[0], p[1]]))
                    .collect::<Vec<_>>();
                thrown = Some((ty, String::from_utf16_lossy(&chars)));
                None
            }
            b"NONE" => return Ok(None),
            b"DONE" => None,
            b"HARR" if key.sig.ends_with(")[J") => {
                let n = word(&mut self.channel)? as usize;
                ensure!(n <= 32768, "JNI 回傳陣列包含過多配置");
                let mut entries = Vec::with_capacity(n);
                for _ in 0..n {
                    let index = word(&mut self.channel)? as usize;
                    let region = (
                        wire::wide(&mut self.channel)?,
                        wire::wide(&mut self.channel)?,
                        wire::wide(&mut self.channel)?,
                    );
                    entries.push((index, region));
                }
                regions = Some(entries);
                None
            }
            b"HEAP" if signature.ret == b'J' => Some((
                wire::wide(&mut self.channel)?,
                wire::wide(&mut self.channel)?,
                wire::wide(&mut self.channel)?,
            )),
            _ => bail!("JNI 回應格式錯誤"),
        };
        let mut value = [0; 8];
        self.channel.read_exact(&mut value)?;
        let mut updates = vec![];
        let mut byte_updates = vec![];
        let value = u64::from_le_bytes(value);
        ensure!(
            (raised.is_none() && thrown.is_none()) || value == 0,
            "JNI 例外不可附帶回傳值"
        );
        if let Some(region) = grant {
            self.record_grant(value, region, Access::Returned)?;
        }
        if signature.ret == b'L' && value != 0 {
            let reference = u32::try_from(value)?;
            ensure!(
                reference == receiver
                    || self.locals.contains(&reference)
                    || self.globals.contains_key(&reference)
                    || arrays.iter().any(|&(id, _)| id == reference),
                "JNI 回傳未授權的工作階段參照"
            );
            let (_, ret) = key.sig.split_once(')').context("物件回傳原型不符")?;
            ensure!(
                app.is_type(reference, &dex::qualified(ret, self.scope))?,
                "JNI 物件回傳型別不符 {ret}"
            );
        }
        for &(id, kind) in &arrays {
            let n = app.obj(id)?.array_len();
            let updated = match kind {
                b'B' => {
                    let mut data = vec![0; n];
                    self.channel.read_exact(&mut data)?;
                    byte_updates.push((id, data));
                    continue;
                }
                _ => read_words(&mut self.channel, n)?,
            };
            let high = if matches!(kind, b'J' | b'D') {
                Some(read_words(&mut self.channel, n)?)
            } else {
                None
            };
            updates.push((id, updated, high));
        }
        if let Some(entries) = regions {
            let (_, lo, hi) = updates
                .iter()
                .find(|(id, _, _)| u64::from(*id) == value)
                .context("JNI 位置清單不在本次回傳的陣列中")?;
            let hi = hi.as_ref().context("缺少 JNI 寬陣列高位")?;
            ensure!(
                entries.len() <= lo.len() && hi.len() == lo.len(),
                "JNI 回傳配置數量無效"
            );
            let mut end = 0;
            for (index, region) in entries {
                ensure!(
                    index < lo.len() && region.0 >= end,
                    "JNI 回傳的配置重疊或索引越界"
                );
                let address = u64::from(lo[index]) | (u64::from(hi[index]) << 32);
                self.record_grant(address, region, Access::Returned)?;
                end = region.0 + region.1;
            }
        }
        for (id, bytes) in byte_updates {
            app.obj_mut(id)?.bytes = bytes;
        }
        for (id, items, high) in updates {
            let obj = app.obj_mut(id)?;
            obj.items = items;
            if let Some(high) = high {
                obj.high_words = high;
            }
        }
        // 例外不會撤銷呼叫期間對陣列所做的修改。
        if let Some(id) = raised {
            return app.throw(id);
        }
        if let Some((ty, message)) = thrown {
            return app.exception(&ty, &message);
        }
        Ok(Some(value))
    }
}
impl App {
    pub(super) fn native_heap_bytes(&mut self) -> Result<u64> {
        let mut total = 0u64;
        for lib in self.native.values_mut() {
            let mut msg = Vec::with_capacity(20);
            if lib.level != 0 {
                msg.extend_from_slice(b"CALL");
            }
            wire::send(&mut msg, "")?;
            wire::send(&mut msg, "HEAP")?;
            wire::send(&mut msg, "")?;
            lib.channel.write_all(&msg)?;
            let mut tag = [0; 4];
            lib.channel.read_exact(&mut tag)?;
            ensure!(&tag == b"HEAP", "助手配置統計回應錯誤");
            let amount = wire::wide(&mut lib.channel)?;
            ensure!(
                amount <= (wire::OBJECT_LIMIT as u64) * (64 << 20),
                "統計超出原生配置上限"
            );
            total = total.checked_add(amount).context("原生配置統計溢位")?;
        }
        Ok(total)
    }
    pub(super) fn memory_access(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        // long 值在這裡只是識別助手與偏移用的數字。讀寫和配置世代驗證都在受限程序內進行。
        let (size, input, swap) = match (m.name.as_str(), m.sig.as_str(), args) {
            ("peekByte", "(J)B", [_, _]) => (1, None, false),
            ("peekShort", "(JZ)S", [_, _, s]) => (2, None, *s != 0),
            ("peekInt", "(JZ)I", [_, _, s]) => (4, None, *s != 0),
            ("peekLong", "(JZ)J", [_, _, s]) => (8, None, *s != 0),
            ("pokeByte", "(JB)V", [_, _, v]) => (1, Some(u64::from(*v)), false),
            ("pokeShort", "(JSZ)V", [_, _, v, s]) => (2, Some(u64::from(*v)), *s != 0),
            ("pokeInt", "(JIZ)V", [_, _, v, s]) => (4, Some(u64::from(*v)), *s != 0),
            ("pokeLong", "(JJZ)V", [_, _, _, _, s]) => (8, Some(api::pair(args, 2)?), *s != 0),
            _ => bail!("尚未支援此原生資料操作"),
        };
        let convert = |v: u64| {
            if swap {
                v.swap_bytes() >> (64 - size * 8)
            } else {
                v
            }
        };
        let address = api::pair(args, 0)?;
        let end = address
            .checked_add(u64::from(size))
            .context("原生資料位置溢位")?;
        let mut candidates = self.native.values_mut().filter_map(|lib| {
            let (&base, &(until, generation, write)) = lib.grants.range(..=address).next_back()?;
            (end <= until).then_some((lib, base, generation, write))
        });
        let (lib, base, generation, write) = candidates
            .next()
            .context("原生位置不在 JNI 回傳的配置範圍內")?;
        ensure!(candidates.next().is_none(), "原生位置同時屬於多個助手");
        ensure!(
            input.is_none() || write == Access::Returned,
            "間接取得的原生資料僅供讀取"
        );
        let mut msg = Vec::new();
        if lib.level != 0 {
            msg.extend_from_slice(b"CALL");
        }
        wire::send(&mut msg, "")?;
        wire::send(&mut msg, if input.is_some() { "WRIT" } else { "READ" })?;
        wire::send(&mut msg, "")?;
        msg.extend_from_slice(&address.to_le_bytes());
        msg.extend_from_slice(&generation.to_le_bytes());
        put(&mut msg, size)?;
        if let Some(v) = input {
            msg.extend_from_slice(&convert(v).to_le_bytes());
        }
        lib.channel.write_all(&msg)?;
        let mut reply = [0u8; 4];
        lib.channel.read_exact(&mut reply)?;
        if &reply == b"GONE" {
            lib.grants.remove(&base);
            bail!("原生配置已釋放或重新配置")
        }
        ensure!(matches!(&reply, b"DATA" | b"LINK"), "原生資料回應無效");
        let bits = wire::wide(&mut lib.channel)?;
        if &reply == b"LINK" {
            ensure!(
                input.is_none() && matches!(size, 4 | 8) && address.is_multiple_of(u64::from(size)),
                "原生連結來源無效"
            );
            let child = (
                wire::wide(&mut lib.channel)?,
                wire::wide(&mut lib.channel)?,
                wire::wide(&mut lib.channel)?,
            );
            if !swap {
                lib.record_grant(bits, child, write.max(Access::Linked))?;
            }
        }
        let value = convert(bits);
        Ok(if input.is_some() {
            0
        } else {
            match size {
                1 => value as i8 as u32 as u64,
                2 => value as i16 as u32 as u64,
                4 => value as u32 as u64,
                _ => value,
            }
        })
    }
    pub(super) fn find_native_library(&mut self, loader: u32, name: &str) -> Result<u32> {
        let Some(abi) = self.selected else {
            return Ok(0);
        };
        if loader == 0
            || name.is_empty()
            || name.len() > 96
            || !name
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"_.+-".contains(&b))
        {
            return Ok(0);
        }
        let apk = if loader == self.class_loader {
            &self.package
        } else if let Some(apk) = self
            .services
            .installed
            .values()
            .find(|e| e.loader == loader && e.code)
            .and_then(|e| e.package.as_deref())
        {
            apk
        } else {
            return Ok(0);
        };
        let path = format!("lib/{abi}/lib{name}.so");
        let mut hits = std::iter::once(&apk.archive)
            .chain(apk.splits.iter().map(|(_, a)| a))
            .enumerate()
            .filter(|(_, a)| a.index_for_name(&path).is_some());
        let Some((idx, _)) = hits.next() else {
            return Ok(0);
        };
        ensure!(hits.next().is_none(), "分割套件函式庫重複");
        let file = if idx == 0 {
            "base.apk".to_owned()
        } else {
            format!("split_{idx}.apk")
        };
        let pkg = apk.metadata["package"].as_str().context("無套件名稱")?;
        ensure!(
            !pkg.is_empty()
                && pkg
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_.".contains(&b)),
            "無效套件名稱"
        );
        self.string(&format!("/data/app/{pkg}/{file}!/{path}"))
    }
    pub fn load_library(&mut self, name: &str) -> Result<()> {
        let scope = self
            .call_stack
            .last()
            .map_or(0, |frame| dex::scope(&frame.owner));
        let key = library_id(scope, name);
        if self.native.contains_key(&key) || self.native_active.contains(&key) {
            return Ok(());
        }
        ensure!(
            self.native.len() + self.native_active.len() < 8
                && !name.is_empty()
                && name.len() <= 96
                && name
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"_.+-".contains(&c)),
            "函式庫數量或名稱不合法"
        );
        // 只有 Java 可處理的連結錯誤交回 APK。助手通道、協定和資源限制失敗仍會中止。
        let Some(abi) = self.selected else {
            return self.exception("Ljava/lang/UnsatisfiedLinkError;", "套件沒有可用的原生庫");
        };
        ensure!(self.link_attempts < 32, "嘗試載入函式庫次數超限");
        self.link_attempts += 1;
        let root = format!("lib{name}.so");
        let data = self.library_bytes(abi, &root, scope)?;
        let exe = if matches!(abi, "armeabi-v7a" | "armeabi") {
            package::ARM32.into()
        } else {
            package::native_path()
        };
        self.native_active.insert(key.clone());
        let lib = Library::start(&exe, &data, self, abi, root, scope);
        self.native_active.remove(&key);
        self.native.insert(key.clone(), lib?);
        self.native_order.push(key);
        Ok(())
    }
    fn library_bytes(&mut self, abi: &str, filename: &str, scope: u32) -> Result<Vec<u8>> {
        let path = format!("lib/{abi}/{filename}");
        let package = if scope == 0 {
            &mut self.package
        } else {
            self.services
                .installed
                .values_mut()
                .find(|v| v.loader == scope)
                .and_then(|e| e.package.as_mut())
                .and_then(Rc::get_mut)
                .context("無法存取原生庫的來源套件")?
        };
        let mut matches = std::iter::once(&mut package.archive)
            .chain(package.splits.iter_mut().map(|(_, a)| a))
            .filter(|a| a.index_for_name(&path).is_some());
        let Some(archive) = matches.next() else {
            return self.exception(
                "Ljava/lang/UnsatisfiedLinkError;",
                &format!("找不到 {path}"),
            );
        };
        ensure!(matches.next().is_none(), "分割套件函式庫重複");
        package::read(archive, &path, 64 * 1024 * 1024)
    }
    pub fn native_call(&mut self, member: &Member, receiver: u32, args: &[u32]) -> Result<u64> {
        let scope = dex::scope(&member.owner);
        let key = Key {
            class: dex::unqualified(&member.owner)
                .strip_prefix('L')
                .and_then(|s| s.strip_suffix(';'))
                .context("JNI 類別無效")?
                .to_owned(),
            name: member.name.clone(),
            sig: signature_types(&member.sig, scope, false)?,
        };
        let sig = Signature::parse(&key.sig).with_context(|| format!("JNI 原型 {}", key.sig))?;
        // 僅移出正在讀取通道的庫。回呼可以使用同一個助手，也能依原載入順序解析其他庫。
        let order = self.native_order.clone();
        let result = order.iter().find_map(|name| {
            if self.native.get(name)?.scope != scope {
                return None;
            }
            let mut library = self.native.remove(name)?;
            self.native_active.insert(name.clone());
            let result = library
                .call(self, &key, &sig, receiver, args)
                .with_context(|| format!("JNI {}.{}{}", key.class, key.name, key.sig))
                .transpose();
            self.native_active.remove(name);
            self.native.insert(name.clone(), library);
            result
        });
        let Some(result) = result else {
            return self.exception(
                "Ljava/lang/UnsatisfiedLinkError;",
                &format!("缺少原生方法 {}.{}{}", key.class, key.name, key.sig),
            );
        };
        let v = result?;
        Ok(match sig.ret {
            b'V' => 0,
            b'B' => v as i8 as u32 as u64,
            b'S' => v as i16 as u32 as u64,
            b'C' => v & 65535,
            b'Z' => u64::from(v as u8 != 0),
            b'J' | b'D' => v,
            _ => v as u32 as u64,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use sha2::{Digest, Sha256};
    #[test]
    fn jni_loader_scope() -> Result<()> {
        let public = "(I[Ljava/lang/String;[Lfoo/Bar;)Lfoo/Baz;";
        let private = "(I[Ljava/lang/String;[L@123/foo/Bar;)L@123/foo/Baz;";
        assert_eq!(signature_types(public, 123, true)?, private);
        assert_eq!(signature_types(private, 123, false)?, public);
        assert!(signature_types(private, 124, false).is_err());
        assert!(signature_types(private, 123, true).is_err());
        assert!(signature_types(private, 0, true).is_err());
        Ok(())
    }
    #[test]
    #[ignore = "需下載固定版本 APK，並先建置同架構原生助手"]
    fn android_x_path() -> Result<()> {
        let dir = std::env::var_os("AOS_ANDROID_SAMPLES")
            .unwrap_or_else(|| "build/android-direct/samples".into());
        let mut count = 0;
        let owner = "Landroidx/graphics/path/ConicConverter;";
        for line in include_str!("../../../../tests/android_samples.tsv").lines() {
            let mut fields = line.split('\t');
            let name = fields.next().unwrap();
            if !name.ends_with(".apk") {
                continue;
            }
            let path = Path::new(&dir).join(name);
            let mut file =
                std::fs::File::open(&path).with_context(|| path.display().to_string())?;
            let mut hash = Sha256::new();
            std::io::copy(&mut file, &mut hash)?;
            ensure!(
                format!("{:x}", hash.finalize()) == fields.next().unwrap(),
                "APK 雜湊不同 {name}"
            );
            let archive = zip::ZipArchive::new(file)?;
            if archive
                .index_for_name(&format!("lib/{}/libandroidx.graphics.path.so", host_abi()))
                .is_none()
            {
                continue;
            }
            let mut app = App::load(&path)?;
            let key = Member::new(owner, "internalConicToQuadratics", "([FI[FFF)I");
            let flags = app.class(owner)?.1.native[&key];
            app.load_library("androidx.graphics.path")
                .with_context(|| name)?;
            let registered = app.native["androidx.graphics.path"].registered;
            assert_eq!(registered, 8);
            let input = app.array("[F", 8)?;
            let output = app.array("[F", 128)?;
            let points = [-7., -9., 1., 2., 3., 4., 6., 0.].map(f32::to_bits);
            app.obj_mut(input)?.items.copy_from_slice(&points);
            let mut args = vec![];
            if flags & 8 == 0 {
                args.push(app.named(owner, "")?);
            }
            for weight in [1.0f32, 0.5] {
                let mut values = args.clone();
                values.extend([input, 2, output, weight.to_bits(), 0.02f32.to_bits()]);
                let n = app.call(key.clone(), &values)? as usize;
                let data = &app.obj(output)?.items;
                assert_eq!(app.obj(input)?.items, points);
                if weight == 1.0 {
                    assert_eq!(n, 1);
                    assert_eq!(&data[..6], &points[2..]);
                } else {
                    assert!((2..=31).contains(&n));
                    assert_eq!(&data[..2], &points[2..4]);
                    assert_eq!(&data[n * 4..n * 4 + 2], &points[6..]);
                }
                println!("{name} 註冊 {registered} 個方法，權重 {weight} 得到 {n} 段");
            }
            count += 1;
        }
        ensure!(count > 0, "沒有對應主機的 AndroidX 原生庫");
        Ok(())
    }
}

pub(super) fn link_error(error: &anyhow::Error) -> Option<Value> {
    let m = error.downcast_ref::<wire::Missing>()?;
    Some(
        json!({"library":m.library,"missing_count":m.count,"symbols":m.symbols,"truncated":m.symbols.len()<m.count}),
    )
}
