//! 工作階段內的 Bundle 可保留有型別的值與物件參照。未處理跨程序序列化。
use super::*;

pub(super) const BUNDLE: &str = "Landroid/os/Bundle;";
pub(super) const READ_ONLY: u64 = 1;
impl App {
    pub(super) fn wide_bundle(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let [id, key, rest @ ..] = args else {
            bail!("缺少 Bundle 鍵")
        };
        ensure!(self.obj(*key)?.ty == "Ljava/lang/String;", "Bundle 鍵無效");
        let name = self.obj(*key)?.text.clone();
        let ty = if m.name.ends_with("Long") { "J" } else { "D" };
        if m.name.starts_with("put")
            && m.sig == format!("(Ljava/lang/String;{ty})V")
            && rest.len() == 2
        {
            self.bundle_put(*id, Member::new(BUNDLE, &name, ty), api::pair(rest, 0)?)?;
            return Ok(0);
        }
        ensure!(
            m.name.starts_with("get")
                && ((rest.is_empty() && m.sig == format!("(Ljava/lang/String;){ty}"))
                    || (rest.len() == 2 && m.sig == format!("(Ljava/lang/String;{ty}){ty}"))),
            "Bundle 64 位元參數無效"
        );
        let default = if rest.is_empty() {
            0
        } else {
            api::pair(rest, 0)?
        };
        Ok(self
            .obj(*id)?
            .fields
            .iter()
            .find(|(k, _)| k.name == name && k.sig == ty)
            .map_or(default, |(_, &value)| value))
    }

    pub(super) fn bundle(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 Bundle")?;
        let name = m.name.as_str();
        match (name, m.sig.as_str(), params) {
            ("<init>", "()V", []) => return Ok(0),
            ("<init>" | "setClassLoader", "(Ljava/lang/ClassLoader;)V", [loader]) => {
                self.obj_mut(id)?.listener = *loader;
                return Ok(0);
            }
            ("getClassLoader", "()Ljava/lang/ClassLoader;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            ("<init>", "(I)V", [n]) => {
                if (*n as i32) < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "容量不能為負數");
                }
                return Ok(0);
            }
            ("<init>" | "putAll", "(Landroid/os/PersistableBundle;)V", [source])
            | ("<init>", "(Landroid/os/Bundle;)V", [source])
            | ("putAll", "(Landroid/os/Bundle;)V", [source]) => {
                if name == "<init>" {
                    self.obj_mut(id)?.listener = self.obj(*source)?.listener;
                }
                let items = self.obj(*source)?.fields.clone();
                for (key, value) in items.0 {
                    self.bundle_put(id, key, value)?;
                }
                return Ok(0);
            }
            ("clear", "()V", []) => {
                self.obj_mut(id)?.fields.clear();
                return Ok(0);
            }
            ("size", "()I", []) => return Ok(self.obj(id)?.fields.len() as u32),
            ("isEmpty", "()Z", []) => return Ok(self.obj(id)?.fields.is_empty().into()),
            ("keySet", "()Ljava/util/Set;", []) => {
                let keys = self
                    .obj(id)?
                    .fields
                    .keys()
                    .map(|k| k.name.clone())
                    .collect::<Vec<_>>();
                let set = self.named("Ljava/util/LinkedHashSet;", "")?;
                self.charge(keys.len() * 4)?;
                for key in keys {
                    let v = self.string(&key)?;
                    self.obj_mut(set)?.items.push(v);
                }
                return Ok(set);
            }
            _ => (),
        }
        let (&key, rest) = params.split_first().context("未支援此 Bundle 操作")?;
        ensure!(
            key != 0 && self.obj(key)?.ty == "Ljava/lang/String;",
            "Bundle 鍵無效"
        );
        let key = self.obj(key)?.text.clone();
        let found = self.obj(id)?.fields.iter().find(|(k, _)| k.name == key);
        match (name, m.sig.as_str(), rest) {
            ("get", "(Ljava/lang/String;)Ljava/lang/Object;", []) => {
                let Some((field, &bits)) = found else {
                    return Ok(0);
                };
                let ty = field.sig.clone();
                return self.box_result(&ty, bits);
            }
            ("containsKey", "(Ljava/lang/String;)Z", []) => return Ok(found.is_some().into()),
            ("remove", "(Ljava/lang/String;)V", []) => {
                self.obj_mut(id)?.fields.retain(|k, _| k.name != key);
                return Ok(0);
            }
            _ => (),
        }
        let kind = name
            .strip_prefix("put")
            .or_else(|| name.strip_prefix("get"))
            .context("未支援此 Bundle 操作")?;
        let ty = match kind {
            "String" => "Ljava/lang/String;",
            "CharSequence" => "Ljava/lang/CharSequence;",
            "Bundle" => BUNDLE,
            "Parcelable" => "Landroid/os/Parcelable;",
            "Serializable" => "Ljava/io/Serializable;",
            "SparseParcelableArray" => "Landroid/util/SparseArray;",
            "Binder" => "Landroid/os/IBinder;",
            "Byte" => "B",
            "Short" => "S",
            "Char" => "C",
            "CharArray" => "[C",
            "ShortArray" => "[S",
            "FloatArray" => "[F",
            "DoubleArray" => "[D",
            "BooleanArray" => "[Z",
            "CharSequenceArray" => "[Ljava/lang/CharSequence;",
            "Size" => "Landroid/util/Size;",
            "SizeF" => "Landroid/util/SizeF;",
            "StringArrayList"
            | "IntegerArrayList"
            | "CharSequenceArrayList"
            | "ParcelableArrayList" => "Ljava/util/ArrayList;",
            "Int" => "I",
            "Boolean" => "Z",
            "Float" => "F",
            "IntArray" => "[I",
            "LongArray" => "[J",
            "ByteArray" => "[B",
            "StringArray" => "[Ljava/lang/String;",
            "ParcelableArray" => "[Landroid/os/Parcelable;",
            _ => bail!("尚未支援此 Bundle 型別"),
        };
        if name.starts_with("put")
            && m.sig == format!("(Ljava/lang/String;{ty})V")
            && let [value] = rest
        {
            self.bundle_put(id, Member::new(BUNDLE, &key, ty), (*value).into())?;
            return Ok(0);
        }
        if name.starts_with("get")
            && (m.sig == format!("(Ljava/lang/String;){ty}")
                || m.sig == format!("(Ljava/lang/String;{ty}){ty}"))
        {
            if let Some((k, &value)) = found
                && (k.sig == ty
                    || (k.sig == BUNDLE && kind == "Parcelable")
                    || (k.sig == "Ljava/lang/String;" && kind == "CharSequence"))
            {
                return Ok(value as u32);
            }
            return Ok(rest.first().copied().unwrap_or(0));
        }
        bail!("尚未支援此 Bundle 簽章")
    }
    pub(super) fn bundle_put(
        &mut self,
        id: u32,
        key: impl Into<Rc<Member>>,
        value: u64,
    ) -> Result<()> {
        let target = self.obj(id)?;
        if target.scalar == READ_ONLY
            && matches!(
                target.ty.as_str(),
                BUNDLE | "Landroid/os/PersistableBundle;"
            )
        {
            return self.exception(
                "Ljava/lang/UnsupportedOperationException;",
                "共用的空 Bundle 不可修改",
            );
        }
        let key = key.into();
        self.charge(key.name.len() + key.sig.len() + 128)?;
        let fields = &mut self.obj_mut(id)?.fields;
        fields.retain(|k, _| k.name != key.name);
        fields.insert(key, value);
        Ok(())
    }
}
