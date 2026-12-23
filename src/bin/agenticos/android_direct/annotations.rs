//! 按需查閱 APK 的 DEX 註解目錄。成員按完整原型配對，註解值只用來源 DEX 的索引解析。
use super::*;
use rd_dex::annotations::{
    EncodedAnnotation, EncodedValue as Value, Visibility, parse_annotation_item,
    parse_annotation_set_item, parse_annotation_set_ref_list, parse_annotations_directory,
};

const VALUES: &str = "[Ljava/lang/annotation/Annotation;";
const INHERITED: &str = "Ljava/lang/annotation/Inherited;";
const DEFAULT: &str = "Ldalvik/annotation/AnnotationDefault;";
pub(super) struct Instance {
    dex: usize,
    annotation: EncodedAnnotation,
}

impl Dex {
    fn annotation_offset(
        &self,
        dir: u32,
        member: Option<&Member>,
        parameters: bool,
    ) -> Result<u32> {
        if dir == 0 {
            return Ok(0);
        }
        let data = self.0.as_bytes();
        let Some(key) = member else {
            return u32at(data, dir as usize);
        };
        for i in 1..=3 {
            ensure!(u32at(data, dir as usize + 4 * i)? <= 8192, "註解目錄過大");
        }
        let table = parse_annotations_directory(data, dir)?;
        let method = key.sig.starts_with('(');
        let rows = if parameters {
            table.parameter_annotations
        } else if method {
            table.method_annotations
        } else {
            table.field_annotations
        };
        for (idx, offset) in rows {
            if self.member(idx as usize, method)? == *key {
                return Ok(offset);
            }
        }
        Ok(0)
    }
    fn annotation_offsets(&self, at: u32, visibility: Visibility) -> Result<Vec<u32>> {
        if at == 0 {
            return Ok(Vec::new());
        }
        let data = self.0.as_bytes();
        ensure!(u32at(data, at as usize)? <= 256, "註解集合過大");
        let mut offsets = parse_annotation_set_item(data, at)?;
        for &idx in &offsets {
            ensure!(
                matches!(data.get(idx as usize), Some(0..=2)),
                "註解可見度無效"
            );
        }
        offsets.retain(|&idx| data[idx as usize] == visibility.code());
        Ok(offsets)
    }
    fn read_annotation(&self, at: u32) -> Result<EncodedAnnotation> {
        Ok(parse_annotation_item(self.0.as_bytes(), at)?.annotation)
    }
    fn parameter_sets(&self, at: u32, count: usize) -> Result<Vec<u32>> {
        ensure!(count <= 255, "參數過多");
        if at == 0 {
            return Ok(vec![0; count]);
        }
        let data = self.0.as_bytes();
        ensure!(
            u32at(data, at as usize)? as usize == count,
            "參數註解數量不符"
        );
        Ok(parse_annotation_set_ref_list(data, at)?)
    }
    fn annotation_field(
        &self,
        annotation: &EncodedAnnotation,
        name: &str,
    ) -> Result<Option<Value>> {
        for part in &annotation.elements {
            if self.text(part.name_idx as usize)? == name {
                return Ok(Some(part.value.clone()));
            }
        }
        Ok(None)
    }
}

