//! 媒體工作階段的狀態與自訂操作，建置後保留當時的欄位、附加資料和清單。
use super::*;
pub(super) const META: &str = "Landroid/media/MediaMetadata;";
const META_BUILDER: &str = "Landroid/media/MediaMetadata$Builder;";
pub(super) const STATE: &str = "Landroid/media/session/PlaybackState;";
const BUILDER: &str = "Landroid/media/session/PlaybackState$Builder;";
const ACTION: &str = "Landroid/media/session/PlaybackState$CustomAction;";
const ACTION_BUILDER: &str = "Landroid/media/session/PlaybackState$CustomAction$Builder;";

pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        STATE | BUILDER | ACTION | ACTION_BUILDER | META | META_BUILDER
    ) && !matches!(
        m.name.as_str(),
        "getClass" | "equals" | "hashCode" | "toString"
    )
}
impl App {
    fn metadata_api(&mut self, m: &Member, id: u32, a: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        let data = self.obj(id)?.listener;
        match (m.owner.as_str(), name, a) {
            (META_BUILDER, "<init>", [] | [_]) => {
                let info = if let Some(src) = a.first() {
                    if *src == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少媒體資料");
                    }
                    self.copy_bundle(self.obj(*src)?.listener)?
                } else {
                    self.named(bundle::BUNDLE, "")?
                };
                self.obj_mut(id)?.listener = info;
                return Ok(0);
            }
            (META_BUILDER, "build", []) => {
                let out = self.named(META, "")?;
                let copy = self.copy_bundle(data)?;
                self.obj_mut(out)?.listener = copy;
                return Ok(out.into());
            }
            (META_BUILDER, op, [key, value] | [key, value, _]) if op.starts_with("put") => {
                if *key == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少媒體鍵");
                }
                let key = self.obj(*key)?.text.clone();
                let kind = if op == "putString" { "Text" } else { &op[3..] };
                if let Some(suffix) = key.strip_prefix("android.media.metadata.")
                    && types::fields(META)
                        .any(|(n, _, _)| n.strip_prefix("METADATA_KEY_") == Some(suffix))
                {
                    let expected = match suffix {
                        "DURATION" | "TRACK_NUMBER" | "NUM_TRACKS" | "DISC_NUMBER" | "YEAR"
                        | "BT_FOLDER_TYPE" => "Long",
                        "ART" | "ALBUM_ART" | "DISPLAY_ICON" => "Bitmap",
                        "RATING" | "USER_RATING" => "Rating",
                        _ => "Text",
                    };
                    if kind != expected {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "媒體鍵的值型別不符",
                        );
                    }
                }
                let (ty, bits) = match kind {
                    "Long" => ("J", api::pair(a, 1)?),
                    "Bitmap" | "Rating" => ("Landroid/os/Parcelable;", u64::from(*value)),
                    "Text" => ("Ljava/lang/CharSequence;", u64::from(*value)),
                    _ => bail!("不支援此媒體資料"),
                };
                self.bundle_put(data, Member::new(bundle::BUNDLE, &key, ty), bits)?;
                Ok(id.into())
            }
            (META, "containsKey" | "size" | "keySet", _) => {
                let mut args = vec![data];
                args.extend_from_slice(a);
                Ok(self
                    .bundle(&Member::new(bundle::BUNDLE, name, &m.sig), &args)?
                    .into())
            }
            (META, "getLong", [key]) => {
                self.wide_bundle(&Member::new(bundle::BUNDLE, name, &m.sig), &[data, *key])
            }
            (META, "getString" | "getText", [key]) => {
                let text = self.bundle(
                    &Member::new(
                        bundle::BUNDLE,
                        "getCharSequence",
                        "(Ljava/lang/String;)Ljava/lang/CharSequence;",
                    ),
                    &[data, *key],
                )?;
                if name == "getString" && text != 0 {
                    self.invoke(
                        &Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;"),
                        &[text],
                        0x6e,
                    )
                } else {
                    Ok(text.into())
                }
            }
            (META, "getBitmap" | "getRating", [key]) => {
                let value = self.bundle(
                    &Member::new(
                        bundle::BUNDLE,
                        "getParcelable",
                        "(Ljava/lang/String;)Landroid/os/Parcelable;",
                    ),
                    &[data, *key],
                )?;
                let expected = if name == "getBitmap" {
                    "Landroid/graphics/Bitmap;"
                } else {
                    "Landroid/media/Rating;"
                };
                Ok(if value != 0 && self.is_type(value, expected)? {
                    value.into()
                } else {
                    0
                })
            }
            (META, "describeContents", []) => Ok(0),
            (META, "writeToParcel", [out, _]) => self.parcel_api(
                &Member::new(parcel::PARCEL, "writeBundle", "(Landroid/os/Bundle;)V"),
                &[*out, data],
            ),
            _ => bail!("尚未支援媒體資料操作 {name}"),
        }
    }
    fn copy_playback(&mut self, source: u32, out: u32) -> Result<()> {
        let fields = self.obj(source)?.fields.clone();
        let items = self.obj(source)?.items.clone();
        self.charge(32 * fields.len() + 4 * items.len())?;
        self.obj_mut(out)?.fields = fields;
        self.obj_mut(out)?.items = items;
        let extras = self.copy_bundle(self.obj(source)?.listener)?;
        self.obj_mut(out)?.listener = extras;
        Ok(())
    }
    pub(super) fn playback(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, a) = args.split_first().context("缺少播放狀態")?;
        let (owner, op, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        ensure!(
            types::methods(owner).any(|(n, s, _)| n == op && s == sig),
            "無效的播放狀態簽章"
        );
        if matches!(owner, META | META_BUILDER) {
            return self.metadata_api(m, id, a);
        }
        let ty = if matches!(owner, ACTION | ACTION_BUILDER) {
            ACTION
        } else {
            STATE
        };
        let field = |k: &str| Member::new(ty, k, "J");
        match (owner, op, a) {
            (BUILDER, "<init>", []) => return Ok(0),
            (BUILDER, "<init>", [src]) => {
                if *src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少播放狀態來源");
                }
                self.copy_playback(*src, id)?;
                return Ok(0);
            }
            (ACTION_BUILDER, "<init>", [key, name, icon]) => {
                if *key == 0
                    || *name == 0
                    || self.obj(*key)?.text.is_empty()
                    || self.obj(*name)?.text.is_empty()
                    || *icon == 0
                {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "自訂操作缺少代號、名稱或圖示",
                    );
                }
                for (k, v) in [("Action", *key), ("Name", *name), ("Icon", *icon)] {
                    self.put_instance_field(id, &field(k), v.into())?;
                }
                return Ok(0);
            }
            (BUILDER | ACTION_BUILDER, "build", []) => {
                let out = self.named(ty, "")?;
                self.copy_playback(id, out)?;
                return Ok(out.into());
            }
            (BUILDER | ACTION_BUILDER, "setExtras", [extras]) => {
                self.obj_mut(id)?.listener = *extras
            }
            (BUILDER, "setState", [state, _, _, speed] | [state, _, _, speed, _, _]) => {
                let time = if a.len() == 6 {
                    api::pair(a, 4)?
                } else {
                    self.api_wide(
                        &Member::new("Landroid/os/SystemClock;", "elapsedRealtime", "()J"),
                        &[],
                    )?
                };
                for (k, v) in [
                    ("State", u64::from(*state)),
                    ("Position", api::pair(a, 1)?),
                    ("PlaybackSpeed", u64::from(*speed)),
                    ("LastPositionUpdateTime", time),
                ] {
                    self.put_instance_field(id, &field(k), v)?;
                }
            }
            (BUILDER, "setActions" | "setActiveQueueItemId" | "setBufferedPosition", [_, _]) => {
                self.put_instance_field(id, &field(&op[3..]), api::pair(a, 0)?)?
            }
            (BUILDER, "setErrorMessage", [msg]) => {
                self.put_instance_field(id, &field("ErrorMessage"), (*msg).into())?
            }
            (BUILDER, "addCustomAction", [item] | [item, _, _]) => {
                let value = if a.len() == 3 {
                    let make = self.named(ACTION_BUILDER, "")?;
                    self.playback(
                        &Member::new(
                            ACTION_BUILDER,
                            "<init>",
                            "(Ljava/lang/String;Ljava/lang/CharSequence;I)V",
                        ),
                        &[make, a[0], a[1], a[2]],
                    )?;
                    self.playback(
                        &Member::new(
                            ACTION_BUILDER,
                            "build",
                            "()Landroid/media/session/PlaybackState$CustomAction;",
                        ),
                        &[make],
                    )? as u32
                } else {
                    *item
                };
                if value == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少自訂操作");
                }
                ensure!(self.obj(id)?.items.len() < 1024, "自訂操作數量超過限制");
                self.charge(4)?;
                self.obj_mut(id)?.items.push(value);
            }
            (STATE | ACTION, "describeContents", []) => return Ok(0),
            (STATE | ACTION, "getExtras", []) => return Ok(self.obj(id)?.listener.into()),
            (STATE, "getCustomActions", []) => {
                let values = self.obj(id)?.items.clone();
                self.charge(4 * values.len())?;
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(list)?.items = values;
                return Ok(list.into());
            }
            (STATE | ACTION, _, []) if op.starts_with("get") => {
                let default = if op == "getActiveQueueItemId" {
                    u64::MAX
                } else {
                    0
                };
                return Ok(self
                    .obj(id)?
                    .fields
                    .get(&field(&op[3..]))
                    .copied()
                    .unwrap_or(default));
            }
            _ => bail!("尚未支援播放狀態操作 {op}{sig}"),
        }
        Ok(id.into())
    }
}
