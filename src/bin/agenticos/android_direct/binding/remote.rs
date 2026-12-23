//! 跨套件的服務連線。沿用已驗簽的快照與提供者的 Application。
//! 套件之間只能交換序列化資料及由本端登記的 Binder 代理。
use super::*;

// 只在同步交易堆疊內借出原呼叫端。離開作用域時自動還原，
// 不把 VM 指標放進 Parcel，也不開放其他套件的類別載入器。
scoped_tls_hkt::scoped_thread_local!(static mut CALLER: App);

#[derive(Hash, Eq, PartialEq, Clone)]
pub(super) struct Key {
    pkg: String,
    class: String,
    explicit: bool,
    filter: [Option<String>; 5],
    categories: Vec<String>,
}
pub(super) struct Connected {
    pub(super) binder: u32,
    intent: u32,
}
#[derive(Default)]
pub(super) struct Registry {
    pub(super) connected: HashMap<Key, Connected>,
    pub(super) exports: HashMap<String, usize>,
    transaction_depth: u8,
    sent: u64,
    received: u64,
    binds: u64,
    active: std::collections::HashSet<String>,
    proxies: HashMap<u32, (String, u32)>,
}

impl App {
    pub(in crate::android::direct) fn binder_stats(&self) -> Value {
        let r = &self.bindings.remote;
        json!({"bindings":r.binds,"sent":r.sent,"received":r.received})
    }
    pub(in crate::android::direct) fn service_started(&self, pkg: &str) -> bool {
        self.bindings.remote.active.contains(pkg)
    }
    pub(in crate::android::direct) fn with_binder_caller<T>(
        client: &mut App,
        f: impl FnOnce() -> Result<T>,
    ) -> Result<T> {
        // 已有 Binder 代理可在提供者同步查詢期間回呼發起端。作用域結束即還原。
        CALLER.set(client, f)
    }
    pub(in crate::android::direct) fn run_service_queue(&mut self, client: &mut App) -> Result<()> {
        CALLER.set(client, || self.idle())
    }
    pub(super) fn remote_service(
        &mut self,
        pkg: &str,
        class: &str,
        data: &activity::Intent,
    ) -> Result<Key> {
        let manifest = &self.services.installed[pkg].manifest;
        let mut allowed = true;
        let mut entries = 0;
        let mut selected = false;
        let mut exported = None;
        let mut filter = false;
        xml::walk(manifest, |t| {
            if t.depth <= 3 {
                selected = false;
            }
            if t.depth == 3 && t.name == "service" {
                let raw = t.text("name")?;
                selected = if raw.starts_with('.') {
                    format!("{pkg}{raw}") == class
                } else if !raw.contains('.') {
                    format!("{pkg}.{raw}") == class
                } else {
                    raw == class
                };
                if selected {
                    entries += 1;
                    exported = t.attrs.get("exported").map(|v| v.kind == 18 && v.data != 0);
                }
            }
            if t.depth == 4 && selected && t.name == "intent-filter" {
                filter = true;
            }
            if t.depth == 2 && t.name == "application" || t.depth == 3 && selected {
                // 無法確定的資源型權限、停用元件與隔離服務不交給一般套件程序。
                allowed &= t
                    .attrs
                    .get("enabled")
                    .is_none_or(|v| v.kind == 18 && v.data != 0);
                if t.attrs.contains_key("permission") {
                    allowed &= t
                        .text("permission")
                        .is_some_and(|p| self.platform_permission(p));
                }
                for key in ["isolatedProcess", "externalService"] {
                    allowed &= t.attrs.get(key).is_none_or(|v| v.kind == 18 && v.data == 0);
                }
            }
            Some(())
        })
        .context("無法核對服務宣告")?;
        if entries != 1 || !allowed || !exported.unwrap_or(filter) {
            return self.exception("Ljava/lang/SecurityException;", "服務未匯出或未授權繫結");
        }
        let mut size = pkg.len() + class.len() + 128;
        let mut label = |id| -> Result<Option<String>> {
            if id == 0 {
                return Ok(None);
            }
            let s = &self.obj(id)?.text;
            size += s.len() + 32;
            ensure!(size <= 65536, "服務篩選資料過大");
            Ok(Some(s.clone()))
        };
        let filter = [
            label(data.action)?,
            label(data.uri)?,
            label(data.mime)?,
            label(data.package)?,
            label(data.identifier)?,
        ];
        let mut categories = Vec::new();
        if data.categories != 0 {
            for &id in &self.obj(data.categories)?.items {
                categories.push(label(id)?.context("服務類別不可為空")?);
            }
            categories.sort();
        }
        self.charge(size)?;
        Ok(Key {
            pkg: pkg.into(),
            class: class.into(),
            explicit: data.component != 0,
            filter,
            categories,
        })
    }