// DEX 將泛型簽章分散在多個字串。僅解析被查詢的父類別，不展開介面或執行類別初始化。
const SIGNATURE: &str = "Ldalvik/annotation/Signature;";
pub(super) const PARAMETERIZED: &str = "Ljava/lang/reflect/ParameterizedType;";
pub(super) const WILDCARD: &str = "Ljava/lang/reflect/WildcardType;";
enum Argument {
    Exact(ConcreteType),
    Extends(ConcreteType),
    Super(ConcreteType),
    Any,
}
struct ConcreteType {
    raw: String,
    parameters: Vec<Argument>,
}
fn superclass_signature(mut text: &str) -> Result<ConcreteType> {
    if text.starts_with('<') {
        // 略過類別本身的型別參數宣告及其上界。
        let mut level = 0;
        for (i, c) in text.char_indices() {
            if c == '<' {
                level += 1;
            }
            if c == '>' {
                level -= 1;
                if level == 0 {
                    text = &text[i + 1..];
                    break;
                }
            }
        }
        ensure!(level == 0, "型別參數宣告未結束");
    }
    fn parse(input: &mut &str, depth: usize) -> Result<ConcreteType> {
        ensure!(depth < 32, "泛型巢狀過深");
        let start = *input;
        let element = start.trim_start_matches('[');
        let rank = start.len() - element.len();
        ensure!(rank <= 255, "陣列維度過高");
        let mut parameters = Vec::new();
        if rank > 0
            && element
                .as_bytes()
                .first()
                .is_some_and(|v| b"ZBSCIJFD".contains(v))
        {
            *input = &element[1..];
            return Ok(ConcreteType {
                raw: start[..rank + 1].into(),
                parameters,
            });
        }
        ensure!(element.starts_with('L'), "只支援具體類別和陣列型別參數");
        let end = element.find(['<', ';']).context("類別簽章未結束")?;
        ensure!(
            end > 1 && !element[..end].contains(['.', '>', '[', ':']),
            "類別簽章無效"
        );
        let raw = format!("{};", &start[..rank + end]);
        *input = &element[end..];
        if let Some(args) = input.strip_prefix('<') {
            ensure!(rank == 0, "尚未支援泛型陣列");
            *input = args;
            while !input.starts_with('>') {
                ensure!(parameters.len() < 255, "型別參數過多");
                parameters.push(if let Some(rest) = input.strip_prefix('*') {
                    *input = rest;
                    Argument::Any
                } else if let Some(rest) = input.strip_prefix('+') {
                    *input = rest;
                    Argument::Extends(parse(input, depth + 1)?)
                } else if let Some(rest) = input.strip_prefix('-') {
                    *input = rest;
                    Argument::Super(parse(input, depth + 1)?)
                } else {
                    Argument::Exact(parse(input, depth + 1)?)
                });
            }
            ensure!(!parameters.is_empty(), "型別參數不可為空");
            *input = &input[1..];
        }
        *input = input.strip_prefix(';').context("類別簽章缺少結尾")?;
        Ok(ConcreteType { raw, parameters })
    }
    ensure!(text.starts_with('L'), "父類別簽章無效");
    let result = parse(&mut text, 0)?;
    ensure!(
        text.is_empty() || text.starts_with('L'),
        "父類別簽章尾端無效"
    );
    Ok(result)
}
impl App {
    fn concrete_type(&mut self, ty: ConcreteType) -> Result<u32> {
        self.tick()?;
        let class = self.class_value(&ty.raw)?;
        if ty.parameters.is_empty() {
            return Ok(class);
        }
        self.charge(ty.parameters.len() * 4)?;
        let parameters = ty
            .parameters
            .into_iter()
            .map(|v| {
                let (upper, lower) = match v {
                    Argument::Exact(t) => return self.concrete_type(t),
                    Argument::Extends(t) => (self.concrete_type(t)?, 0),
                    Argument::Super(t) => (
                        self.class_value("Ljava/lang/Object;")?,
                        self.concrete_type(t)?,
                    ),
                    Argument::Any => (self.class_value("Ljava/lang/Object;")?, 0),
                };
                let id = self.named(WILDCARD, "")?;
                let bounds = self.obj_mut(id)?;
                bounds.listener = upper;
                bounds.id = lower;
                Ok(id)
            })
            .collect::<Result<Vec<_>>>()?;
        let id = self.named(PARAMETERIZED, "")?;
        let obj = self.obj_mut(id)?;
        obj.listener = class;
        obj.items = parameters;
        Ok(id)
    }
    pub(super) fn reflected_interfaces(&mut self, ty: &str) -> Result<u32> {
        // 只列出直接宣告的介面。保留 DEX 的順序及定義載入器，不觸發類別初始化。
        let names = if ty.starts_with('[') {
            vec![
                "Ljava/lang/Cloneable;".to_owned(),
                "Ljava/io/Serializable;".to_owned(),
            ]
        } else if !ty.starts_with('L') {
            Vec::new()
        } else if self.provided(ty) {
            types::parents(ty)
                .filter(|p| types::class_flags(p).is_some_and(|f| f & 0x200 != 0))
                .map(str::to_owned)
                .collect()
        } else {
            self.class(ty)?.1.interfaces.clone()
        };
        let out = self.array("[Ljava/lang/Class;", names.len())?;
        for (i, name) in names.iter().enumerate() {
            let value = self.class_value(name)?;
            self.obj_mut(out)?.items[i] = value;
        }
        Ok(out)
    }
    pub(super) fn reflected_parent(&mut self, ty: &str, generic: bool) -> Result<u32> {
        let object = "Ljava/lang/Object;";
        if ty == object || ty.len() == 1 {
            return Ok(0);
        }
        if ty.starts_with('[') {
            return self.class_value(object);
        }
        if self.provided(ty) {
            if types::class_flags(ty).is_some_and(|flags| flags & 0x200 != 0) {
                return Ok(0);
            }
            let parent = types::parents(ty)
                .find(|p| types::class_flags(p).is_some_and(|flags| flags & 0x200 == 0))
                .unwrap_or(object);
            return self.class_value(parent);
        }
        let (idx, class) = self.class(ty)?;
        if class.flags & 0x200 != 0 || class.parent.is_empty() {
            return Ok(0);
        }
        let (idx, dir, parent) = (*idx, class.annotations, class.parent.clone());
        if generic && dir != 0 {
            let dex = &self.dex[idx];
            let set = dex.annotation_offset(dir, None, false)?;
            for offset in dex.annotation_offsets(set, Visibility::System)? {
                let a = dex.read_annotation(offset)?;
                if dex.ty(a.type_idx as usize)? != SIGNATURE {
                    continue;
                }
                let Some(Value::Array(parts)) = dex.annotation_field(&a, "value")? else {
                    bail!("缺少類別簽章");
                };
                let mut text = String::new();
                for part in parts {
                    let Value::String(index) = part else {
                        bail!("簽章片段必須是字串");
                    };
                    let part = dex.text(index as usize)?;
                    ensure!(text.len() + part.len() <= 16384, "類別簽章太長");
                    text.push_str(&part);
                }
                let signature = superclass_signature(&text)?;
                ensure!(signature.raw == parent, "DEX 父類別與簽章不符");
                return self.concrete_type(signature);
            }
        }
        self.class_value(&parent)
    }
}
#[cfg(test)]
#[test]
fn concrete_superclass() {
    let sig =
        superclass_signature("<T:Ljava/lang/Object;>Lx/A<Ly/B<[[I>;[Lz/C;>;Ljava/io/Serializable;")
            .unwrap();
    assert_eq!(sig.raw, "Lx/A;");
    let [Argument::Exact(first), Argument::Exact(second)] = sig.parameters.as_slice() else {
        panic!()
    };
    assert!(matches!(&first.parameters[0],Argument::Exact(param) if param.raw=="[[I"));
    assert_eq!(second.raw, "[Lz/C;");
    for s in [
        "La<;",
        "L<>;",
        "La<Lb;",
        "Lx/L<+*>;",
        "Lx/L<TT;>;",
        "[I",
        "<TT:",
    ] {
        assert!(superclass_signature(s).is_err());
    }
    assert!(superclass_signature(&"La<".repeat(40)).is_err());
}

