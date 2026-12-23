//! 所有操作都限定在本工作階段的物件表。Java 欄位位移只是一個索引。
use super::*;
pub const BOXES: [(&str, &str); 9] = [
    ("V", "Ljava/lang/Void;"),
    ("Z", "Ljava/lang/Boolean;"),
    ("C", "Ljava/lang/Character;"),
    ("B", "Ljava/lang/Byte;"),
    ("S", "Ljava/lang/Short;"),
    ("I", "Ljava/lang/Integer;"),
    ("J", "Ljava/lang/Long;"),
    ("F", "Ljava/lang/Float;"),
    ("D", "Ljava/lang/Double;"),
];
pub const ATOMIC: &str = "Lsun/misc/Unsafe;";
// JNI 需要完整回傳型別及 static 旗標。反射只以參數型別查找。
pub enum MethodQuery {
    Jni { is_static: bool },
    Public,
    Declared,
}
impl App {
    pub fn lookup_method(
        &mut self,
        owner: &str,
        name: &str,
        sig: &str,
        query: MethodQuery,
    ) -> Result<Option<(Member, u32)>> {
        let jni = matches!(query, MethodQuery::Jni { .. });
        if name.starts_with('<')
            && !(name == "<init>" && matches!(query, MethodQuery::Jni { is_static: false }))
        {
            return Ok(None);
        }
        let mut remaining = vec![owner.to_owned()];
        let mut seen = std::collections::HashSet::new();
        // SDK 的父類別與介面會交錯出現。遍歷其他分支後才接受 Object，
        // 避免空介面讓較近的 equals 或 hashCode 宣告失效。
        let mut object = None;
        while let Some(ty) = remaining.pop() {
            if ty.is_empty() || !seen.insert(ty.clone()) {
                continue;
            }
            ensure!(
                seen.len() <= 128 && remaining.len() < 1024,
                "方法繼承圖過大"
            );
            let inherit = name != "<init>" && !matches!(query, MethodQuery::Declared);
            let mut best: Option<(Member, u32)> = None;
            let mut consider = |n: &str, s: &str, flags: u32| {
                if n != name || (jni && s != sig) || (!jni && !s.starts_with(sig)) {
                    return;
                }
                match query {
                    MethodQuery::Jni { is_static } if (flags & 8 != 0) != is_static => return,
                    MethodQuery::Public if flags & 1 == 0 => return,
                    _ => (),
                }
                // 同參數的泛型橋接方法與實際方法共存時優先使用實際宣告。
                if best
                    .as_ref()
                    .is_none_or(|(old, f)| (flags & 0x40, s) < (f & 0x40, old.sig.as_str()))
                {
                    best = Some((Member::new(&ty, n, s), flags));
                }
            };
            if self.provided(&ty) {
                for (n, s, flags) in types::methods(&ty).chain(insets::extra_method(&ty)) {
                    consider(n, s, flags)
                }
                if inherit && ty != "Ljava/lang/Object;" {
                    if ty.starts_with("Landroidx/") {
                        remaining.push("Landroid/app/Activity;".into())
                    } else if types::lookup(&ty).is_some()
                        || self.optional_class(&ty)
                        || ty.starts_with('[')
                    {
                        remaining.push("Ljava/lang/Object;".into());
                        remaining.extend(types::parents(&ty).map(str::to_owned));
                    }
                }
            } else if let Some((_, class)) = self.find_class(&ty)? {
                for (key, def) in &class.methods {
                    consider(&key.name, &key.sig, def.flags)
                }
                if inherit {
                    remaining.extend(class.interfaces.iter().rev().cloned());
                    remaining.push(class.parent.clone());
                }
            }
            if ty == "Ljava/lang/Object;" {
                object = best;
            } else if best.is_some() {
                return Ok(best);
            }
        }
        Ok(object)
    }
    pub fn reflect_method(
        &mut self,
        class: &str,
        name: &str,
        params: u32,
        public: bool,
    ) -> Result<u32> {
        self.reflect_executable(class, Some(name), params, public)
    }
    pub(super) fn reflect_executable(
        &mut self,
        class: &str,
        method: Option<&str>,
        params: u32,
        public: bool,
    ) -> Result<u32> {
        let name = method.unwrap_or("<init>");
        let mut sig = String::from("(");
        if params != 0 {
            let args = &self.obj(params)?.items;
            ensure!(args.len() <= 255, "反射參數過多");
            for &arg in args {
                if arg == 0 {
                    return self.exception("Ljava/lang/NoSuchMethodException;", name);
                }
                ensure!(self.obj(arg)?.ty == "Ljava/lang/Class;", "反射參數類別無效");
                sig.push_str(&self.obj(arg)?.text);
                ensure!(sig.len() <= 65535, "反射參數簽章過長");
            }
        }
        sig.push(')');
        // 建構子只查指定類別，完整比對參數與 V 回傳型別，不能從父類別繼承。
        let query = if method.is_none() {
            sig.push('V');
            MethodQuery::Jni { is_static: false }
        } else if public {
            MethodQuery::Public
        } else {
            MethodQuery::Declared
        };
        let Some((key, flags)) = self.lookup_method(class, name, &sig, query)? else {
            return self.exception("Ljava/lang/NoSuchMethodException;", name);
        };
        if public && flags & 1 == 0 {
            return self.exception("Ljava/lang/NoSuchMethodException;", name);
        }
        let formals = if params == 0 {
            vec![]
        } else {
            self.obj(params)?.items.clone()
        };
        self.executable_object(key, flags, formals)
    }
    pub(super) fn new_reflected_instance(&mut self, ty: &str) -> Result<u32> {
        // Class.newInstance 只接受無參數建構子，建構子拋出的例外直接交給呼叫端。
        let flags = if self.provided(ty) || ty.len() == 1 {
            types::class_flags(ty).unwrap_or(1)
        } else {
            self.class(ty)?.1.flags
        };
        if flags & 0x600 != 0 || !ty.starts_with('L') {
            return self.exception("Ljava/lang/InstantiationException;", ty);
        }
        let Some((key, access)) =
            self.lookup_method(ty, "<init>", "()V", MethodQuery::Jni { is_static: false })?
        else {
            return self.exception("Ljava/lang/InstantiationException;", ty);
        };
        let caller = self.call_stack.last().map(|m| m.owner.as_str());
        fn package(s: &str) -> &str {
            s.rsplit_once('/').map_or("", |p| p.0)
        }
        let local = caller.is_some_and(|c| package(c) == package(ty));
        if caller != Some(ty) && (access & 2 != 0 || (!local && flags & access & 1 == 0)) {
            return self.exception("Ljava/lang/IllegalAccessException;", ty);
        }
        let id = self.instance(ty)?;
        self.invoke(&key, &[id], 0x70)?;
        Ok(id)
    }

