//! 從 APK 與分割檔的 META-INF/services 取得宣告。首次 next 才建立實例。
use super::*;
pub(super) const TYPE: &str = "Ljava/util/ServiceLoader;";
pub(super) const ITER: &str = "Ljava/util/ServiceLoader$LazyIterator;";
const CONFIG: &str = "Ljava/util/ServiceConfigurationError;";
impl App {
    pub(super) fn provider_service(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少服務參數")?;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("load", "(Ljava/lang/Class;)Ljava/util/ServiceLoader;", [])
            | (
                "load",
                "(Ljava/lang/Class;Ljava/lang/ClassLoader;)Ljava/util/ServiceLoader;",
                [_],
            ) => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少服務類別");
                }
                let name = self.obj(id)?.text.clone();
                let ty = name
                    .strip_prefix('L')
                    .and_then(|s| s.strip_suffix(';'))
                    .context("服務類別名稱無效")?;
                let path = format!("META-INF/services/{}", ty.replace('/', "."));
                let mut seen = std::collections::HashSet::new();
                let mut ordered = vec![];
                let mut left = 256 * 1024;
                for zip in std::iter::once(&mut self.package.archive)
                    .chain(self.package.splits.iter_mut().map(|(_, a)| a))
                {
                    if zip.index_for_name(&path).is_none() {
                        continue;
                    }
                    let data = package::read(zip, &path, left)?;
                    left -= data.len() as u64;
                    for line in std::str::from_utf8(&data)?.lines() {
                        let text = line.split('#').next().unwrap_or_default().trim();
                        if text.is_empty() {
                            continue;
                        }
                        if text.len() > 508
                            || text.split('.').any(|p| {
                                p.is_empty()
                                    || !p
                                        .chars()
                                        .all(|c| c.is_alphanumeric() || c == '_' || c == '$')
                            })
                        {
                            return self.exception(CONFIG, "服務實作類別名稱無效");
                        }
                        if seen.insert(text.to_owned()) {
                            ordered.push(descriptor(text));
                        }
                        ensure!(ordered.len() <= 1024, "服務提供者過多");
                    }
                }
                let loader = match tail.first().copied() {
                    Some(0) => self.package_loader()?,
                    Some(v) => v,
                    None => {
                        let thread = self.current_thread()?;
                        self.concurrent(
                            &Member::new(
                                "Ljava/lang/Thread;",
                                "getContextClassLoader",
                                "()Ljava/lang/ClassLoader;",
                            ),
                            &[thread],
                        )?
                    }
                };
                let service = self.named(TYPE, &name)?;
                self.charge(8 * ordered.len())?;
                let mut pairs = Vec::with_capacity(2 * ordered.len());
                for ty in ordered {
                    pairs.extend([self.class_value(&ty)?, 0]);
                }
                let obj = self.obj_mut(service)?;
                obj.items = pairs;
                obj.listener = loader;
                Ok(service)
            }
            ("reload", "()V", []) => {
                let obj = self.obj_mut(id)?;
                for entry in obj.items.chunks_exact_mut(2) {
                    entry[1] = 0
                }
                obj.scalar += 1;
                Ok(0)
            }
            ("iterator", "()Ljava/util/Iterator;", []) => {
                let iter = self.named(ITER, "")?;
                self.obj_mut(iter)?.listener = id;
                self.obj_mut(iter)?.scalar = self.obj(id)?.scalar;
                Ok(iter)
            }
            ("hasNext", "()Z", []) | ("next", "()Ljava/lang/Object;", []) => {
                let it = self.obj(id)?;
                let source = it.listener;
                let at = it.id as usize;
                let obj = self.obj(source)?;
                ensure!(obj.ty == TYPE, "服務迭代來源不符");
                if it.scalar != obj.scalar {
                    return self.exception(
                        "Ljava/util/ConcurrentModificationException;",
                        "重新載入後迭代器失效",
                    );
                }
                if m.name == "hasNext" {
                    return Ok((at < obj.items.len()).into());
                }
                if at >= obj.items.len() {
                    return self.exception("Ljava/util/NoSuchElementException;", "服務列舉已結束");
                }
                let (ty, interface, loader, cached) = (
                    self.obj(obj.items[at])?.text.clone(),
                    obj.text.clone(),
                    obj.listener,
                    obj.items[at + 1],
                );
                self.obj_mut(id)?.id += 2;
                if cached != 0 {
                    return Ok(cached);
                }
                if !self.visible_to_loader(loader, &ty)? || !self.subtype(ty.clone(), &interface)? {
                    return self.exception(CONFIG, "無法取得指定的服務實作");
                }
                let key = Member::new(&ty, "<init>", "()V");
                let class = &self.class(&ty)?.1;
                if class.flags & 1 == 0
                    || !class
                        .methods
                        .get(&key)
                        .is_some_and(|method| method.flags & 1 != 0)
                {
                    return self.exception(CONFIG, "服務缺少公開的無參數建構子");
                }
                let instance = self.new_reflected_instance(&ty)?;
                self.obj_mut(source)?.items[at + 1] = instance;
                Ok(instance)
            }
            _ => bail!("尚未支援的服務載入器操作"),
        }
    }
}