    pub(super) fn connect_remote(&mut self, key: Key, intent: u32) -> Result<()> {
        if self.bindings.remote.connected.contains_key(&key) {
            return Ok(());
        }
        let mut remote_intent = 0;
        let binder = self.with_package_process(&key.pkg, false, |peer, client| {
            remote_intent = parcel::transfer(client, peer, activity::INTENT, intent)?;
            // 服務的生命週期內也可能執行等待中的工作，並使用先前取得的回呼。
            let handle = Self::with_binder_caller(client, || {
                let service = peer.service_instance(&key.class)?;
                peer.invoke(
                    &Member::new(
                        SERVICE,
                        "onBind",
                        "(Landroid/content/Intent;)Landroid/os/IBinder;",
                    ),
                    &[service, remote_intent],
                    0x6e,
                )
            })? as u32;
            let proxy = client.receive_binder(peer, handle)?;
            *peer
                .bindings
                .remote
                .exports
                .entry(key.class.clone())
                .or_default() += 1;
            Ok(proxy)
        })?;
        self.bindings.remote.binds += 1;
        self.bindings.remote.active.insert(key.pkg.clone());
        self.bindings.remote.connected.insert(
            key,
            Connected {
                binder,
                intent: remote_intent,
            },
        );
        Ok(())
    }

