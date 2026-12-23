//! 單一工作階段的媒體路由。本機輸出與 AudioManager 共用音量。
//! 自訂路由只由 APK 建立，遠端音量交由它提供的 VolumeCallback 處理。
use super::*;
pub(in super::super) const ROUTER: &str = "Landroid/media/MediaRouter;";
pub(in super::super) const ROUTE: &str = "Landroid/media/MediaRouter$RouteInfo;";
pub(in super::super) const USER: &str = "Landroid/media/MediaRouter$UserRouteInfo;";
pub(in super::super) const CATEGORY: &str = "Landroid/media/MediaRouter$RouteCategory;";
const USER_TYPE: u32 = 0x800000;
const CB: &str = "Landroid/media/MediaRouter$Callback;";
#[derive(Default)]
pub(super) struct Routes {
    local: u32,
    selected: u32,
    listed: Vec<u32>,
    entries: HashMap<u32, Item>,
}
struct Item {
    category: u32,
    name: u32,
    description: u32,
    playback: u32,
    stream: u32,
    handling: u32,
    max: u32,
    volume: u32,
    cb: u32,
}
impl App {
    fn route_event(&mut self, router: u32, id: u32, op: &str) -> Result<()> {
        let types = if self.audio.routes.local == id {
            3
        } else {
            USER_TYPE
        };
        let selection = matches!(op, "onRouteSelected" | "onRouteUnselected");
        let method = Member::new(
            CB,
            op,
            if selection {
                "(Landroid/media/MediaRouter;ILandroid/media/MediaRouter$RouteInfo;)V"
            } else {
                "(Landroid/media/MediaRouter;Landroid/media/MediaRouter$RouteInfo;)V"
            },
        );
        let list = self.obj(router)?.items.clone();
        for item in list.chunks_exact(3) {
            if item[1] & types == 0 && item[2] & 2 == 0 {
                continue;
            }
            if selection {
                self.invoke(&method, &[item[0], router, types, id], 0x6e)?;
            } else {
                self.invoke(&method, &[item[0], router, id], 0x6e)?;
            }
        }
        Ok(())
    }
    fn select_output(&mut self, router: u32, next: u32) -> Result<()> {
        let old = std::mem::replace(&mut self.audio.routes.selected, next);
        if old != next {
            self.route_event(router, old, "onRouteUnselected")?;
            if self.audio.routes.selected == next {
                self.route_event(router, next, "onRouteSelected")?;
            }
        }
        Ok(())
    }
    pub(in super::super) fn media_router(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (ty, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        let (&id, rest) = args.split_first().context("缺少媒體路由")?;
        let arg = |i: usize| args.get(i).copied().context("媒體路由參數不足");
        if ty == ROUTER && self.audio.routes.local == 0 {
            let route = self.named(ROUTE, "")?;
            self.obj_mut(route)?.base_context = id;
            self.audio.routes.local = route;
            self.audio.routes.selected = route;
            self.audio.routes.listed.push(route);
        }
        if ty == USER || ty == ROUTE && self.audio.routes.entries.contains_key(&id) {
            let router = self.obj(id)?.base_context;
            let listed = self.audio.routes.listed.contains(&id);
            let selected = self.audio.routes.selected == id;
            let item = self
                .audio
                .routes
                .entries
                .get_mut(&id)
                .context("未建立自訂路由")?;
            match (name, rest) {
                ("setName", [v]) => item.name = *v,
                ("setDescription", [v]) => item.description = *v,
                ("setPlaybackType", [v]) => item.playback = *v,
                ("setPlaybackStream", [v]) => item.stream = *v,
                ("setVolumeHandling", [v]) => item.handling = *v,
                ("setVolumeMax", [v]) => item.max = (*v as i32).max(0) as u32,
                ("setVolume", [v]) => item.volume = (*v as i32).max(0).min(item.max as i32) as u32,
                ("setTag", [v]) => self.obj_mut(id)?.listener = *v,
                ("setVolumeCallback", [cb]) => {
                    item.cb = *cb;
                    return Ok(0);
                }
                ("requestSetVolume" | "requestUpdateVolume", [v]) => {
                    if item.handling != 0 && item.cb != 0 {
                        let method = Member::new(
                            "Landroid/media/MediaRouter$VolumeCallback;",
                            if name == "requestSetVolume" {
                                "onVolumeSetRequest"
                            } else {
                                "onVolumeUpdateRequest"
                            },
                            "(Landroid/media/MediaRouter$RouteInfo;I)V",
                        );
                        let cb = item.cb;
                        self.invoke(&method, &[cb, id, *v], 0x6e)?;
                    }
                    return Ok(0);
                }
                ("getName", [] | [_]) => return Ok(item.name),
                ("getCategory", []) => return Ok(item.category),
                ("getDescription", []) => return Ok(item.description),
                ("getTag", []) => return Ok(self.obj(id)?.listener),
                ("isEnabled", []) => return Ok(1),
                ("isSelected", []) => return Ok(selected.into()),
                ("getSupportedTypes", []) => return Ok(USER_TYPE),
                ("getVolume", []) => return Ok(item.volume),
                ("getVolumeHandling", []) => return Ok(item.handling),
                ("getVolumeMax", []) => return Ok(item.max),
                ("getPlaybackStream", []) => return Ok(item.stream),
                ("getPlaybackType", []) => return Ok(item.playback),
                ("getDeviceType" | "isDefault" | "isConnecting" | "getPresentationDisplay", []) => {
                    return Ok(0);
                }
                _ => bail!("尚未支援此自訂路由操作"),
            }
            if listed {
                self.route_event(
                    router,
                    id,
                    if name == "setVolume" {
                        "onRouteVolumeChanged"
                    } else {
                        "onRouteChanged"
                    },
                )?;
            }
            return Ok(0);
        }
        match (ty, name, sig) {
            (ROUTER, "getRouteCount", "()I") => return Ok(self.audio.routes.listed.len() as u32),
            (ROUTER, "getRouteAt", "(I)Landroid/media/MediaRouter$RouteInfo;") => {
                if let Some(&route) = self.audio.routes.listed.get(arg(1)? as usize) {
                    return Ok(route);
                }
                return self.exception("Ljava/lang/IndexOutOfBoundsException;", "找不到媒體路由");
            }
            (ROUTER, "getDefaultRoute", "()Landroid/media/MediaRouter$RouteInfo;") => {
                return Ok(self.audio.routes.local);
            }
            (ROUTER, "getSelectedRoute", "(I)Landroid/media/MediaRouter$RouteInfo;") => {
                let types = arg(1)?;
                let routes = &self.audio.routes;
                return Ok(
                    if routes.selected != routes.local && types & USER_TYPE != 0 {
                        routes.selected
                    } else if types == USER_TYPE {
                        0
                    } else {
                        routes.local
                    },
                );
            }
            (
                ROUTER,
                "createRouteCategory",
                "(Ljava/lang/CharSequence;Z)Landroid/media/MediaRouter$RouteCategory;",
            ) => {
                let c = self.named(CATEGORY, "")?;
                let obj = self.obj_mut(c)?;
                obj.base_context = id;
                obj.listener = arg(1)?;
                obj.scalar = arg(2)? as u64;
                return Ok(c);
            }
            (CATEGORY, "isGroupable", "()Z") => return Ok(self.obj(id)?.scalar as u32),
            (
                CATEGORY,
                "getName",
                "()Ljava/lang/CharSequence;"
                | "(Landroid/content/Context;)Ljava/lang/CharSequence;",
            ) => return Ok(self.obj(id)?.listener),
            (CATEGORY, "getSupportedTypes", "()I") => return Ok(USER_TYPE),
            (
                ROUTER,
                "createUserRoute",
                "(Landroid/media/MediaRouter$RouteCategory;)Landroid/media/MediaRouter$UserRouteInfo;",
            ) => {
                let category = arg(1)?;
                ensure!(
                    self.obj(category)?.ty == CATEGORY && self.obj(category)?.base_context == id,
                    "路由分類不符"
                );
                let route = self.named(USER, "")?;
                self.obj_mut(route)?.base_context = id;
                self.charge(96)?;
                self.audio.routes.entries.insert(
                    route,
                    Item {
                        category,
                        name: 0,
                        description: 0,
                        playback: 1,
                        stream: MUSIC as u32,
                        handling: 0,
                        max: 0,
                        volume: 0,
                        cb: 0,
                    },
                );
                return Ok(route);
            }
            (
                ROUTER,
                "addUserRoute" | "removeUserRoute",
                "(Landroid/media/MediaRouter$UserRouteInfo;)V",
            ) => {
                let route = arg(1)?;
                ensure!(
                    self.audio.routes.entries.contains_key(&route)
                        && self.obj(route)?.base_context == id,
                    "自訂路由來源不符"
                );
                let where_at = self.audio.routes.listed.iter().position(|&x| x == route);
                if name == "addUserRoute" && where_at.is_none() {
                    ensure!(self.audio.routes.listed.len() < 512, "自訂路由過多");
                    self.audio.routes.listed.push(route);
                    self.route_event(id, route, "onRouteAdded")?;
                } else if name == "removeUserRoute"
                    && let Some(index) = where_at
                {
                    self.audio.routes.listed.remove(index);
                    if self.audio.routes.selected == route {
                        self.select_output(id, self.audio.routes.local)?
                    }
                    self.route_event(id, route, "onRouteRemoved")?;
                }
            }
            (ROUTER, "selectRoute", "(ILandroid/media/MediaRouter$RouteInfo;)V") => {
                let next = arg(2)?;
                if self.audio.routes.listed.contains(&next)
                    && arg(1)?
                        & (if next == self.audio.routes.local {
                            3
                        } else {
                            USER_TYPE
                        })
                        != 0
                {
                    self.select_output(id, next)?;
                }
            }
            (
                CB | "Landroid/media/MediaRouter$SimpleCallback;",
                "onRouteAdded" | "onRouteRemoved" | "onRouteChanged" | "onRouteSelected"
                | "onRouteUnselected",
                _,
            ) => return Ok(0),
            (
                ROUTER,
                "addCallback",
                "(ILandroid/media/MediaRouter$Callback;I)V"
                | "(ILandroid/media/MediaRouter$Callback;)V",
            ) => {
                let cb = arg(2)?;
                if cb == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少媒體路由監聽器");
                }
                let types = arg(1)?;
                let flags = args.get(3).copied().unwrap_or(0);
                let list = &mut self.obj_mut(id)?.items;
                if let Some(entry) = list.chunks_exact_mut(3).find(|item| item[0] == cb) {
                    entry[1] |= types;
                    entry[2] |= flags;
                } else {
                    ensure!(list.len() < 3 * 256, "媒體路由監聽器過多");
                    list.extend([cb, types, flags]);
                }
            }
            (ROUTER, "removeCallback", "(Landroid/media/MediaRouter$Callback;)V") => {
                let cb = arg(1)?;
                let list = &mut self.obj_mut(id)?.items;
                if let Some(i) = list.chunks_exact(3).position(|entry| entry[0] == cb) {
                    list.drain(i * 3..i * 3 + 3);
                }
            }
            (
                "Landroid/media/MediaRouter$Callback;"
                | "Landroid/media/MediaRouter$SimpleCallback;"
                | "Landroid/media/MediaRouter$VolumeCallback;",
                "<init>",
                "()V",
            ) => return Ok(0),
            (
                "Landroid/media/MediaRouter$Callback;"
                | "Landroid/media/MediaRouter$SimpleCallback;",
                "onRouteVolumeChanged",
                "(Landroid/media/MediaRouter;Landroid/media/MediaRouter$RouteInfo;)V",
            ) => return Ok(0),
            (
                ROUTE,
                "getName",
                "()Ljava/lang/CharSequence;"
                | "(Landroid/content/Context;)Ljava/lang/CharSequence;",
            ) => return self.string("本機輸出"),
            (ROUTE, "getDescription", "()Ljava/lang/CharSequence;")
            | (ROUTE, "getPresentationDisplay", "()Landroid/view/Display;")
            | (ROUTE, "getPlaybackType" | "getDeviceType", "()I")
            | (ROUTE, "isConnecting", "()Z") => return Ok(0),
            (ROUTE, "getTag", "()Ljava/lang/Object;") => return Ok(self.obj(id)?.listener),
            (ROUTE, "setTag", "(Ljava/lang/Object;)V") => self.obj_mut(id)?.listener = arg(1)?,
            (ROUTE, "isSelected", "()Z") => return Ok((self.audio.routes.selected == id).into()),
            (ROUTE, "isEnabled" | "isDefault", "()Z") | (ROUTE, "getVolumeHandling", "()I") => {
                return Ok(1);
            }
            (ROUTE, "getSupportedTypes", "()I") => return Ok(3),
            (ROUTE, "getPlaybackStream", "()I") => return Ok(MUSIC as u32),
            (ROUTE, "getVolumeMax", "()I") => return Ok(15),
            (ROUTE, "getVolume", "()I") => return Ok(self.audio.volumes[MUSIC]),
            (ROUTE, "requestSetVolume" | "requestUpdateVolume", "(I)V") => {
                let old = self.audio.volumes[MUSIC] as i32;
                let value = arg(1)? as i32;
                let level = if name == "requestUpdateVolume" {
                    old.saturating_add(value)
                } else {
                    value
                }
                .clamp(0, 15);
                if level != old {
                    self.audio.volumes[MUSIC] = level as u32;
                    let router = self.obj(id)?.base_context;
                    self.route_event(router, id, "onRouteVolumeChanged")?;
                }
            }
            _ => bail!("尚未支援此媒體路由操作"),
        }
        Ok(0)
    }
}
