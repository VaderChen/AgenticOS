//! 只索引已用到的類別。方法參照包含完整原型，避免多載或跨 DEX 時誤呼叫。
use super::*;

#[derive(Clone, Hash, Eq, PartialEq, Debug)]
pub struct Member {
    pub owner: String,
    pub name: String,
    pub sig: String,
}
impl Member {
    pub fn new(owner: &str, name: &str, sig: &str) -> Self {
        Self {
            owner: owner.into(),
            name: name.into(),
            sig: sig.into(),
        }
    }
}

#[derive(Default)]
pub struct Nesting {
    pub anonymous: bool,
    pub outer: Option<String>,
    pub method: Option<Member>,
}
impl Nesting {
    pub fn local(&self) -> bool {
        !self.anonymous && self.method.is_some()
    }
    pub fn member(&self) -> bool {
        !self.anonymous && self.outer.is_some()
    }
}

pub struct MethodDef {
    pub offset: usize,
    pub flags: u32,
}

#[derive(Default)]
pub struct Class {
    pub(super) reused: std::cell::Cell<bool>,
    pub flags: u32,
    pub parent: String,
    pub annotations: u32,
    pub interfaces: Vec<String>,
    pub native: HashMap<Member, usize>,
    pub declared: HashMap<Member, u32>,
    pub methods: HashMap<Member, MethodDef>,
    pub interface_methods: std::collections::HashSet<Member>,
    pub fields: HashMap<Member, u64>,
    pub strings: Vec<(Member, String)>,
}

impl Class {
    // 以容器容量和字串緩衝區計費，另計快取鍵與佇列中的類別名。
    pub(super) fn cache_bytes(&self, ty: &str) -> usize {
        let slots = |count: usize, elem: usize| count * (elem + 1);
        let names = self
            .native
            .keys()
            .chain(self.declared.keys())
            .chain(self.methods.keys())
            .chain(self.interface_methods.iter())
            .chain(self.fields.keys())
            .chain(self.strings.iter().map(|p| &p.0));
        size_of::<Self>()
            + size_of::<(String, String, usize, usize)>()
            + 2 * ty.len()
            + self.parent.capacity()
            + self.interfaces.capacity() * size_of::<String>()
            + self.interfaces.iter().map(String::capacity).sum::<usize>()
            + slots(self.native.capacity(), size_of::<(Member, usize)>())
            + slots(self.declared.capacity(), size_of::<(Member, u32)>())
            + slots(self.methods.capacity(), size_of::<(Member, MethodDef)>())
            + slots(self.interface_methods.capacity(), size_of::<Member>())
            + slots(self.fields.capacity(), size_of::<(Member, u64)>())
            + self.strings.capacity() * size_of::<(Member, String)>()
            + self
                .strings
                .iter()
                .map(|(_, s)| s.capacity())
                .sum::<usize>()
            + names
                .map(|m| m.owner.capacity() + m.sig.capacity() + m.name.capacity())
                .sum::<usize>()
    }
}

// 使用上游的延遲索引，只有實際呼叫的方法才解碼指令。此處不依賴上游的執行引擎。
use rd_dex::{LazyDex, annotations::EncodedValue, classes::ClassDef, code::CodeItem};

