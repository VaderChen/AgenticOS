//! 同一應用程式的 PendingIntent 以操作、要求碼和 Intent 篩選欄位識別。
//! 鬧鐘僅進入工作階段的主佇列，不登記到主機系統。
use super::*;
use concurrent::Task;
pub(super) const TYPE: &str = "Landroid/app/PendingIntent;";
pub(super) const ALARM: &str = "Landroid/app/AlarmManager;";
const ONCE: u32 = 1 << 30;
const LOOKUP: u32 = 1 << 29;
const CANCEL: u32 = 1 << 28;
const UPDATE: u32 = 1 << 27;
#[derive(Clone, Copy, PartialEq)]
enum Operation {
    Broadcast,
    Activity,
    Service,
    Foreground,
}
#[derive(Clone, Copy)]
pub(super) struct Token {
    op: Operation,
    code: u32,
    flags: u32,
    context: u32,
    intent: u32,
}
impl App {
    fn matches_token(&self, entry: &Token, other: &Token) -> Result<bool> {
        if entry.op != other.op || entry.code != other.code || entry.flags != other.flags {
            return Ok(false);
        }
        self.same_filter(entry.intent, other.intent)
    }
    fn cancel_alarm(&mut self, id: u32) {
        self.pending
            .retain(|job| !matches!(job,Task::Alarm(key,_) if *key==id));
        self.delayed
            .retain(|(_, job)| !matches!(job,Task::Alarm(key,_) if *key==id));
    }
    fn cancel_token(&mut self, id: u32) {
        self.services.tokens.remove(&id);
        self.cancel_alarm(id);
    }
    pub(super) fn send_token(&mut self, id: u32) -> Result<u32> {
        let Some(token) = self.services.tokens.get(&id).copied() else {
            return self.exception(
                "Landroid/app/PendingIntent$CanceledException;",
                "待送意圖已取消",
            );
        };
        if token.flags & ONCE != 0 {
            self.cancel_token(id)
        }
        match token.op {
            Operation::Broadcast => self.broadcast_api(
                &Member::new(
                    "Landroid/content/Context;",
                    "sendBroadcast",
                    "(Landroid/content/Intent;)V",
                ),
                &[token.context, token.intent],
            ),
            Operation::Activity => self.activity_api(
                &Member::new(
                    "Landroid/app/Activity;",
                    "startActivity",
                    "(Landroid/content/Intent;)V",
                ),
                &[self.activity, token.intent],
            ),
            _ => bail!("尚未支援啟動背景服務"),
        }
    }
    // 只在工作階段的 Binder 參照表內傳遞。不能由位元組推導操作、意圖或權限。
    pub(super) fn read_pending_token(&mut self, parcel: u32) -> Result<u32> {
        let binder = self.parcel_api(
            &Member::new(parcel::PARCEL, "readStrongBinder", "()Landroid/os/IBinder;"),
            &[parcel],
        )? as u32;
        if binder == 0 {
            return Ok(0);
        }
        if let Some(&token) = self.services.token_binders.get(&binder) {
            return Ok(token);
        }
        self.exception(
            "Landroid/os/BadParcelableException;",
            "未登記的待送意圖參照",
        )
    }
    fn write_pending_token(&mut self, parcel: u32, token: u32) -> Result<u32> {
        let binder = if token == 0 {
            0
        } else if let Some((&key, _)) = self
            .services
            .token_binders
            .iter()
            .find(|(_, id)| **id == token)
        {
            key
        } else {
            ensure!(
                self.obj(token)?.ty == TYPE && self.services.token_binders.len() < 4096,
                "待送意圖無效或過多"
            );
            self.charge(48)?;
            let binder = self.named("Landroid/os/Binder;", "")?;
            self.services.token_binders.insert(binder, token);
            binder
        };
        self.parcel_api(
            &Member::new(
                parcel::PARCEL,
                "writeStrongBinder",
                "(Landroid/os/IBinder;)V",
            ),
            &[parcel, binder],
        )?;
        Ok(0)
    }
    pub(super) fn pending_intent(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, a) = args.split_first().context("缺少操作目標")?;
        if m.owner == ALARM {
            return match (m.name.as_str(), m.sig.as_str(), a) {
                ("cancel", "(Landroid/app/PendingIntent;)V", [token]) => {
                    self.cancel_alarm(*token);
                    Ok(0)
                }
                (
                    "set" | "setExact" | "setAndAllowWhileIdle" | "setExactAndAllowWhileIdle",
                    "(IJLandroid/app/PendingIntent;)V",
                    [kind, _, _, token],
                )
                | (
                    "setWindow" | "setInexactRepeating" | "setRepeating",
                    "(IJJLandroid/app/PendingIntent;)V",
                    [kind, _, _, _, _, token],
                )
                | (
                    "set",
                    "(IJJJLandroid/app/PendingIntent;Landroid/os/WorkSource;)V",
                    [kind, _, _, _, _, _, _, token, _],
                ) => {
                    if *kind > 3 {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "未知時鐘類型");
                    }
                    if !self.services.tokens.contains_key(token) {
                        return Ok(0);
                    }
                    let clock = if *kind < 2 {
                        Member::new("Ljava/lang/System;", "currentTimeMillis", "()J")
                    } else {
                        Member::new("Landroid/os/SystemClock;", "elapsedRealtime", "()J")
                    };
                    let now = self.api_wide(&clock, &[])? as i64;
                    let delay = (api::pair(a, 1)? as i64).saturating_sub(now);
                    let interval = if m.name.ends_with("Repeating") || a.len() == 9 {
                        let millis = api::pair(a, if a.len() == 9 { 5 } else { 3 })? as i64;
                        if millis > 0 { millis.max(60_000) } else { 0 }
                    } else {
                        0
                    };
                    self.cancel_alarm(*token);
                    self.enqueue_main(Task::Alarm(*token, interval), delay.max(0), false)?;
                    Ok(0)
                }
                _ => bail!("尚未支援此鬧鐘操作"),
            };
        }
        match (m.name.as_str(), m.sig.as_str(), a) {
            ("describeContents", "()I", []) => Ok(0),
            ("writeToParcel", "(Landroid/os/Parcel;I)V", [parcel, _]) => {
                self.write_pending_token(*parcel, id)
            }
            (
                "writePendingIntentOrNullToParcel",
                "(Landroid/app/PendingIntent;Landroid/os/Parcel;)V",
                [parcel],
            ) => self.write_pending_token(*parcel, id),
            (
                "readPendingIntentOrNullFromParcel",
                "(Landroid/os/Parcel;)Landroid/app/PendingIntent;",
                [],
            ) => self.read_pending_token(id),
            ("cancel", "()V", []) => {
                self.cancel_token(id);
                Ok(0)
            }
            ("send", "()V", []) => self.send_token(id),
            ("getIntentSender", "()Landroid/content/IntentSender;", []) => {
                if self.obj(id)?.listener == 0 {
                    let sender = self.named("Landroid/content/IntentSender;", "")?;
                    self.obj_mut(sender)?.listener = id;
                    self.obj_mut(id)?.listener = sender;
                }
                Ok(self.obj(id)?.listener)
            }
            ("equals", "(Ljava/lang/Object;)Z", [other]) => Ok((id == *other).into()),
            ("hashCode", "()I", []) => Ok(id),
            ("isImmutable", "()Z", []) => Ok((self.obj(id)?.scalar & (1 << 26) != 0).into()),
            ("getCreatorPackage" | "getTargetPackage", "()Ljava/lang/String;", []) => {
                let mut package = self.obj(id)?.text.clone();
                if package.is_empty() {
                    package = self.local_package_name(None)?;
                }
                self.string(&package)
            }
            ("getCreatorUid", "()I", []) => {
                let package = &self.obj(id)?.text;
                if package.is_empty() {
                    Ok(self.process_uid())
                } else {
                    Ok(self
                        .services
                        .installed
                        .get(package)
                        .map_or(u32::MAX, |e| e.uid))
                }
            }
            (name, _, [code, intent, flags] | [code, intent, flags, 0])
                if types::methods(TYPE).any(|(n, s, _)| n == name && s == m.sig) =>
            {
                let op = match name {
                    "getActivity" => Operation::Activity,
                    "getBroadcast" => Operation::Broadcast,
                    "getService" => Operation::Service,
                    "getForegroundService" => Operation::Foreground,
                    _ => bail!("未支援此待送意圖類型"),
                };
                if id == 0 || *intent == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未提供環境或意圖");
                }
                let mut token = Token {
                    context: id,
                    intent: *intent,
                    op,
                    code: *code,
                    flags: *flags & !(LOOKUP | CANCEL | UPDATE),
                };
                let mut found = None;
                for (&key, entry) in &self.services.tokens {
                    if self.matches_token(entry, &token)? {
                        found = Some(key);
                        break;
                    }
                }
                if let Some(key) = found {
                    if *flags & CANCEL != 0 {
                        self.cancel_token(key)
                    } else {
                        if *flags & UPDATE != 0 {
                            token.intent = self.copy_intent(*intent)?;
                            self.services.tokens.insert(key, token);
                        }
                        return Ok(key);
                    }
                }
                if *flags & LOOKUP != 0 {
                    return Ok(0);
                }
                ensure!(self.services.tokens.len() < 1024, "待送意圖過多");
                self.charge(64)?;
                token.intent = self.copy_intent(*intent)?;
                let key = self.named(TYPE, "")?;
                self.obj_mut(key)?.scalar = token.flags as u64;
                self.services.tokens.insert(key, token);
                Ok(key)
            }
            _ => bail!("尚未支援此待送意圖操作"),
        }
    }
}
