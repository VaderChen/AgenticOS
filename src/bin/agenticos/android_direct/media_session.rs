//! 工作階段內的媒體控制器只接受本執行器建立的權杖。
//! 播放指令由原應用程式的回呼處理，控制器本身不推斷播放狀態。
use super::*;
pub(super) const SESSION: &str = "Landroid/media/session/MediaSession;";
pub(super) const CONTROL: &str = "Landroid/media/session/MediaController;";
pub(super) const TRANSPORT: &str = "Landroid/media/session/MediaController$TransportControls;";
pub(super) const SESSION_CB: &str = "Landroid/media/session/MediaSession$Callback;";
pub(super) const CONTROL_CB: &str = "Landroid/media/session/MediaController$Callback;";
const TOKEN: &str = "Landroid/media/session/MediaSession$Token;";
#[derive(Default)]
pub(super) struct Session {
    token: u32,
    controller: u32,
    active: bool,
    released: bool,
    handler: u32,
    callback: u32,
    watchers: Vec<(u32, u32, u32)>,
    activity: u32,
    button: u32,
    flags: u32,
    state: u32,
    metadata: u32,
    extras: u32,
    rating: u32,
    local: u32,
}
pub(super) struct Event {
    session: u32,
    target: u32,
    listener: u32,
    kind: &'static str,
    value: u32,
}
impl App {
    pub(super) fn deliver_media(&mut self, event: Event) -> Result<()> {
        let Event {
            session,
            target,
            listener,
            kind,
            value,
        } = event;
        let Some(info) = self.media.get(&session) else {
            return Ok(());
        };
        if target == 0 {
            if info.callback == listener && !info.released {
                self.invoke(&Member::new(SESSION_CB, kind, "()V"), &[listener], 0x6e)?;
            }
        } else if info
            .watchers
            .iter()
            .any(|&(c, l, _)| c == target && l == listener)
        {
            let sig = match kind {
                "onMetadataChanged" => "(Landroid/media/MediaMetadata;)V",
                "onPlaybackStateChanged" => "(Landroid/media/session/PlaybackState;)V",
                "onExtrasChanged" => "(Landroid/os/Bundle;)V",
                "onSessionDestroyed" => "()V",
                _ => bail!("未知的媒體控制器回呼"),
            };
            let args = [listener, value];
            self.invoke(
                &Member::new(CONTROL_CB, kind, sig),
                &args[..if sig == "()V" { 1 } else { 2 }],
                0x6e,
            )?;
        }
        Ok(())
    }
    pub(super) fn media_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少媒體工作階段")?;
        let (owner, op, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        if matches!(owner, SESSION_CB | CONTROL_CB)
            && matches!(
                op,
                "<init>"
                    | "onPlay"
                    | "onPause"
                    | "onStop"
                    | "onSessionDestroyed"
                    | "onMetadataChanged"
                    | "onPlaybackStateChanged"
                    | "onExtrasChanged"
            )
        {
            return Ok(0);
        }
        if owner == SESSION
            && op == "<init>"
            && matches!(
                sig,
                "(Landroid/content/Context;Ljava/lang/String;)V"
                    | "(Landroid/content/Context;Ljava/lang/String;Landroid/os/Bundle;)V"
            )
        {
            if tail[0] == 0 || tail[1] == 0 || self.obj(tail[1])?.text.is_empty() {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "媒體工作階段缺少環境或標籤",
                );
            }
            ensure!(self.media.len() < 256, "媒體工作階段過多");
            let token = self.named(TOKEN, "")?;
            let controller = self.named(CONTROL, "")?;
            self.obj_mut(controller)?.listener = id;
            self.obj_mut(token)?.listener = id;
            self.media.insert(
                id,
                Session {
                    token,
                    controller,
                    ..Default::default()
                },
            );
            return Ok(0);
        }
        if owner == CONTROL
            && op == "<init>"
            && sig == "(Landroid/content/Context;Landroid/media/session/MediaSession$Token;)V"
        {
            let session = if tail[1] == 0 {
                0
            } else {
                self.obj(tail[1])?.listener
            };
            if tail[0] == 0 || self.media.get(&session).is_none_or(|s| s.token != tail[1]) {
                return self
                    .exception("Ljava/lang/IllegalArgumentException;", "無效的工作階段權杖");
            }
            self.obj_mut(id)?.listener = session;
            return Ok(0);
        }
        let session = if owner == SESSION {
            id
        } else {
            self.obj(id)?.listener
        };
        let s = self
            .media
            .get_mut(&session)
            .context("尚未建立媒體工作階段")?;
        match (owner, op, tail) {
            (SESSION | CONTROL, "getSessionToken", []) => return Ok(s.token),
            (SESSION, "getController", []) => return Ok(s.controller),
            (SESSION, "isActive", []) => return Ok(s.active.into()),
            (CONTROL, "getMetadata", []) => return Ok(s.metadata),
            (CONTROL, "getPlaybackState", []) => return Ok(s.state),
            (CONTROL, "getExtras", []) => return Ok(s.extras),
            (CONTROL, "getRatingType", []) => return Ok(s.rating),
            (CONTROL, "getSessionActivity", []) => return Ok(s.activity),
            (CONTROL, "getTransportControls", []) => {
                if self.obj(id)?.id == 0 {
                    let transport = self.named(TRANSPORT, "")?;
                    self.obj_mut(transport)?.listener = session;
                    self.obj_mut(id)?.id = transport;
                }
                return Ok(self.obj(id)?.id);
            }
            (CONTROL, "unregisterCallback", [listener]) => {
                s.watchers.retain(|&(c, l, _)| c != id || l != *listener);
                return Ok(0);
            }
            (CONTROL, "registerCallback", [listener] | [listener, _]) => {
                if *listener == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少媒體回呼");
                }
                if !s
                    .watchers
                    .iter()
                    .any(|&(c, l, _)| c == id && l == *listener)
                {
                    ensure!(s.watchers.len() < 256, "媒體回呼過多");
                    let handler = tail.get(1).copied().unwrap_or(0);
                    s.watchers.push((id, *listener, handler));
                    if s.released {
                        self.enqueue_main(
                            concurrent::Task::Media(
                                handler,
                                Event {
                                    session,
                                    target: id,
                                    listener: *listener,
                                    kind: "onSessionDestroyed",
                                    value: 0,
                                },
                            ),
                            0,
                            false,
                        )?;
                    }
                }
                return Ok(0);
            }
            _ => (),
        }
        if s.released && matches!(owner, SESSION | TRANSPORT) {
            return Ok(0);
        }
        let notice = match (owner, op, tail) {
            (SESSION, "setCallback", [cb] | [cb, _]) => {
                s.callback = *cb;
                s.handler = tail.get(1).copied().unwrap_or(0);
                None
            }
            (SESSION, "setActive", [v]) => {
                s.active = *v != 0;
                None
            }
            (SESSION, "setFlags", [v]) => {
                s.flags = *v;
                None
            }
            (SESSION, "setSessionActivity", [v]) => {
                s.activity = *v;
                None
            }
            (SESSION, "setMediaButtonReceiver", [v]) => {
                s.button = *v;
                None
            }
            (SESSION, "setPlaybackToLocal", [v]) => {
                s.local = *v;
                None
            }
            (SESSION, "setRatingType", [v]) => {
                s.rating = *v;
                None
            }
            (SESSION, "setMetadata", [v]) => {
                s.metadata = *v;
                Some(("onMetadataChanged", *v))
            }
            (SESSION, "setPlaybackState", [v]) => {
                s.state = *v;
                Some(("onPlaybackStateChanged", *v))
            }
            (SESSION, "setExtras", [v]) => {
                s.extras = *v;
                Some(("onExtrasChanged", *v))
            }
            (SESSION, "release", []) => {
                s.active = false;
                s.released = true;
                s.callback = 0;
                Some(("onSessionDestroyed", 0))
            }
            (TRANSPORT, "play" | "pause" | "stop", []) => {
                let (listener, handler) = (s.callback, s.handler);
                if listener != 0 {
                    let kind = match op {
                        "play" => "onPlay",
                        "pause" => "onPause",
                        _ => "onStop",
                    };
                    self.enqueue_main(
                        concurrent::Task::Media(
                            handler,
                            Event {
                                session,
                                target: 0,
                                listener,
                                kind,
                                value: 0,
                            },
                        ),
                        0,
                        false,
                    )?;
                }
                return Ok(0);
            }
            _ => bail!("尚未支援此媒體工作階段操作"),
        };
        if let Some((kind, value)) = notice {
            for (target, listener, handler) in s.watchers.clone() {
                self.enqueue_main(
                    concurrent::Task::Media(
                        handler,
                        Event {
                            session,
                            target,
                            listener,
                            kind,
                            value,
                        },
                    ),
                    0,
                    false,
                )?;
            }
        }
        Ok(0)
    }
}
