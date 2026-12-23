//! 工作階段僅公開桌面轉送的單點觸控與鍵盤，無需查詢主機裝置。
use super::*;
pub(super) const MANAGER: &str = "Landroid/hardware/input/InputManager;";
pub(super) const DEVICE: &str = "Landroid/view/InputDevice;";
pub(super) const RANGE: &str = "Landroid/view/InputDevice$MotionRange;";
const TOUCH: u32 = 0x1002;
const KEYBOARD: u32 = 0x101;
impl App {
    pub(super) fn desktop_input(&mut self) -> Result<u32> {
        if self.services.input_device != 0 {
            return Ok(self.services.input_device);
        }
        let id = self.named(DEVICE, "AgenticOS")?;
        for axis in 0..=2 {
            let r = self.named(RANGE, "")?;
            self.obj_mut(r)?.scalar = axis;
            self.obj_mut(id)?.items.push(r);
        }
        self.services.input_device = id;
        Ok(id)
    }
    pub(super) fn input_devices(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, p) = args.split_first().unwrap_or((&0, &[]));
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), p) {
            (MANAGER, "getInputDeviceIds", "()[I", []) | (DEVICE, "getDeviceIds", "()[I", []) => {
                self.array("[I", 1)
            }
            (DEVICE, "getDevice", "(I)Landroid/view/InputDevice;", []) => {
                if id == 0 {
                    self.desktop_input()
                } else {
                    Ok(0)
                }
            }
            (MANAGER, "getInputDevice", "(I)Landroid/view/InputDevice;", [device]) => {
                if *device == 0 {
                    self.desktop_input()
                } else {
                    Ok(0)
                }
            }
            (
                MANAGER,
                "registerInputDeviceListener",
                "(Landroid/hardware/input/InputManager$InputDeviceListener;Landroid/os/Handler;)V",
                [cb, _],
            )
            | (
                MANAGER,
                "unregisterInputDeviceListener",
                "(Landroid/hardware/input/InputManager$InputDeviceListener;)V",
                [cb],
            ) => {
                if *cb == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少輸入監聽器");
                }
                self.obj(*cb)?;
                if m.name == "registerInputDeviceListener" {
                    if !self.obj(id)?.items.contains(cb) {
                        self.charge(4)?;
                        self.obj_mut(id)?.items.push(*cb);
                    }
                } else {
                    self.obj_mut(id)?.items.retain(|v| v != cb);
                }
                Ok(0)
            }
            (DEVICE, "getName", "()Ljava/lang/String;", []) => self.string("AgenticOS"),
            (DEVICE, "getDescriptor", "()Ljava/lang/String;", []) => {
                self.string("agenticos.virtual.input")
            }
            (
                DEVICE,
                "getId"
                | "getVendorId"
                | "getProductId"
                | "getControllerNumber"
                | "describeContents",
                "()I",
                [],
            ) => Ok(0),
            (DEVICE, "getSources", "()I", []) => Ok(TOUCH | KEYBOARD),
            (DEVICE, "supportsSource", "(I)Z", [s]) => Ok(((TOUCH | KEYBOARD) & s == *s).into()),
            (DEVICE, "isEnabled" | "isVirtual", "()Z", []) => Ok(1),
            (DEVICE, "hasMicrophone", "()Z", []) => Ok(0),
            (DEVICE, "getKeyboardType", "()I", []) => Ok(2),
            (DEVICE, "getMotionRanges", "()Ljava/util/List;", []) => {
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(list)?.items = self.obj(id)?.items.clone();
                Ok(list)
            }
            (
                DEVICE,
                "getMotionRange",
                "(I)Landroid/view/InputDevice$MotionRange;"
                | "(II)Landroid/view/InputDevice$MotionRange;",
                [axis, ..],
            ) => {
                if p.get(1).is_some_and(|s| *s != TOUCH) {
                    return Ok(0);
                }
                Ok(self
                    .obj(id)?
                    .items
                    .get(*axis as usize)
                    .copied()
                    .unwrap_or(0))
            }
            (RANGE, "getAxis", "()I", []) => Ok(self.obj(id)?.scalar as u32),
            (RANGE, "getSource", "()I", []) => Ok(TOUCH),
            (RANGE, "isFromSource", "(I)Z", [s]) => Ok((TOUCH & s == *s).into()),
            (RANGE, "getFlat" | "getFuzz" | "getResolution" | "getMin", "()F", []) => Ok(0),
            (RANGE, "getMax" | "getRange", "()F", []) => Ok((match self.obj(id)?.scalar {
                0 => self.width - 1,
                1 => self.height - 1,
                _ => 1,
            } as f32)
                .to_bits()),
            _ => bail!("不支援此輸入裝置操作"),
        }
    }
}

impl App {
    // 桌面每個字元對應一對按下、放開事件。這與 TextView 的文字編輯器分開。
    pub(super) fn dispatch_key_listener(&mut self, sym: u32) -> Result<bool> {
        let view = self.focus;
        if view == 0 {
            return Ok(false);
        }
        let listener = self.obj(view)?.on_key;
        if listener == 0 || self.obj(view)?.disabled {
            return Ok(false);
        }
        let (code, ch) = match sym {
            0xff1b => (4, 0),
            0xff08 => (67, 0),
            0xff09 => (61, 9),
            0xff0d | 0xff8d => (66, 10),
            0xff51 => (21, 0),
            0xff52 => (19, 0),
            0xff53 => (22, 0),
            0xff54 => (20, 0),
            0xff00..=0xffff => (0, 0),
            _ => {
                let ch = sym & 0xffffff;
                let code = match ch {
                    48..=57 => 7 + ch - 48,
                    65..=90 => 29 + ch - 65,
                    97..=122 => 29 + ch - 97,
                    32 => 62,
                    44 => 55,
                    46 => 56,
                    _ => 0,
                };
                (code, ch)
            }
        };
        let key = Member::new(
            "Landroid/view/View$OnKeyListener;",
            "onKey",
            "(Landroid/view/View;ILandroid/view/KeyEvent;)Z",
        );
        let mut consumed = false;
        for action in [0, 1] {
            let event = self.named("Landroid/view/KeyEvent;", "")?;
            let obj = self.obj_mut(event)?;
            obj.id = action;
            obj.scalar = (u64::from(ch) << 32) | u64::from(code);
            consumed |= self.invoke(&key, &[listener, view, code, event], 0x72)? != 0;
        }
        Ok(consumed)
    }
}
