//! Android 無障礙操作。操作身分依整數編號決定，標籤只供顯示。
use super::*;
pub(super) const ACTION: &str =
    "Landroid/view/accessibility/AccessibilityNodeInfo$AccessibilityAction;";

// SDK 早期操作使用 AccessibilityNodeInfo 的單一旗標。新操作由 android.R.id 定義。
fn action_id(name: &str) -> Option<u32> {
    let op = name.strip_prefix("ACTION_")?;
    let flags = [
        "FOCUS",
        "CLEAR_FOCUS",
        "SELECT",
        "CLEAR_SELECTION",
        "CLICK",
        "LONG_CLICK",
        "ACCESSIBILITY_FOCUS",
        "CLEAR_ACCESSIBILITY_FOCUS",
        "NEXT_AT_MOVEMENT_GRANULARITY",
        "PREVIOUS_AT_MOVEMENT_GRANULARITY",
        "NEXT_HTML_ELEMENT",
        "PREVIOUS_HTML_ELEMENT",
        "SCROLL_FORWARD",
        "SCROLL_BACKWARD",
        "COPY",
        "PASTE",
        "CUT",
        "SET_SELECTION",
        "EXPAND",
        "COLLAPSE",
        "DISMISS",
        "SET_TEXT",
    ];
    if let Some(bit) = flags.iter().position(|s| *s == op) {
        return Some(1 << bit);
    }
    let mut label = String::from("accessibilityAction");
    for part in op.split('_') {
        let mut letters = part.chars();
        label.push(letters.next()?);
        label.push_str(&letters.as_str().to_ascii_lowercase());
    }
    resources::framework_names()
        .iter()
        .find(|(_, kind, key)| *kind == "id" && *key == label)
        .map(|row| row.0)
}

impl App {
    pub(super) fn standard_action(&mut self, key: &Member) -> Result<u64> {
        let code = action_id(&key.name).context("無法辨識無障礙操作編號")?;
        let id = self.named(ACTION, &key.name)?;
        self.obj_mut(id)?.id = code;
        self.statics.insert(key.clone(), id.into());
        Ok(id.into())
    }
    pub(super) fn accessibility_action(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少無障礙操作")?;
        let code = self.obj(id)?.id;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("<init>", "(ILjava/lang/CharSequence;)V", [action, label]) => {
                if action & 0xff000000 == 0 && action.count_ones() != 1 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "舊式無障礙操作只能包含一個旗標",
                    );
                }
                let obj = self.obj_mut(id)?;
                obj.id = *action;
                obj.listener = *label;
                Ok(0)
            }
            ("getId" | "hashCode", "()I", []) => Ok(code),
            ("getLabel", "()Ljava/lang/CharSequence;", []) => Ok(self.obj(id)?.listener),
            ("equals", "(Ljava/lang/Object;)Z", [other]) => Ok((*other != 0
                && self.obj(*other)?.ty == ACTION
                && self.obj(*other)?.id == code)
                .into()),
            ("toString", "()Ljava/lang/String;", []) => {
                let obj = self.obj(id)?;
                let name = if obj.text.is_empty() {
                    format!("{code:#x}")
                } else {
                    obj.text.clone()
                };
                self.string(&format!(
                    "AccessibilityAction: {name} - {}",
                    self.text(obj.listener)?
                ))
            }
            _ => bail!("尚未處理無障礙操作 {}", m.name),
        }
    }
}
#[test]
fn sdk_actions() {
    for (name, ty, _) in types::fields(ACTION).filter(|(_, ty, _)| *ty == ACTION) {
        assert!(action_id(name).is_some(), "{ty} {name}");
    }
    assert_eq!(action_id("ACTION_CLICK"), Some(16));
    assert_eq!(action_id("ACTION_SCROLL_TO_POSITION"), Some(0x01020037));
}