    pub(super) fn reflect_methods(&mut self, class: &str, public: bool) -> Result<u32> {
        // 優先記住接收類別與父類別的覆寫，再查介面。保留回傳型別不同的橋接方法。
        let mut entries = std::collections::BTreeMap::new();
        let mut pending = vec![class.to_owned()];
        let mut seen = std::collections::HashSet::new();
        while let Some(ty) = pending.pop() {
            if ty.is_empty() || ty.len() == 1 || !seen.insert(ty.clone()) {
                continue;
            }
            ensure!(seen.len() <= 128 && pending.len() <= 1024, "方法繼承圖過大");
            let mut record = |name: &str, sig: &str, flags: u32, interface: bool| -> Result<()> {
                if name.starts_with('<')
                    || public && flags & 1 == 0
                    || interface && flags & 8 != 0 && ty != class
                {
                    return Ok(());
                }
                entries
                    .entry((name.to_owned(), sig.to_owned()))
                    .or_insert_with(|| (Member::new(&ty, name, sig), flags));
                ensure!(entries.len() <= 4096, "反射方法過多");
                Ok(())
            };
            if self.provided(&ty) {
                let interface = types::class_flags(&ty).is_some_and(|v| v & 0x200 != 0);
                for (n, s, flags) in types::methods(&ty) {
                    record(n, s, flags, interface)?;
                }
                if public && ty != "Ljava/lang/Object;" {
                    if !interface {
                        pending.push("Ljava/lang/Object;".into());
                    }
                    let (interfaces, classes): (Vec<_>, Vec<_>) = types::parents(&ty)
                        .partition(|p| types::class_flags(p).is_some_and(|v| v & 0x200 != 0));
                    pending.extend(interfaces.into_iter().chain(classes).map(str::to_owned));
                }
            } else {
                let (_, c) = self.class(&ty)?;
                let interface = c.flags & 0x200 != 0;
                for (key, def) in &c.methods {
                    record(&key.name, &key.sig, def.flags, interface)?;
                }
                if public {
                    pending.extend(c.interfaces.iter().cloned());
                    if !interface {
                        pending.push(c.parent.clone());
                    }
                }
            }
        }
        let array = self.array("[Ljava/lang/reflect/Method;", entries.len())?;
        for (i, (key, flags)) in entries.into_values().enumerate() {
            let method = self.reflect_definition(key, flags)?;
            self.obj_mut(array)?.items[i] = method;
        }
        Ok(array)
    }
    pub(super) fn reflect_constructors(&mut self, class: &str, public: bool) -> Result<u32> {
        let mut entries = Vec::new();
        if self.provided(class) {
            for (name, sig, flags) in types::methods(class) {
                if name == "<init>" && (!public || flags & 1 != 0) {
                    entries.push((Member::new(class, name, sig), flags));
                }
            }
        } else if let Some((_, c)) = self.find_class(class)? {
            for (key, definition) in &c.methods {
                if key.name == "<init>" && (!public || definition.flags & 1 != 0) {
                    entries.push((key.clone(), definition.flags));
                }
            }
        }
        ensure!(entries.len() <= 4096, "反射建構子過多");
        entries.sort_by(|a, b| a.0.sig.cmp(&b.0.sig));
        let array = self.array("[Ljava/lang/reflect/Constructor;", entries.len())?;
        for (i, (key, flags)) in entries.into_iter().enumerate() {
            let id = self.reflect_definition(key, flags)?;
            self.obj_mut(array)?.items[i] = id;
        }
        Ok(array)
    }
    fn reflect_definition(&mut self, key: Member, flags: u32) -> Result<u32> {
        let mut params = key
            .sig
            .strip_prefix('(')
            .and_then(|s| s.split_once(')').map(|(args, _)| args))
            .context("方法簽章錯誤")?;
        let mut formals = vec![];
        while !params.is_empty() {
            ensure!(formals.len() < 255, "反射參數過多");
            let base = params.trim_start_matches('[');
            let width = match base.as_bytes().first() {
                Some(b'L') => base.find(';').context("反射參數截斷")? + 1,
                Some(c) if b"ZBCSIJFD".contains(c) => 1,
                _ => bail!("反射參數型別錯誤"),
            };
            let (part, rest) = params.split_at(params.len() - base.len() + width);
            formals.push(self.class_value(part)?);
            params = rest;
        }
        self.executable_object(key, flags, formals)
    }
    pub(super) fn enclosing(&mut self, ty: &str, op: &str) -> Result<u32> {
        if !ty.starts_with('L') {
            return Ok(0);
        }
        if self.provided(ty) {
            if matches!(op, "getEnclosingClass" | "getDeclaringClass")
                && let Some((outer, _)) = ty.rsplit_once('$')
            {
                return self.class_value(&format!("{outer};"));
            }
            return Ok(0);
        }
        let (idx, c) = self.class(ty)?;
        let (idx, dir) = (*idx, c.annotations);
        let nesting = self.dex[idx].nesting(dir)?;
        if op == "getDeclaringClass" && !nesting.member() {
            return Ok(0);
        }
        if matches!(op, "getEnclosingClass" | "getDeclaringClass") {
            let outer = nesting.outer.or_else(|| nesting.method.map(|m| m.owner));
            return outer.map_or(Ok(0), |class| self.class_value(&class));
        }
        let Some(key) = nesting.method else {
            return Ok(0);
        };
        if key.name == "<clinit>" || (key.name == "<init>") != (op == "getEnclosingConstructor") {
            return Ok(0);
        }
        let flags = self
            .class(&key.owner)?
            .1
            .methods
            .get(&key)
            .context("外層方法不存在")?
            .flags;
        self.reflect_definition(key, flags)
    }
    fn executable_object(&mut self, key: Member, flags: u32, formals: Vec<u32>) -> Result<u32> {
        self.charge(formals.len() * 4 + key.sig.len() + key.owner.len() + key.name.len())?;
        let class = &key.owner;
        let id = if key.name != "<init>" {
            self.named("Ljava/lang/reflect/Method;", &key.name)?
        } else {
            self.named(
                "Ljava/lang/reflect/Constructor;",
                &class
                    .trim_start_matches('L')
                    .trim_end_matches(';')
                    .replace('/', "."),
            )?
        };
        self.bind_member(id, key)?;
        let obj = self.obj_mut(id)?;
        obj.items = formals;
        obj.scalar = u64::from(flags & 0xffff);
        Ok(id)
    }

