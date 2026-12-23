//! Android 9 Parcel 與 BaseBundle 的行程內位元組格式。沒有主機參照或檔案描述符。
//! 本機 Binder 參照另存於偏移表，無法從匯入的位元組建立。
use super::*;
use bundle::BUNDLE;
pub(super) const PARCEL: &str = "Landroid/os/Parcel;";
pub(super) const PERSIST: &str = "Landroid/os/PersistableBundle;";
const STRING: &str = "Ljava/lang/String;";
const LIST: &str = "Ljava/util/ArrayList;";
const PARCELABLE: &str = "Landroid/os/Parcelable;";
const CREATOR: &str = "Landroid/os/Parcelable$Creator;";
const CLASS_CREATOR: &str = "Landroid/os/Parcelable$ClassLoaderCreator;";
const SPARSE: &str = "Landroid/util/SparseArray;";
const PARCEL_ARRAY: &str = "[Landroid/os/Parcelable;";
const MAX: usize = 4 * 1024 * 1024;
pub(super) const LOCAL_REF: usize = 24;
fn forget_refs(parcel: &mut Object, start: usize, end: usize) {
    if start == end {
        return;
    }
    let mut i = 0;
    while i < parcel.items.len() {
        let offset = parcel.items[i] as usize;
        if offset < end && offset + LOCAL_REF > start {
            parcel.items.drain(i..i + 2);
        } else {
            i += 2
        }
    }
}
const MAGIC: u32 = 0x4c444e42;
const BAD: &str = "Landroid/os/BadParcelableException;";

const KINDS: &[(i32, &str)] = &[
    (-1, "Ljava/lang/Object;"),
    (0, STRING),
    (1, "I"),
    (3, BUNDLE),
    (5, "S"),
    (6, "J"),
    (7, "F"),
    (8, "D"),
    (9, "Z"),
    (11, LIST),
    (13, "[B"),
    (14, "[Ljava/lang/String;"),
    (18, "[I"),
    (19, "[J"),
    (20, "B"),
    (23, "[Z"),
    (25, PERSIST),
    (28, "[D"),
];

#[derive(Default)]
struct Writer(Vec<u8>);
impl Writer {
    fn put(&mut self, bytes: &[u8]) -> Result<()> {
        ensure!(bytes.len() <= MAX - self.0.len(), "Parcel 資料超過 4 MiB");
        self.0.extend_from_slice(bytes);
        Ok(())
    }
    fn word(&mut self, n: u32) -> Result<()> {
        self.put(&n.to_le_bytes())
    }
    fn pad(&mut self) -> Result<()> {
        self.put(&[0; 3][..self.0.len().wrapping_neg() & 3])
    }
    fn text(&mut self, chars: &[u16]) -> Result<()> {
        self.word(u32::try_from(chars.len())?)?;
        for c in chars {
            self.put(&c.to_le_bytes())?;
        }
        self.put(&[0, 0])?;
        self.pad()
    }
    fn value(&mut self, app: &App, ty: &str, bits: u64, depth: usize) -> Result<()> {
        let id = bits as u32;
        if ty.starts_with(['L', '[']) {
            if id == 0 {
                return self.word(u32::MAX);
            }
            let o = app.obj(id)?;
            if let Some(&(kind, _)) = reflection::BOXES.iter().find(|(_, t)| *t == o.ty) {
                let raw = if kind == "Z" {
                    u64::from(o.text == "true")
                } else {
                    o.scalar
                };
                return self.value(app, kind, raw, depth);
            }
            return self.typed(app, &o.ty, bits, depth);
        }
        self.typed(app, ty, bits, depth)
    }
    // Android 9 的受限平台 Parcelable。只按固定資料欄位複製，不載入對端類別。
    fn intent(&mut self, app: &App, id: u32, depth: usize) -> Result<()> {
        ensure!(depth <= 32, "Intent 巢狀過深");
        let data = app.intent(id)?;
        ensure!(
            data.clip == 0 && data.identifier == 0,
            "尚未支援此 Intent 的剪貼資料或識別碼"
        );
        let string = |w: &mut Self, s: u32| w.write(app, STRING, s.into(), depth);
        string(self, data.action)?;
        self.word(u32::from(data.uri != 0))?;
        if data.uri != 0 {
            self.text(&app.obj(data.uri)?.text.encode_utf16().collect::<Vec<_>>())?;
        }
        string(self, data.mime)?;
        self.word(data.flags)?;
        string(self, data.package)?;
        if data.component == 0 {
            self.word(u32::MAX)?;
        } else {
            let c = app.obj(data.component)?;
            ensure!(c.ty == activity::COMPONENT && c.listener != 0, "無效的元件");
            string(self, c.listener)?;
            self.text(&c.text.encode_utf16().collect::<Vec<_>>())?;
        }
        self.word(0)?; // 無來源邊界
        let categories: &[u32] = if data.categories == 0 {
            &[]
        } else {
            &app.obj(data.categories)?.items
        };
        ensure!(categories.len() <= 65536, "Intent 類別過多");
        self.word(categories.len() as u32)?;
        for &item in categories {
            string(self, item)?;
        }
        self.word(u32::from(data.selector != 0))?;
        if data.selector != 0 {
            self.intent(app, data.selector, depth + 1)?;
        }
        self.word(0)?; // 無 ClipData
        self.word((-2i32) as u32)?; // USER_CURRENT
        self.write(app, BUNDLE, data.extras.into(), depth + 1)
    }
    fn parcelable(&mut self, app: &App, id: u32, depth: usize) -> Result<()> {
        ensure!(depth <= 32, "Parcelable 巢狀過深");
        if id == 0 {
            return self.word(u32::MAX);
        }
        let ty = app.obj(id)?.ty.as_str();
        let name = ty
            .strip_prefix('L')
            .and_then(|s| s.strip_suffix(';'))
            .context("Parcelable 名稱無效")?
            .replace('/', ".");
        self.text(&name.encode_utf16().collect::<Vec<_>>())?;
        self.parcelable_body(app, id, depth)
    }
    fn parcelable_body(&mut self, app: &App, id: u32, depth: usize) -> Result<()> {
        let obj = app.obj(id)?;
        match obj.ty.as_str() {
            activity::INTENT => self.intent(app, id, depth),
            services::HANDLE => self.word(obj.scalar as u32),
            power::WORK => {
                let n = u32::try_from(obj.items.len())?;
                self.word(n)?;
                self.word(if n == 0 { u32::MAX } else { n })?;
                for &uid in &obj.items {
                    self.word(uid)?;
                }
                self.word(u32::MAX)?; // 沒有套件名稱
                self.word(u32::MAX) // 沒有工作鏈
            }
            services::ACCOUNT => {
                let [name, kind] = obj.items.as_slice() else {
                    bail!("未初始化的帳戶值");
                };
                self.write(app, STRING, (*name).into(), depth)?;
                self.write(app, STRING, (*kind).into(), depth)?;
                self.word(u32::MAX) // 單純資料值沒有 accessId
            }
            BUNDLE => self.write(app, BUNDLE, id.into(), depth),
            ty => bail!("不支援的 Parcelable 型別 {ty}"),
        }
    }
    fn typed(&mut self, app: &App, ty: &str, bits: u64, depth: usize) -> Result<()> {
        if matches!(
            ty,
            activity::INTENT | services::ACCOUNT | power::WORK | services::HANDLE
        ) {
            self.word(4)?;
            return self.parcelable(app, bits as u32, depth);
        }
        if matches!(
            ty,
            "[Landroid/os/Parcelable;"
                | "[Landroid/accounts/Account;"
                | "[Landroid/content/Intent;"
                | "[Landroid/os/Bundle;"
        ) {
            let values = &app.obj(bits as u32)?.items;
            ensure!(values.len() <= 65536, "Parcelable 陣列過長");
            self.word(16)?;
            self.word(values.len() as u32)?;
            for &id in values {
                self.parcelable(app, id, depth + 1)?;
            }
            return Ok(());
        }
        let tag = KINDS
            .iter()
            .find(|(k, t)| *k >= 0 && *t == ty)
            .with_context(|| format!("尚未支援 Parcel 值 {ty}"))?
            .0;
        self.word(tag as u32)?;
        self.write(app, ty, bits, depth)
    }
    fn write(&mut self, app: &App, ty: &str, bits: u64, depth: usize) -> Result<()> {
        ensure!(depth <= 32, "Parcel 巢狀過深");
        let id = bits as u32;
        if ty.len() == 1 {
            return if matches!(ty, "J" | "D") {
                self.put(&bits.to_le_bytes())
            } else {
                self.word(id)
            };
        }
        if id == 0 {
            return self.word(u32::MAX);
        }
        let o = app.obj(id)?;
        match ty {
            STRING => {
                if let Some(Some(raw)) = app.string_units.get(&id) {
                    self.text(raw)
                } else {
                    self.text(&o.text.encode_utf16().collect::<Vec<_>>())
                }
            }
            BUNDLE | PERSIST => {
                if o.fields.is_empty() {
                    return self.word(0);
                }
                let offset = self.0.len();
                self.word(0)?;
                self.word(MAGIC)?;
                self.word(o.fields.len() as u32)?;
                let mut fields = o.fields.iter().collect::<Vec<_>>();
                fields.sort_by_cached_key(|(k, _)| services::string_hash(&k.name) as i32);
                for (k, v) in fields {
                    self.text(&k.name.encode_utf16().collect::<Vec<_>>())?;
                    self.value(app, &k.sig, *v, depth + 1)?;
                }
                let n = (self.0.len() - offset - 8) as u32;
                self.0[offset..offset + 4].copy_from_slice(&n.to_le_bytes());
                Ok(())
            }
            "[B" => self.bytes(&o.bytes),
            LIST | "[I" | "[J" | "[D" | "[Z" | "[Ljava/lang/String;" => {
                self.word(o.items.len() as u32)?;
                for (i, &item) in o.items.iter().enumerate() {
                    match ty {
                        LIST => self.value(app, "Ljava/lang/Object;", item.into(), depth + 1)?,
                        "[Ljava/lang/String;" => self.write(app, STRING, item.into(), depth + 1)?,
                        "[J" | "[D" => {
                            self.word(item)?;
                            self.word(*o.high_words.get(i).context("缺少高位")?)?;
                        }
                        _ => self.word(item)?,
                    }
                }
                Ok(())
            }
            _ => bail!("尚未支援 Parcel 寫入 {ty}"),
        }
    }
    fn bytes(&mut self, bytes: &[u8]) -> Result<()> {
        self.word(bytes.len() as u32)?;
        self.put(bytes)?;
        self.pad()
    }
}

