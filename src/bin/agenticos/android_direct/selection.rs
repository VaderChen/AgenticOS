//! 選取端點以 UTF-16 碼元表示。EditText 與目前綁定的 Editable 共用一份狀態。
use super::*;
impl App {
    pub(super) fn selection_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少文字物件")?;
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "選取目標為空");
        }
        let owner = self.obj(id)?.edit_owner;
        let target = if owner == 0 { id } else { owner };
        let len = self.obj(target)?.text.encode_utf16().count() as u32;
        let current = self.obj(target)?.selection;
        let next = match (m.name.as_str(), rest) {
            ("getSelectionStart", []) => return Ok(current.map_or(u32::MAX, |s| s[0])),
            ("getSelectionEnd", []) => return Ok(current.map_or(u32::MAX, |s| s[1])),
            ("hasSelection", []) => return Ok(current.is_some_and(|[a, b]| a != b).into()),
            ("setSelection", [pos]) => Some([*pos, *pos]),
            ("setSelection", [a, b]) => Some([*a, *b]),
            ("selectAll", []) => Some([0, len]),
            ("extendSelection", [pos]) => Some([current.map_or(*pos, |s| s[0]), *pos]),
            ("removeSelection", []) => None,
            _ => bail!("未支援此選取操作 {}{}", m.name, m.sig),
        };
        if next.is_some_and(|[a, b]| a > len || b > len) {
            return self.exception("Ljava/lang/IndexOutOfBoundsException;", "選取範圍越界");
        }
        if current != next {
            self.view_mut(target)?.selection = next;
            self.invalidate_frame();
        }
        Ok(0)
    }
    pub(super) fn shift_selection(
        &mut self,
        id: u32,
        start: u32,
        removed: u32,
        added: u32,
    ) -> Result<()> {
        let obj = self.view_mut(id)?;
        if let Some(range) = obj.selection {
            obj.selection = Some(range.map(|x| {
                if x < start {
                    x
                } else if x >= start + removed {
                    x - removed + added
                } else {
                    start + added
                }
            }));
        }
        Ok(())
    }
    pub(super) fn keyboard_edit(&mut self, id: u32, ch: Option<char>) -> Result<bool> {
        let o = self.obj(id)?;
        let mut units: Vec<_> = o.text.encode_utf16().collect();
        let n = units.len() as u32;
        let [a, b] = o.selection.unwrap_or([n, n]);
        let (mut lo, mut hi) = (a.min(b) as usize, a.max(b) as usize);
        ensure!(hi <= units.len(), "文字游標超出範圍");
        let pair = |index: usize| {
            index > 0
                && index < units.len()
                && matches!(units[index - 1], 0xd800..=0xdbff)
                && matches!(units[index], 0xdc00..=0xdfff)
        };
        if pair(hi) {
            hi += 1;
        }
        if a == b {
            lo = hi;
        } else if pair(lo) {
            lo -= 1;
        }
        if ch.is_none() && lo == hi {
            if lo == 0 {
                return Ok(true);
            }
            lo -= 1;
            if pair(lo) {
                lo -= 1;
            }
        }
        let added = ch.map_or(0, char::len_utf16) as u32;
        let mut buf = [0; 2];
        let insert: &[u16] = match ch {
            Some(c) => c.encode_utf16(&mut buf),
            None => &[],
        };
        units.splice(lo..hi, insert.iter().copied());
        let text = String::from_utf16(&units)?;
        if text.len() > 4096 && text.len() > o.text.len() {
            return Ok(false);
        }
        self.view_mut(id)?.selection = Some([hi as u32; 2]);
        self.edit_text(id, text, lo as u32, (hi - lo) as u32, added)?;
        Ok(true)
    }
}