    pub fn invoke_method(&mut self, id: u32, receiver: u32, params: u32) -> Result<u32> {
        let method = self.obj(id)?;
        let key = method.member.as_deref().cloned().context("缺少反射方法")?;
        let flags = method.scalar;
        if flags & 1 == 0 && flags >> 32 == 0 {
            return self.exception("Ljava/lang/IllegalAccessException;", &key.name);
        }
        let formals = method.items.clone();
        let actuals = if params == 0 {
            &[][..]
        } else {
            &self.obj(params)?.items[..]
        };
        if actuals.len() != formals.len() {
            return self.exception("Ljava/lang/IllegalArgumentException;", "參數數量不符");
        }
        let actuals = actuals.to_vec();
        let mut words = Vec::new();
        let construct = key.name == "<init>";
        let kind = if construct {
            words.push(0);
            0x70
        } else if flags & 8 != 0 {
            0x71
        } else {
            if receiver == 0 {
                return self.exception("Ljava/lang/NullPointerException;", &key.name);
            }
            if !self.is_type(receiver, &key.owner)? {
                return self.exception("Ljava/lang/IllegalArgumentException;", "接收物件型別不符");
            }
            words.push(receiver);
            if flags & 2 != 0 { 0x70 } else { 0x6e }
        };
        for (formal, value) in formals.into_iter().zip(actuals) {
            let ty = self.obj(formal)?.text.clone();
            let bits = self.reflect_value(&ty, value)?;
            words.push(bits as u32);
            if matches!(ty.as_str(), "J" | "D") {
                words.push((bits >> 32) as u32);
            }
        }
        ensure!(self.depth < MAX_CALL_DEPTH, "反射呼叫過深");
        if construct {
            words[0] = self.instance(&key.owner)?;
        }
        self.depth += 1;
        let result = self.invoke(&key, &words, kind);
        self.depth -= 1;
        let bits = match result {
            Ok(n) => n,
            Err(e) => return self.invocation_error(e),
        };
        if construct {
            return Ok(words[0]);
        }
        let ret = key.sig.split_once(')').context("反射簽章無效")?.1;
        self.box_result(ret, bits)
    }
    pub(super) fn box_result(&mut self, ret: &str, bits: u64) -> Result<u32> {
        if ret == "V" {
            return Ok(0);
        }
        if ret.starts_with(['L', '[']) {
            return Ok(bits as u32);
        }
        let (_, wrapper) = BOXES
            .iter()
            .find(|(desc, _)| *desc == ret)
            .context("反射回傳型別無效")?;
        let mut args = vec![bits as u32];
        if matches!(ret, "J" | "D") {
            args.push((bits >> 32) as u32)
        }
        self.api(
            &Member::new(wrapper, "valueOf", &format!("({ret}){wrapper}")),
            &args,
        )
    }