    pub(super) fn disconnect_remote(&mut self, key: &Key) -> Result<()> {
        if self
            .bindings
            .pending
            .values()
            .any(|b| b.remote.as_ref() == Some(key))
        {
            return Ok(());
        }
        let Some(c) = self.bindings.remote.connected.remove(key) else {
            return Ok(());
        };
        self.with_package_process(&key.pkg, false, |peer, client| {
            let id = peer
                .bindings
                .running
                .get(&key.class)
                .context("遠端服務已結束")?
                .id;
            let active = peer
                .bindings
                .remote
                .exports
                .get_mut(&key.class)
                .context("服務連線已結束")?;
            *active -= 1;
            if *active == 0 {
                peer.bindings.remote.exports.remove(&key.class);
            }
            Self::with_binder_caller(client, || {
                peer.invoke(
                    &Member::new(SERVICE, "onUnbind", "(Landroid/content/Intent;)Z"),
                    &[id, c.intent],
                    0x6e,
                )?;
                peer.destroy_idle_service(&key.class)
            })?;
            Ok(0)
        })?;
        Ok(())
    }
    fn receive_binder(&mut self, peer: &mut App, id: u32) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        if let Some((owner, original)) = peer.bindings.remote.proxies.get(&id) {
            ensure!(
                self.package.metadata["package"].as_str() == Some(owner),
                "不可轉交第三方 Binder"
            );
            return Ok(*original);
        }
        ensure!(peer.is_type(id, BINDER)?, "服務未傳回 IBinder");
        let pkg = peer.package.metadata["package"]
            .as_str()
            .context("缺少 Binder 套件")?;
        if let Some((&proxy, _)) = self
            .bindings
            .remote
            .proxies
            .iter()
            .find(|(_, (p, handle))| p == pkg && *handle == id)
        {
            return Ok(proxy);
        }
        ensure!(
            self.bindings.remote.proxies.len() < 4096,
            "遠端 Binder 過多"
        );
        self.charge(pkg.len() + 64)?;
        let proxy = self.named(BINDER, "")?;
        if let Some(&token) = peer.services.token_binders.get(&id) {
            // 接收端只保留來源與旗標。原操作仍只存在建立端的 tokens 中。
            ensure!(self.services.token_binders.len() < 4096, "待送意圖參照過多");
            self.charge(48)?;
            let wrapper = self.named(pending_intent::TYPE, pkg)?;
            self.obj_mut(wrapper)?.scalar = peer.obj(token)?.scalar;
            self.services.token_binders.insert(proxy, wrapper);
        }
        self.bindings
            .remote
            .proxies
            .insert(proxy, (pkg.to_owned(), id));
        Ok(proxy)
    }

    // Binder 只依 Parcel 的參照表轉移。位元組中的數字永遠無法變成物件參照。
    fn import_parcel(&mut self, peer: &mut App, source: u32, dest: u32) -> Result<()> {
        let p = peer.obj(source)?;
        ensure!(
            p.ty == parcel::PARCEL
                && p.bytes.len() <= 1024 * 1024
                && p.items.len() <= 2048
                && p.items.len() % 2 == 0,
            "Binder 資料過大或格式有誤"
        );
        self.charge(p.bytes.len() + p.items.len() * 4)?;
        let bytes = p.bytes.clone();
        let mut refs = p.items.clone();
        for pair in refs.chunks_exact_mut(2) {
            ensure!(
                (pair[0] as usize)
                    .checked_add(parcel::LOCAL_REF)
                    .is_some_and(|n| n <= bytes.len()),
                "Binder 位置越界"
            );
            pair[1] = self.receive_binder(peer, pair[1])?;
        }
        let dst = self.obj_mut(dest)?;
        ensure!(dst.ty == parcel::PARCEL, "缺少回覆 Parcel");
        dst.bytes = bytes;
        dst.items = refs;
        dst.scalar = 0;
        Ok(())
    }
    fn with_binder_target(
        &mut self,
        pkg: &str,
        op: impl FnOnce(&mut App, &mut App) -> Result<u32>,
    ) -> Result<u32> {
        // 代理由 receive_binder 登記。只可回到當下的直接呼叫端，不允許跨越中間套件。
        if CALLER.is_set()
            && CALLER.with(|app| app.package.metadata["package"].as_str() == Some(pkg))
        {
            return CALLER.with(|target| {
                // 外層 with_package_process 已統計兩邊的工作及配置。回程只傳遞剩餘額度。
                let saved = std::mem::replace(&mut target.budget, self.budget);
                let result = op(target, self);
                self.budget = std::mem::replace(&mut target.budget, saved);
                if result
                    .as_ref()
                    .err()
                    .and_then(exceptions::thrown_id)
                    .is_some()
                {
                    return self.exception("Landroid/os/RemoteException;", "Binder 回呼拋出例外");
                }
                result
            });
        }
        self.with_package_process(pkg, false, op)
    }
    fn invoke_remote_binder(&mut self, caller: &mut App, m: &Member, args: &[u32]) -> Result<u64> {
        let depth = self.bindings.remote.transaction_depth;
        ensure!(depth < 4, "巢狀 Binder 交易過深");
        self.bindings.remote.transaction_depth = depth + 1;
        let uid = caller.process_uid();
        let saved = self.services.providers.caller_uid.replace(uid);
        let transaction = self.services.providers.transaction_uid.replace(uid);
        let result = CALLER.set(caller, || self.invoke(m, args, 0x72));
        self.services.providers.caller_uid = saved;
        self.services.providers.transaction_uid = transaction;
        self.bindings.remote.transaction_depth = depth;
        result
    }
    pub(in crate::android::direct) fn binder_proxy(
        &mut self,
        m: &Member,
        args: &[u32],
    ) -> Result<u32> {
        let (pkg, handle) = self
            .bindings
            .remote
            .proxies
            .get(&args[0])
            .context("沒有此 Binder 代理")?
            .clone();
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("queryLocalInterface", "(Ljava/lang/String;)Landroid/os/IInterface;", _) => Ok(0),
            ("isBinderAlive" | "pingBinder", "()Z", _) => Ok(1),
            ("linkToDeath", "(Landroid/os/IBinder$DeathRecipient;I)V", [proxy, recipient, _]) => {
                if *recipient == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少 Binder 死亡回呼");
                }
                ensure!(
                    self.is_type(*recipient, "Landroid/os/IBinder$DeathRecipient;")?,
                    "死亡回呼型別不符"
                );
                // 套件執行環境在工作階段內存活，解除繫結不代表程序死亡。
                ensure!(self.obj(*proxy)?.items.len() < 1024, "Binder 死亡回呼超限");
                self.charge(4)?;
                self.obj_mut(*proxy)?.items.push(*recipient);
                Ok(0)
            }
            ("unlinkToDeath", "(Landroid/os/IBinder$DeathRecipient;I)Z", [proxy, recipient, _]) => {
                let list = &mut self.obj_mut(*proxy)?.items;
                let Some(at) = list.iter().position(|v| v == recipient) else {
                    return self.exception(
                        "Ljava/util/NoSuchElementException;",
                        "未登記此 Binder 死亡回呼",
                    );
                };
                list.remove(at);
                Ok(1)
            }
            ("getInterfaceDescriptor", "()Ljava/lang/String;", _) => {
                self.with_binder_target(&pkg, |peer, client| {
                    let desc = peer.invoke_remote_binder(client, m, &[handle])? as u32;
                    parcel::transfer(peer, client, "Ljava/lang/String;", desc)
                })
            }
            (
                "transact",
                "(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z",
                [_, code, data, out, flags],
            ) => {
                if *data == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少交易資料");
                }
                if *out != 0 {
                    ensure!(
                        self.obj(*out)?.ty == parcel::PARCEL,
                        "交易需要有效的 Parcel"
                    );
                }
                self.with_binder_target(&pkg, |peer, client| {
                    let input = peer.named(parcel::PARCEL, "")?;
                    peer.import_parcel(client, *data, input)?;
                    let reply = if *out != 0 && flags & 1 == 0 {
                        peer.named(parcel::PARCEL, "")?
                    } else {
                        0
                    };
                    let handled = peer.invoke_remote_binder(
                        client,
                        m,
                        &[handle, *code, input, reply, *flags],
                    )? as u32;
                    if reply != 0 {
                        client.import_parcel(peer, reply, *out)?;
                    }
                    if handled != 0 {
                        client.bindings.remote.sent += 1;
                        peer.bindings.remote.received += 1;
                    }
                    Ok(handled)
                })
            }
            _ => bail!("尚未支援 Binder 代理 {}{}", m.name, m.sig),
        }
    }
}
