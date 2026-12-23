//! 只在本次工作階段解析已宣告的提供者，沒有主機資料庫或外部 Binder 通道。
use super::*;
pub(super) const PROVIDER: &str = "Landroid/content/ContentProvider;";
pub(super) const CLIENT: &str = "Landroid/content/ContentProviderClient;";
const INFO: &str = "Landroid/content/pm/ProviderInfo;";
const ATTACH: &str = "(Landroid/content/Context;Landroid/content/pm/ProviderInfo;)V";
const CALL: &str = "(Ljava/lang/String;Ljava/lang/String;Landroid/os/Bundle;)Landroid/os/Bundle;";
const OPEN_FILE: &str = "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;";
const QUERY: &str = "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;";
const STRING: &str = "Ljava/lang/String;";
const SIGNAL: &str = "Landroid/os/CancellationSignal;";
const QUERY_CANCEL: &str = "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;Landroid/os/CancellationSignal;)Landroid/database/Cursor;";

#[derive(Default)]
pub(super) struct Registry {
    pub(super) processes: HashMap<String, Box<App>>,
    startup_left: usize,
    failed: std::collections::HashSet<String>,
    pub(super) caller_uid: Option<u32>,
    pub(super) transaction_uid: Option<u32>,
    clients: HashMap<u32, String>,
    // 同一個元件可以有多個 authority。初始化期間的空值可阻止遞迴建立。
    instances: HashMap<(String, String), u32>,
    pub(super) callers: Vec<(u32, u32)>,
}

