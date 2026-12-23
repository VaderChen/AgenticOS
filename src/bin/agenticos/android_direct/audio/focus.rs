//! 單一 APK 工作階段內的音訊焦點。不讀取或控制宿主的其他播放器。
use super::*;
pub(in super::super) const REQUEST: &str = "Landroid/media/AudioFocusRequest;";
pub(in super::super) const BUILDER: &str = "Landroid/media/AudioFocusRequest$Builder;";
const CALLBACK: &str = "Landroid/media/AudioManager$OnAudioFocusChangeListener;";
const BAD: &str = "Ljava/lang/IllegalArgumentException;";
#[derive(Copy, Clone)]
pub(super) struct Owner {
    listener: u32,
    handler: u32,
}
impl App {
    fn audio_focus_change(&mut self, owner: Owner, change: i32) -> Result<()> {
        if owner.listener != 0 {
            self.enqueue_main(
                concurrent::Task::AudioFocus(owner.handler, owner.listener, change),
                0,
                false,
            )?;
        }
        Ok(())
    }
    pub(in super::super) fn send_audio_focus(&mut self, listener: u32, change: i32) -> Result<()> {
        self.invoke(
            &Member::new(CALLBACK, "onAudioFocusChange", "(I)V"),
            &[listener, change as u32],
            0x72,
        )?;
        Ok(())
    }
    fn claim_focus(&mut self, owner: Owner, gain: u32) -> Result<u32> {
        if !(1..=4).contains(&gain) {
            return self.exception(BAD, "無效的音訊焦點類型");
        }
        let stack = &mut self.audio.focus;
        let same = stack.last().is_some_and(|o| o.listener == owner.listener);
        stack.retain(|o| o.listener != owner.listener);
        if gain == 1 {
            let previous = std::mem::take(stack);
            for old in previous.into_iter().rev() {
                self.audio_focus_change(old, -1)?;
            }
        } else if !same && let Some(&old) = stack.last() {
            self.audio_focus_change(old, if gain == 3 { -3 } else { -2 })?;
        }
        if self.audio.focus.len() >= 64 {
            return Ok(0);
        }
        self.audio.focus.push(owner);
        Ok(1)
    }
    fn drop_focus(&mut self, listener: u32) -> Result<u32> {
        let stack = &mut self.audio.focus;
        let active = stack.last().is_some_and(|o| o.listener == listener);
        stack.retain(|o| o.listener != listener);
        if active && let Some(&old) = stack.last() {
            self.audio_focus_change(old, 1)?
        }
        Ok(1)
    }
    pub(super) fn focus_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少焦點物件")?;
        let name = m.name.as_str();
        let ty = m.owner.as_str();
        if ty == MANAGER {
            return match (name, tail) {
                ("requestAudioFocus", [listener, _, gain]) => self.claim_focus(
                    Owner {
                        listener: *listener,
                        handler: 0,
                    },
                    *gain,
                ),
                ("abandonAudioFocus", [listener]) => self.drop_focus(*listener),
                ("requestAudioFocus" | "abandonAudioFocusRequest", [r]) => {
                    if *r == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "未提供音訊焦點請求");
                    }
                    let req = self.obj(*r)?;
                    ensure!(req.ty == REQUEST, "無效焦點請求");
                    let owner = Owner {
                        listener: req.listener,
                        handler: req.base_context,
                    };
                    if name == "requestAudioFocus" {
                        self.claim_focus(owner, req.id)
                    } else {
                        self.drop_focus(owner.listener)
                    }
                }
                _ => bail!("尚未支援此焦點請求"),
            };
        }
        if ty == REQUEST {
            let obj = self.obj(id)?;
            return match name {
                "getFocusGain" => Ok(obj.id),
                "getAudioAttributes" => Ok(obj.items.first().copied().unwrap_or(0)),
                "getOnAudioFocusChangeListener" => Ok(obj.listener),
                "acceptsDelayedFocusGain" => Ok((obj.scalar & 1) as u32),
                "willPauseWhenDucked" => Ok((obj.scalar >> 1 & 1) as u32),
                _ => bail!("尚未支援此焦點查詢"),
            };
        }
        match (name, tail) {
            ("<init>", [r]) if m.sig == "(Landroid/media/AudioFocusRequest;)V" => {
                self.copy_focus(*r, id)?;
                return Ok(0);
            }
            ("<init>" | "setFocusGain", [gain]) => {
                if !(1..=4).contains(gain) {
                    return self.exception(BAD, "無效的音訊焦點類型");
                }
                self.obj_mut(id)?.id = *gain;
                if name == "<init>" {
                    return Ok(0);
                }
            }
            ("setOnAudioFocusChangeListener", [listener, ..]) => {
                let handler = tail.get(1).copied();
                if *listener == 0 || handler == Some(0) {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少監聽器或處理器");
                }
                let obj = self.obj_mut(id)?;
                obj.listener = *listener;
                obj.base_context = handler.unwrap_or_default();
            }
            ("setAudioAttributes", [attrs]) => {
                if *attrs == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少音訊屬性");
                }
                self.obj_mut(id)?.items = vec![*attrs];
            }
            ("setAcceptsDelayedFocusGain" | "setWillPauseWhenDucked", [v]) => {
                let mask = if name == "setAcceptsDelayedFocusGain" {
                    1
                } else {
                    2
                };
                let flags = &mut self.obj_mut(id)?.scalar;
                if *v == 0 {
                    *flags &= !mask
                } else {
                    *flags |= mask
                }
            }
            ("build", []) => {
                let obj = self.obj(id)?;
                if obj.scalar != 0 && obj.listener == 0 {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "焦點變化需要監聽器");
                }
                if obj.items.is_empty() {
                    let a = self.named(ATTRIBUTES, "")?;
                    self.obj_mut(a)?
                        .fields
                        .insert(Member::new(ATTRIBUTES, "Usage", "I"), 1);
                    self.obj_mut(id)?.items.push(a);
                }
                let result = self.named(REQUEST, "")?;
                self.copy_focus(id, result)?;
                return Ok(result);
            }
            _ => bail!("尚未支援此焦點設定"),
        }
        Ok(id)
    }
    fn copy_focus(&mut self, from: u32, to: u32) -> Result<()> {
        let obj = self.obj(from)?;
        ensure!(matches!(obj.ty.as_str(), REQUEST | BUILDER), "焦點物件無效");
        let values = (
            obj.id,
            obj.listener,
            obj.base_context,
            obj.scalar,
            obj.items.clone(),
        );
        let out = self.obj_mut(to)?;
        (
            out.id,
            out.listener,
            out.base_context,
            out.scalar,
            out.items,
        ) = values;
        Ok(())
    }
}
