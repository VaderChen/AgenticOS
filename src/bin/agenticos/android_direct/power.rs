//! 工作階段內的喚醒鎖，沒有要求桌面或主機變更電源政策。
use super::*;
use std::time::{Duration, Instant};
pub(super) const BATTERY: &str = "Landroid/os/BatteryManager;";
pub(super) const WORK: &str = "Landroid/os/WorkSource;";
pub(super) const MANAGER: &str = "Landroid/os/PowerManager;";
pub(super) const LOCK: &str = "Landroid/os/PowerManager$WakeLock;";
pub(super) const WIFI: &str = "Landroid/net/wifi/WifiManager;";
pub(super) const WIFI_INFO: &str = "Landroid/net/wifi/WifiInfo;";
pub(super) const WIFI_LOCK: &str = "Landroid/net/wifi/WifiManager$WifiLock;";
const WIFI_PERMISSION: &str = "android.permission.ACCESS_WIFI_STATE";
const PERMISSION: &str = "android.permission.WAKE_LOCK";

#[derive(Default)]
pub(super) struct WakeLock {
    single: bool,
    active: u32,
    balance: i64,
    held: bool,
    timers: Vec<Instant>,
}
impl WakeLock {
    fn expire(&mut self, now: Instant) {
        let before = self.timers.len();
        self.timers.retain(|at| *at > now);
        let n = before - self.timers.len();
        self.active = self.active.saturating_sub(n as u32);
        if n != 0 && (self.active == 0 || self.single) {
            self.held = false;
            self.timers.clear();
        }
    }
}
impl App {
    pub(super) fn local_permission(&self, name: &str) -> bool {
        self.platform_permission(name)
            || self.package.metadata["private_signature_permissions"]
                .as_array()
                .is_some_and(|v| v.iter().any(|p| p.as_str() == Some(name)))
    }
    // 其他套件不可憑呼叫端自訂的簽章權限取得存取權。
    pub(super) fn platform_permission(&self, name: &str) -> bool {
        (matches!(
            name,
            PERMISSION | WIFI_PERMISSION | "android.permission.ACCESS_NETWORK_STATE"
        ) || name == web::INTERNET && self.web.enabled())
            && self.package.metadata["requested_permissions"]
                .as_array()
                .is_some_and(|v| v.iter().any(|p| p.as_str() == Some(name)))
    }
    // 僅追蹤工作歸屬的 UID 集合，不改變權限或主機電源政策。
    pub(super) fn work_source(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少工作來源")?;
        let values = &self.obj(id)?.items;
        let name = m.name.as_str();
        let updated = match (name, m.sig.as_str(), rest) {
            ("writeToParcel", "(Landroid/os/Parcel;I)V", [parcel, _]) => {
                return self.write_platform_parcelable(*parcel, id);
            }
            ("<init>" | "clear", "()V", []) => vec![],
            ("size", "()I", []) => return Ok(values.len() as u32),
            ("isEmpty", "()Z", []) => return Ok(values.is_empty().into()),
            ("describeContents", "()I", []) => return Ok(0),
            ("get", "(I)I", [idx]) => {
                return match values.get(*idx as usize) {
                    Some(&n) => Ok(n),
                    None => self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "工作來源索引越界",
                    ),
                };
            }
            ("hashCode", "()I", []) => {
                return Ok(values
                    .iter()
                    .fold(0u32, |hash, uid| hash.rotate_left(4) ^ uid));
            }
            ("toString", "()Ljava/lang/String;", []) => {
                let text = values
                    .iter()
                    .map(|&x| (x as i32).to_string())
                    .collect::<Vec<_>>()
                    .join(", ");
                return self.string(&format!("WorkSource{{{text}}}"));
            }
            ("equals", "(Ljava/lang/Object;)Z", [other]) => {
                return Ok((*other != 0
                    && self.obj(*other)?.ty == WORK
                    && self.obj(*other)?.items == *values)
                    .into());
            }
            ("<init>" | "set", "(I)V", [uid]) => vec![*uid],
            ("add", "(I)Z", [uid]) => {
                let Err(at) = values.binary_search_by_key(&(*uid as i32), |&v| v as i32) else {
                    return Ok(0);
                };
                self.charge(4)?;
                self.obj_mut(id)?.items.insert(at, *uid);
                return Ok(1);
            }
            ("<init>" | "set", "(Landroid/os/WorkSource;)V", [other]) => {
                if *other == 0 {
                    vec![]
                } else {
                    self.obj(*other)?.items.clone()
                }
            }
            ("add" | "remove" | "diff", "(Landroid/os/WorkSource;)Z", [other]) => {
                if *other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少工作來源");
                }
                let rhs = &self.obj(*other)?.items;
                if name == "diff" {
                    return Ok((rhs != values).into());
                }
                let mut next = values.clone();
                if name == "add" {
                    next.extend(rhs);
                    next.sort_unstable_by_key(|&v| v as i32);
                    next.dedup();
                } else {
                    next.retain(|&x| {
                        rhs.binary_search_by_key(&(x as i32), |&v| v as i32)
                            .is_err()
                    });
                }
                next
            }
            _ => bail!("尚未支援此工作來源操作"),
        };
        let changed = updated != *values;
        if changed {
            self.charge(updated.len() * 4)?;
            self.obj_mut(id)?.items = updated;
        }
        Ok((changed && m.sig.ends_with('Z')).into())
    }
    pub(super) fn power_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        // 與 ConnectivityManager 共用離線狀態。這些值不查詢或改變主機的網路。
        if m.owner == WIFI || m.owner == WIFI_INFO {
            return match (m.owner.as_str(), name, sig, args) {
                (WIFI, "calculateSignalLevel", "(II)I", [rssi, levels]) => {
                    let rssi = *rssi as i32;
                    let max = (*levels as i32).wrapping_sub(1);
                    Ok(if rssi <= -100 {
                        0
                    } else if rssi >= -55 {
                        max as u32
                    } else {
                        (((rssi + 100) as f32 * max as f32 / 45.0) as i32) as u32
                    })
                }
                (
                    WIFI,
                    "createWifiLock",
                    "(ILjava/lang/String;)Landroid/net/wifi/WifiManager$WifiLock;",
                    [_, _, tag],
                )
                | (
                    WIFI,
                    "createWifiLock",
                    "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$WifiLock;",
                    [_, tag],
                ) => {
                    if *tag == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "缺少 Wi-Fi 鎖標籤");
                    }
                    let id = self.named(WIFI_LOCK, &self.obj(*tag)?.text.clone())?;
                    self.charge(96)?;
                    self.wake_locks.insert(id, WakeLock::default());
                    Ok(id)
                }
                (WIFI, "setWifiEnabled", "(Z)Z", _) => {
                    self.exception("Ljava/lang/SecurityException;", "不允許變更主機網路")
                }
                (WIFI, "getConnectionInfo" | "getWifiState" | "isWifiEnabled", _, _)
                    if !self.local_permission(WIFI_PERMISSION) =>
                {
                    self.exception(
                        "Ljava/lang/SecurityException;",
                        "套件未宣告 ACCESS_WIFI_STATE",
                    )
                }
                (WIFI, "getConnectionInfo", "()Landroid/net/wifi/WifiInfo;", [_]) => {
                    self.named(WIFI_INFO, "")
                }
                (WIFI, "getWifiState", "()I", [_]) => Ok(1),
                (WIFI, "isWifiEnabled" | "isScanAlwaysAvailable", "()Z", [_]) => Ok(0),
                (WIFI_INFO, "getSSID", "()Ljava/lang/String;", [_]) => {
                    self.string("<unknown ssid>")
                }
                (WIFI_INFO, "getBSSID", "()Ljava/lang/String;", [_])
                | (WIFI_INFO, "getIpAddress", "()I", [_]) => Ok(0),
                (WIFI_INFO, "getRssi", "()I", [_]) => Ok((-127i32) as u32),
                (WIFI_INFO, "getNetworkId" | "getLinkSpeed" | "getFrequency", "()I", [_]) => {
                    Ok(u32::MAX)
                }
                _ => bail!("尚未支援此 Wi-Fi 操作"),
            };
        }
        if m.owner == MANAGER {
            return match (name, sig, args) {
                (
                    "newWakeLock",
                    "(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;",
                    [_, flags, tag],
                ) => {
                    if *tag == 0 || !matches!(flags & 0xffff, 1 | 6 | 10 | 26 | 32 | 64 | 128) {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "喚醒鎖標籤或等級無效",
                        );
                    }
                    let id = self.named(LOCK, &self.obj(*tag)?.text.clone())?;
                    self.charge(96)?;
                    self.wake_locks.insert(id, WakeLock::default());
                    Ok(id)
                }
                // 此工作階段無溫控限速，也不將主機溫度當成 Android 感測器值。
                ("getCurrentThermalStatus", "()I", [_]) => Ok(0),
                (
                    "addThermalStatusListener",
                    "(Landroid/os/PowerManager$OnThermalStatusChangedListener;)V",
                    [_, listener],
                )
                | (
                    "addThermalStatusListener",
                    "(Ljava/util/concurrent/Executor;Landroid/os/PowerManager$OnThermalStatusChangedListener;)V",
                    [_, _, listener],
                ) => {
                    if *listener == 0 || args.len() == 3 && args[1] == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "溫控回呼不可為空");
                    }
                    if self.thermal_listeners.contains_key(listener) {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "已登錄溫控回呼");
                    }
                    ensure!(self.thermal_listeners.len() < 256, "溫控監聽數過多");
                    let task = self.named("Ljava/lang/Runnable;", "thermal")?;
                    self.obj_mut(task)?.listener = *listener;
                    self.thermal_listeners.insert(*listener, task);
                    if args.len() == 3 {
                        self.invoke(
                            &Member::new(
                                "Ljava/util/concurrent/Executor;",
                                "execute",
                                "(Ljava/lang/Runnable;)V",
                            ),
                            &[args[1], task],
                            0x72,
                        )?;
                    } else {
                        self.enqueue_main(concurrent::Task::Post(0, task), 0, false)?;
                    }
                    Ok(0)
                }
                (
                    "removeThermalStatusListener",
                    "(Landroid/os/PowerManager$OnThermalStatusChangedListener;)V",
                    [_, listener],
                ) => {
                    if self.thermal_listeners.remove(listener).is_none() {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "未登錄溫控回呼");
                    }
                    Ok(0)
                }
                ("isScreenOn" | "isInteractive", "()Z", [_]) => Ok(1),
                ("isDeviceIdleMode" | "isPowerSaveMode" | "isLightDeviceIdleMode", "()Z", [_]) => {
                    Ok(0)
                }
                ("getLocationPowerSaveMode", "()I", [_]) => Ok(0),
                _ => bail!("尚未支援此電源服務操作"),
            };
        }
        let id = *args.first().context("缺少喚醒鎖")?;
        let now = Instant::now();
        if name == "acquire" && !self.local_permission(PERMISSION) {
            return self.exception("Ljava/lang/SecurityException;", "套件未宣告 WAKE_LOCK");
        }
        let lock = self
            .wake_locks
            .get_mut(&id)
            .context("喚醒鎖並非由電源服務建立")?;
        lock.expire(now);
        match (name, sig, args) {
            ("setReferenceCounted", "(Z)V", [_, value]) => lock.single = *value == 0,
            ("isHeld", "()Z", [_]) => return Ok(lock.held.into()),
            ("acquire", "()V", [_]) | ("acquire", "(J)V", [_, _, _]) => {
                if lock.single {
                    lock.timers.clear();
                }
                if sig == "(J)V" {
                    let ms = api::pair(args, 1)? as i64;
                    ensure!(lock.timers.len() < 4096, "喚醒鎖計時數量超限");
                    let deadline = now
                        .checked_add(Duration::from_millis(ms.max(0) as u64))
                        .context("喚醒期限溢位")?;
                    lock.timers.push(deadline);
                }
                lock.active += 1;
                lock.balance += 1;
                lock.held = true;
                if sig == "(J)V" {
                    self.charge(size_of::<Instant>())?;
                }
            }
            ("release", "()V", [_]) | ("release", "(I)V", [_, _]) => {
                lock.active = lock.active.saturating_sub(1);
                lock.balance -= 1;
                if lock.single || lock.active == 0 {
                    lock.timers.clear();
                    lock.held = false;
                }
                if !lock.single && lock.balance < 0 {
                    return self.exception("Ljava/lang/RuntimeException;", "喚醒鎖被重複釋放");
                }
            }
            _ => bail!("尚未支援此喚醒鎖操作"),
        }
        Ok(0)
    }
}