    // DEX 欄位參照可能使用子型別。以完整名稱和型別找出真正宣告者，
    // 讓不同指令、不同 DEX 和反射共用同一個欄位，同名遮蔽仍各自保存。
    pub(super) fn resolve_dex_field(&mut self, key: &Member, is_static: bool) -> Result<Member> {
        let mut next = vec![key.owner.clone()];
        let mut seen = std::collections::HashSet::new();
        let mut candidate = key.clone();
        while let Some(owner) = next.pop() {
            if owner.is_empty() || !seen.insert(owner.clone()) {
                continue;
            }
            ensure!(seen.len() <= 128 && next.len() < 1024, "欄位繼承圖過大");
            candidate.owner = owner;
            let flags = if self.provided(&candidate.owner) {
                let flags = types::fields(&candidate.owner)
                    .chain(insets::extra_field(&candidate.owner))
                    .find(|(n, s, _)| *n == key.name && *s == key.sig)
                    .map(|(_, _, flags)| flags);
                if flags.is_none() {
                    next.extend(types::parents(&candidate.owner).map(str::to_owned));
                }
                flags
            } else {
                let class = &self.class(&candidate.owner)?.1;
                let flags = class.declared.get(&candidate).copied();
                if flags.is_none() {
                    next.push(class.parent.clone());
                    if is_static {
                        next.extend(class.interfaces.iter().rev().cloned());
                    }
                }
                flags
            };
            if let Some(flags) = flags {
                if (flags & 8 != 0) != is_static {
                    return self.exception("Ljava/lang/IncompatibleClassChangeError;", &key.name);
                }
                return Ok(candidate);
            }
        }
        // 平台可能另外提供 SDK 清單之外的擴充欄位。已宣告的繼承欄位一律使用真正宣告者。
        if self.provided(&key.owner) {
            return Ok(key.clone());
        }
        self.exception(
            "Ljava/lang/NoSuchFieldError;",
            &format!("{}.{} {}", key.owner, key.name, key.sig),
        )
    }
    pub fn reflect_fields(&mut self, class: &str) -> Result<Vec<(Member, u32)>> {
        if class == ATOMIC {
            return Ok(vec![(Member::new(ATOMIC, "theUnsafe", ATOMIC), 0x1a)]);
        }
        if self.provided(class) {
            return Ok(types::fields(class)
                .chain(insets::extra_field(class))
                .map(|(n, s, f)| (Member::new(class, n, s), f))
                .collect());
        }
        let mut result = self
            .class(class)?
            .1
            .declared
            .iter()
            .map(|(k, &flags)| (k.clone(), flags))
            .collect::<Vec<_>>();
        result.sort_by(|(a, _), (b, _)| (&a.name, &a.sig).cmp(&(&b.name, &b.sig)));
        Ok(result)
    }
    pub fn reflect_field(&mut self, key: Member, flags: u32) -> Result<u32> {
        let id = self.named("Ljava/lang/reflect/Field;", &key.name)?;
        self.bind_member(id, key)?;
        let obj = self.obj_mut(id)?;
        obj.scalar = flags.into();
        Ok(id)
    }
    pub fn lookup_field(
        &mut self,
        class: &str,
        field: &str,
        public: bool,
        inherit: bool,
    ) -> Result<Option<(Member, u32)>> {
        let mut next = vec![class.to_owned()];
        let mut seen = std::collections::HashSet::new();
        while let Some(ty) = next.pop() {
            if ty.is_empty() || !seen.insert(ty.clone()) {
                continue;
            }
            ensure!(seen.len() <= 128 && next.len() < 1024, "欄位繼承圖過大");
            if self.provided(&ty) && ty != ATOMIC {
                if let Some((n, s, f)) = types::fields(&ty)
                    .chain(insets::extra_field(&ty))
                    .find(|(n, _, f)| *n == field && (!public || f & 1 != 0))
                {
                    return Ok(Some((Member::new(&ty, n, s), f)));
                }
                if inherit {
                    next.extend(types::parents(&ty).map(str::to_owned))
                }
                continue;
            }
            if let Some(item) = self
                .reflect_fields(&ty)?
                .into_iter()
                .find(|(k, f)| k.name == field && (!public || f & 1 != 0))
            {
                return Ok(Some(item));
            }
            if inherit && ty != ATOMIC {
                let c = &self.class(&ty)?.1;
                next.push(c.parent.clone());
                next.extend(c.interfaces.iter().rev().cloned());
            }
        }
        Ok(None)
    }
    pub fn field_by_name(&mut self, class: String, field: &str, public: bool) -> Result<u32> {
        if let Some((key, flags)) = self.lookup_field(&class, field, public, public)? {
            return self.reflect_field(key, flags);
        }
        self.exception("Ljava/lang/NoSuchFieldException;", field)
    }
    // 反射引數與 Field.set 都只允許自動拆箱與基本型別擴大轉換。
    fn reflect_value(&mut self, ty: &str, value: u32) -> Result<u64> {
        if ty.starts_with(['L', '[']) {
            if value == 0 || self.is_type(value, ty)? {
                return Ok(value.into());
            }
        } else if value != 0 {
            let obj = self.obj(value)?;
            let from = BOXES
                .iter()
                .find(|(_, wrapper)| *wrapper == obj.ty)
                .map(|p| p.0)
                .unwrap_or("");
            let bits = if from == "Z" {
                u64::from(obj.text == "true")
            } else {
                obj.scalar
            };
            return self.reflect_widen(from, ty, bits);
        }
        self.exception("Ljava/lang/IllegalArgumentException;", "反射值型別不符")
    }
    fn reflect_widen(&mut self, from: &str, ty: &str, bits: u64) -> Result<u64> {
        {
            let rank = match from {
                "B" => "BSIJFD",
                "S" => "SIJFD",
                "C" => "CIJFD",
                "I" => "IJFD",
                "J" => "JFD",
                "F" => "FD",
                "D" => "D",
                "Z" => "Z",
                _ => "",
            };
            if ty.len() == 1 && rank.contains(ty) {
                if from == "Z" {
                    return Ok(u64::from(bits != 0));
                }
                if from == ty {
                    return Ok(bits);
                }
                if from == "F" {
                    return Ok((f32::from_bits(bits as u32) as f64).to_bits());
                }
                let n = match from {
                    "B" => bits as i8 as i64,
                    "S" => bits as i16 as i64,
                    "C" => bits as u16 as i64,
                    "I" => bits as i32 as i64,
                    _ => bits as i64,
                };
                return Ok(match ty {
                    "J" => n as u64,
                    "F" => (n as f32).to_bits() as u64,
                    "D" => (n as f64).to_bits(),
                    _ => n as u32 as u64,
                });
            }
        }
        self.exception("Ljava/lang/IllegalArgumentException;", "反射值型別不符")
    }

