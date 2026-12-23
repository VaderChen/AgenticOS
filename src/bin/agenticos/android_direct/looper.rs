//! 主執行緒沿用桌面事件佇列。背景 Looper 在等待期間保留 DEX 呼叫堆疊，
//! 僅於自己的訊息到期或收到結束要求時喚醒。
use super::*;
use concurrent::Task;
use std::{
    collections::VecDeque,
    time::{Duration, Instant},
};
pub(super) const LOOPER: &str = "Landroid/os/Looper;";
pub(super) const HANDLER: &str = "Landroid/os/Handler;";
pub(super) const MESSAGE: &str = "Landroid/os/Message;";
const QUEUE: &str = "Landroid/os/MessageQueue;";

pub(super) struct Queue {
    owner: u32,
    object: u32,
    pub(super) tasks: VecDeque<(Instant, Task)>,
    quitting: bool,
    idle: bool,
}
impl Queue {
    pub(super) fn wake(&self, now: Instant) -> Option<Instant> {
        if self.quitting || !self.idle {
            return Some(now);
        }
        self.tasks.front().map(|(at, _)| *at)
    }
    pub(super) fn push(&mut self, task: Task, millis: i64, front: bool) -> Result<u32> {
        if self.quitting {
            return Ok(0);
        }
        ensure!(self.tasks.len() < 4096, "背景訊息佇列過長");
        let now = Instant::now();
        if front {
            self.tasks.push_front((now, task));
        } else {
            let due = now
                .checked_add(Duration::from_millis(millis.max(0) as u64))
                .context("訊息期限溢位")?;
            let index = self.tasks.partition_point(|(at, _)| *at <= due);
            self.tasks.insert(index, (due, task));
        }
        Ok(1)
    }
}
impl App {
    pub(super) fn handler_queue(&mut self, handler: u32) -> Result<Option<&mut Queue>> {
        let target = self.obj(handler)?.listener;
        if target != 0 && self.loops.contains_key(&target) && self.is_type(handler, HANDLER)? {
            return Ok(self.loops.get_mut(&target));
        }
        Ok(None)
    }
    fn main_looper(&mut self) -> Result<u32> {
        if self.looper == 0 {
            self.looper = self.named(LOOPER, "")?;
        }
        Ok(self.looper)
    }
    fn current_looper(&mut self) -> Result<u32> {
        if self.running_thread == 0 {
            return self.main_looper();
        }
        Ok(self
            .loops
            .iter()
            .find(|(_, v)| v.owner == self.running_thread)
            .map_or(0, |(&k, _)| k))
    }
    pub(super) fn messenger_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少 Messenger")?;
        let binder = self.obj(id)?.listener;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("<init>", "(Landroid/os/Handler;)V", [handler]) => {
                if *handler == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 Handler");
                }
                ensure!(self.is_type(*handler, HANDLER)?, "Messenger 需要 Handler");
                let token = if let Some(&b) = self.messenger_binders.get(handler) {
                    b
                } else {
                    self.charge(32)?;
                    let b = self.named("Landroid/os/Binder;", "")?;
                    let descriptor = self.string("android.os.IMessenger")?;
                    self.obj_mut(b)?.items = vec![0, descriptor];
                    self.messenger_binders.insert(*handler, b);
                    b
                };
                self.obj_mut(id)?.listener = token;
            }
            ("<init>", "(Landroid/os/IBinder;)V", [token]) => {
                if *token == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 Binder");
                }
                ensure!(
                    self.is_type(*token, "Landroid/os/IBinder;")?,
                    "Messenger 需要 IBinder"
                );
                self.obj_mut(id)?.listener = *token;
            }
            ("getBinder", "()Landroid/os/IBinder;", []) => return Ok(binder),
            ("hashCode", "()I", []) => return Ok(binder),
            ("equals", "(Ljava/lang/Object;)Z", [other]) => {
                return Ok((*other != 0
                    && self.obj(*other)?.ty == m.owner
                    && self.obj(*other)?.listener == binder)
                    .into());
            }
            ("send", "(Landroid/os/Message;)V", [message]) => {
                if *message == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少訊息");
                }
                let Some(handler) = self
                    .messenger_binders
                    .iter()
                    .find_map(|(&h, &b)| (b == binder).then_some(h))
                else {
                    return self.exception("Landroid/os/RemoteException;", "沒有可用的訊息通道");
                };
                self.put_instance_field(
                    *message,
                    &Member::new(MESSAGE, "sendingUid", "I"),
                    self.process_uid().into(),
                )?;
                self.invoke(
                    &Member::new(HANDLER, "sendMessage", "(Landroid/os/Message;)Z"),
                    &[handler, *message],
                    0x6e,
                )?;
            }
            _ => bail!("尚未支援此 Messenger 操作"),
        }
        Ok(0)
    }
    fn obtain_message(&mut self, handler: u32, sig: &str, args: &[u32]) -> Result<u32> {
        let id = self.named(MESSAGE, "")?;
        self.obj_mut(id)?.listener = handler;
        let (what, a, b, obj) = match (sig, args) {
            ("", []) => return Ok(id),
            ("Ljava/lang/Runnable;", [cb]) => {
                self.obj_mut(id)?.scalar = u64::from(*cb);
                return Ok(id);
            }
            ("I", [w]) => (*w, 0, 0, 0),
            ("III", [w, a, b]) => (*w, *a, *b, 0),
            ("ILjava/lang/Object;", [w, v]) => (*w, 0, 0, *v),
            ("IIILjava/lang/Object;", [w, a, b, v]) => (*w, *a, *b, *v),
            _ => bail!("無效的 Message 參數 {sig}"),
        };
        for (field, ty, v) in [
            ("what", "I", what),
            ("arg1", "I", a),
            ("arg2", "I", b),
            ("obj", "Ljava/lang/Object;", obj),
        ] {
            if v != 0 {
                self.put_instance_field(id, &Member::new(MESSAGE, field, ty), v.into())?;
            }
        }
        Ok(id)
    }
    pub(super) fn message_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        if matches!(name, "obtain" | "obtainMessage") {
            let params = sig
                .strip_prefix('(')
                .and_then(|s| s.strip_suffix(")Landroid/os/Message;"))
                .context("訊息簽章錯誤")?;
            if m.owner == MESSAGE && params.is_empty() {
                return self.obtain_message(0, "", args);
            }
            let (&target, rest) = args.split_first().context("缺少訊息目標")?;
            let types = if m.owner == MESSAGE {
                params.strip_prefix(HANDLER).context("訊息需要 Handler")?
            } else {
                params
            };
            return self.obtain_message(target, types, rest);
        }
        let (&id, rest) = args.split_first().context("缺少訊息物件")?;
        let (handler, msg, mut delay) = match (name, sig, rest) {
            ("<init>", "()V", []) => return Ok(0),
            ("getCallback", "()Ljava/lang/Runnable;", []) => return Ok(self.obj(id)?.scalar as u32),
            ("setTarget", "(Landroid/os/Handler;)V", [h]) => {
                self.obj_mut(id)?.listener = *h;
                return Ok(0);
            }
            ("getData" | "peekData", "()Landroid/os/Bundle;", []) => {
                let mut data = self.obj(id)?.items.first().copied().unwrap_or(0);
                if name == "getData" && data == 0 {
                    data = self.named(bundle::BUNDLE, "")?;
                    self.obj_mut(id)?.items = vec![data];
                }
                return Ok(data);
            }
            ("setData", "(Landroid/os/Bundle;)V", [data]) => {
                self.obj_mut(id)?.items = vec![*data];
                return Ok(0);
            }
            ("setAsynchronous", "(Z)V", [b]) => {
                let msg = self.obj_mut(id)?;
                msg.scalar = (msg.scalar & 0xffff_ffff) | (u64::from(*b != 0) << 32);
                return Ok(0);
            }
            ("isAsynchronous", "()Z", []) => return Ok((self.obj(id)?.scalar >> 32) as u32),
            ("sendToTarget", "()V", []) => {
                let target = self.obj(id)?.listener;
                self.invoke(
                    &Member::new(HANDLER, "sendMessage", "(Landroid/os/Message;)Z"),
                    &[target, id],
                    0x6e,
                )?;
                return Ok(0);
            }
            (
                "postAtTime" | "postDelayed",
                "(Ljava/lang/Runnable;Ljava/lang/Object;J)Z",
                [cb, token, _, _],
            ) => {
                self.obj(*cb)?;
                let msg = self.obtain_message(id, "Ljava/lang/Runnable;", &[*cb])?;
                self.put_instance_field(
                    msg,
                    &Member::new(MESSAGE, "obj", "Ljava/lang/Object;"),
                    (*token).into(),
                )?;
                (id, msg, api::pair(args, 3)? as i64)
            }
            ("postAtTime", "(Ljava/lang/Runnable;J)Z", [cb, _, _]) => {
                self.obj(*cb)?;
                (
                    id,
                    self.obtain_message(id, "Ljava/lang/Runnable;", &[*cb])?,
                    api::pair(args, 2)? as i64,
                )
            }
            ("sendMessage" | "sendMessageAtFrontOfQueue", "(Landroid/os/Message;)Z", [msg]) => {
                (id, *msg, 0)
            }
            (
                "sendMessageDelayed" | "sendMessageAtTime",
                "(Landroid/os/Message;J)Z",
                [msg, _, _],
            ) => (id, *msg, api::pair(args, 2)? as i64),
            ("sendEmptyMessage", "(I)Z", [_]) => (id, self.obtain_message(id, "I", rest)?, 0),
            ("sendEmptyMessageDelayed" | "sendEmptyMessageAtTime", "(IJ)Z", [_, _, _]) => (
                id,
                self.obtain_message(id, "I", &rest[..1])?,
                api::pair(args, 2)? as i64,
            ),
            _ => bail!("未支援的訊息操作 {name}{sig}"),
        };
        if name.ends_with("AtTime") {
            let now = self.api_wide(
                &Member::new("Landroid/os/SystemClock;", "uptimeMillis", "()J"),
                &[],
            )?;
            delay = delay.saturating_sub(now as i64);
        }
        if msg == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "Message");
        }
        let value = self.obj(msg)?;
        ensure!(value.ty == MESSAGE, "訊息型別錯誤");
        let token = value
            .fields
            .get(&Member::new(MESSAGE, "obj", "Ljava/lang/Object;"))
            .copied()
            .unwrap_or(0) as u32;
        let callback = value.scalar as u32;
        let what = value
            .fields
            .get(&Member::new(MESSAGE, "what", "I"))
            .copied()
            .unwrap_or(0) as u32;
        if self
            .pending
            .iter()
            .chain(self.delayed.iter().map(|(_, t)| t))
            .chain(
                self.loops
                    .values()
                    .flat_map(|q| q.tasks.iter().map(|(_, t)| t)),
            )
            .any(|t| matches!(t,Task::Message{id:key,..} if *key==msg))
        {
            return self.exception("Ljava/lang/IllegalStateException;", "Message 已排入佇列");
        }
        self.obj_mut(msg)?.listener = handler;
        self.enqueue_main(
            Task::Message {
                handler,
                what,
                id: msg,
                token,
                callback,
            },
            delay,
            name == "sendMessageAtFrontOfQueue",
        )
    }
    pub(super) fn handler_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let (id, target, callback) = match (name, sig, args) {
            ("getLooper", "()Landroid/os/Looper;", [id]) => {
                let target = self.obj(*id)?.listener;
                return if target == 0 {
                    self.main_looper()
                } else {
                    Ok(target)
                };
            }
            ("<init>", "()V", [id]) => (*id, self.current_looper()?, 0),
            ("<init>", "(Landroid/os/Handler$Callback;)V", [id, callback]) => {
                (*id, self.current_looper()?, *callback)
            }
            ("<init>", "(Landroid/os/Looper;)V", [id, target]) => (*id, *target, 0),
            ("<init>", "(Landroid/os/Looper;Landroid/os/Handler$Callback;)V", [id, target, cb]) => {
                (*id, *target, *cb)
            }
            ("createAsync", "(Landroid/os/Looper;)Landroid/os/Handler;", [target]) => {
                (self.named(HANDLER, "")?, *target, 0)
            }
            (
                "createAsync",
                "(Landroid/os/Looper;Landroid/os/Handler$Callback;)Landroid/os/Handler;",
                [target, cb],
            ) => (self.named(HANDLER, "")?, *target, *cb),
            _ => bail!("未支援此 Handler 操作"),
        };
        if target == 0 {
            return self.exception("Ljava/lang/RuntimeException;", "執行緒沒有 Looper");
        }
        ensure!(
            target == self.looper || self.loops.contains_key(&target),
            "未登錄的 Looper"
        );
        let handler = self.obj_mut(id)?;
        handler.listener = target;
        handler.scalar = callback.into();
        Ok(if name == "createAsync" { id } else { 0 })
    }
    pub(super) fn create_looper(&mut self, owner: u32) -> Result<u32> {
        ensure!(self.loops.len() < 512, "背景 Looper 過多");
        let id = self.named(LOOPER, "")?;
        let object = self.named(QUEUE, "")?;
        self.charge(size_of::<Queue>() + 32)?;
        self.loops.insert(
            id,
            Queue {
                owner,
                object,
                tasks: VecDeque::new(),
                quitting: false,
                idle: false,
            },
        );

        Ok(id)
    }
    pub(super) fn looper_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("getMainLooper", "()Landroid/os/Looper;", []) => self.main_looper(),
            ("myLooper", "()Landroid/os/Looper;", []) => self.current_looper(),
            ("prepare", "()V", []) => {
                if self.current_looper()? != 0 {
                    return self.exception(
                        "Ljava/lang/RuntimeException;",
                        "同一執行緒只可準備一次 Looper",
                    );
                }
                self.create_looper(self.running_thread)?;
                Ok(0)
            }
            ("myQueue" | "getQueue", "()Landroid/os/MessageQueue;", _) => {
                let id = if m.name == "myQueue" {
                    self.current_looper()?
                } else {
                    *args.first().context("缺少 Looper")?
                };
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "執行緒沒有 Looper");
                }
                if let Some(queue) = self.loops.get(&id) {
                    return Ok(queue.object);
                }
                ensure!(id == self.looper, "未登錄的 Looper");
                if self.queue == 0 {
                    self.queue = self.named(QUEUE, "")?;
                }
                Ok(self.queue)
            }
            ("getThread", "()Ljava/lang/Thread;", [id]) => {
                if *id == self.looper {
                    return self.main_thread();
                }
                Ok(self.loops.get(id).context("未登錄的 Looper")?.owner)
            }
            ("isCurrentThread", "()Z", [id]) => Ok((*id == self.current_looper()?).into()),
            ("loop", "()V", []) => {
                let id = self.current_looper()?;
                if id == 0 {
                    return self.exception("Ljava/lang/RuntimeException;", "尚未準備 Looper");
                }
                ensure!(self.running_thread != 0, "主事件迴圈由桌面管理");
                self.suspend_loop(id)
            }
            ("quit" | "quitSafely", "()V", [id]) => {
                if *id == self.looper {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "主訊息佇列不可關閉");
                }
                let q = self.loops.get_mut(id).context("未登錄的 Looper")?;
                if !q.quitting {
                    q.quitting = true;
                    if m.name == "quit" {
                        q.tasks.clear();
                    } else {
                        let now = Instant::now();
                        q.tasks.retain(|(at, _)| *at <= now);
                    }
                }
                Ok(0)
            }
            _ => bail!("尚未支援此 Looper 操作"),
        }
    }
    pub(super) fn dispatch_loop(&mut self, id: u32) -> Result<bool> {
        loop {
            self.tick()?;
            let q = self.loops.get_mut(&id).context("未登錄的 Looper")?;
            ensure!(q.owner == self.running_thread, "訊息佇列執行緒錯誤");
            if q.tasks.front().is_some_and(|(at, _)| *at <= Instant::now()) {
                let (_, task) = q.tasks.pop_front().context("缺少背景訊息")?;
                q.idle = false;
                // 外層 loop() 的返回點由排程器保管。回呼暫停後只恢復該回呼，
                // 目前訊息已移出佇列，後續訊息必須等它返回才可派送。
                self.run_task(task)?;
                continue;
            }
            if q.quitting {
                return Ok(true);
            }
            if q.idle {
                return Ok(false);
            }
            q.idle = true;
            let object = q.object;
            for callback in self.obj(object)?.watchers.clone() {
                self.platform_depth += 1;
                let result = self.invoke(
                    &Member::new("Landroid/os/MessageQueue$IdleHandler;", "queueIdle", "()Z"),
                    &[callback],
                    0x72,
                );
                self.platform_depth -= 1;
                if result? == 0 {
                    self.view_mut(object)?
                        .watchers
                        .retain(|&item| item != callback);
                }
            }
        }
    }
}