fn annotation_size(a: &EncodedAnnotation) -> usize {
    fn nested(v: &Value) -> usize {
        match v {
            Value::Array(vs) => {
                vs.capacity() * size_of::<Value>() + vs.iter().map(nested).sum::<usize>()
            }
            Value::Annotation(a) => annotation_size(a),
            _ => 0,
        }
    }
    a.elements.capacity() * size_of::<rd_dex::annotations::AnnotationElement>()
        + a.elements
            .iter()
            .map(|item| nested(&item.value))
            .sum::<usize>()
}

impl App {
    fn annotation_instance(&mut self, dex: usize, annotation: EncodedAnnotation) -> Result<u32> {
        let ty = self.dex[dex].ty(annotation.type_idx as usize)?;
        self.charge(annotation_size(&annotation) + size_of::<Instance>())?;
        let id = self.named(&ty, "")?;
        self.annotations.insert(id, Instance { dex, annotation });
        Ok(id)
    }

    // 系統註解中的預設值在註解介面自己的 DEX 內，未必和使用者相同。
    fn annotation_default(&mut self, key: &Member) -> Result<Option<(usize, Value)>> {
        ensure!(!self.provided(&key.owner), "平台宣告索引不含註解預設值");
        let (idx, class) = self.class(&key.owner)?;
        if class.flags & 0x2000 == 0 {
            return Ok(None);
        }
        let (idx, dir) = (*idx, class.annotations);
        let dex = &self.dex[idx];
        let set = dex.annotation_offset(dir, None, false)?;
        for offset in dex.annotation_offsets(set, Visibility::System)? {
            let a = dex.read_annotation(offset)?;
            if dex.ty(a.type_idx as usize)? == DEFAULT {
                let Some(Value::Annotation(inner)) = dex.annotation_field(&a, "value")? else {
                    bail!("註解預設值格式錯誤")
                };
                ensure!(
                    dex.ty(inner.type_idx as usize)? == key.owner,
                    "註解預設值類型不符"
                );
                return Ok(dex.annotation_field(&inner, &key.name)?.map(|v| (idx, v)));
            }
        }
        Ok(None)
    }