    pub(super) fn primitive_field(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let [id, receiver, tail @ ..] = args else {
            bail!("缺少反射欄位引數")
        };
        let (operation, suffix) = m.name.split_at(3);
        let primitive = match suffix {
            "Boolean" => "Z",
            "Byte" => "B",
            "Short" => "S",
            "Char" => "C",
            "Int" => "I",
            "Long" => "J",
            "Float" => "F",
            "Double" => "D",
            _ => bail!("無效基本型別"),
        };
        if operation == "get" {
            ensure!(
                tail.is_empty() && m.sig == format!("(Ljava/lang/Object;){primitive}"),
                "無效欄位讀取簽名"
            );
            let (ty, bits) = self.read_field_bits(*id, *receiver)?;
            return self.reflect_widen(&ty, primitive, bits);
        }
        ensure!(
            operation == "set" && m.sig == format!("(Ljava/lang/Object;{primitive})V"),
            "無效欄位寫入簽名"
        );
        let bits = match (primitive, tail) {
            ("J" | "D", [_, _]) => api::pair(tail, 0)?,
            (_, [bits]) if !matches!(primitive, "J" | "D") => u64::from(*bits),
            _ => bail!("無效基本型別引數"),
        };
        self.write_field_value(*id, *receiver, 0, Some((primitive, bits)))
            .map(u64::from)
    }
    pub fn reflect_write(&mut self, id: u32, receiver: u32, value: u32) -> Result<u32> {
        self.write_field_value(id, receiver, value, None)
    }
    fn write_field_value(
        &mut self,
        id: u32,
        receiver: u32,
        value: u32,
        primitive: Option<(&str, u64)>,
    ) -> Result<u32> {
        let obj = self.obj(id)?;
        let key = obj.member.as_deref().cloned().context("缺少反射欄位")?;
        let access = obj.scalar >> 32 != 0;
        let flags = if self.provided(&key.owner) {
            None
        } else {
            self.class(&key.owner)?.1.declared.get(&key).copied()
        };
        let Some(flags) = flags else {
            return self.exception("Ljava/lang/IllegalAccessException;", &key.name);
        };
        let is_static = flags & 8 != 0;
        if (flags & 1 == 0 && !access) || (flags & 16 != 0 && (is_static || !access)) {
            return self.exception("Ljava/lang/IllegalAccessException;", &key.name);
        }
        if !is_static {
            if receiver == 0 {
                return self.exception("Ljava/lang/NullPointerException;", &key.name);
            }
            if !self.is_type(receiver, &key.owner)? {
                return self.exception("Ljava/lang/IllegalArgumentException;", &key.name);
            }
        }
        let bits = if let Some((from, bits)) = primitive {
            self.reflect_widen(from, &key.sig, bits)?
        } else {
            self.reflect_value(&key.sig, value)?
        };
        if is_static {
            self.initialize(&key.owner)?;
            self.statics.insert(key, bits);
        } else {
            self.put_instance_field(receiver, &key, bits)?;
        }
        Ok(0)
    }
    pub fn reflect_read(&mut self, id: u32, receiver: u32) -> Result<u32> {
        let (ty, bits) = self.read_field_bits(id, receiver)?;
        self.box_result(&ty, bits)
    }
    fn read_field_bits(&mut self, id: u32, receiver: u32) -> Result<(String, u64)> {
        let obj = self.obj(id)?;
        let key = obj.member.as_deref().cloned().context("缺少反射欄位")?;
        let flags = obj.scalar;
        if flags & 1 == 0 && flags >> 32 == 0 {
            return self.exception("Ljava/lang/IllegalAccessException;", &key.name);
        }
        let bits = if flags & 8 != 0 {
            self.static_field(&key)?
        } else {
            if receiver == 0 {
                return self.exception("Ljava/lang/NullPointerException;", &key.name);
            }
            if !self.is_type(receiver, &key.owner)? {
                return self.exception("Ljava/lang/IllegalArgumentException;", &key.name);
            }
            self.obj(receiver)?.fields.get(&key).copied().unwrap_or(0)
        };
        Ok((key.sig, bits))
    }
    pub fn field_offset(&mut self, id: u32) -> Result<u64> {
        let obj = self.obj(id)?;
        let key = obj.member.as_deref().cloned().context("缺少反射欄位")?;
        ensure!(
            obj.ty == "Ljava/lang/reflect/Field;"
                && !self.provided(&key.owner)
                && (key.sig.starts_with(['L', '['])
                    || matches!(
                        key.sig.as_str(),
                        "Z" | "B" | "C" | "S" | "F" | "D" | "I" | "J"
                    ))
                && self
                    .class(&key.owner)?
                    .1
                    .declared
                    .get(&key)
                    .is_some_and(|f| f & 8 == 0),
            "需要 APK 實例欄位 {}.{} {}",
            key.owner,
            key.name,
            key.sig
        );
        if let Some(i) = self.offset_index.get(&key) {
            return Ok(u64::from(*i) * 8);
        }
        ensure!(self.offsets.len() < 32768, "欄位位移數量超限");
        self.charge(size_of::<Member>() + key.owner.len() + key.name.len() + key.sig.len() + 80)?;
        let key = Rc::new(key);
        self.offsets.push(key.clone());
        self.offset_index.insert(key, self.offsets.len() as u32);
        // 以 8 位元組對齊的虛擬欄位保留低位元。整數讀寫可覆蓋單一基本欄位及其補零空間。
        Ok(self.offsets.len() as u64 * 8)
    }
    pub fn atomic_field(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u64> {
        // 偏移由陣列第一個元素起算，只有邏輯索引，不暴露主機位址或物件標頭。
        if matches!(name, "arrayBaseOffset" | "arrayIndexScale") && sig == "(Ljava/lang/Class;)I" {
            let class = self.obj(*args.get(1).context("缺少陣列類別")?)?;
            ensure!(class.ty == "Ljava/lang/Class;", "需要陣列類別");
            let Some(component) = class.text.strip_prefix('[') else {
                return self.exception("Ljava/lang/IllegalArgumentException;", "需要陣列型別");
            };
            let width = match component {
                "Z" | "B" => 1,
                "S" | "C" => 2,
                "I" | "F" => 4,
                "J" | "D" => 8,
                other if other.starts_with(['L', '[']) => 4,
                _ => bail!("陣列元素型別無效"),
            };
            return Ok(if name == "arrayBaseOffset" { 0 } else { width });
        }
        let [_, id, lo, hi, tail @ ..] = args else {
            bail!("原子操作參數不足")
        };
        if self.obj(*id)?.ty == "[B" {
            ensure!(*hi == 0, "位元組陣列位移越界");
            let (width, write) = match (name, sig, tail) {
                ("getByte", "(Ljava/lang/Object;J)B", []) => (1, None),
                ("getInt", "(Ljava/lang/Object;J)I", []) => (4, None),
                ("getLong", "(Ljava/lang/Object;J)J", []) => (8, None),
                ("putByte", "(Ljava/lang/Object;JB)V", [v]) => (1, Some(*v as u64)),
                ("putInt", "(Ljava/lang/Object;JI)V", [v]) => (4, Some(*v as u64)),
                ("putLong", "(Ljava/lang/Object;JJ)V", [a, b]) => {
                    (8, Some(*a as u64 | ((*b as u64) << 32)))
                }
                _ => bail!("尚未支援此位元組陣列操作"),
            };
            let start = *lo as usize;
            let slice = self
                .obj_mut(*id)?
                .bytes
                .get_mut(start..start.saturating_add(width))
                .context("位元組陣列範圍越界")?;
            if let Some(v) = write {
                slice.copy_from_slice(&v.to_le_bytes()[..width]);
                return Ok(0);
            }
            if width == 1 {
                return Ok(slice[0] as i8 as u32 as u64);
            }
            let mut bytes = [0; 8];
            bytes[..width].copy_from_slice(slice);
            return Ok(u64::from_le_bytes(bytes));
        }
        // 參照陣列使用 32 位元的工作階段物件編號。位移 0 是有效的第一項。
        // 在同一個排程步驟內檢查範圍、比較及寫入，絕不把位移轉成主機指標。
        let target = self.obj(*id)?;
        let (key, index, ty) = if let Some(element) = target.ty.strip_prefix('[') {
            ensure!(
                matches!(element, "I" | "J") || element.starts_with(['L', '[']),
                "不支援此原子陣列型別"
            );
            let width = if element == "J" { 8 } else { 4 };
            ensure!(*hi == 0 && lo.is_multiple_of(width), "原子陣列位移錯誤");
            let index = (*lo / width) as usize;
            ensure!(index < target.items.len(), "原子陣列索引越界");
            (None, index, element.to_owned())
        } else {
            ensure!(
                *hi == 0 && *lo != 0 && lo.is_multiple_of(8),
                "原子欄位索引越界"
            );
            let key = self
                .offsets
                .get(*lo as usize / 8 - 1)
                .context("未宣告的原子欄位")?
                .as_ref()
                .clone();
            ensure!(self.is_type(*id, &key.owner)?, "原子欄位物件不符");
            let ty = key.sig.clone();
            (Some(key), 0, ty)
        };
        if let Some(key) = key.as_ref()
            && matches!(ty.as_str(), "Z" | "B" | "C" | "S" | "F" | "D")
        {
            let kind = match ty.as_str() {
                "Z" => "Boolean",
                "B" => "Byte",
                "S" => "Short",
                "C" => "Char",
                "F" => "Float",
                _ => "Double",
            };

            let narrow = |bits: u64| -> u64 {
                match ty.as_str() {
                    "Z" => bits & 1,
                    "B" => bits as i8 as u32 as u64,
                    "S" => bits as i16 as u32 as u64,
                    "C" => bits as u16 as u64,
                    "F" => bits as u32 as u64,
                    _ => bits,
                }
            };
            let plain = name.strip_suffix("Volatile").unwrap_or(name);
            let raw = self.obj(*id)?.fields.get(key).copied().unwrap_or(0);
            let mask = match ty.as_str() {
                "Z" => 1,
                "B" => 0xff,
                "S" | "C" => 0xffff,
                "F" => 0xffff_ffff,
                _ => u64::MAX,
            };
            match (plain, sig, tail) {
                ("getInt", "(Ljava/lang/Object;J)I", []) if ty != "D" => return Ok(raw & mask),
                ("getLong", "(Ljava/lang/Object;J)J", []) if ty == "D" => return Ok(raw),
                ("putInt", "(Ljava/lang/Object;JI)V", [v]) if ty != "D" => {
                    self.put_instance_field(*id, key, narrow(u64::from(*v)))?;
                    return Ok(0);
                }
                ("putLong", "(Ljava/lang/Object;JJ)V", [a, b]) if ty == "D" => {
                    self.put_instance_field(*id, key, u64::from(*a) | (u64::from(*b) << 32))?;
                    return Ok(0);
                }
                _ => (),
            }
            let op = plain.strip_suffix(kind).context("基本欄位型別不符")?;
            match (op, tail) {
                ("get", []) if sig == format!("(Ljava/lang/Object;J){ty}") => {
                    return Ok(narrow(self.obj(*id)?.fields.get(key).copied().unwrap_or(0)));
                }
                ("put", [l, h]) if ty == "D" && sig == "(Ljava/lang/Object;JD)V" => {
                    self.put_instance_field(*id, key, u64::from(*l) | (u64::from(*h) << 32))?
                }
                ("put", [v]) if ty != "D" && sig == format!("(Ljava/lang/Object;J{ty})V") => {
                    self.put_instance_field(*id, key, narrow(u64::from(*v)))?
                }
                _ => bail!("尚未支援基本欄位操作 {name}{sig}"),
            }
            return Ok(0);
        }
        if matches!(ty.as_str(), "J" | "I") {
            let suffix = if ty == "I" { "Int" } else { "Long" };
            let op = name
                .strip_suffix("Volatile")
                .unwrap_or(name)
                .strip_suffix(suffix)
                .context("原子欄位型別不符")?;
            let op = match op {
                "get" => "get",
                "compareAndSwap" => "compareAndSet",
                "put" | "putOrdered" => "set",
                "getAndSet" | "getAndAdd" => op,
                _ => bail!("未支援的原子操作"),
            };
            if let Some(key) = key {
                return self.numeric_field(*id, key, op, sig, tail, true);
            }
            let a = self.obj_mut(*id)?;
            let high = if ty == "J" {
                *a.high_words.get(index).context("長整數陣列高位元缺失")?
            } else {
                0
            };
            let old = a.items[index] as u64 | ((high as u64) << 32);
            let (next, answer) = numeric_update(old, &ty, op, sig, tail, true)?;
            if let Some(next) = next {
                a.items[index] = next as u32;
                if ty == "J" {
                    a.high_words[index] = (next >> 32) as u32;
                }
            }
            return Ok(answer);
        }
        ensure!(ty.starts_with(['L', '[']), "非參照欄位");
        let target = self.obj(*id)?;
        let old = if let Some(k) = &key {
            target.fields.get(k).copied().unwrap_or(0) as u32
        } else {
            target.items[index]
        };
        let (value, result) = match (name, sig, tail) {
            ("getObjectVolatile" | "getObject", "(Ljava/lang/Object;J)Ljava/lang/Object;", []) => {
                return Ok(old.into());
            }
            (
                "compareAndSwapObject",
                "(Ljava/lang/Object;JLjava/lang/Object;Ljava/lang/Object;)Z",
                [expected, new],
            ) => {
                if old != *expected {
                    return Ok(0);
                }
                (*new, 1)
            }
            (
                "putObjectVolatile" | "putObject" | "putOrderedObject",
                "(Ljava/lang/Object;JLjava/lang/Object;)V",
                [v],
            ) => (*v, 0),
            (
                "getAndSetObject",
                "(Ljava/lang/Object;JLjava/lang/Object;)Ljava/lang/Object;",
                [v],
            ) => (*v, old),
            _ => bail!("尚未支援此原子操作 {name}{sig}"),
        };
        ensure!(value == 0 || self.is_type(value, &ty)?, "原子欄位型別不符");
        if let Some(k) = key {
            self.put_instance_field(*id, &k, value.into())?;
        } else {
            self.obj_mut(*id)?.items[index] = value;
        }
        Ok(result.into())
    }
    pub(super) fn numeric_updater(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let ty = if m.owner == LONG_UPDATER { "J" } else { "I" };
        let [id, other, rest @ ..] = args else {
            bail!("缺少更新器參數")
        };
        if m.name == "newUpdater" {
            ensure!(
                rest.is_empty()
                    && m.sig == format!("(Ljava/lang/Class;Ljava/lang/String;){}", m.owner),
                "更新器簽章不符"
            );
            let owner = self.obj(*id)?.text.clone();
            let field = self.obj(*other)?.text.clone();
            let key = Member::new(&owner, &field, ty);
            if self.provided(&owner)
                || !self
                    .class(&owner)?
                    .1
                    .declared
                    .get(&key)
                    .is_some_and(|flags| flags & (0x40 | 8) == 0x40)
            {
                return self.exception("Ljava/lang/IllegalArgumentException;", &field);
            }
            let updater = self.named(&m.owner, &field)?;
            self.bind_member(updater, key)?;
            return Ok(updater.into());
        }
        let key = self
            .obj(*id)?
            .member
            .as_deref()
            .cloned()
            .context("缺少更新欄位")?;
        ensure!(
            key.sig == ty && self.is_type(*other, &key.owner)?,
            "原子欄位物件不符"
        );
        self.numeric_field(*other, key, &m.name, &m.sig, rest, false)
    }
    fn numeric_field(
        &mut self,
        id: u32,
        key: Member,
        name: &str,
        sig: &str,
        words: &[u32],
        offset: bool,
    ) -> Result<u64> {
        let old = self.obj(id)?.fields.get(&key).copied().unwrap_or(0);
        let (next, value) = numeric_update(old, &key.sig, name, sig, words, offset)?;
        if let Some(next) = next {
            if !self.obj(id)?.fields.contains_key(&key) {
                self.charge(96 + key.name.len() + key.owner.len() + key.sig.len())?;
            }
            self.obj_mut(id)?.fields.insert(key, next);
        }
        Ok(value)
    }
}

pub(super) const INT_ARRAY: &str = "Ljava/util/concurrent/atomic/AtomicIntegerArray;";
pub(super) const LONG_ARRAY: &str = "Ljava/util/concurrent/atomic/AtomicLongArray;";
impl App {
    pub(super) fn atomic_array(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, params) = args.split_first().context("缺少原子陣列")?;
        let wide = m.owner == LONG_ARRAY;
        let (ty, array) = if wide { ("J", "[J") } else { ("I", "[I") };
        if m.name == "<init>" {
            let source = match (m.sig.as_str(), params) {
                ("(I)V", [n]) => {
                    if (*n as i32) < 0 {
                        return self
                            .exception("Ljava/lang/NegativeArraySizeException;", "原子陣列長度");
                    }
                    self.array(array, *n as usize)?
                }
                (sig, [src]) if sig == format!("({array})V") => {
                    if *src == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少來源陣列");
                    }
                    let a = self.obj(*src)?;
                    ensure!(a.ty == array, "原子陣列類型錯誤");
                    self.copy_array(*src, 0, a.array_len() as i32, false)?
                }
                _ => bail!("原子陣列建構子不符"),
            };
            self.obj_mut(id)?.listener = source;
            return Ok(0);
        }
        let source = self.obj(id)?.listener;
        let a = self.obj_mut(source)?;
        ensure!(a.ty == array, "原子陣列類型錯誤");
        if m.name == "length" && m.sig == "()I" {
            return Ok(a.array_len() as u64);
        }
        let (&index, words) = params.split_first().context("缺少原子陣列索引")?;
        let i = index as usize;
        if i >= a.array_len() {
            return self.exception("Ljava/lang/IndexOutOfBoundsException;", "原子陣列索引越界");
        }
        let sig = format!(
            "(Ljava/lang/Object;{}",
            m.sig.strip_prefix("(I").context("缺少索引型別")?
        );
        let high = if wide { a.high_words[i] } else { 0 };
        let old = u64::from(a.items[i]) | (u64::from(high) << 32);
        let (next, result) = numeric_update(old, ty, &m.name, &sig, words, false)?;
        if let Some(value) = next {
            a.items[i] = value as u32;
            if wide {
                a.high_words[i] = (value >> 32) as u32;
            }
        }
        Ok(result)
    }
}
pub(super) const LONG_ADDER: &str = "Ljava/util/concurrent/atomic/LongAdder;";
pub(super) const DOUBLE_ADDER: &str = "Ljava/util/concurrent/atomic/DoubleAdder;";
impl App {
    // 每個方法都在同一工作階段的一次排程中完成，不在讀改寫之間切換工作。
    pub(super) fn adder(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, rest) = args.split_first().context("缺少累加器")?;
        let double = m.owner == DOUBLE_ADDER;
        let bits = &mut self.obj_mut(id)?.scalar;
        let n = *bits;
        let whole = || {
            if double {
                f64::from_bits(n) as i64
            } else {
                n as i64
            }
        };
        let real = || {
            if double {
                f64::from_bits(n)
            } else {
                n as i64 as f64
            }
        };
        match (m.name.as_str(), m.sig.as_str(), double, rest) {
            ("<init>" | "reset", "()V", _, []) => *bits = 0,
            ("increment", "()V", false, []) => *bits = n.wrapping_add(1),
            ("decrement", "()V", false, []) => *bits = n.wrapping_sub(1),
            ("add", "(J)V", false, [_, _]) => *bits = n.wrapping_add(api::pair(rest, 0)?),
            ("add", "(D)V", true, [_, _]) => {
                *bits = (real() + f64::from_bits(api::pair(rest, 0)?)).to_bits()
            }
            ("sum" | "sumThenReset", "()J", false, [])
            | ("sum" | "sumThenReset", "()D", true, []) => {
                if m.name == "sumThenReset" {
                    *bits = 0
                }
                return Ok(n);
            }
            ("doubleValue", "()D", _, []) => return Ok(real().to_bits()),
            ("floatValue", "()F", _, []) => {
                return Ok((if double {
                    real() as f32
                } else {
                    whole() as f32
                })
                .to_bits()
                .into());
            }
            ("longValue", "()J", _, []) => return Ok(whole() as u64),
            ("intValue", "()I", _, []) => {
                return Ok(if double {
                    real() as i32 as u32
                } else {
                    n as u32
                }
                .into());
            }
            ("shortValue", "()S", _, []) => return Ok(whole() as i16 as u32 as u64),
            ("byteValue", "()B", _, []) => return Ok(whole() as i8 as u32 as u64),
            ("toString", "()Ljava/lang/String;", _, []) => {
                let text = if double {
                    format!("{:?}", real())
                } else {
                    whole().to_string()
                };
                return self.string(&text).map(u64::from);
            }
            _ => bail!("尚未支援此累加器操作"),
        }
        Ok(0)
    }
}
pub(super) const ATOMIC_LONG: &str = "Ljava/util/concurrent/atomic/AtomicLong;";
impl App {
    pub(super) fn atomic_long(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&receiver, words) = args.split_first().context("缺少原子長整數")?;
        // 與 AtomicLongFieldUpdater 共用寬度、簽章和比較交換規則。
        let sig = format!(
            "(Ljava/lang/Object;{}",
            m.sig.strip_prefix('(').context("原子方法原型錯誤")?
        );
        let value = &mut self.obj_mut(receiver)?.scalar;
        let (next, answer) = numeric_update(*value, "J", &m.name, &sig, words, false)?;
        if let Some(n) = next {
            *value = n;
        }
        Ok(answer)
    }
}
pub(super) const LONG_UPDATER: &str = "Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;";
pub(super) const INT_UPDATER: &str = "Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;";

