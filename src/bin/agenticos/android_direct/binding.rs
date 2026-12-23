//! 繫結由主佇列派送。已授權的其他套件在自己的 Application 和物件表中執行。
mod remote;
use super::*;
const SERVICE: &str = "Landroid/app/Service;";
const CONNECTION: &str = "Landroid/content/ServiceConnection;";
const BINDER: &str = "Landroid/os/IBinder;";

struct Binding {
    remote: Option<remote::Key>,
    executor: u32,
    context: u32,
    callback: u32,
    component: u32,
    intent: u32,
    name: String,
}
struct Running {
    // 只保存工作階段內的前景服務狀態，不授予主機常駐或發送通知的能力。
    foreground: Option<(u32, u32, u32)>,
    id: u32,
    binder: u32,
    intent: u32,
}
pub(super) const CALLBACKS: &str = "Landroid/os/RemoteCallbackList;";
#[derive(Default)]
struct CallbackList {
    entries: Vec<(u32, u32, u32)>,
    broadcast: Option<Vec<(u32, u32, u32)>>,
    killed: bool,
}
#[derive(Default)]
pub(super) struct Bindings {
    remote: remote::Registry,
    callbacks: HashMap<u32, CallbackList>,
    pending: HashMap<u32, Binding>,
    started: HashMap<String, u32>,
    commands: HashMap<u32, (String, u32, u32)>,
    running: HashMap<String, Running>,
    missed: std::collections::HashSet<(u32, u32)>,
    serial: u32,
    pub(super) unavailable: std::collections::BTreeSet<(String, String)>,
}
impl App {
    // 依工作階段內 asBinder 的身分去重，
    // 傳送中的回呼清單不受下一次異動影響。
    pub(super) fn remote_callbacks(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少回呼清單")?;
        let op = m.name.as_str();
        ensure!(
            types::methods(CALLBACKS).any(|(n, s, _)| n == op && s == m.sig),
            "回呼清單簽章無效"
        );
        if op == "<init>" && rest.is_empty() {
            self.charge(128)?;
            self.bindings.callbacks.insert(id, Default::default());
            return Ok(0);
        }
        let binder = if matches!(op, "register" | "unregister") {
            let callback = *rest.first().context("缺少登記介面")?;
            if callback == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少登記介面");
            }
            let token = self.invoke(
                &Member::new(
                    "Landroid/os/IInterface;",
                    "asBinder",
                    "()Landroid/os/IBinder;",
                ),
                &[callback],
                0x72,
            )? as u32;
            if token == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少回呼 Binder");
            }
            ensure!(self.is_type(token, BINDER)?, "回呼的 Binder 型別不符");
            token
        } else {
            0
        };
        let list = self
            .bindings
            .callbacks
            .get_mut(&id)
            .context("回呼清單尚未初始化")?;
        match (op, rest) {
            ("register", [item] | [item, _]) => {
                if list.killed {
                    return Ok(0);
                }
                let entry = (binder, *item, rest.get(1).copied().unwrap_or_default());
                if let Some(found) = list.entries.iter_mut().find(|e| e.0 == binder) {
                    *found = entry;
                } else {
                    ensure!(list.entries.len() < 4096, "同一清單的回呼過多");
                    list.entries.push(entry);
                    self.charge(24)?;
                }
                return Ok(1);
            }
            ("unregister", [_]) => {
                let n = list.entries.len();
                list.entries.retain(|e| e.0 != binder);
                return Ok((n != list.entries.len()).into());
            }
            ("kill", []) => {
                list.killed = true;
                list.entries.clear();
            }
            ("beginBroadcast", []) => {
                if list.broadcast.is_some() {
                    return self.exception("Ljava/lang/IllegalStateException;", "前次回呼尚未完成");
                }
                list.broadcast = Some(list.entries.clone());
                return Ok(list.entries.len() as u32);
            }
            ("finishBroadcast", []) => {
                if list.broadcast.take().is_none() {
                    return self.exception("Ljava/lang/IllegalStateException;", "回呼尚未開始");
                }
            }
            ("getRegisteredCallbackCount", []) => return Ok(list.entries.len() as u32),
            (
                "getRegisteredCallbackItem"
                | "getRegisteredCallbackCookie"
                | "getBroadcastItem"
                | "getBroadcastCookie",
                [index],
            ) => {
                let data = if op.starts_with("getBroadcast") {
                    let Some(active) = list.broadcast.as_ref() else {
                        return self.exception("Ljava/lang/IllegalStateException;", "回呼尚未開始");
                    };
                    active
                } else {
                    &list.entries
                };
                let Some(&(_, item, cookie)) = data.get(*index as usize) else {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "回呼索引超出範圍",
                    );
                };
                return Ok(if op.ends_with("Cookie") { cookie } else { item });
            }
            ("onCallbackDied", [_]) => (),
            ("onCallbackDied", [item, _]) => {
                self.invoke(
                    &Member::new(CALLBACKS, op, "(Landroid/os/IInterface;)V"),
                    &[id, *item],
                    0x6e,
                )?;
            }
            _ => bail!("尚未支援的回呼清單操作 {op}"),
        }
        Ok(0)
    }
    fn failed_bind(
        &mut self,
        context: u32,
        callback: u32,
        package: u32,
        action: u32,
    ) -> Result<u32> {
        if self.bindings.unavailable.len() < 32 {
            let label = |id| {
                self.obj(id)
                    .map(|o| o.text.chars().take(240).collect::<String>())
                    .unwrap_or_default()
            };
            self.bindings
                .unavailable
                .insert((label(package), label(action)));
        }
        ensure!(self.bindings.missed.len() < 1024, "未完成的服務繫結過多");
        self.bindings.missed.insert((context, callback));
        Ok(0)
    }
    pub(super) fn bind_service(
        &mut self,
        context: u32,
        intent: u32,
        callback: u32,
        flags: u32,
        executor: u32,
    ) -> Result<u32> {
        if callback == 0 || intent == 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "缺少服務或回呼");
        }
        let data = self.intent(intent)?;
        if data.component == 0 && data.package == 0 {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "繫結服務需要指定套件或元件",
            );
        }
        let package = if data.component == 0 {
            data.package
        } else {
            self.obj(data.component)?.listener
        };
        let target = if data.action != 0 {
            data.action
        } else {
            data.component
        };
        let pkg = self.obj(package)?.text.clone();
        let foreign = self.package.metadata["package"].as_str() != Some(pkg.as_str());
        if foreign
            && (!self.services.installed.get(&pkg).is_some_and(|e| e.code) || data.selector != 0)
        {
            return self.failed_bind(context, callback, package, target);
        }
        let found = self.query_intent("resolveService", intent, 0)?;
        if found == 0 {
            return self.failed_bind(context, callback, package, target);
        }
        let name = self.resolved_service_name(found)?;
        let remote = if foreign {
            Some(self.remote_service(&pkg, &name, &data)?)
        } else {
            None
        };
        let running = match &remote {
            Some(key) => self.bindings.remote.connected.contains_key(key),
            None => self.bindings.running.contains_key(&name),
        };
        if flags & 1 == 0 && !running {
            return self.failed_bind(context, callback, package, target);
        }
        if self.bindings.pending.values().any(|b| {
            b.context == context && b.callback == callback && b.name == name && b.remote == remote
        }) {
            return Ok(1);
        }
        ensure!(self.bindings.pending.len() < 128, "繫結服務過多");
        let component = self.named(activity::COMPONENT, &name)?;
        self.obj_mut(component)?.listener = package;
        let intent = self.copy_intent(intent)?;
        self.bindings.serial = self
            .bindings
            .serial
            .checked_add(1)
            .context("服務序號溢位")?;
        let token = self.bindings.serial;
        self.bindings.pending.insert(
            token,
            Binding {
                remote,
                executor,
                context,
                callback,
                component,
                intent,
                name,
            },
        );
        self.enqueue_main(concurrent::Task::Service(token), 0, false)
    }
    fn resolved_service_name(&self, found: u32) -> Result<String> {
        let info = *self
            .obj(found)?
            .fields
            .get(&Member::new(
                "Landroid/content/pm/ResolveInfo;",
                "serviceInfo",
                "Landroid/content/pm/ServiceInfo;",
            ))
            .context("缺少服務資訊")? as u32;
        let name = *self
            .obj(info)?
            .fields
            .get(&Member::new(
                "Landroid/content/pm/ServiceInfo;",
                "name",
                "Ljava/lang/String;",
            ))
            .context("缺少服務名稱")? as u32;
        let name = self.obj(name)?.text.clone();
        Ok(name)
    }
    fn service_instance(&mut self, name: &str) -> Result<u32> {
        if let Some(existing) = self.bindings.running.get(name) {
            return Ok(existing.id);
        }
        ensure!(self.bindings.running.len() < 128, "服務過多");
        let id = self.instance(&descriptor(name))?;
        ensure!(self.is_type(id, SERVICE)?, "宣告的服務類別錯誤");
        self.lifecycle(id, "<init>", "()V", &[id])?;
        self.attach_context(id)?;
        self.bindings.running.insert(
            name.to_owned(),
            Running {
                foreground: None,
                id,
                binder: 0,
                intent: 0,
            },
        );
        if let Err(e) = self.lifecycle(id, "onCreate", "()V", &[id]) {
            self.bindings.running.remove(name);
            return Err(e);
        }
        Ok(id)
    }
    fn queue_command(&mut self, name: String, intent: u32, start: u32) -> Result<()> {
        ensure!(self.bindings.commands.len() < 128, "等待啟動的服務過多");
        self.bindings.serial = self
            .bindings
            .serial
            .checked_add(1)
            .context("服務序號溢位")?;
        let serial = self.bindings.serial;
        self.bindings.commands.insert(serial, (name, intent, start));
        self.enqueue_main(concurrent::Task::Service(serial), 0, false)?;
        Ok(())
    }
    fn stop_running(&mut self, name: String, id: Option<u32>) -> Result<u32> {
        let Some(&latest) = self.bindings.started.get(&name) else {
            return Ok(0);
        };
        if id.is_some_and(|v| v != latest && (v as i32) >= 0) {
            return Ok(0);
        }
        self.bindings.started.remove(&name);
        self.queue_command(name, 0, 0)?;
        Ok(1)
    }
    pub(super) fn service_foreground(
        &mut self,
        id: u32,
        state: Option<(u32, u32, u32)>,
    ) -> Result<u32> {
        if matches!(state, Some((_, 0, _))) {
            return self.exception("Ljava/lang/IllegalArgumentException;", "前景服務缺少通知");
        }
        if let Some(s) = self.bindings.running.values_mut().find(|s| s.id == id) {
            s.foreground = state.filter(|v| v.0 != 0);
        }
        Ok(0)
    }
    pub(super) fn service_foreground_type(&self, id: u32) -> u32 {
        self.bindings
            .running
            .values()
            .find(|s| s.id == id)
            .and_then(|s| s.foreground)
            .map_or(0, |v| v.2)
    }
    pub(super) fn stop_own_service(&mut self, service: u32, id: Option<u32>) -> Result<u32> {
        let Some(name) = self
            .bindings
            .running
            .iter()
            .find(|(_, s)| s.id == service)
            .map(|(name, _)| name.clone())
        else {
            return Ok(0);
        };
        self.stop_running(name, id)
    }
    pub(super) fn start_or_stop_service(&mut self, intent: u32, stop: bool) -> Result<u32> {
        if intent == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少服務 Intent");
        }
        let data = self.intent(intent)?;
        let package = if data.component == 0 {
            data.package
        } else {
            self.obj(data.component)?.listener
        };
        if package == 0 {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "服務需要明確的套件或元件",
            );
        }
        if self.package.metadata["package"].as_str() != Some(&self.obj(package)?.text) {
            return Ok(0);
        }
        let found = self.query_intent("resolveService", intent, 0)?;
        if found == 0 {
            return Ok(0);
        }
        let name = self.resolved_service_name(found)?;
        if stop {
            return self.stop_running(name, None);
        }
        let start = self
            .bindings
            .started
            .get(&name)
            .copied()
            .unwrap_or_default()
            .checked_add(1)
            .context("啟動序號溢位")?;
        let component = self.named(activity::COMPONENT, &name)?;
        self.obj_mut(component)?.listener = package;
        let copy = self.copy_intent(intent)?;
        self.bindings.started.insert(name.clone(), start);
        self.queue_command(name, copy, start)?;
        Ok(component)
    }
    fn destroy_idle_service(&mut self, name: &str) -> Result<()> {
        if !self.bindings.started.contains_key(name)
            && !self
                .bindings
                .pending
                .values()
                .any(|b| b.remote.is_none() && b.name == name)
            && !self.bindings.remote.exports.contains_key(name)
            && let Some(service) = self.bindings.running.remove(name)
        {
            self.lifecycle(service.id, "onDestroy", "()V", &[service.id])?;
        }
        Ok(())
    }
    pub(super) fn connect_service(&mut self, token: u32) -> Result<()> {
        if let Some((name, intent, start)) = self.bindings.commands.remove(&token) {
            if intent == 0 {
                return self.destroy_idle_service(&name);
            }
            let id = self.service_instance(&name)?;
            self.invoke(
                &Member::new(SERVICE, "onStartCommand", "(Landroid/content/Intent;II)I"),
                &[id, intent, 0, start],
                0x6e,
            )?;
            return Ok(());
        }
        let Some(binding) = self.bindings.pending.get(&token) else {
            return Ok(());
        };
        let (executor, intent, name) = (binding.executor, binding.intent, binding.name.clone());
        if let Some(key) = binding.remote.clone() {
            self.connect_remote(key, intent)?;
        } else {
            let id = self.service_instance(&name)?;
            if self.bindings.running[&name].intent == 0 {
                let binder = self.invoke(
                    &Member::new(
                        SERVICE,
                        "onBind",
                        "(Landroid/content/Intent;)Landroid/os/IBinder;",
                    ),
                    &[id, intent],
                    0x6e,
                )? as u32;
                ensure!(
                    binder == 0 || self.is_type(binder, BINDER)?,
                    "服務未傳回 IBinder"
                );
                if let Some(service) = self.bindings.running.get_mut(&name) {
                    service.binder = binder;
                    service.intent = intent;
                }
            }
        }
        if executor == 0 {
            return self.deliver_connection(token);
        }
        let runnable = self.named("Ljava/lang/Runnable;", "")?;
        self.obj_mut(runnable)?.id = token;
        self.invoke(
            &Member::new(
                "Ljava/util/concurrent/Executor;",
                "execute",
                "(Ljava/lang/Runnable;)V",
            ),
            &[executor, runnable],
            0x72,
        )?;
        Ok(())
    }
    pub(super) fn deliver_connection(&mut self, token: u32) -> Result<()> {
        if let Some(binding) = self.bindings.pending.get(&token) {
            let component = binding.component;
            let callback = binding.callback;
            let binder = match &binding.remote {
                Some(key) => {
                    self.bindings
                        .remote
                        .connected
                        .get(key)
                        .context("遠端繫結尚未完成")?
                        .binder
                }
                None => self.bindings.running[&binding.name].binder,
            };
            if binder == 0 {
                self.invoke(
                    &Member::new(
                        CONNECTION,
                        "onNullBinding",
                        "(Landroid/content/ComponentName;)V",
                    ),
                    &[callback, component],
                    0x72,
                )?;
            } else {
                self.invoke(
                    &Member::new(
                        CONNECTION,
                        "onServiceConnected",
                        "(Landroid/content/ComponentName;Landroid/os/IBinder;)V",
                    ),
                    &[callback, component, binder],
                    0x72,
                )?;
            }
        }
        Ok(())
    }
    pub(super) fn unbind_service(&mut self, context: u32, callback: u32) -> Result<u32> {
        let mut names = Vec::new();
        self.bindings.pending.retain(|_, binding| {
            let remove = binding.callback == callback && binding.context == context;
            if remove {
                names.push((binding.name.clone(), binding.remote.clone()));
            }
            !remove
        });
        if !self.bindings.missed.remove(&(context, callback)) && names.is_empty() {
            return self.exception("Ljava/lang/IllegalArgumentException;", "服務連線未登記");
        }
        for (name, remote) in names {
            if let Some(key) = remote {
                self.disconnect_remote(&key)?;
                continue;
            }
            if !self
                .bindings
                .pending
                .values()
                .any(|b| b.remote.is_none() && b.name == name)
                && let Some(s) = self.bindings.running.get_mut(&name)
                && s.intent != 0
            {
                let id = s.id;
                let intent = std::mem::take(&mut s.intent);
                s.binder = 0;
                self.invoke(
                    &Member::new(SERVICE, "onUnbind", "(Landroid/content/Intent;)Z"),
                    &[id, intent],
                    0x6e,
                )?;
                self.destroy_idle_service(&name)?;
            }
        }
        Ok(0)
    }
}