pub struct Dex(pub(super) LazyDex, pub(super) u32);
impl Dex {
    pub fn new(data: Vec<u8>) -> Result<Self> {
        ensure!(
            data.len() >= 112 && u32at(&data, 32)? as usize == data.len(),
            "DEX 長度不符"
        );
        for offset in [56, 64, 72, 80, 88, 96] {
            ensure!(u32at(&data, offset)? <= 1_000_000, "DEX 表格過大");
        }
        Ok(Self(
            LazyDex::mount(data.into()).context("DEX 表格無效")?,
            0,
        ))
    }
    pub fn text(&self, id: usize) -> Result<String> {
        let s = self.0.string(id.try_into()?)?;
        ensure!(s.len() <= 65536, "DEX 字串過長");
        Ok(s.into_owned())
    }
    pub fn ty(&self, id: usize) -> Result<String> {
        let text = self.text(self.0.type_string_idx(id.try_into()?)? as usize)?;
        ensure!(!text.is_empty() && text.len() <= 512, "DEX 型別無效");
        ensure!(
            !text.trim_start_matches('[').starts_with("L@"),
            "不合法的 DEX 型別名稱"
        );
        if self.1 == 0 {
            Ok(text)
        } else {
            Ok(qualified(&text, self.1))
        }
    }
    pub fn member(&self, id: usize, method: bool) -> Result<Member> {
        let (owner, name, sig) = if method {
            let m = self.0.method_id(id.try_into()?)?;
            let p = self.0.proto_id(m.proto_idx)?;
            let params = self.0.proto_params(m.proto_idx)?;
            ensure!(params.len() <= 255, "DEX 參數過多");
            let mut sig = String::from("(");
            for param in params {
                sig += &self.ty(param as usize)?;
                ensure!(sig.len() < 4096, "DEX 原型過長");
            }
            sig.push(')');
            sig += &self.ty(p.return_type_idx as usize)?;
            (m.class_idx, m.name_idx, sig)
        } else {
            let f = self.0.field_id(id.try_into()?)?;
            (f.class_idx, f.name_idx, self.ty(f.type_idx as usize)?)
        };
        let name = self.text(name as usize)?;
        ensure!(name.len() <= 512, "DEX 名稱過長");
        Ok(Member {
            owner: self.ty(owner as usize)?,
            name,
            sig,
        })
    }
    pub fn find(&self, name: &str) -> Option<ClassDef> {
        if self.1 == 0 {
            return self.0.find_class(name);
        }
        let (loader, plain) = name.strip_prefix("L@")?.split_once('/')?;
        if loader.parse::<u32>().ok()? != self.1 {
            return None;
        }
        self.0.find_class(&format!("L{plain}"))
    }
    pub fn class(&self, def: ClassDef) -> Result<Class> {
        let ty = self.ty(def.class_idx as usize)?;
        let interfaces = self.0.interfaces(&def)?;
        ensure!(interfaces.len() <= 512, "DEX 介面過多");
        let mut result = Class {
            flags: def.access_flags,
            annotations: def.annotations_off,
            parent: if def.superclass_idx == u32::MAX {
                String::new()
            } else {
                self.ty(def.superclass_idx as usize)?
            },
            interfaces: interfaces
                .into_iter()
                .map(|i| self.ty(i as usize))
                .collect::<Result<_>>()?,
            ..Default::default()
        };
        let Some(data) = self.0.class_data(&def)? else {
            return Ok(result);
        };
        ensure!(
            data.total_fields() + data.total_methods() <= 8192,
            "DEX 類別過大"
        );
        for method in data.direct_methods.into_iter().chain(data.virtual_methods) {
            let key = self.member(method.method_idx as usize, true)?;
            ensure!(key.owner == ty, "DEX 方法所屬類別不符");
            if def.access_flags & 0x200 != 0 && method.access_flags & (0x2 | 0x8) == 0 {
                result.interface_methods.insert(key.clone());
            }
            if method.access_flags & 0x100 != 0 {
                result
                    .native
                    .insert(key.clone(), method.access_flags as usize);
            }
            ensure!(
                result
                    .methods
                    .insert(
                        key,
                        MethodDef {
                            offset: method.code_off as usize,
                            flags: method.access_flags as u32
                        }
                    )
                    .is_none(),
                "重複的 DEX 方法"
            );
        }
        for field in data.instance_fields.iter().chain(&data.static_fields) {
            let key = self.member(field.field_idx as usize, false)?;
            ensure!(key.owner == ty, "DEX 欄位所屬類別不符");
            result.declared.insert(key, field.access_flags as u32);
        }
        let values = self.0.static_values(&def)?;
        ensure!(values.len() <= data.static_fields.len(), "DEX 初值過多");
        for (field, v) in data.static_fields.into_iter().zip(values) {
            let key = self.member(field.field_idx as usize, false)?;
            let value = match v {
                EncodedValue::Byte(x) => x as u64,
                EncodedValue::Short(x) => x as u64,
                EncodedValue::Char(x) => x.into(),
                EncodedValue::Int(x) => x as u64,
                EncodedValue::Long(x) => x as u64,
                EncodedValue::Float(x) => x.to_bits().into(),
                EncodedValue::Double(x) => x.to_bits(),
                EncodedValue::Boolean(x) => x.into(),
                EncodedValue::Null => 0,
                EncodedValue::String(i) => {
                    result.strings.push((key, self.text(i as usize)?));
                    continue;
                }
                _ => bail!("尚未支援 DEX 初值類型 {}", v.type_code()),
            };
            result.fields.insert(key, value);
        }
        Ok(result)
    }
    // 只有程式查詢巢狀型別時才讀類別註解。不能依縮短後的類別名稱判斷匿名性。
    pub fn nesting(&self, directory: u32) -> Result<Nesting> {
        use rd_dex::annotations::{Visibility, parse_annotation_item, parse_annotation_set_item};
        let mut nesting = Nesting::default();
        if directory == 0 {
            return Ok(nesting);
        }
        let data = self.0.as_bytes();
        let offset = u32at(data, directory as usize)?;
        if offset == 0 {
            return Ok(nesting);
        }
        ensure!(u32at(data, offset as usize)? <= 256, "類別註解過多");

        for at in parse_annotation_set_item(data, offset)? {
            if data.get(at as usize) != Some(&Visibility::System.code()) {
                continue;
            }
            let annotation = parse_annotation_item(data, at)?.annotation;
            match self.ty(annotation.type_idx as usize)?.as_str() {
                "Ldalvik/annotation/InnerClass;" => {
                    for item in annotation.elements {
                        if self.text(item.name_idx as usize)? == "name" {
                            nesting.anonymous = matches!(item.value, EncodedValue::Null);
                        }
                    }
                }
                "Ldalvik/annotation/EnclosingClass;" | "Ldalvik/annotation/EnclosingMethod;" => {
                    for item in annotation.elements {
                        if self.text(item.name_idx as usize)? != "value" {
                            continue;
                        }
                        match item.value {
                            EncodedValue::Type(i) => nesting.outer = Some(self.ty(i as usize)?),
                            EncodedValue::Method(i) => {
                                nesting.method = Some(self.member(i as usize, true)?)
                            }
                            _ => bail!("DEX 外層類別註解格式無效"),
                        }
                    }
                }
                _ => (),
            }
        }
        Ok(nesting)
    }
    pub fn code(&self, at: usize) -> Result<CodeItem> {
        let b = self.0.as_bytes();
        ensure!(
            at >= 112
                && at.is_multiple_of(4)
                && usize::from(u16at(b, at)?) <= super::native::MAX_REGS
                && u16at(b, at + 2)? <= u16at(b, at)?
                && (1..=32_768).contains(&u32at(b, at + 12)?)
                && u16at(b, at + 6)? <= 2048,
            "DEX 方法超出限制"
        );
        self.0.code(at.try_into()?)?.context("缺少 DEX 方法")
    }
}

// 外部 DEX 的類別鍵包含載入器身分。只有型別、參照和方法原型使用此鍵；
// DEX 字串、使用者可見的類別名及原始 APK 均保留原值。
pub(super) fn qualified(raw: &str, loader: u32) -> String {
    let ty = raw.trim_start_matches('[');
    if loader == 0 || !ty.starts_with('L') || App::platform(ty) || types::lookup(ty).is_some() {
        return raw.to_owned();
    }
    format!("{}L@{loader}/{}", &raw[..raw.len() - ty.len()], &ty[1..])
}
pub(super) fn unqualified(raw: &str) -> String {
    let ty = raw.trim_start_matches('[');
    if let Some((id, name)) = ty.strip_prefix("L@").and_then(|t| t.split_once('/'))
        && id.parse::<u32>().is_ok()
    {
        return format!("{}L{name}", &raw[..raw.len() - ty.len()]);
    }
    raw.to_owned()
}

pub(super) fn scope(ty: &str) -> u32 {
    ty.trim_start_matches('[')
        .strip_prefix("L@")
        .and_then(|v| v.split_once('/'))
        .and_then(|(id, _)| id.parse().ok())
        .unwrap_or(0)
}