// 只在單一執行緒的物件表內讀改寫，整數溢位依 Java 位寬截斷。
fn numeric_update(
    old: u64,
    ty: &str,
    name: &str,
    sig: &str,
    words: &[u32],
    offset: bool,
) -> Result<(Option<u64>, u64)> {
    let (arity, ret) = match name {
        "get" | "getAndIncrement" | "getAndDecrement" | "incrementAndGet" | "decrementAndGet" => {
            (0, ty)
        }
        "set" | "lazySet" => (1, "V"),
        "getAndAdd" | "addAndGet" | "getAndSet" => (1, ty),
        "compareAndSet" | "weakCompareAndSet" => (2, "Z"),
        _ => bail!("尚未支援此整數更新操作"),
    };
    let (width, mask) = match ty {
        "J" => (2, u64::MAX),
        "I" => (1, u32::MAX as u64),
        _ => bail!("非整數欄位"),
    };
    let index = if offset { "J" } else { "" };
    ensure!(
        sig == format!("(Ljava/lang/Object;{index}{}){ret}", ty.repeat(arity))
            && words.len() == width * arity,
        "原子操作簽章不符"
    );
    let arg = |i: usize| {
        let at = i * width;
        u64::from(words[at])
            | if width == 2 {
                u64::from(words[at + 1]) << 32
            } else {
                0
            }
    };
    let old = old & mask;
    let next = match name {
        "get" => return Ok((None, old)),
        "set" | "lazySet" | "getAndSet" => arg(0),
        "compareAndSet" | "weakCompareAndSet" => {
            return Ok(if old == arg(0) {
                (Some(arg(1)), 1)
            } else {
                (None, 0)
            });
        }
        "incrementAndGet" | "getAndIncrement" => old.wrapping_add(1),
        "decrementAndGet" | "getAndDecrement" => old.wrapping_sub(1),
        _ => old.wrapping_add(arg(0)),
    } & mask;
    Ok((
        Some(next),
        if ret == "V" {
            0
        } else if name.starts_with("get") {
            old
        } else {
            next
        },
    ))
}

#[cfg(test)]
#[test]
fn integer_updates() -> Result<()> {
    ensure!(
        numeric_update(
            u32::MAX as u64,
            "I",
            "incrementAndGet",
            "(Ljava/lang/Object;)I",
            &[],
            false
        )? == (Some(0), 0)
    );
    ensure!(
        numeric_update(
            1,
            "J",
            "getAndAdd",
            "(Ljava/lang/Object;JJ)J",
            &[2, 3],
            true
        )? == (Some((3 << 32) + 3), 1)
    );
    let sig = "(Ljava/lang/Object;JJ)Z";
    ensure!(
        numeric_update(5, "J", "compareAndSet", sig, &[5, 0, 4, 2], false)?
            == (Some((2 << 32) + 4), 1)
    );
    ensure!(numeric_update(5, "J", "compareAndSet", sig, &[5, 1, 4, 2], false)? == (None, 0));
    ensure!(numeric_update(5, "I", "compareAndSet", sig, &[5, 1, 4, 2], false).is_err());
    Ok(())
}