struct Reader<'a>(&'a [u8]);
pub(super) fn transfer(from: &App, to: &mut App, ty: &str, id: u32) -> Result<u32> {
    if id == 0 {
        return Ok(0);
    }
    let mut w = Writer::default();
    if ty == activity::INTENT {
        w.intent(from, id, 0)?;
    } else {
        w.write(from, ty, id.into(), 0)?;
    }
    let mut r = Reader(&w.0);
    let out = if ty == activity::INTENT {
        r.intent(to, 0)?
    } else {
        r.read(to, ty, 0)? as u32
    };
    ensure!(r.0.is_empty(), "跨套件資料未讀完");
    Ok(out)
}
impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Result<&'a [u8]> {
        let (out, rest) = self.0.split_at_checked(n).context("Parcel 資料截斷")?;
        self.0 = rest;
        Ok(out)
    }
    fn word(&mut self) -> Result<u32> {
        Ok(u32::from_le_bytes(self.take(4)?.try_into()?))
    }
    fn intent(&mut self, app: &mut App, depth: usize) -> Result<u32> {
        ensure!(depth <= 32, "Intent 巢狀過深");
        let string = |r: &mut Self, app: &mut App| r.read(app, STRING, depth).map(|x| x as u32);
        let action = string(self, app)?;
        let uri = match self.word()? {
            0 => 0,
            1 => {
                let text = string(self, app)?;
                app.named(settings::URI, &app.obj(text)?.text.clone())?
            }
            _ => bail!("未支援的 Intent URI 格式"),
        };
        let mime = string(self, app)?;
        let flags = self.word()?;
        let package = string(self, app)?;
        let owner = string(self, app)?;
        let component = if owner == 0 {
            0
        } else {
            let class = string(self, app)?;
            let c = app.named(activity::COMPONENT, &app.obj(class)?.text.clone())?;
            app.obj_mut(c)?.listener = owner;
            c
        };
        ensure!(self.word()? == 0, "尚未支援 Intent 來源邊界");
        let count = self.word()? as usize;
        ensure!(
            count <= 65536 && count <= self.0.len() / 4,
            "Intent 類別數量無效"
        );
        let categories = if count == 0 {
            0
        } else {
            app.charge(count * 4)?;
            let set = app.named("Ljava/util/HashSet;", "")?;
            for _ in 0..count {
                let item = string(self, app)?;
                ensure!(item != 0, "Intent 類別不可為空");
                app.obj_mut(set)?.items.push(item);
            }
            set
        };
        let selector = match self.word()? {
            0 => 0,
            1 => self.intent(app, depth + 1)?,
            _ => bail!("Intent 選擇器標記無效"),
        };
        ensure!(self.word()? == 0, "尚未支援 Intent 剪貼資料");
        ensure!(self.word()? as i32 == -2, "不支援跨使用者傳遞 Intent");
        let extras = self.read(app, BUNDLE, depth + 1)? as u32;
        let data = activity::Intent {
            action,
            uri,
            mime,
            flags,
            package,
            component,
            categories,
            selector,
            extras,
            ..Default::default()
        };
        let id = app.named(activity::INTENT, "")?;
        app.navigation.intents.insert(id, data);
        Ok(id)
    }
    fn work_source(&mut self, app: &mut App) -> Result<u32> {
        let n = self.word()? as usize;
        let capacity = match self.word()? {
            u32::MAX => 0,
            x => x as usize,
        };
        ensure!(
            n <= capacity && capacity <= 65536 && capacity <= self.0.len() / 4,
            "工作來源 UID 陣列長度無效"
        );
        app.charge(n * 4)?;
        let mut values = Vec::with_capacity(n);
        for i in 0..capacity {
            let uid = self.word()?;
            if i < n {
                values.push(uid);
            }
        }
        ensure!(
            self.word()? == u32::MAX && self.word()? == u32::MAX,
            "尚未支援具名工作來源或工作鏈"
        );
        ensure!(
            values.windows(2).all(|p| (p[0] as i32) < (p[1] as i32)),
            "工作來源 UID 順序無效"
        );
        let id = app.named(power::WORK, "")?;
        app.obj_mut(id)?.items = values;
        Ok(id)
    }
    fn parcelable(&mut self, app: &mut App, depth: usize) -> Result<u32> {
        let class = self.read(app, STRING, depth)? as u32;
        if class == 0 {
            return Ok(0);
        }
        match app.obj(class)?.text.as_str() {
            "android.content.Intent" => self.intent(app, depth),
            "android.os.UserHandle" => app.user_handle(self.word()?),
            "android.os.WorkSource" => self.work_source(app),
            "android.os.Bundle" => Ok(self.read(app, BUNDLE, depth)? as u32),
            "android.accounts.Account" => {
                let name = self.read(app, STRING, depth)? as u32;
                let kind = self.read(app, STRING, depth)? as u32;
                ensure!(self.read(app, STRING, depth)? == 0, "不支援帳戶授權識別碼");
                let id = app.named(services::ACCOUNT, "")?;
                app.account(
                    &Member::new(
                        services::ACCOUNT,
                        "<init>",
                        "(Ljava/lang/String;Ljava/lang/String;)V",
                    ),
                    &[id, name, kind],
                )?;
                Ok(id)
            }
            _ => bail!("不支援的 Parcelable 型別"),
        }
    }
    fn value(&mut self, app: &mut App, depth: usize) -> Result<(&'static str, u64)> {
        let kind = self.word()? as i32;
        if kind == 4 {
            return Ok((
                "Landroid/os/Parcelable;",
                self.parcelable(app, depth)?.into(),
            ));
        }
        if kind == 16 {
            let ty = "[Landroid/os/Parcelable;";
            let n = self.word()?;
            if n == u32::MAX {
                return Ok((ty, 0));
            }
            let n = n as usize;
            ensure!(
                n <= 65536 && n <= self.0.len() / 4,
                "Parcelable 陣列長度無效"
            );
            let array = app.array(ty, n)?;
            for i in 0..n {
                let item = self.parcelable(app, depth + 1)?;
                app.obj_mut(array)?.items[i] = item;
            }
            return Ok((ty, array.into()));
        }
        let ty = KINDS
            .iter()
            .find(|(k, _)| *k == kind)
            .with_context(|| format!("未知 Parcel 型別 {kind}"))?
            .1;
        Ok((
            ty,
            if kind < 0 {
                0
            } else {
                self.read(app, ty, depth)?
            },
        ))
    }
    fn read(&mut self, app: &mut App, ty: &str, depth: usize) -> Result<u64> {
        ensure!(depth <= 32, "Parcel 巢狀過深");
        if ty.len() == 1 {
            return Ok(if matches!(ty, "J" | "D") {
                u64::from_le_bytes(self.take(8)?.try_into()?)
            } else {
                self.word()?.into()
            });
        }
        let n = self.word()?;
        if n == u32::MAX {
            return Ok(0);
        }
        let n = n as usize;
        ensure!(n <= MAX, "Parcel 長度無效");
        let id = match ty {
            STRING => {
                let bytes = self.take(((n + 1) * 2).next_multiple_of(4))?;
                ensure!(bytes[n * 2..n * 2 + 2] == [0, 0], "Parcel 字串無結尾");
                let raw = bytes[..n * 2]
                    .chunks_exact(2)
                    .map(|p| u16::from_le_bytes([p[0], p[1]]))
                    .collect();
                app.raw_utf16_string(raw)?
            }
            BUNDLE | PERSIST => {
                let bundle = app.named(ty, "")?;
                if n > 0 {
                    ensure!(
                        n % 4 == 0 && matches!(self.word()?, MAGIC | 0x4c444e44),
                        "Bundle 標頭無效"
                    );
                    let mut data = Reader(self.take(n)?);
                    let count = data.word()? as usize;
                    ensure!(
                        count <= 65536 && count <= data.0.len() / 8,
                        "Bundle 筆數無效"
                    );
                    for _ in 0..count {
                        let key = data.read(app, STRING, depth + 1)? as u32;
                        ensure!(key != 0, "Bundle 鍵為空");
                        let (t, v) = data.value(app, depth + 1)?;
                        let k = Member::new(BUNDLE, &app.obj(key)?.text, t);
                        ensure!(
                            !app.obj(bundle)?.fields.contains_key(&k),
                            "重複的 Bundle 鍵"
                        );
                        app.charge(k.name.len() + k.sig.len() + 128)?;
                        app.obj_mut(bundle)?.fields.insert(k, v);
                    }
                    ensure!(data.0.is_empty(), "Bundle 長度不符");
                }
                bundle
            }
            "[B" => {
                let data = self.take(n.next_multiple_of(4))?;
                let id = app.array(ty, n)?;
                app.obj_mut(id)?.bytes.copy_from_slice(&data[..n]);
                id
            }
            LIST | "[I" | "[J" | "[D" | "[Z" | "[Ljava/lang/String;" => {
                ensure!(n <= 65536 && n <= self.0.len() / 4, "Parcel 陣列長度無效");
                let id = if ty == LIST {
                    app.charge(n * 4)?;
                    app.named(ty, "")?
                } else {
                    app.array(ty, n)?
                };
                for i in 0..n {
                    if ty == LIST {
                        let (t, bits) = self.value(app, depth + 1)?;
                        let value = app.box_result(t, bits)?;
                        app.obj_mut(id)?.items.push(value);
                    } else {
                        let low = if ty == "[Ljava/lang/String;" {
                            self.read(app, STRING, depth + 1)? as u32
                        } else {
                            self.word()?
                        };
                        app.obj_mut(id)?.items[i] = low;
                        if matches!(ty, "[J" | "[D") {
                            app.obj_mut(id)?.high_words[i] = self.word()?;
                        }
                    }
                }
                id
            }
            _ => bail!("尚未支援 Parcel 讀取 {ty}"),
        };
        Ok(id.into())
    }
}

