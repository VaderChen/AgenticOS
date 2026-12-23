//! EnumSet 與反射共用依宣告次序排列的列舉物件，不依欄位名稱推斷 DEX 順序。
use super::*;
const SET: &str = "Ljava/util/EnumSet;";
const ENUM: &str = "Ljava/lang/Enum;";
impl App {
    pub(super) fn enum_class(&mut self, member: u32) -> Result<u32> {
        if member == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "列舉不可為空");
        }
        let mut ty = self.obj(member)?.ty.clone();
        if !constants::enum_type(&ty) {
            if Self::platform(&ty) {
                return self.exception("Ljava/lang/ClassCastException;", "需要列舉值");
            }
            let parent = self.class(&ty)?.1.parent.clone();
            if parent != ENUM {
                ty = parent;
            }
            if Self::platform(&ty) || self.class(&ty)?.1.parent != ENUM {
                return self.exception("Ljava/lang/ClassCastException;", "需要列舉值");
            }
        }
        self.class_value(&ty)
    }
    fn universe(&mut self, class: u32) -> Result<Option<Vec<u32>>> {
        let ty = self.obj(class)?.text.clone();
        if let Some(order) = constants::enum_order(&ty) {
            return order
                .iter()
                .map(|name| {
                    self.static_field(&Member::new(&ty, name, &ty))
                        .map(|id| id as u32)
                })
                .collect::<Result<Vec<_>>>()
                .map(Some);
        }
        if constants::enum_type(&ty) {
            bail!("缺少平台列舉的宣告順序 {ty}")
        }
        if Self::platform(&ty)
            || ty.len() == 1
            || ty.starts_with('[')
            || self.class(&ty)?.1.parent != ENUM
        {
            return Ok(None);
        }
        self.initialize(&ty)?;
        let mut variants = Vec::new();
        for (key, flags) in self.reflect_fields(&ty)? {
            if flags & 0x4008 == 0x4008 && key.sig == ty {
                let value = self.static_field(&key)? as u32;
                let ordinal = self.obj(value)?.scalar;
                variants.push((ordinal, value));
            }
        }
        variants.sort_unstable_by_key(|x| x.0);
        Ok(Some(variants.into_iter().map(|(_, v)| v).collect()))
    }
    pub(super) fn enum_constants(&mut self, class: u32) -> Result<u32> {
        let Some(values) = self.universe(class)? else {
            return Ok(0);
        };
        let ty = format!("[{}", self.obj(class)?.text);
        let array = self.array(&ty, values.len())?;
        self.obj_mut(array)?.items = values;
        Ok(array)
    }
    pub(super) fn enum_factory(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&first, rest) = args.split_first().context("缺少列舉參數")?;
        if first == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少列舉物件");
        }
        let empty = Member::new(SET, "noneOf", "(Ljava/lang/Class;)Ljava/util/EnumSet;");
        let add = Member::new(SET, "add", "(Ljava/lang/Object;)Z");
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let (class, values) = match (name, sig, rest) {
            ("of", "(Ljava/lang/Enum;[Ljava/lang/Enum;)Ljava/util/EnumSet;", [tail]) => {
                if *tail == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少列舉陣列");
                }
                let class = self.enum_class(first)?;
                let mut values = vec![first];
                let other = self.obj(*tail)?;
                ensure!(other.ty.starts_with("[L"), "需要物件陣列");
                values.extend_from_slice(&other.items);
                (class, values)
            }
            ("of", _, _)
                if args.len() <= 5 && sig == format!("({}){SET}", ENUM.repeat(args.len())) =>
            {
                (self.enum_class(first)?, args.to_vec())
            }
            ("clone", "()Ljava/util/EnumSet;" | "()Ljava/lang/Object;", [])
            | (
                "copyOf",
                "(Ljava/util/EnumSet;)Ljava/util/EnumSet;"
                | "(Ljava/util/Collection;)Ljava/util/EnumSet;",
                [],
            ) if self.obj(first)?.ty == SET => {
                let src = self.obj(first)?;
                let (class, copy) = (src.listener, src.items.clone());
                let id = self.api(&empty, &[class])?;
                self.charge(copy.len() * 4)?;
                self.obj_mut(id)?.items = copy;
                return Ok(id);
            }
            ("copyOf", "(Ljava/util/Collection;)Ljava/util/EnumSet;", []) => {
                let iter = self.invoke(
                    &Member::new(
                        "Ljava/util/Collection;",
                        "iterator",
                        "()Ljava/util/Iterator;",
                    ),
                    &[first],
                    0x72,
                )? as u32;
                let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                if self.invoke(&has, &[iter], 0x72)? == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "空集合缺少列舉型別");
                }
                let value = self.invoke(&next, &[iter], 0x72)? as u32;
                let cls = self.enum_class(value)?;
                let set = self.api(&empty, &[cls])?;
                self.api(&add, &[set, value])?;
                while self.invoke(&has, &[iter], 0x72)? != 0 {
                    let value = self.invoke(&next, &[iter], 0x72)? as u32;
                    self.api(&add, &[set, value])?;
                }
                return Ok(set);
            }
            ("allOf", "(Ljava/lang/Class;)Ljava/util/EnumSet;", [])
            | ("complementOf", "(Ljava/util/EnumSet;)Ljava/util/EnumSet;", [])
            | ("range", "(Ljava/lang/Enum;Ljava/lang/Enum;)Ljava/util/EnumSet;", [_]) => {
                let class = match name {
                    "range" => self.enum_class(first)?,
                    "complementOf" => self.obj(first)?.listener,
                    _ => first,
                };
                let Some(mut values) = self.universe(class)? else {
                    return self.exception("Ljava/lang/ClassCastException;", "需要列舉類別");
                };
                if name == "complementOf" {
                    let excluded: std::collections::HashSet<_> =
                        self.obj(first)?.items.iter().copied().collect();
                    values.retain(|v| !excluded.contains(v));
                } else if name == "range" {
                    if self.enum_class(rest[0])? != class {
                        return self.exception("Ljava/lang/ClassCastException;", "列舉型別不符");
                    }
                    let lo = self.obj(first)?.scalar;
                    let hi = self.obj(rest[0])?.scalar;
                    if lo > hi {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "列舉範圍無效");
                    }
                    values.retain(|&v| (lo..=hi).contains(&self.objects[v as usize].scalar));
                }
                (class, values)
            }
            _ => bail!("尚未支援此列舉集合操作"),
        };
        let set = self.api(&empty, &[class])?;
        for value in values {
            self.api(&add, &[set, value])?;
        }
        Ok(set)
    }
}