impl App {
    pub(super) fn resolver_open(&mut self, uri: u32, mode: u32, signal: u32) -> Result<u32> {
        const MISSING: &str = "Ljava/io/FileNotFoundException;";
        if uri == 0 || mode == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少 URI 或開檔模式");
        }
        if self.obj(mode)?.text != "r" {
            return self.exception("Ljava/lang/SecurityException;", "只允許唯讀開檔");
        }
        if signal != 0 {
            ensure!(self.is_type(signal, SIGNAL)?, "開檔的取消訊號型別錯誤");
            self.api(&Member::new(SIGNAL, "throwIfCanceled", "()V"), &[signal])?;
        }
        if let Some(path) = uri::private_file_uri(&self.obj(uri)?.text) {
            if !self.owned_path(&path) {
                return self.exception(MISSING, "路徑不在工作階段");
            }
            let file = self.named("Ljava/io/File;", &path)?;
            return Ok(self.nio_api(
                &Member::new(
                    "Landroid/os/ParcelFileDescriptor;",
                    "open",
                    "(Ljava/io/File;I)Landroid/os/ParcelFileDescriptor;",
                ),
                &[file, 0x10000000],
            )? as u32);
        }
        let client = self.acquire_provider(uri, true)?;
        if client == 0 {
            return self.exception(MISSING, "找不到內容提供者");
        }
        let result = self.content_provider_api(
            &Member::new(CLIENT, "openFile", OPEN_FILE),
            &[client, uri, mode],
        );
        let release = self.content_provider_api(&Member::new(CLIENT, "close", "()V"), &[client]);
        self.services.providers.clients.remove(&client);
        release?;
        result
    }
    pub(super) fn resolver_call(
        &mut self,
        uri: bool,
        target: u32,
        method: u32,
        arg: u32,
        extras: u32,
    ) -> Result<u32> {
        if target == 0 || method == 0 {
            return self.exception(
                "Ljava/lang/NullPointerException;",
                "未提供內容提供者或呼叫方法",
            );
        }
        let client = self.acquire_provider(target, uri)?;
        if client == 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "找不到內容提供者");
        }
        let value = self.content_provider_api(
            &Member::new(CLIENT, "call", CALL),
            &[client, method, arg, extras],
        );
        let release = self.content_provider_api(&Member::new(CLIENT, "close", "()V"), &[client]);
        self.services.providers.clients.remove(&client);
        release?;
        if let Err(e) = &value
            && let Some(ex) = exceptions::thrown_id(e)
            && self.is_type(ex, "Landroid/os/RemoteException;")?
        {
            return Ok(0);
        }
        value
    }
    pub(super) fn acquire_provider(&mut self, id: u32, uri: bool) -> Result<u32> {
        self.provider_client(id, uri, true)
    }
    pub(super) fn provider_client(
        &mut self,
        id: u32,
        uri: bool,
        allow_external: bool,
    ) -> Result<u32> {
        if uri && !self.obj(id)?.text.starts_with("content://") {
            return Ok(0);
        }
        let authority = if uri {
            self.uri_api(
                &Member::new("Landroid/net/Uri;", "getAuthority", "()Ljava/lang/String;"),
                &[id],
            )?
        } else {
            id
        };
        if authority == 0 {
            return Ok(0);
        }
        let info = self.resolve_authority(authority, 0x80)?;
        if info == 0 {
            return Ok(0);
        }
        let field = |key: &str, ty: &str| {
            self.obj(info).map(|o| {
                o.fields
                    .get(&Member::new(INFO, key, ty))
                    .copied()
                    .unwrap_or_default() as u32
            })
        };
        let package = field("packageName", STRING)?;
        let name = field("name", STRING)?;
        let authorities = self.obj(field("authority", STRING)?)?.text.clone();
        let pkg = self.obj(package)?.text.clone();
        let class = self.obj(name)?.text.clone();
        let foreign = self.package.metadata["package"].as_str() != Some(pkg.as_str());
        if foreign && !allow_external {
            return Ok(0);
        }
        if foreign {
            let Some(entry) = self.services.installed.get(&pkg).filter(|entry| entry.code) else {
                return Ok(0);
            };
            if field("exported", "Z")? == 0 {
                return self.exception("Ljava/lang/SecurityException;", "提供者未匯出");
            }
            // 尚未提供跨套件授權及 URI 授權。權限屬性包含資源參照時也採拒絕。
            let mut protected = false;
            xml::walk(&entry.manifest, |tag| {
                if (tag.depth == 2
                    && tag.name == "application"
                    && tag.attrs.contains_key("permission"))
                    || (tag.depth == 3
                        && tag.name == "provider"
                        && tag.text("authorities").is_some_and(|s| {
                            s.split(';')
                                .any(|a| self.obj(authority).is_ok_and(|o| a == o.text))
                        })
                        && ["permission", "readPermission", "writePermission"]
                            .iter()
                            .any(|k| tag.attrs.contains_key(*k)))
                {
                    protected = true;
                }
                Some(())
            })
            .context("提供者權限宣告無效")?;
            if protected {
                return self.exception("Ljava/lang/SecurityException;", "未授權讀寫提供者");
            }
            let name = self.obj(authority)?.text.clone();
            let remote = self.with_package_process(&pkg, true, |peer, client| {
                let value = peer.string(&name)?;
                Self::with_binder_caller(client, || peer.acquire_provider(value, false))
            })?;
            if remote == 0 {
                return Ok(0);
            }
            let client = self.named(CLIENT, &authorities)?;
            self.charge(48 + pkg.len())?;
            self.services.providers.clients.insert(client, pkg);
            self.obj_mut(client)?.listener = remote;
            return Ok(client);
        }
        let key = (pkg, class);
        let provider = if let Some(v) = self.services.providers.instances.get(&key) {
            *v
        } else {
            self.charge(96 + key.0.len() + key.1.len())?;
            self.services.providers.instances.insert(key.clone(), 0);
            let result = self.start_provider(&key.1, info);
            match result {
                Ok(p) => {
                    self.services.providers.instances.insert(key, p);
                    p
                }
                Err(e) => {
                    self.services.providers.instances.remove(&key);
                    return Err(e);
                }
            }
        };
        if provider == 0 {
            return Ok(0);
        }
        let client = self.named(CLIENT, &authorities)?;
        self.obj_mut(client)?.listener = provider;
        Ok(client)
    }
    // 服務套件與呼叫端各自擁有 Application、類別、許可權、檔案和執行佇列。
    // 服務不繼承 HTTPS 清單。跨過邊界的參數用 Parcel 重新建立。
    // 只喚醒有 Binder 連線記錄的程序。唯讀套件及單純查詢的提供者不跑常駐佇列。
    fn service_due(&self) -> Option<std::time::Instant> {
        (!self.pending.is_empty())
            .then(std::time::Instant::now)
            .into_iter()
            .chain(self.delayed.iter().map(|pair| pair.0))
            .chain(self.next_worker_wake())
            .min()
    }
    pub(super) fn next_service_wake(&self) -> Option<std::time::Instant> {
        self.services
            .providers
            .processes
            .iter()
            .filter(|(name, _)| self.service_started(name))
            .filter_map(|(_, app)| app.service_due())
            .min()
    }
    pub(super) fn run_services(&mut self) -> Result<()> {
        let mut ready = self
            .services
            .providers
            .processes
            .iter()
            .filter(|(name, app)| {
                self.service_started(name)
                    && app
                        .service_due()
                        .is_some_and(|t| t <= std::time::Instant::now())
            })
            .map(|(name, _)| name.clone())
            .collect::<Vec<_>>();
        ready.sort();
        for pkg in ready {
            self.with_package_process(&pkg, false, |peer, client| {
                peer.run_service_queue(client)?;
                Ok(0)
            })
            .with_context(|| format!("背景服務 {pkg}"))?;
        }
        Ok(())
    }
    pub(super) fn with_package_process(
        &mut self,
        pkg: &str,
        provider: bool,
        op: impl FnOnce(&mut App, &mut App) -> Result<u32>,
    ) -> Result<u32> {
        if self.services.providers.failed.contains(pkg) {
            return self.exception("Landroid/os/DeadObjectException;", "套件初始化失敗");
        }
        let mut peer = match self.services.providers.processes.remove(pkg) {
            Some(child) => child,
            None => self.provider_process(pkg)?,
        };
        let fresh = peer.application == 0;
        if fresh {
            // 初次建立服務可能須解壓並建立整包模組的索引。每套件限一次，
            // 延後的初始化可能發生在背景佇列或第一個同步查詢。
            self.event_timeout += SERVICE_TIME;
        }
        peer.started = self.started;
        peer.event_timeout = self.event_timeout;
        // 服務與提供者共用該程序尚未耗用的一次性啟動額度，優先扣除，
        // 耗盡後才動用事件額度。兩者都不會因為往返回呼而重置。
        let original = self.budget;
        let extra = std::mem::take(&mut peer.services.providers.startup_left);
        peer.budget = if fresh {
            SERVICE_WORK
        } else {
            original + extra
        };
        let old = (peer.total_work, peer.allocated);
        let result = (|| {
            // 提供者先於 Application.onCreate 建立，Service 則在其後。
            if fresh {
                if provider {
                    peer.attach_application()?;
                } else {
                    peer.start_application()?;
                }
            }
            let value = op(&mut peer, self)?;
            if fresh && provider {
                peer.lifecycle(peer.application, "onCreate", "()V", &[peer.application])?;
            }
            Ok(value)
        })();
        if fresh {
            peer.services.providers.startup_left = peer.budget.min(SERVICE_WORK);
        } else {
            peer.services.providers.startup_left = peer.budget.saturating_sub(original).min(extra);
            self.budget = peer.budget.min(original);
        }
        self.total_work += peer.total_work - old.0;
        self.charge(peer.allocated.saturating_sub(old.1))?;
        let thrown = result
            .as_ref()
            .err()
            .and_then(exceptions::thrown_id)
            .map(|id| peer.obj(id).map(|o| o.ty.clone()))
            .transpose()?;
        if fresh && result.is_err() {
            // 初始化不完整的 Application 不可重用，也不能透過反覆重啟取得額外額度。
            self.services.providers.failed.insert(pkg.to_owned());
        } else {
            self.services
                .providers
                .processes
                .insert(pkg.to_owned(), peer);
            if fresh {
                let uid = self.services.providers.processes[pkg].process_uid();
                self.notify_importance(uid, 1000, self.uid_importance(uid))?;
            }
        }
        if let Some(ty) = thrown {
            if ty == "Landroid/os/OperationCanceledException;" {
                return self.exception(&ty, "查詢已取消");
            }
            if ty == "Ljava/io/FileNotFoundException;" {
                return self.exception(&ty, "提供者無法開啟檔案");
            }
            if ty == "Ljava/lang/SecurityException;" {
                return self.exception(&ty, "遠端套件拒絕存取");
            }
            return self.exception(
                "Landroid/os/RemoteException;",
                &format!("遠端套件拋出 {ty}"),
            );
        }
        result
    }
    fn peer_call(&mut self, client: u32, pkg: &str, m: &Member, args: &[u32]) -> Result<u32> {
        let remote = self.obj(client)?.listener;
        if remote == 0 {
            if matches!(m.name.as_str(), "release" | "close") {
                return Ok(0);
            }
            return self.exception("Ljava/lang/IllegalStateException;", "內容提供者連線已釋放");
        }
        let out = self.with_package_process(pkg, true, |peer, app| {
            let mut params = vec![remote];
            let types: &[&str] = match (m.name.as_str(), m.sig.as_str(), args.len()) {
                ("call", CALL, 3) => &[STRING, STRING, bundle::BUNDLE],
                ("openFile", OPEN_FILE, 2) => &["Landroid/net/Uri;", STRING],
                ("query", QUERY_CANCEL, 6) => &[
                    "Landroid/net/Uri;",
                    "[Ljava/lang/String;",
                    STRING,
                    "[Ljava/lang/String;",
                    STRING,
                    SIGNAL,
                ],
                ("query", QUERY, 5) => &[
                    "Landroid/net/Uri;",
                    "[Ljava/lang/String;",
                    STRING,
                    "[Ljava/lang/String;",
                    STRING,
                ],
                ("release", "()Z", 0) | ("close", "()V", 0) => &[],
                _ => bail!("尚未支援跨套件提供者方法 {}{}", m.name, m.sig),
            };
            for (&v, &ty) in args.iter().zip(types) {
                params.push(if v == 0 {
                    0
                } else if ty == "Landroid/net/Uri;" {
                    peer.named(ty, &app.obj(v)?.text)?
                } else if ty == SIGNAL {
                    // 工作階段同步呼叫。接收端只持有本地取消物件，絕不複製監聽器或傳遞堆積參照。
                    peer.named(SIGNAL, "")?
                } else {
                    parcel::transfer(app, peer, ty, v)?
                });
            }
            peer.services.providers.transaction_uid = Some(app.process_uid());
            peer.services.providers.caller_uid = Some(app.process_uid());
            let result = Self::with_binder_caller(app, || peer.content_provider_api(m, &params));
            peer.services.providers.transaction_uid = None;
            peer.services.providers.caller_uid = None;
            let v = result?;
            match m.name.as_str() {
                "query" => peer.transfer_cursor(v, app),
                "openFile" => peer.transfer_file(v, app),
                "call" => parcel::transfer(peer, app, bundle::BUNDLE, v),
                _ => Ok(v),
            }
        })?;
        if matches!(m.name.as_str(), "close" | "release") {
            self.obj_mut(client)?.listener = 0;
        }
        Ok(out)
    }
    fn start_provider(&mut self, name: &str, info: u32) -> Result<u32> {
        let context = self.application;
        let ty = descriptor(name);
        if self.find_class(&ty)?.is_none() {
            return Ok(0);
        }
        let p = self.new_reflected_instance(&ty)?;
        ensure!(self.is_type(p, PROVIDER)?, "提供者的父類別錯誤");
        self.invoke(
            &Member::new(PROVIDER, "attachInfo", ATTACH),
            &[p, context, info],
            0x6e,
        )?;
        Ok(p)
    }
    pub(super) fn content_provider_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, args) = args.split_first().context("缺少內容提供者")?;
        if m.owner == CLIENT
            && m.name == "query"
            && m.sig == QUERY_CANCEL
            && let [_, _, _, _, _, signal] = args
            && *signal != 0
        {
            ensure!(self.is_type(*signal, SIGNAL)?, "查詢的取消訊號型別錯誤");
            self.invoke(
                &Member::new(SIGNAL, "throwIfCanceled", "()V"),
                &[*signal],
                0x6e,
            )?;
        }
        if m.owner == CLIENT
            && let Some(pkg) = self.services.providers.clients.get(&id).cloned()
        {
            return self.peer_call(id, &pkg, m, args);
        }
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (PROVIDER, "<init>", "()V", []) => Ok(0),
            (PROVIDER, "query", QUERY_CANCEL, [uri, columns, condition, values, order, _]) => self
                .invoke(
                    &Member::new(PROVIDER, "query", QUERY),
                    &[id, *uri, *columns, *condition, *values, *order],
                    0x6e,
                )
                .map(|v| v as u32),
            (PROVIDER, "attachInfo", ATTACH, [ctx, info]) => {
                if self.obj(id)?.base_context == 0 {
                    self.obj_mut(id)?.base_context = *ctx;
                    self.obj_mut(id)?.listener = *info;
                    self.invoke(&Member::new(PROVIDER, "onCreate", "()Z"), &[id], 0x6e)?;
                }
                Ok(0)
            }
            (PROVIDER, "getContext", "()Landroid/content/Context;", []) => {
                Ok(self.obj(id)?.base_context)
            }
            (PROVIDER, "getCallingPackage", "()Ljava/lang/String;", []) => Ok(self
                .services
                .providers
                .callers
                .iter()
                .rev()
                .find(|(p, _)| *p == id)
                .map_or(0, |(_, pkg)| *pkg)),
            (PROVIDER, "getReadPermission" | "getWritePermission", "()Ljava/lang/String;", []) => {
                let info = self.obj(id)?.listener;
                if info == 0 {
                    return Ok(0);
                }
                let key = if m.name == "getReadPermission" {
                    "readPermission"
                } else {
                    "writePermission"
                };
                Ok(self
                    .obj(info)?
                    .fields
                    .get(&Member::new(INFO, key, STRING))
                    .copied()
                    .unwrap_or_default() as u32)
            }
            (PROVIDER, "openFile", OPEN_FILE, _) => {
                self.exception("Ljava/io/FileNotFoundException;", "提供者沒有開檔功能")
            }
            (PROVIDER, "call", CALL, [_, _, _]) => Ok(0),
            (CLIENT, "close", "()V", []) | (CLIENT, "release", "()Z", []) => {
                let was_open = std::mem::take(&mut self.obj_mut(id)?.listener) != 0;
                Ok((was_open && m.name == "release").into())
            }
            (CLIENT, "insert", suggestions::INSERT, [first, _])
            | (CLIENT, "delete", suggestions::DELETE, [first, _, _])
            | (CLIENT, "openFile", OPEN_FILE, [first, _])
            | (CLIENT, "call", CALL, [first, _, _])
            | (CLIENT, "query", QUERY_CANCEL, [first, _, _, _, _, _])
            | (CLIENT, "query", QUERY, [first, _, _, _, _]) => {
                let p = self.obj(id)?.listener;
                if p == 0 {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "內容提供者連線已釋放");
                }
                if *first == 0 {
                    return self.exception(
                        "Ljava/lang/NullPointerException;",
                        "缺少提供者方法名稱或 URI",
                    );
                }
                if m.name == "openFile" && (args[1] == 0 || self.obj(args[1])?.text != "r") {
                    return self.exception("Ljava/lang/SecurityException;", "只允許唯讀開檔");
                }
                if matches!(m.name.as_str(), "query" | "openFile" | "insert" | "delete") {
                    if !self.obj(*first)?.text.starts_with("content://") {
                        return self
                            .exception("Ljava/lang/SecurityException;", "需要內容提供者 URI");
                    }
                    let authority = self.uri_api(
                        &Member::new("Landroid/net/Uri;", "getAuthority", "()Ljava/lang/String;"),
                        &[*first],
                    )?;
                    let host = if authority == 0 {
                        ""
                    } else {
                        self.obj(authority)?.text.as_str()
                    };
                    if host.is_empty() || !self.obj(id)?.text.split(';').any(|a| a == host) {
                        return self
                            .exception("Ljava/lang/SecurityException;", "查詢 URI 不屬於本提供者");
                    }
                }
                let caller = if let Some(uid) = self.services.providers.caller_uid {
                    self.services
                        .installed
                        .iter()
                        .find(|(_, e)| e.uid == uid)
                        .map(|(name, _)| name.clone())
                        .context("找不到呼叫套件")?
                } else {
                    self.local_package_name(None)?
                };
                let caller = self.string(&caller)?;
                self.services.providers.callers.push((p, caller));
                let mut params = vec![p];
                params.extend_from_slice(args);
                let result = self.invoke(&Member::new(PROVIDER, &m.name, &m.sig), &params, 0x6e);
                self.services.providers.callers.pop();
                Ok(result? as u32)
            }
            _ => bail!("尚未支援內容提供者方法 {}{}", m.name, m.sig),
        }
    }
}