fn kind(name: &str) -> Option<&'static str> {
    Some(match name {
        "Int" => "I",
        "Long" => "J",
        "Byte" => "B",
        "Boolean" => "Z",
        "Float" => "F",
        "Double" => "D",
        "String" => STRING,
        "ByteArray" => "[B",
        "IntArray" => "[I",
        "LongArray" => "[J",
        "DoubleArray" => "[D",
        "BooleanArray" => "[Z",
        "StringArray" => "[Ljava/lang/String;",
        "Bundle" => BUNDLE,
        "PersistableBundle" => PERSIST,
        _ => return None,
    })
}
impl App {
    // 僅同一執行環境可回呼應用程式的 Parcelable。跨套件 transfer 仍只接受平台格式。
    fn write_parcelable(&mut self, id: u32, value: u32, flags: u32, typed: bool) -> Result<u64> {
        let mut w = Writer::default();
        if value == 0 {
            w.word(if typed { 0 } else { u32::MAX })?;
            return self.parcel_put(id, &w.0);
        }
        if !self.is_type(value, PARCELABLE)? {
            return self.exception(BAD, "物件未實作 Parcelable");
        }
        let ty = self.obj(value)?.ty.clone();
        if typed {
            w.word(1)?;
        }
        if matches!(
            ty.as_str(),
            activity::INTENT | services::ACCOUNT | BUNDLE | power::WORK | services::HANDLE
        ) {
            if typed {
                w.parcelable_body(self, value, 0)?;
            } else {
                w.parcelable(self, value, 0)?;
            }
            return self.parcel_put(id, &w.0);
        }
        if !typed {
            let name = dex::unqualified(&ty);
            let name = name
                .strip_prefix('L')
                .and_then(|s| s.strip_suffix(';'))
                .context("Parcelable 名稱無效")?
                .replace('/', ".");
            w.text(&name.encode_utf16().collect::<Vec<_>>())?;
        }
        self.parcel_put(id, &w.0)?;
        self.invoke(
            &Member::new(PARCELABLE, "writeToParcel", "(Landroid/os/Parcel;I)V"),
            &[value, id, flags],
            0x72,
        )
    }
    fn create_parcelable(&mut self, id: u32, creator: u32, loader: Option<u32>) -> Result<u64> {
        if creator == 0 || !self.is_type(creator, CREATOR)? {
            return self.exception(BAD, "缺少有效的 Parcelable.Creator");
        }
        if let Some(loader) = loader
            && self.is_type(creator, CLASS_CREATOR)?
        {
            self.invoke(
                &Member::new(
                    CLASS_CREATOR,
                    "createFromParcel",
                    "(Landroid/os/Parcel;Ljava/lang/ClassLoader;)Ljava/lang/Object;",
                ),
                &[creator, id, loader],
                0x72,
            )
        } else {
            self.invoke(
                &Member::new(
                    CREATOR,
                    "createFromParcel",
                    "(Landroid/os/Parcel;)Ljava/lang/Object;",
                ),
                &[creator, id],
                0x72,
            )
        }
    }
    fn read_parcelable(&mut self, id: u32, loader: u32) -> Result<u64> {
        let pos = self.obj(id)?.scalar;
        let name = self.parcel_read(id, STRING)? as u32;
        if name == 0 {
            return Ok(0);
        }
        if self.obj(name)?.text == "android.app.PendingIntent" {
            return self.read_pending_token(id).map(u64::from);
        }
        if matches!(
            self.obj(name)?.text.as_str(),
            "android.accounts.Account"
                | "android.content.Intent"
                | "android.os.Bundle"
                | "android.os.WorkSource"
                | "android.os.UserHandle"
        ) {
            self.obj_mut(id)?.scalar = pos;
            return self.parcel_read(id, "parcelable");
        }
        let class = self.class_by_name(name, false, loader)?;
        let ty = self.obj(class)?.text.clone();
        if !self.subtype(ty.clone(), PARCELABLE)? {
            return self.exception(BAD, "指定類別未實作 Parcelable");
        }
        let Some((field, flags)) = self.lookup_field(&ty, "CREATOR", true, true)? else {
            return self.exception(BAD, "找不到公開 CREATOR");
        };
        if flags & 8 == 0 || !self.subtype(field.sig.clone(), CREATOR)? {
            return self.exception(BAD, "CREATOR 必須是靜態 Parcelable.Creator");
        }
        self.initialize(&field.owner)?;
        let creator = self.static_field(&field)? as u32;
        let out = self.create_parcelable(id, creator, Some(loader))? as u32;
        if out != 0 && !self.is_type(out, &ty)? {
            return self.exception(BAD, "CREATOR 傳回型別不符");
        }
        Ok(out.into())
    }
    fn parcel_word(&mut self, id: u32, n: u32) -> Result<()> {
        self.parcel_put(id, &n.to_le_bytes()).map(|_| ())
    }
    // 使用原有 Parcel 游標，讓自訂 writeToParcel 可定位和回填長度。
    fn parcel_bundle(&mut self, id: u32, value: u32, depth: usize) -> Result<u64> {
        ensure!(depth <= 32, "Bundle 巢狀過深");
        if value == 0 {
            return self.parcel_put(id, &u32::MAX.to_le_bytes());
        }
        let obj = self.obj(value)?;
        ensure!(
            matches!(obj.ty.as_str(), BUNDLE | PERSIST),
            "Bundle 型別錯誤"
        );
        ensure!(obj.fields.len() <= 65536, "Bundle 欄位過多");
        if obj.fields.is_empty() {
            return self.parcel_put(id, &0u32.to_le_bytes());
        }
        let mut fields: Vec<_> = obj.fields.iter().map(|(k, v)| (k.clone(), *v)).collect();
        fields.sort_by_cached_key(|(k, _)| services::string_hash(&k.name) as i32);
        let offset = self.obj(id)?.scalar as usize;
        self.parcel_word(id, 0)?;
        self.parcel_word(id, MAGIC)?;
        self.parcel_word(id, fields.len() as u32)?;
        for (key, bits) in fields {
            let mut w = Writer::default();
            w.text(&key.name.encode_utf16().collect::<Vec<_>>())?;
            self.parcel_put(id, &w.0)?;
            self.parcel_local_value(id, &key.sig, bits, depth + 1)?;
        }
        let end = self.obj(id)?.scalar as usize;
        ensure!(
            end >= offset + 12 && end <= self.obj(id)?.bytes.len(),
            "Bundle 回呼位置無效"
        );
        self.obj_mut(id)?.scalar = offset as u64;
        self.parcel_word(id, (end - offset - 8) as u32)?;
        self.obj_mut(id)?.scalar = end as u64;
        Ok(0)
    }
    fn parcel_local_value(&mut self, id: u32, ty: &str, bits: u64, depth: usize) -> Result<u64> {
        ensure!(depth <= 32, "Parcel 巢狀過深");
        let value = bits as u32;
        if value != 0 && ty.starts_with(['L', '[']) {
            let actual = self.obj(value)?.ty.clone();
            match actual.as_str() {
                BUNDLE | PERSIST => {
                    self.parcel_word(id, if actual == BUNDLE { 3 } else { 25 })?;
                    return self.parcel_bundle(id, value, depth);
                }
                SPARSE => {
                    let rows = self.sparse.get(&value).context("稀疏陣列未初始化")?;
                    ensure!(rows.len() <= 65536, "稀疏陣列過長");
                    let rows = rows.clone();
                    self.parcel_word(id, 12)?;
                    self.parcel_word(id, rows.len() as u32)?;
                    for (k, v) in rows {
                        self.parcel_word(id, k as u32)?;
                        self.parcel_local_value(id, "Ljava/lang/Object;", v, depth + 1)?;
                    }
                    return Ok(0);
                }
                LIST => {
                    let items = &self.obj(value)?.items;
                    ensure!(items.len() <= 65536, "Parcel 清單過長");
                    let items = items.clone();
                    self.parcel_word(id, 11)?;
                    self.parcel_word(id, items.len() as u32)?;
                    for v in items {
                        self.parcel_local_value(id, "Ljava/lang/Object;", v.into(), depth + 1)?;
                    }
                    return Ok(0);
                }
                _ if self.is_type(value, PARCELABLE)? => {
                    self.parcel_word(id, 4)?;
                    return self.write_parcelable(id, value, 0, false);
                }
                _ if actual.starts_with("[L") && self.is_type(value, PARCEL_ARRAY)? => {
                    self.parcel_word(id, 16)?;
                    return self.parcel_array(id, value, 0, false);
                }
                _ => (),
            }
        }
        let mut w = Writer::default();
        w.value(self, ty, bits, depth)?;
        self.parcel_put(id, &w.0)
    }
    fn parcel_array(&mut self, id: u32, value: u32, flags: u32, typed: bool) -> Result<u64> {
        if value == 0 {
            return self.parcel_put(id, &u32::MAX.to_le_bytes());
        }
        ensure!(self.is_type(value, PARCEL_ARRAY)?, "需要 Parcelable 陣列");
        let items = self.obj(value)?.items.clone();
        ensure!(items.len() <= 65536, "Parcelable 陣列過長");
        self.parcel_word(id, items.len() as u32)?;
        for v in items {
            self.write_parcelable(id, v, flags, typed)?;
        }
        Ok(0)
    }
    fn parcel_count(&mut self, id: u32, width: usize) -> Result<Option<usize>> {
        let n = self.parcel_read(id, "I")? as u32;
        if n == u32::MAX {
            return Ok(None);
        }
        let o = self.obj(id)?;
        let n = n as usize;
        ensure!(
            n <= 65536 && n <= (o.bytes.len() - o.scalar as usize) / width,
            "Parcel 容器長度無效"
        );
        Ok(Some(n))
    }
    pub(super) fn read_local_bundle(
        &mut self,
        id: u32,
        ty: &str,
        loader: u32,
        depth: usize,
    ) -> Result<u32> {
        ensure!(depth <= 32, "Bundle 巢狀過深");
        let len = self.parcel_read(id, "I")? as u32;
        if len == u32::MAX {
            return Ok(0);
        }
        let bundle = self.named(ty, "")?;
        self.obj_mut(bundle)?.listener = loader;
        if len == 0 {
            return Ok(bundle);
        }
        ensure!(
            len % 4 == 0 && matches!(self.parcel_read(id, "I")? as u32, MAGIC | 0x4c444e44),
            "Bundle 標頭無效"
        );
        let o = self.obj(id)?;
        let end = o.scalar + u64::from(len);
        ensure!(end <= o.bytes.len() as u64, "Bundle 截斷");
        let n = self.parcel_count(id, 8)?.context("缺少 Bundle 資料")?;
        ensure!(n <= (len as usize - 4) / 8, "Bundle 欄位數量無效");
        let mut keys = std::collections::HashSet::new();
        for _ in 0..n {
            let key = self.parcel_read(id, STRING)? as u32;
            ensure!(key != 0, "Bundle 鍵為空");
            let key = self.obj(key)?.text.clone();
            ensure!(keys.insert(key.clone()), "重複的 Bundle 鍵");
            let (kind, bits) = self.read_local_value(id, loader, depth + 1)?;
            ensure!(self.obj(id)?.scalar <= end, "Bundle 欄位超出範圍");
            self.charge(key.len() + kind.len() + 128)?;
            self.obj_mut(bundle)?
                .fields
                .insert(Member::new(BUNDLE, &key, kind), bits);
        }
        ensure!(self.obj(id)?.scalar == end, "Bundle 長度不符");
        Ok(bundle)
    }
    fn read_local_value(
        &mut self,
        id: u32,
        loader: u32,
        depth: usize,
    ) -> Result<(&'static str, u64)> {
        ensure!(depth <= 32, "Parcel 巢狀過深");
        let tag = self.parcel_read(id, "I")? as i32;
        let (ty, value) = match tag {
            -1 => ("Ljava/lang/Object;", 0),
            3 | 25 => {
                let ty = if tag == 3 { BUNDLE } else { PERSIST };
                (ty, self.read_local_bundle(id, ty, loader, depth)?.into())
            }
            4 => (PARCELABLE, self.read_parcelable(id, loader)?),
            11 | 12 => {
                let ty = if tag == 11 { LIST } else { SPARSE };
                let Some(n) = self.parcel_count(id, if tag == 11 { 4 } else { 8 })? else {
                    return Ok((ty, 0));
                };
                let out = self.named(ty, "")?;
                self.charge(n * if tag == 11 { 4 } else { 16 })?;
                let mut rows = Vec::new();
                for _ in 0..n {
                    let k = if tag == 12 {
                        self.parcel_read(id, "I")? as i32 as i64
                    } else {
                        0
                    };
                    let (t, bits) = self.read_local_value(id, loader, depth + 1)?;
                    let v = self.box_result(t, bits)?;
                    if tag == 11 {
                        self.obj_mut(out)?.items.push(v);
                    } else {
                        rows.push((k, v.into()));
                    }
                }
                if tag == 12 {
                    rows.sort_by_key(|p| p.0);
                    ensure!(
                        rows.windows(2).all(|w| w[0].0 != w[1].0),
                        "稀疏陣列出現重複鍵"
                    );
                    self.sparse.insert(out, rows);
                }
                (ty, out.into())
            }
            16 => (PARCEL_ARRAY, self.read_parcel_array(id, loader)?),
            _ => {
                let ty = KINDS
                    .iter()
                    .find(|(k, _)| *k == tag)
                    .with_context(|| format!("未知 Parcel 型別 {tag}"))?
                    .1;
                (ty, self.parcel_read(id, ty)?)
            }
        };
        Ok((ty, value))
    }
    fn read_typed(&mut self, id: u32, creator: u32) -> Result<u64> {
        if self.parcel_read(id, "I")? == 0 {
            return Ok(0);
        }
        self.create_parcelable(id, creator, None)
    }
    fn typed_sequence(
        &mut self,
        id: u32,
        creator: u32,
        target: Option<u32>,
        list: bool,
    ) -> Result<u64> {
        let Some(n) = self.parcel_count(id, 4)? else {
            if target.is_some() {
                return self.exception("Ljava/lang/RuntimeException;", "陣列長度不符");
            }
            return Ok(0);
        };
        if creator == 0 || !self.is_type(creator, CREATOR)? {
            return self.exception(BAD, "缺少有效的 Parcelable.Creator");
        }
        let dest = if let Some(a) = target {
            a
        } else if list {
            self.charge(n * 4)?;
            self.named(LIST, "")?
        } else {
            self.invoke(
                &Member::new(CREATOR, "newArray", "(I)[Ljava/lang/Object;"),
                &[creator, n as u32],
                0x72,
            )? as u32
        };
        if dest == 0 {
            return self.exception(BAD, "缺少接收物件的陣列");
        }
        let ty = self.obj(dest)?.ty.clone();
        if !list && (!ty.starts_with("[L") || self.obj(dest)?.items.len() != n) {
            return self.exception("Ljava/lang/RuntimeException;", "陣列型別或長度不符");
        }
        for index in 0..n {
            let value = self.read_typed(id, creator)? as u32;
            if list {
                self.obj_mut(dest)?.items.push(value)
            } else {
                if value != 0 && !self.is_type(value, &ty[1..])? {
                    return self.exception("Ljava/lang/ArrayStoreException;", "項目不符合陣列型別");
                }
                *self
                    .obj_mut(dest)?
                    .items
                    .get_mut(index)
                    .context("陣列長度改變")? = value;
            }
        }
        Ok(if target.is_some() { 0 } else { dest.into() })
    }
    fn read_parcel_array(&mut self, id: u32, loader: u32) -> Result<u64> {
        let Some(n) = self.parcel_count(id, 4)? else {
            return Ok(0);
        };
        let a = self.array(PARCEL_ARRAY, n)?;
        for i in 0..n {
            let v = self.read_parcelable(id, loader)? as u32;
            self.obj_mut(a)?.items[i] = v;
        }
        Ok(a.into())
    }
    pub(super) fn parcel_int(&mut self, id: u32, value: u32) -> Result<()> {
        ensure!(self.obj(id)?.ty == PARCEL, "需要 Parcel");
        self.parcel_word(id, value)
    }
    pub(super) fn write_platform_parcelable(&mut self, id: u32, who: u32) -> Result<u32> {
        ensure!(self.obj(id)?.ty == PARCEL, "需要 Parcel");
        let mut w = Writer::default();
        w.parcelable_body(self, who, 0)?;
        self.parcel_put(id, &w.0)?;
        Ok(0)
    }
    pub(super) fn parcel_read(&mut self, id: u32, ty: &str) -> Result<u64> {
        let pos = self.obj(id)?.scalar as usize;
        ensure!(pos <= self.obj(id)?.bytes.len(), "Parcel 讀取位置越界");
        let bytes = std::mem::take(&mut self.obj_mut(id)?.bytes);
        let mut r = Reader(&bytes[pos..]);
        let result = if ty == "parcelable" {
            r.parcelable(self, 0).map(u64::from)
        } else if ty == power::WORK {
            r.work_source(self).map(u64::from)
        } else {
            r.read(self, ty, 0)
        };
        let end = bytes.len() - r.0.len();
        self.obj_mut(id)?.bytes = bytes;
        if result.is_ok() {
            self.obj_mut(id)?.scalar = end as u64;
        }
        result
    }
    fn parcel_put(&mut self, id: u32, bytes: &[u8]) -> Result<u64> {
        let obj = self.obj(id)?;
        let pos = obj.scalar as usize;
        ensure!(
            pos <= obj.bytes.len() && bytes.len() <= MAX - pos,
            "Parcel 寫入超限"
        );
        let end = pos + bytes.len();
        if end > obj.bytes.len() {
            self.charge(end - obj.bytes.len())?;
            self.obj_mut(id)?.bytes.resize(end, 0);
        }
        let obj = self.obj_mut(id)?;
        forget_refs(obj, pos, end);
        obj.bytes[pos..end].copy_from_slice(bytes);
        obj.scalar = end as u64;
        Ok(0)
    }
    pub(super) fn parcel_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        if name == "obtain" && sig == "()Landroid/os/Parcel;" {
            return Ok(self.named(PARCEL, "")?.into());
        }
        let (&receiver, tail) = args.split_first().context("缺少 Parcel 接收者")?;
        let bundle = m.owner != PARCEL;
        let id = if bundle {
            *tail.first().context("缺少 Parcel")?
        } else {
            receiver
        };
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少 Parcel");
        }
        let o = self.obj(id)?;
        ensure!(
            o.ty == PARCEL && o.scalar <= o.bytes.len() as u64,
            "Parcel 已回收或型別無效"
        );
        let pos = o.scalar as usize;
        let size = o.bytes.len();
        let mut w = Writer::default();
        match (name, sig, tail) {
            ("writeToParcel", "(Landroid/os/Parcel;I)V", [_, _]) if bundle => {
                return self.parcel_bundle(id, receiver, 0);
            }
            ("readFromParcel", "(Landroid/os/Parcel;)V", [_]) if bundle => {
                let source = self.read_local_bundle(id, BUNDLE, self.obj(receiver)?.listener, 0)?;
                if source == 0 {
                    return self.exception(BAD, "缺少 Bundle");
                }
                let fields = std::mem::take(&mut self.obj_mut(source)?.fields);
                self.obj_mut(receiver)?.fields = fields;
                return Ok(0);
            }
            ("recycle", "()V", []) => {
                let p = self.obj_mut(id)?;
                p.bytes = vec![];
                p.items.clear();
                p.scalar = u64::MAX;
                return Ok(0);
            }
            ("dataPosition", "()I", []) => return Ok(pos as u64),
            ("dataSize", "()I", []) => return Ok(size as u64),
            ("dataAvail", "()I", []) => return Ok((size - pos) as u64),
            ("setDataPosition", "(I)V", [n]) => {
                if *n as usize > size {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "Parcel 位置超限");
                }
                self.obj_mut(id)?.scalar = (*n).into();
                return Ok(0);
            }
            ("setDataSize", "(I)V", [n]) => {
                let n = *n as usize;
                ensure!(n <= MAX, "Parcel 長度超限");
                self.charge(n.saturating_sub(size))?;
                let p = self.obj_mut(id)?;
                if n < size {
                    forget_refs(p, n, size)
                }
                p.bytes.resize(n, 0);
                p.scalar = n.min(pos) as u64;
                return Ok(0);
            }
            ("marshall", "()[B", []) => {
                if !o.items.is_empty() {
                    return self.exception(
                        "Ljava/lang/RuntimeException;",
                        "包含 Binder 參照的 Parcel 無法匯出",
                    );
                }
                let output = self.array("[B", size)?;
                self.obj_mut(output)?.bytes = self.obj(id)?.bytes.clone();
                return Ok(output.into());
            }
            ("unmarshall" | "writeByteArray", "([BII)V", [buf, start, len]) => {
                let start = *start as usize;
                let len = *len as usize;
                let bytes = &self.obj(*buf)?.bytes;
                if start > bytes.len() || len > bytes.len() - start {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "Parcel 來源越界",
                    );
                }
                let bytes = &bytes[start..start + len];
                if name == "unmarshall" {
                    let data = bytes.to_vec();
                    self.charge(data.len())?;
                    let p = self.obj_mut(id)?;
                    p.items.clear();
                    p.bytes = data;
                    p.scalar = len as u64;
                    return Ok(0);
                }
                w.bytes(bytes)?;
            }
            ("writeStringList", "(Ljava/util/List;)V", [source]) => {
                if *source == 0 {
                    w.word(u32::MAX)?;
                } else {
                    let count = self.invoke(
                        &Member::new("Ljava/util/List;", "size", "()I"),
                        &[*source],
                        0x72,
                    )? as u32;
                    ensure!(count <= 65536, "Parcel 字串清單過長");
                    w.word(count)?;
                    let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
                    for i in 0..count {
                        let v = self.invoke(&get, &[*source, i], 0x72)? as u32;
                        if v != 0 && self.obj(v)?.ty != STRING {
                            return self
                                .exception("Ljava/lang/ClassCastException;", "清單元素不是字串");
                        }
                        w.write(self, STRING, v.into(), 0)?;
                    }
                }
            }
            ("createStringArrayList", "()Ljava/util/ArrayList;", []) => {
                let array = self.parcel_read(id, "[Ljava/lang/String;")? as u32;
                if array == 0 {
                    return Ok(0);
                }
                let list = self.named(LIST, "")?;
                self.obj_mut(list)?.items = std::mem::take(&mut self.obj_mut(array)?.items);
                return Ok(list.into());
            }
            ("readStringList", "(Ljava/util/List;)V", [target]) => {
                let method = |name: &str, sig: &str| Member::new("Ljava/util/List;", name, sig);
                let old = self.invoke(&method("size", "()I"), &[*target], 0x72)? as u32;
                ensure!(old <= 65536, "目標字串清單過長");
                let array = self.parcel_read(id, "[Ljava/lang/String;")? as u32;
                let count = if array == 0 {
                    0
                } else {
                    self.obj(array)?.items.len() as u32
                };
                let set = method("set", "(ILjava/lang/Object;)Ljava/lang/Object;");
                let add = method("add", "(Ljava/lang/Object;)Z");
                let remove = method("remove", "(I)Ljava/lang/Object;");
                for i in 0..count {
                    let item = self.obj(array)?.items[i as usize];
                    if i < old {
                        self.invoke(&set, &[*target, i, item], 0x72)?;
                    } else {
                        self.invoke(&add, &[*target, item], 0x72)?;
                    }
                }
                for _ in count..old {
                    self.invoke(&remove, &[*target, count], 0x72)?;
                }
                return Ok(0);
            }
            (
                "writeParcelable" | "writeTypedObject",
                "(Landroid/os/Parcelable;I)V",
                [value, flags],
            ) => {
                return self.write_parcelable(id, *value, *flags, name == "writeTypedObject");
            }
            ("readParcelable", "(Ljava/lang/ClassLoader;)Landroid/os/Parcelable;", [loader]) => {
                return self.read_parcelable(id, *loader);
            }
            (
                "readTypedObject",
                "(Landroid/os/Parcelable$Creator;)Ljava/lang/Object;",
                [creator],
            ) => {
                return self.read_typed(id, *creator);
            }
            (
                "createTypedArray",
                "(Landroid/os/Parcelable$Creator;)[Ljava/lang/Object;",
                [creator],
            ) => return self.typed_sequence(id, *creator, None, false),
            (
                "readTypedArray",
                "([Ljava/lang/Object;Landroid/os/Parcelable$Creator;)V",
                [array, creator],
            ) => return self.typed_sequence(id, *creator, Some(*array), false),
            (
                "createTypedArrayList",
                "(Landroid/os/Parcelable$Creator;)Ljava/util/ArrayList;",
                [creator],
            ) => return self.typed_sequence(id, *creator, None, true),
            (
                "writeTypedList",
                "(Ljava/util/List;)V" | "(Ljava/util/List;I)V",
                [list, rest @ ..],
            ) => {
                if *list == 0 {
                    return self.parcel_put(id, &u32::MAX.to_le_bytes());
                }
                let size = self.invoke(
                    &Member::new("Ljava/util/List;", "size", "()I"),
                    &[*list],
                    0x72,
                )? as u32;
                ensure!(size <= 65536, "Parcel 清單過長");
                self.parcel_word(id, size)?;
                let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
                for index in 0..size {
                    let v = self.invoke(&get, &[*list, index], 0x72)? as u32;
                    self.write_parcelable(id, v, rest.first().copied().unwrap_or(0), true)?;
                }
                return Ok(0);
            }
            ("writeBundle", "(Landroid/os/Bundle;)V", [value])
            | ("writePersistableBundle", "(Landroid/os/PersistableBundle;)V", [value]) => {
                return self.parcel_bundle(id, *value, 0);
            }
            (
                "readBundle",
                "()Landroid/os/Bundle;" | "(Ljava/lang/ClassLoader;)Landroid/os/Bundle;",
                _,
            )
            | (
                "readPersistableBundle",
                "()Landroid/os/PersistableBundle;"
                | "(Ljava/lang/ClassLoader;)Landroid/os/PersistableBundle;",
                _,
            ) => {
                let ty = if name == "readBundle" {
                    BUNDLE
                } else {
                    PERSIST
                };
                return self
                    .read_local_bundle(id, ty, tail.first().copied().unwrap_or(0), 0)
                    .map(u64::from);
            }
            (
                "writeParcelableArray" | "writeTypedArray",
                "([Landroid/os/Parcelable;I)V",
                [value, flags],
            ) => return self.parcel_array(id, *value, *flags, name == "writeTypedArray"),
            (
                "readParcelableArray",
                "(Ljava/lang/ClassLoader;)[Landroid/os/Parcelable;",
                [loader],
            ) => return self.read_parcel_array(id, *loader),
            ("writeValue", "(Ljava/lang/Object;)V", [value]) => {
                return self.parcel_local_value(id, "Ljava/lang/Object;", (*value).into(), 0);
            }
            ("readValue", "(Ljava/lang/ClassLoader;)Ljava/lang/Object;", [loader]) => {
                let (ty, bits) = self.read_local_value(id, *loader, 0)?;
                return self.box_result(ty, bits).map(u64::from);
            }
            ("writeInterfaceToken", "(Ljava/lang/String;)V", [token]) => {
                if *token == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少 Binder 介面名稱");
                }
                w.word(0x40 << 16)?;
                w.write(self, STRING, u64::from(*token), 0)?;
            }
            ("enforceInterface", "(Ljava/lang/String;)V", [token]) => {
                if *token == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少 Binder 介面名稱");
                }
                self.parcel_read(id, "I")?;
                let stored = self.parcel_read(id, STRING)? as u32;
                if stored == 0 || !self.equal(*token, stored) {
                    return self.exception("Ljava/lang/SecurityException;", "Binder 介面名稱不符");
                }
                return Ok(0);
            }
            ("writeStrongBinder", "(Landroid/os/IBinder;)V", [refer])
            | ("writeStrongInterface", "(Landroid/os/IInterface;)V", [refer]) => {
                let handle = if name == "writeStrongInterface" && *refer != 0 {
                    self.invoke(
                        &Member::new(
                            "Landroid/os/IInterface;",
                            "asBinder",
                            "()Landroid/os/IBinder;",
                        ),
                        &[*refer],
                        0x72,
                    )? as u32
                } else {
                    *refer
                };
                ensure!(
                    handle == 0 || self.is_type(handle, "Landroid/os/IBinder;")?,
                    "需要 Binder 參照"
                );
                ensure!(
                    self.obj(id)?.scalar == pos as u64,
                    "回呼期間 Parcel 位置改變"
                );
                self.parcel_put(id, &[0; LOCAL_REF])?;
                if handle != 0 {
                    ensure!(
                        self.obj(id)?.items.len() < 2048,
                        "Parcel 的 Binder 參照過多"
                    );
                    self.charge(8)?;
                    self.obj_mut(id)?.items.extend([pos as u32, handle]);
                }
                return Ok(0);
            }
            ("readStrongBinder", "()Landroid/os/IBinder;", []) => {
                if size - pos < LOCAL_REF {
                    return self.exception(BAD, "Binder 欄位長度不足");
                }
                let value = o
                    .items
                    .chunks_exact(2)
                    .find(|p| p[0] as usize == pos)
                    .map_or(0, |p| p[1]);
                self.obj_mut(id)?.scalar += LOCAL_REF as u64;
                return Ok(value.into());
            }
            ("writeNoException", "()V", []) => w.word(0)?,
            ("readException", "()V", []) => {
                let code = self.parcel_read(id, "I")?;
                ensure!(code == 0, "未支援的 Parcel 例外碼 {code}");
                return Ok(0);
            }
            _ if let Some(ty) = name.strip_prefix("write").and_then(kind)
                && sig == format!("({ty})V") =>
            {
                let bits = if matches!(ty, "D" | "J") {
                    api::pair(tail, 0)?
                } else {
                    u64::from(*tail.first().context("缺少寫入資料")?)
                };
                w.write(self, ty, bits, 0)?;
            }
            _ if let Some(ty) = name
                .strip_prefix("read")
                .or_else(|| name.strip_prefix("create"))
                .and_then(kind)
                && (sig == format!("(){ty}")
                    || (matches!(ty, BUNDLE | PERSIST)
                        && sig == format!("(Ljava/lang/ClassLoader;){ty}"))) =>
            {
                // Parcel.readAligned<T>() 在剩餘位元組不足時傳回零，不推進位置。
                // 只套用於直接讀取純量，陣列、Bundle、Binder 與內部結構仍逐欄驗證。
                let width = match ty {
                    "I" | "F" | "Z" | "B" => 4,
                    "J" | "D" => 8,
                    _ => 0,
                };
                if size - pos < width {
                    return Ok(0);
                }
                return self.parcel_read(id, ty);
            }
            _ => bail!("尚未支援 Parcel {name}{sig}"),
        }
        self.parcel_put(id, &w.0)
    }
}
