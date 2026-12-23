//! 單一顯示器採 160 dpi。數值依 AOSP Android 9 的 ViewConfiguration 預設設定。
use super::*;

pub(super) const LONG_PRESS_MS: u32 = 500;
pub(super) const TOUCH_SLOP: u32 = 8;
pub(super) const CONFIG: &str = "Landroid/view/ViewConfiguration;";

impl App {
    pub(super) fn view_config(&mut self, key: &Member, args: &[u32]) -> Result<u32> {
        let name = key.name.as_str();
        let sig = key.sig.as_str();
        if name == "get" && sig == "(Landroid/content/Context;)Landroid/view/ViewConfiguration;" {
            self.obj(*args.first().context("缺少 Context")?)?;
            if self.view_config == 0 {
                self.view_config = self.named(CONFIG, "")?;
            }
            return Ok(self.view_config);
        }
        // API 29 起公開的雙指縮放最小間距，平台 config_minScalingSpan 使用 27 mm。
        if name == "getScaledMinimumScalingSpan" && sig == "()I" {
            let &[id] = args else {
                bail!("缺少檢視設定物件")
            };
            ensure!(id != 0 && id == self.view_config, "檢視設定物件不符");
            return Ok((27f32 * 160. / 25.4).round() as u32);
        }
        ensure!(
            types::methods(CONFIG).any(|(n, s, _)| n == name && s == sig),
            "此版本沒有這個檢視設定"
        );
        Ok(match name {
            "getTapTimeout" | "getDoubleTapSlop" | "getScaledDoubleTapSlop" => 100,
            "getLongPressTimeout" | "getKeyRepeatTimeout" | "getJumpTapTimeout" => LONG_PRESS_MS,
            "getDoubleTapTimeout" | "getScrollDefaultDelay" | "getMultiPressTimeout" => 300,
            "getPressedStateDuration" => 64,
            "getTouchSlop" | "getScaledTouchSlop" => TOUCH_SLOP,
            "getScaledHoverSlop" | "getScaledScrollBarSize" | "getScrollBarSize" => 4,
            "getScaledPagingTouchSlop" | "getWindowTouchSlop" | "getScaledWindowTouchSlop" => 16,
            "getScaledEdgeSlop"
            | "getEdgeSlop"
            | "getScaledFadingEdgeLength"
            | "getFadingEdgeLength" => 12,
            "getScaledMinimumFlingVelocity" | "getMinimumFlingVelocity" | "getKeyRepeatDelay" => 50,
            "getScaledMaximumFlingVelocity" | "getMaximumFlingVelocity" => 8000,
            "getScaledHorizontalScrollFactor" | "getScaledVerticalScrollFactor" => 64f32.to_bits(),
            "getScrollFriction" => 0.015f32.to_bits(),
            "getScrollBarFadeDuration" => 250,
            "getScaledMaximumDrawingCacheSize" => WIDTH * HEIGHT * 4,
            "getScaledOverflingDistance" => 6,
            "getScaledOverscrollDistance"
            | "hasPermanentMenuKey"
            | "shouldShowMenuShortcutsWhenKeyboardPresent" => 0,
            _ => bail!("尚未支援此檢視設定"),
        })
    }
}