    fn annotation_value(&mut self, idx: usize, ty: &str, value: Value) -> Result<u64> {
        self.tick()?;
        Ok(match (value, ty) {
            (Value::Byte(v), "B") => v as u32 as u64,
            (Value::Short(v), "S") => v as u32 as u64,
            (Value::Char(v), "C") => v as u64,
            (Value::Boolean(v), "Z") => v as u64,
            (Value::Int(v), "I") => v as u32 as u64,
            (Value::Float(v), "F") => v.to_bits().into(),
            (Value::Long(v), "J") => v as u64,
            (Value::Double(v), "D") => v.to_bits(),
            (Value::String(s), "Ljava/lang/String;") => {
                self.string(&self.dex[idx].text(s as usize)?)?.into()
            }
            (Value::Type(t), "Ljava/lang/Class;") => {
                self.class_value(&self.dex[idx].ty(t as usize)?)?.into()
            }
            (Value::Enum(f), _) => {
                let field = self.dex[idx].member(f as usize, false)?;
                ensure!(field.owner == ty && field.sig == ty, "列舉型別不符");
                self.static_field(&field)?
            }
            (Value::Annotation(a), _) => {
                ensure!(
                    self.dex[idx].ty(a.type_idx as usize)? == ty,
                    "巢狀註解型別不符"
                );
                self.annotation_instance(idx, a)?.into()
            }
            (Value::Array(values), _) => {
                let element = ty.strip_prefix('[').context("註解陣列型別不符")?;
                ensure!(!element.starts_with('['), "註解不能有多維陣列");
                let array = self.array(ty, values.len())?;
                for (i, v) in values.into_iter().enumerate() {
                    let bits = self.annotation_value(idx, element, v)?;
                    let obj = self.obj_mut(array)?;
                    obj.items[i] = bits as u32;
                    if matches!(element, "D" | "J") {
                        obj.high_words[i] = (bits >> 32) as u32;
                    }
                }
                array.into()
            }
            _ => bail!("註解成員型別不符 {ty}"),
        })
    }
    pub(super) fn annotation_member(&mut self, id: u32, key: &Member) -> Result<u64> {
        let ty = self.obj(id)?.ty.clone();
        if key.name == "annotationType" && key.sig == "()Ljava/lang/Class;" {
            return Ok(self.class_value(&ty)?.into());
        }
        ensure!(key.owner == ty, "尚未支援註解物件的 {}", key.name);
        let ret = key.sig.strip_prefix("()").context("註解成員不可有參數")?;
        let a = &self.annotations[&id];
        let (idx, value) = match self.dex[a.dex].annotation_field(&a.annotation, &key.name)? {
            Some(value) => (a.dex, value),
            None => self
                .annotation_default(key)?
                .context("缺少註解成員與預設值")?,
        };
        self.annotation_value(idx, ret, value)
    }

