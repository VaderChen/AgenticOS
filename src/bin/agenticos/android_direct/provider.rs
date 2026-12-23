//! 工作階段內的 Java 服務提供者資料。只記錄應用程式註冊的項目，不變更主機設定。
use super::*;
pub(super) const TYPE: &str = "Ljava/security/Provider;";
pub(super) const SECURITY: &str = "Ljava/security/Security;";

#[derive(Default)]
pub(super) struct Registry {
    pub(super) order: Vec<u32>,
    properties: HashMap<String, u32>,
}

impl App {
    pub(super) fn provider_spi(&mut self, p: u32, service: u32, base: &str) -> Result<Option<u32>> {
        if service == 0 {
            return Ok(None);
        }
        let class = self.invoke(
            &Member::new(
                "Ljava/security/Provider$Service;",
                "getClassName",
                "()Ljava/lang/String;",
            ),
            &[service],
            0x6e,
        )? as u32;
        // 由註冊服務的提供者所屬載入器解析實作類別。
        let raw = descriptor(&self.obj(class)?.text);
        ensure!(!raw.starts_with("L@"), "提供者不可指定內部載入器");
        let class = dex::qualified(&raw, dex::scope(&self.obj(p)?.ty));
        if Self::platform(&class)
            || self.find_class(&class)?.is_none()
            || !self.subtype(class.clone(), base)?
        {
            return Ok(None);
        }
        self.initialize(&class)?;

        self.new_reflected_instance(&class).map(Some)
    }
    fn provider_position(&self, name: &str) -> Result<Option<usize>> {
        for (index, &id) in self.providers.order.iter().enumerate() {
            if self.obj(self.obj(id)?.id)?.text == name {
                return Ok(Some(index));
            }
        }
        Ok(None)
    }

