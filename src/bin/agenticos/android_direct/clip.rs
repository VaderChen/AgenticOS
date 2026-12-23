//! 工作階段內的剪貼資料。只保留本機參照，不啟動 Intent、不開啟 URI，也不連接主機剪貼簿。
use super::*;
pub(super) const CLIP: &str = "Landroid/content/ClipData;";
pub(super) const ITEM: &str = "Landroid/content/ClipData$Item;";
pub(super) const DESC: &str = "Landroid/content/ClipDescription;";
pub(super) const MANAGER: &str = "Landroid/content/ClipboardManager;";
fn mime(actual: &str, pattern: &str) -> bool {
    pattern == "*/*"
        || actual == pattern
        || pattern.strip_suffix("/*").is_some_and(|p| {
            actual
                .split_once('/')
                .is_some_and(|(prefix, _)| prefix == p)
        })
}
impl App {
    pub(super) fn clipboard_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (owner, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        ensure!(
            types::methods(owner).any(|(n, s, _)| n == name && s == sig),
            "剪貼介面簽章不符"
        );
        let (&id, rest) = args.split_first().context("剪貼資料缺少參數")?;
        match (owner, name, rest) {
            (CLIP, "newIntent" | "newPlainText" | "newRawUri", [_])
            | (CLIP, "newHtmlText" | "newUri", [_, _]) => {
                let mut info = [0; 4];
                let mut label = id;
                let v = rest[0];
                let kinds: &[&str] = match name {
                    "newIntent" => {
                        info[2] = v;
                        &["text/vnd.android.intent"]
                    }
                    "newPlainText" => {
                        info[0] = v;
                        &["text/plain"]
                    }
                    "newHtmlText" => {
                        info[0] = v;
                        info[1] = rest[1];
                        &["text/html", "text/plain"]
                    }
                    _ => {
                        if name == "newUri" {
                            label = v;
                            info[3] = rest[1]
                        } else {
                            info[3] = v
                        };
                        &["text/uri-list"]
                    }
                };
                if info[1] != 0 && info[0] == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "HTML 缺少純文字");
                }
                let item = self.named(ITEM, "")?;
                self.obj_mut(item)?.items = info.to_vec();
                let desc = self.named(DESC, "")?;
                self.obj_mut(desc)?.listener = label;
                for &kind in kinds {
                    let key = self.string(kind)?;
                    self.obj_mut(desc)?.items.push(key);
                }
                let clip = self.named(CLIP, "")?;
                self.obj_mut(clip)?.listener = desc;
                self.obj_mut(clip)?.items.push(item);
                self.charge(32)?;
                return Ok(clip);
            }
            (ITEM, "<init>", a) => {
                let entry = match (sig, a) {
                    ("(Landroid/net/Uri;)V", [v]) => [0, 0, 0, *v],
                    ("(Landroid/content/Intent;)V", [v]) => [0, 0, *v, 0],
                    (_, [t]) => [*t, 0, 0, 0],
                    (_, [t, h]) => [*t, *h, 0, 0],
                    (_, [t, i, u]) => [*t, 0, *i, *u],
                    (_, [t, h, i, u]) => [*t, *h, *i, *u],
                    _ => bail!("剪貼項目參數不符"),
                };
                if entry[1] != 0 && entry[0] == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "HTML 缺少純文字");
                }
                self.charge(16)?;
                self.obj_mut(id)?.items = entry.to_vec();
            }
            (ITEM, "getText" | "getHtmlText" | "getIntent" | "getUri", []) => {
                let index = match name {
                    "getText" => 0,
                    "getHtmlText" => 1,
                    "getIntent" => 2,
                    _ => 3,
                };
                return self
                    .obj(id)?
                    .items
                    .get(index)
                    .copied()
                    .context("剪貼項目尚未初始化");
            }
            (ITEM, "coerceToText" | "coerceToStyledText", [_]) => {
                let [text, _, intent, uri] = self.obj(id)?.items[..] else {
                    bail!("缺少剪貼項目")
                };
                if text != 0 {
                    return Ok(text);
                }
                if uri != 0 {
                    return self
                        .invoke(
                            &Member::new("Landroid/net/Uri;", "toString", "()Ljava/lang/String;"),
                            &[uri],
                            0x6e,
                        )
                        .map(|v| v as u32);
                }
                ensure!(intent == 0, "尚未支援 Intent URI 序列化");
                return self.string("");
            }
            (CLIP | DESC, "<init>", [src]) => {
                let entries = self.obj(*src)?.items.clone();
                let label = self.obj(*src)?.listener;
                self.charge(entries.len() * 4)?;
                self.obj_mut(id)?.items = entries;
                self.obj_mut(id)?.listener = label;
            }
            (DESC, "<init>", [label, kinds]) => {
                if *kinds == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少媒體類型");
                }
                let list = self.obj(*kinds)?.items.clone();
                self.charge(list.len() * 4)?;
                self.obj_mut(id)?.items = list;
                self.obj_mut(id)?.listener = *label;
            }
            (CLIP, "<init>", [_, item] | [_, _, item]) => {
                if *item == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少剪貼項目");
                }
                let desc = if rest.len() == 2 {
                    rest[0]
                } else {
                    let desc = self.named(DESC, "")?;
                    self.clipboard_api(
                        &Member::new(
                            DESC,
                            "<init>",
                            "(Ljava/lang/CharSequence;[Ljava/lang/String;)V",
                        ),
                        &[desc, rest[0], rest[1]],
                    )?;
                    desc
                };
                self.obj_mut(id)?.listener = desc;
                self.obj_mut(id)?.items.push(*item);
            }
            (CLIP, "addItem", [item]) => {
                if *item == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少剪貼項目");
                }
                self.charge(4)?;
                self.obj_mut(id)?.items.push(*item);
            }
            (CLIP, "getDescription", []) | (DESC, "getLabel", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (DESC, "getExtras", []) => return Ok(self.obj(id)?.id),
            (DESC, "setExtras", [v]) => self.obj_mut(id)?.id = *v,
            (CLIP, "getItemCount", []) | (DESC, "getMimeTypeCount", []) => {
                return Ok(self.obj(id)?.items.len() as u32);
            }
            (CLIP, "getItemAt", [n]) | (DESC, "getMimeType", [n]) => {
                let Some(&v) = self.obj(id)?.items.get(*n as usize) else {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "剪貼索引越界");
                };
                return Ok(v);
            }
            (DESC, "compareMimeTypes", [test]) => {
                return Ok(mime(&self.obj(id)?.text, &self.obj(*test)?.text).into());
            }
            (DESC, "hasMimeType", [test]) => {
                let pattern = &self.obj(*test)?.text;
                for &ty in &self.obj(id)?.items {
                    if mime(&self.obj(ty)?.text, pattern) {
                        return Ok(1);
                    }
                }
                return Ok(0);
            }
            (CLIP | DESC, "describeContents", []) => return Ok(0),
            (MANAGER, _, _) => {
                let uid = self.process_uid();
                let current = self.clipboard.get(&uid).copied().unwrap_or_default();
                match (name, rest) {
                    ("setPrimaryClip", [value]) => {
                        if *value == 0 {
                            return self
                                .exception("Ljava/lang/NullPointerException;", "缺少剪貼資料");
                        }
                        self.clipboard.insert(uid, *value);
                    }
                    ("clearPrimaryClip", []) => {
                        self.clipboard.remove(&uid);
                    }
                    ("hasPrimaryClip", []) => return Ok((current != 0).into()),
                    ("getPrimaryClip", []) => return Ok(current),
                    ("getPrimaryClipDescription", []) => {
                        return Ok(if current == 0 {
                            0
                        } else {
                            self.obj(current)?.listener
                        });
                    }
                    _ => bail!("尚未支援此剪貼簿操作 {name}"),
                }
            }
            _ => bail!("尚未支援此剪貼操作 {name}"),
        }
        Ok(0)
    }
}
