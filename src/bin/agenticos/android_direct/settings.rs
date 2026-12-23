//! 提供工作階段內唯讀的顯示設定。URI 只是識別字，沒有連線到主機的內容提供者。
use super::*;

pub(super) const GLOBAL: &str = "Landroid/provider/Settings$Global;";
pub(super) const SYSTEM: &str = "Landroid/provider/Settings$System;";
pub(super) const SECURE: &str = "Landroid/provider/Settings$Secure;";
const RESOLVER: &str = "Landroid/content/ContentResolver;";
pub(super) const OBSERVER: &str = "Landroid/database/ContentObserver;";
pub(super) const URI: &str = "Landroid/net/Uri;";
impl App {
    pub(super) fn media_store_uri(&mut self, owner: &str, volume: &str) -> Result<u32> {
        let path = match owner.strip_prefix("Landroid/provider/MediaStore$") {
            Some("Images$Media;") => "images/media",
            Some("Images$Thumbnails;") => "images/thumbnails",
            Some("Video$Media;") => "video/media",
            Some("Video$Thumbnails;") => "video/thumbnails",
            Some("Audio$Media;") => "audio/media",
            Some("Audio$Albums;") => "audio/albums",
            Some("Audio$Artists;") => "audio/artists",
            Some("Audio$Genres;") => "audio/genres",
            Some("Audio$Playlists;") => "audio/playlists",
            Some("Files;") => "file",
            Some("Downloads;") => "downloads",
            _ => bail!("尚未支援此媒體集合"),
        };
        ensure!(
            volume.len() <= 128
                && volume
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-')),
            "無效的媒體磁碟區名稱"
        );
        self.named(URI, &format!("content://media/{volume}/{path}"))
    }
}

impl App {
    pub(super) fn notify_content(&mut self, id: u32, source: u32, flags: u32) -> Result<()> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少內容 URI");
        }
        let Some(path) = uri::content_path(&self.obj(id)?.text) else {
            return self.exception("Ljava/lang/IllegalArgumentException;", "無效的內容 URI");
        };
        let own = source != 0
            && self.invoke(
                &Member::new(OBSERVER, "deliverSelfNotifications", "()Z"),
                &[source],
                0x6e,
            )? != 0;
        // 父層改變會影響已註冊的子項。觀察父層則需選擇接收後代通知。
        let mut targets = Vec::new();
        for (parts, desc, observer) in &self.content_observers {
            if *observer == source && !own {
                continue;
            }
            let matched = parts.starts_with(&path) || *desc && path.starts_with(parts);
            if matched && !(flags & 2 != 0 && *desc && parts.len() >= path.len()) {
                targets.push(*observer)
            }
        }
        for observer in targets {
            self.invoke(
                &Member::new(OBSERVER, "dispatchChange", "(ZLandroid/net/Uri;)V"),
                &[observer, u32::from(source == observer), id],
                0x6e,
            )?;
        }
        Ok(())
    }
    pub(super) fn content_resolver(&mut self) -> Result<u32> {
        if self.resolver == 0 {
            self.resolver = self.named(RESOLVER, "")?;
        }
        Ok(self.resolver)
    }
    pub(super) fn settings_table(owner: &str) -> Result<&'static str> {
        Ok(match owner {
            GLOBAL => "global",
            SECURE => "secure",
            SYSTEM => "system",
            _ => bail!("未知設定來源"),
        })
    }
    pub(super) fn settings_uri(&mut self, owner: &str, name: &str) -> Result<u32> {
        let table = Self::settings_table(owner)?;
        let encoded = uri::encode(name, "");
        self.named(URI, &format!("content://settings/{table}/{encoded}"))
    }
    pub(super) fn settings_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let owner = m.owner.as_str();
        if m.name == "getUriFor" && m.sig == "(Ljava/lang/String;)Landroid/net/Uri;" {
            let name = self
                .obj(*args.first().context("缺少設定名稱")?)?
                .text
                .clone();
            return self.settings_uri(owner, &name);
        }
        let [id, key, rest @ ..] = args else {
            bail!("未支援此設定操作")
        };
        ensure!(
            *id != 0 && *id == self.resolver,
            "不是工作階段的 ContentResolver"
        );
        let key = self.obj(*key)?.text.clone();
        let value = match (owner, key.as_str()) {
            (
                GLOBAL,
                "animator_duration_scale" | "transition_animation_scale" | "window_animation_scale",
            ) => Some("0.0"),
            (SYSTEM, "sound_effects_enabled") => Some("0"),
            (SYSTEM, "font_scale") => Some("1.0"),
            _ => None,
        };
        match (m.name.as_str(), m.sig.as_str()) {
            // 工作階段只有唯讀設定快照，沒有可寫入的 SettingsProvider。
            (
                "putString",
                "(Landroid/content/ContentResolver;Ljava/lang/String;Ljava/lang/String;)Z",
            )
            | ("putInt", "(Landroid/content/ContentResolver;Ljava/lang/String;I)Z")
            | ("putLong", "(Landroid/content/ContentResolver;Ljava/lang/String;J)Z")
            | ("putFloat", "(Landroid/content/ContentResolver;Ljava/lang/String;F)Z") => {
                return Ok(0);
            }
            (
                "getString",
                "(Landroid/content/ContentResolver;Ljava/lang/String;)Ljava/lang/String;",
            ) => return value.map_or(Ok(0), |v| self.string(v)),
            (
                "getFloat",
                "(Landroid/content/ContentResolver;Ljava/lang/String;F)F"
                | "(Landroid/content/ContentResolver;Ljava/lang/String;)F",
            ) => {
                if let Some(v) = value {
                    return Ok(v.parse::<f32>()?.to_bits());
                }
            }
            (
                "getInt",
                "(Landroid/content/ContentResolver;Ljava/lang/String;I)I"
                | "(Landroid/content/ContentResolver;Ljava/lang/String;)I",
            ) => {
                if let Some(v) = value.and_then(|v| v.parse::<i32>().ok()) {
                    return Ok(v as u32);
                }
            }
            _ => bail!("尚未支援此設定操作"),
        }
        if let [default] = rest {
            return Ok(*default);
        }
        self.exception("Landroid/provider/Settings$SettingNotFoundException;", &key)
    }
}