    pub(super) fn provider_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        if m.owner == SECURITY {
            self.ensure_tls_provider()?;
        }
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (
                TYPE,
                "<init>",
                "(Ljava/lang/String;DLjava/lang/String;)V",
                [id, name, _, _, info],
            ) => {
                let version = api::pair(args, 2)?;
                let class = dex::unqualified(&self.obj(*id)?.ty)
                    .trim_start_matches('L')
                    .trim_end_matches(';')
                    .replace('/', ".");
                let class = self.string(&class)?;
                let ver = self.string(&format!("{:?}", f64::from_bits(version)))?;
                let obj = self.obj_mut(*id)?;
                obj.id = *name;
                obj.scalar = version;
                obj.listener = *info;
                self.charge(32)?;
                for (label, value) in [
                    ("name", *name),
                    ("version", ver),
                    ("info", *info),
                    ("className", class),
                ] {
                    let k = self.intern(&format!("Provider.id {label}"), None)?;
                    let v = if value == 0 {
                        self.intern("null", None)?
                    } else {
                        value
                    };
                    self.obj_mut(*id)?.items.extend([k, v]);
                }
                Ok(0)
            }
            (TYPE, "getName", "()Ljava/lang/String;", [id]) => Ok(self.obj(*id)?.id),
            (TYPE, "getInfo", "()Ljava/lang/String;", [id]) => Ok(self.obj(*id)?.listener),
            (TYPE, "toString", "()Ljava/lang/String;", [id]) => {
                let obj = self.obj(*id)?;
                self.string(&format!(
                    "{} version {:?}",
                    self.obj(obj.id)?.text,
                    f64::from_bits(obj.scalar)
                ))
            }
            (
                TYPE,
                "put",
                "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                [_, key, val],
            )
            | (
                TYPE,
                "setProperty",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;",
                [_, key, val],
            ) => {
                if *key == 0 || *val == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "空的提供者屬性");
                }
                if self.obj(*key)?.text.starts_with("Provider.") {
                    return Ok(0);
                }
                self.api(
                    &Member::new(
                        "Ljava/util/Hashtable;",
                        "put",
                        "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                    ),
                    args,
                )
            }
            (TYPE, "get", "(Ljava/lang/Object;)Ljava/lang/Object;", [_, _])
            | (TYPE, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;", [_, _]) => {
                let value = self.api(
                    &Member::new(
                        "Ljava/util/Hashtable;",
                        "get",
                        "(Ljava/lang/Object;)Ljava/lang/Object;",
                    ),
                    args,
                )?;
                if m.name == "getProperty"
                    && value != 0
                    && self.obj(value)?.ty != "Ljava/lang/String;"
                {
                    return Ok(0);
                }
                Ok(value)
            }
            (TYPE, "stringPropertyNames", "()Ljava/util/Set;", [id]) => {
                let keys = self
                    .obj(*id)?
                    .items
                    .chunks_exact(2)
                    .filter(|e| {
                        e.iter()
                            .all(|&v| self.obj(v).is_ok_and(|o| o.ty == "Ljava/lang/String;"))
                    })
                    .map(|e| e[0])
                    .collect::<Vec<_>>();
                let set = self.named("Ljava/util/HashSet;", "")?;
                self.charge(keys.len() * 4)?;
                self.obj_mut(set)?.items = keys;
                Ok(set)
            }
            (
                TYPE,
                "getService",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/security/Provider$Service;",
                [id, kind, name],
            ) => {
                if *kind == 0 || *name == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少服務型別或名稱");
                }
                // 查詢由屬性宣告的服務及別名，服務的建立與執行仍須各自支援。
                let prefix = format!("{}.", self.obj(*kind)?.text);
                let prop = |key: &str| -> Result<Option<(u32, u32)>> {
                    for pair in self.obj(*id)?.items.chunks_exact(2) {
                        let k = self.obj(pair[0])?;
                        if k.ty == "Ljava/lang/String;"
                            && k.text.eq_ignore_ascii_case(key)
                            && self.obj(pair[1])?.ty == "Ljava/lang/String;"
                        {
                            return Ok(Some((pair[0], pair[1])));
                        }
                    }
                    Ok(None)
                };
                let requested = format!("{prefix}{}", self.obj(*name)?.text);
                let target = if let Some((_, alias)) = prop(&format!("Alg.Alias.{requested}"))? {
                    format!("{prefix}{}", self.obj(alias)?.text)
                } else {
                    requested
                };
                let Some((key, class)) = prop(&target)? else {
                    return Ok(0);
                };
                let algorithm = self.obj(key)?.text[prefix.len()..].to_owned();
                let algorithm = self.string(&algorithm)?;
                let service = self.named("Ljava/security/Provider$Service;", "")?;
                self.charge(16)?;
                self.obj_mut(service)?.items = vec![*id, *kind, algorithm, class];
                Ok(service)
            }
            (SECURITY, "insertProviderAt", "(Ljava/security/Provider;I)I", [id, _])
            | (SECURITY, "addProvider", "(Ljava/security/Provider;)I", [id]) => {
                if *id == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少安全服務提供者");
                }
                let name = &self.obj(self.obj(*id)?.id)?.text;
                if self.provider_position(name)?.is_some() {
                    return Ok(u32::MAX);
                }
                let index = if let Some(&n) = args.get(1).filter(|&&n| n as i32 > 0) {
                    (n as usize - 1).min(self.providers.order.len())
                } else {
                    self.providers.order.len()
                };
                self.charge(4)?;
                self.providers.order.insert(index, *id);
                Ok(index as u32 + 1)
            }
            (SECURITY, "getProvider", "(Ljava/lang/String;)Ljava/security/Provider;", [name])
            | (SECURITY, "removeProvider", "(Ljava/lang/String;)V", [name]) => {
                if *name == 0 {
                    return Ok(0);
                }
                let Some(i) = self.provider_position(&self.obj(*name)?.text)? else {
                    return Ok(0);
                };
                if m.name == "removeProvider" {
                    self.providers.order.remove(i);
                    Ok(0)
                } else {
                    Ok(self.providers.order[i])
                }
            }
            (SECURITY, "getProviders", "()[Ljava/security/Provider;", []) => {
                let arr = self.array("[Ljava/security/Provider;", self.providers.order.len())?;
                self.obj_mut(arr)?.items = self.providers.order.clone();
                Ok(arr)
            }
            (SECURITY, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;", [key]) => {
                if *key == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少安全屬性名稱");
                }
                let name = &self.obj(*key)?.text;
                if let Some(value) = self.providers.properties.get(name) {
                    return Ok(*value);
                }
                match name.as_str() {
                    "ssl.KeyManagerFactory.algorithm" | "ssl.TrustManagerFactory.algorithm" => {
                        self.intern("PKIX", None)
                    }
                    _ => Ok(0),
                }
            }
            (SECURITY, "setProperty", "(Ljava/lang/String;Ljava/lang/String;)V", [key, value]) => {
                if *key == 0 || *value == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少安全屬性");
                }
                let key = self.obj(*key)?.text.clone();
                let value = self.obj(*value)?.text.trim_matches(|c| c <= ' ').to_owned();
                self.charge(key.len() + 32)?;
                let value = self.string(&value)?;
                self.providers.properties.insert(key, value);
                Ok(0)
            }
            ("Ljava/security/Provider$Service;", op, ret, [id]) => {
                let index = match (op, ret) {
                    ("getProvider", "()Ljava/security/Provider;") => 0,
                    ("getType", "()Ljava/lang/String;") => 1,
                    ("getAlgorithm", "()Ljava/lang/String;") => 2,
                    ("getClassName", "()Ljava/lang/String;") => 3,
                    _ => bail!("尚未支援此服務操作"),
                };
                self.obj(*id)?
                    .items
                    .get(index)
                    .copied()
                    .context("服務描述不完整")
            }
            _ => bail!("尚未支援此服務提供者 API"),
        }
    }
}