    fn inherited_annotation(&mut self, ty: &str) -> Result<bool> {
        // SDK 宣告表未收錄平台註解的後設資料。
        if self.provided(ty) {
            return Ok(false);
        }
        let (idx, class) = self.class(ty)?;
        let (idx, dir) = (*idx, class.annotations);
        let dex = &self.dex[idx];
        let set = dex.annotation_offset(dir, None, false)?;
        for offset in dex.annotation_offsets(set, Visibility::Runtime)? {
            let annotation = dex.read_annotation(offset)?;
            if dex.ty(annotation.type_idx as usize)? == INHERITED {
                return Ok(true);
            }
        }
        Ok(false)
    }
    fn annotation_array(&mut self, values: Vec<u32>) -> Result<u32> {
        let result = self.array(VALUES, values.len())?;
        self.obj_mut(result)?.items = values;
        Ok(result)
    }
    pub(super) fn annotation_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&receiver, params) = args.split_first().context("缺少反射物件")?;
        let obj = self.obj(receiver)?;
        let member = obj.member.as_deref().cloned();
        let mut owner = member
            .as_ref()
            .map_or_else(|| obj.text.clone(), |key| key.owner.clone());
        let count = obj.items.len();
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let wanted = match (name, sig, params) {
            ("isAnnotation", "()Z", []) if m.owner == "Ljava/lang/Class;" => {
                if self.provided(&owner) {
                    return Ok(types::parents(&owner)
                        .any(|t| t == "Ljava/lang/annotation/Annotation;")
                        as u32);
                }
                return Ok((owner.len() > 1 && self.class(&owner)?.1.flags & 0x2000 != 0) as u32);
            }
            ("getDefaultValue", "()Ljava/lang/Object;", [])
                if m.owner == "Ljava/lang/reflect/Method;" =>
            {
                let key = member.context("缺少方法")?;
                let Some((idx, v)) = self.annotation_default(&key)? else {
                    return Ok(0);
                };
                let ty = key.sig.strip_prefix("()").context("註解成員不可有參數")?;
                let bits = self.annotation_value(idx, ty, v)?;
                return self.box_result(ty, bits);
            }
            (
                "getAnnotations" | "getDeclaredAnnotations",
                "()[Ljava/lang/annotation/Annotation;",
                [],
            ) => None,
            (
                "getAnnotation" | "getDeclaredAnnotation",
                "(Ljava/lang/Class;)Ljava/lang/annotation/Annotation;",
                [ty],
            )
            | ("isAnnotationPresent", "(Ljava/lang/Class;)Z", [ty]) => {
                if *ty == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少註解類別");
                }
                Some(self.obj(*ty)?.text.clone())
            }
            ("getParameterAnnotations", "()[[Ljava/lang/annotation/Annotation;", []) => {
                let key = member.as_ref().context("缺少方法")?;
                ensure!(key.sig.starts_with('('), "參數註解只適用於方法或建構子");
                let (idx, class) = self.class(&owner)?;
                let (idx, dir) = (*idx, class.annotations);
                let at = self.dex[idx].annotation_offset(dir, Some(key), true)?;
                let sets = self.dex[idx].parameter_sets(at, count)?;
                let result = self.array("[[Ljava/lang/annotation/Annotation;", count)?;
                for (i, set) in sets.into_iter().enumerate() {
                    let mut elements = vec![];
                    for offset in self.dex[idx].annotation_offsets(set, Visibility::Runtime)? {
                        self.tick()?;
                        elements.push(
                            self.annotation_instance(idx, self.dex[idx].read_annotation(offset)?)?,
                        );
                    }
                    let array = self.annotation_array(elements)?;
                    self.obj_mut(result)?.items[i] = array;
                }
                return Ok(result);
            }
            _ => bail!("不支援此註解查詢"),
        };
        let mut seen = std::collections::HashSet::new();
        let mut result = vec![];
        let inherit = member.is_none() && !name.starts_with("getDeclared");
        let mut depth = 0;
        while !owner.is_empty() && owner.len() > 1 && !owner.starts_with('[') {
            if self.provided(&owner) {
                // 由平台載入的類別及成員不可能引用應用的類別載入器才提供的註解。
                // 查詢平台本身的註解或列舉全部註解仍需要完整的執行期索引。
                let application_annotation = wanted.as_ref().is_some_and(|ty| !self.provided(ty))
                    && types::class_flags(&owner).is_some();
                ensure!(
                    depth > 0 || application_annotation,
                    "平台宣告索引不含執行期註解"
                );
                break;
            }
            ensure!(depth < 48, "註解繼承過深");
            let (idx, class) = self.class(&owner)?;
            let (idx, dir, parent) = (*idx, class.annotations, class.parent.clone());
            let set = self.dex[idx].annotation_offset(dir, member.as_ref(), false)?;
            for offset in self.dex[idx].annotation_offsets(set, Visibility::Runtime)? {
                self.tick()?;
                let a = self.dex[idx].read_annotation(offset)?;
                let ty = self.dex[idx].ty(a.type_idx as usize)?;
                if wanted.as_ref().is_some_and(|s| s != &ty)
                    || !seen.insert(ty.clone())
                    || depth > 0 && !self.inherited_annotation(&ty)?
                {
                    continue;
                }
                if name == "isAnnotationPresent" {
                    return Ok(1);
                }
                let id = self.annotation_instance(idx, a)?;
                if wanted.is_some() {
                    return Ok(id);
                }
                result.push(id);
            }
            if !inherit {
                break;
            }
            owner = parent;
            depth += 1;
        }
        if wanted.is_some() {
            Ok(0)
        } else {
            self.annotation_array(result)
        }
    }
}
