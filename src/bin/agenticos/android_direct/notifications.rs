//! 工作階段沒有桌面通知權限。保留程式建立的頻道設定及快照，
//! 不將通知內容、Intent 或可執行的動作送到主機通知中心。
use super::*;
pub(super) const MANAGER: &str = "Landroid/app/NotificationManager;";
pub(super) const GROUP: &str = "Landroid/app/NotificationChannelGroup;";
pub(super) const CHANNEL: &str = "Landroid/app/NotificationChannel;";
#[derive(Default, Clone)]
struct Channel {
    id: u32,
    name: u32,
    importance: u32,
    group: u32,
    description: u32,
    sound: u32,
    attributes: u32,
    badge: bool,
    light: bool,
    vibration: bool,
    visibility: u32,
}
#[derive(Default)]
pub(super) struct Notifications {
    delegate: u32,
    objects: HashMap<u32, Channel>,
    groups: std::collections::BTreeMap<String, Channel>,
    channels: std::collections::BTreeMap<String, Channel>,
}
impl App {
    fn channel_copy(&mut self, channel: Channel) -> Result<u32> {
        let id = self.named(CHANNEL, "")?;
        self.charge(size_of::<Channel>() + 32)?;
        self.services.notifications.objects.insert(id, channel);
        Ok(id)
    }
    fn group_copy(&mut self, group: Channel) -> Result<u32> {
        let id = self.named(GROUP, "")?;
        let mut channels = Vec::new();
        for channel in self.services.notifications.channels.values() {
            if channel.group != 0 && self.equal(channel.group, group.id) {
                channels.push(channel.clone());
            }
        }
        self.charge(size_of::<Channel>() + 32 + channels.len() * 4)?;
        self.services.notifications.objects.insert(id, group);
        for channel in channels {
            let item = self.channel_copy(channel)?;
            self.obj_mut(id)?.items.push(item);
        }
        Ok(id)
    }
    pub(super) fn notification_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少通知參數")?;
        let op = m.name.as_str();
        if m.owner == GROUP {
            if let ("<init>", [key, label]) = (op, tail) {
                self.charge(size_of::<Channel>() + 32)?;
                self.services.notifications.objects.insert(
                    id,
                    Channel {
                        id: *key,
                        name: *label,
                        ..Default::default()
                    },
                );
                return Ok(0);
            }
            let group = self
                .services
                .notifications
                .objects
                .get_mut(&id)
                .context("尚未建立通知群組")?;
            return match (op, tail) {
                ("getId", []) => Ok(group.id),
                ("getName", []) => Ok(group.name),
                ("getDescription", []) => Ok(group.description),
                ("setDescription", [text]) => {
                    group.description = *text;
                    Ok(0)
                }
                ("isBlocked", []) => Ok(0),
                ("getChannels", []) => {
                    let items = self.obj(id)?.items.clone();
                    self.charge(items.len() * 4)?;
                    let list = self.named("Ljava/util/ArrayList;", "")?;
                    self.obj_mut(list)?.items = items;
                    Ok(list)
                }
                _ => bail!("尚未支援此通知群組操作"),
            };
        }
        if m.owner == CHANNEL {
            if let (
                "<init>",
                "(Ljava/lang/String;Ljava/lang/CharSequence;I)V",
                [key, label, importance],
            ) = (op, m.sig.as_str(), tail)
            {
                let sound = self.static_field(&Member::new(
                    "Landroid/provider/Settings$System;",
                    "DEFAULT_NOTIFICATION_URI",
                    "Landroid/net/Uri;",
                ))? as u32;
                self.charge(size_of::<Channel>() + 32)?;
                self.services.notifications.objects.insert(
                    id,
                    Channel {
                        id: *key,
                        name: *label,
                        importance: *importance,
                        visibility: (-1000i32) as u32,
                        badge: true,
                        sound,
                        ..Default::default()
                    },
                );
                return Ok(0);
            }
            let item = self
                .services
                .notifications
                .objects
                .get_mut(&id)
                .context("尚未建立通知頻道")?;
            match (op, tail) {
                ("getName", []) => return Ok(item.name),
                ("getId", []) => return Ok(item.id),
                ("getGroup", []) => return Ok(item.group),
                ("getDescription", []) => return Ok(item.description),
                ("getImportance", []) => return Ok(item.importance),
                ("getLockscreenVisibility", []) => return Ok(item.visibility),
                ("getSound", []) => return Ok(item.sound),
                ("getAudioAttributes", []) => return Ok(item.attributes),
                ("canBypassDnd", []) => return Ok(0),
                ("canShowBadge", []) => return Ok(item.badge.into()),
                ("shouldShowLights", []) => return Ok(item.light.into()),
                ("shouldVibrate", []) => return Ok(item.vibration.into()),
                ("setName", [v]) => item.name = *v,
                ("setGroup", [v]) => item.group = *v,
                ("setDescription", [v]) => item.description = *v,
                ("setShowBadge", [v]) => item.badge = *v != 0,
                ("setSound", [v, a]) => {
                    item.sound = *v;
                    item.attributes = *a;
                }
                ("enableLights", [v]) => item.light = *v != 0,
                ("enableVibration", [v]) => item.vibration = *v != 0,
                ("setLockscreenVisibility", [v]) => item.visibility = *v,
                ("setImportance", [v]) => item.importance = *v,
                _ => bail!("尚未支援此通知頻道操作"),
            }
            return Ok(0);
        }
        match (op, m.sig.as_str(), tail) {
            (
                "areNotificationsEnabled"
                | "isNotificationPolicyAccessGranted"
                | "canPostPromotedNotifications",
                "()Z",
                [],
            )
            | ("getImportance", "()I", []) => Ok(0),
            ("getNotificationDelegate", "()Ljava/lang/String;", []) => {
                Ok(self.services.notifications.delegate)
            }
            ("setNotificationDelegate", "(Ljava/lang/String;)V", [pkg]) => {
                // 限工作階段內登記或撤回，沒有通往主機通知中心的授權。
                if *pkg == 0
                    || self.services.installed.contains_key(&self.obj(*pkg)?.text)
                    || self.package.metadata["package"].as_str() == Some(&self.obj(*pkg)?.text)
                {
                    self.services.notifications.delegate = *pkg;
                }
                Ok(0)
            }
            ("getCurrentInterruptionFilter", "()I", []) => Ok(1),
            (
                "getActiveNotifications",
                "()[Landroid/service/notification/StatusBarNotification;",
                [],
            ) => self.array("[Landroid/service/notification/StatusBarNotification;", 0),
            (
                "getNotificationChannelGroups" | "getNotificationChannels",
                "()Ljava/util/List;",
                [],
            ) => {
                let id = self.named("Ljava/util/ArrayList;", "")?;
                if op == "getNotificationChannels" {
                    let values = self
                        .services
                        .notifications
                        .channels
                        .values()
                        .cloned()
                        .collect::<Vec<_>>();
                    for info in values {
                        let copy = self.channel_copy(info)?;
                        self.obj_mut(id)?.items.push(copy);
                    }
                } else {
                    let groups = self
                        .services
                        .notifications
                        .groups
                        .values()
                        .cloned()
                        .collect::<Vec<_>>();
                    self.charge(groups.len() * 4)?;
                    for group in groups {
                        let copy = self.group_copy(group)?;
                        self.obj_mut(id)?.items.push(copy);
                    }
                }
                Ok(id)
            }
            (
                "createNotificationChannelGroup",
                "(Landroid/app/NotificationChannelGroup;)V",
                [obj],
            ) => {
                if *obj == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "通知群組不可為空");
                }
                let group = self
                    .services
                    .notifications
                    .objects
                    .get(obj)
                    .context("無效的通知群組")?
                    .clone();
                if group.id == 0 || group.name == 0 || self.text(group.name)?.is_empty() {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "缺少通知群組名稱或識別碼",
                    );
                }
                let key = self.text(group.id)?;
                if !self.services.notifications.groups.contains_key(&key) {
                    ensure!(
                        self.services.notifications.groups.len() < 1024,
                        "通知群組過多"
                    );
                    self.charge(96 + key.len())?;
                }
                self.services.notifications.groups.insert(key, group);
                Ok(0)
            }
            (
                "getNotificationChannelGroup",
                "(Ljava/lang/String;)Landroid/app/NotificationChannelGroup;",
                [name],
            ) => {
                if *name == 0 {
                    return Ok(0);
                }
                let key = self.text(*name)?;
                match self.services.notifications.groups.get(&key).cloned() {
                    Some(g) => self.group_copy(g),
                    None => Ok(0),
                }
            }
            ("deleteNotificationChannelGroup", "(Ljava/lang/String;)V", [name]) => {
                let key = self.text(*name)?;
                if self.services.notifications.groups.remove(&key).is_some() {
                    let objects = &self.objects;
                    self.services
                        .notifications
                        .channels
                        .retain(|_, c| c.group == 0 || objects[c.group as usize].text != key);
                }
                Ok(0)
            }
            ("createNotificationChannel", "(Landroid/app/NotificationChannel;)V", [object]) => {
                if *object == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "通知頻道不可為空");
                }
                let info = self
                    .services
                    .notifications
                    .objects
                    .get(object)
                    .context("無效的通知頻道")?
                    .clone();
                if info.id == 0
                    || info.name == 0
                    || self.text(info.name)?.is_empty()
                    || info.importance > 5
                {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的通知頻道設定");
                }
                let key = self.text(info.id)?;
                if let Some(old) = self.services.notifications.channels.get_mut(&key) {
                    old.name = info.name;
                    old.description = info.description;
                    old.importance = old.importance.min(info.importance);
                } else {
                    ensure!(
                        self.services.notifications.channels.len() < 1024,
                        "通知頻道過多"
                    );
                    self.charge(96 + key.len())?;
                    self.services.notifications.channels.insert(key, info);
                }
                Ok(0)
            }
            (
                "getNotificationChannel",
                "(Ljava/lang/String;)Landroid/app/NotificationChannel;",
                [name],
            ) => {
                if *name == 0 {
                    return Ok(0);
                }
                let key = self.text(*name)?;
                if let Some(info) = self.services.notifications.channels.get(&key).cloned() {
                    self.channel_copy(info)
                } else {
                    Ok(0)
                }
            }
            ("deleteNotificationChannel", "(Ljava/lang/String;)V", [name]) => {
                let key = self.text(*name)?;
                self.services.notifications.channels.remove(&key);
                Ok(0)
            }
            ("cancelAll", "()V", [])
            | ("cancel", "(I)V", [_])
            | ("cancel", "(Ljava/lang/String;I)V", [_, _])
            | ("notify", "(ILandroid/app/Notification;)V", [_, _])
            | ("notify", "(Ljava/lang/String;ILandroid/app/Notification;)V", [_, _, _]) => Ok(0),
            _ => bail!("尚未支援此通知服務操作"),
        }
    }
}
