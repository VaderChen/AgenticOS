//! 只保存 MediaCodec 的資料敘述和格式。這裡不開啟解碼器，也不處理受保護的內容。
use super::*;

pub(super) const FORMAT: &str = "Landroid/media/MediaFormat;";
pub(super) const BUFFER: &str = "Landroid/media/MediaCodec$BufferInfo;";
pub(super) const CRYPTO: &str = "Landroid/media/MediaCodec$CryptoInfo;";
pub(super) const PATTERN: &str = "Landroid/media/MediaCodec$CryptoInfo$Pattern;";
pub(super) const CALLBACK: &str = "Landroid/media/MediaCodec$Callback;";

impl App {
    pub(super) fn codec_data(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少媒體描述物件")?;
        let owner = m.owner.as_str();
        match (owner, m.name.as_str(), m.sig.as_str(), tail) {
            (BUFFER | CRYPTO | CALLBACK, "<init>", "()V", []) => {
                self.obj(id)?;
            }
            (BUFFER, "set", "(IIJI)V", [offset, size, _, _, flags]) => {
                let time = api::pair(tail, 2)?;
                let fields = &mut self.obj_mut(id)?.fields;
                for (key, value) in [("offset", *offset), ("size", *size), ("flags", *flags)] {
                    fields.insert(Member::new(owner, key, "I"), value.into());
                }
                fields.insert(Member::new(owner, "presentationTimeUs", "J"), time);
            }
            (PATTERN, "<init>" | "set", "(II)V", [_, _]) => {
                self.obj_mut(id)?.scalar = api::pair(tail, 0)?
            }
            (PATTERN, "getEncryptBlocks", "()I", []) => return Ok(self.obj(id)?.scalar as u32),
            (PATTERN, "getSkipBlocks", "()I", []) => return Ok((self.obj(id)?.scalar >> 32) as u32),
            (
                CRYPTO,
                "setPattern",
                "(Landroid/media/MediaCodec$CryptoInfo$Pattern;)V",
                [pattern],
            ) => self.obj_mut(id)?.listener = *pattern,
            (CRYPTO, "set", "(I[I[I[B[BI)V", [_, _, _, _, _, _]) => {
                let data = self.obj_mut(id)?;
                data.listener = 0;
                for ((name, ty), &value) in [
                    ("numSubSamples", "I"),
                    ("numBytesOfClearData", "[I"),
                    ("numBytesOfEncryptedData", "[I"),
                    ("key", "[B"),
                    ("iv", "[B"),
                    ("mode", "I"),
                ]
                .into_iter()
                .zip(tail)
                {
                    data.fields
                        .insert(Member::new(owner, name, ty), value.into());
                }
            }
            _ => bail!("尚未支援此媒體描述操作"),
        }
        Ok(0)
    }

    pub(super) fn media_format(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let (&id, tail) = args.split_first().context("缺少媒體格式")?;
        if let (
            "createVideoFormat" | "createAudioFormat",
            "(Ljava/lang/String;II)Landroid/media/MediaFormat;",
            [a, b],
        ) = (name, sig, tail)
        {
            let result = self.named(FORMAT, "")?;
            let (first, second) = if name == "createVideoFormat" {
                ("width", "height")
            } else {
                ("sample-rate", "channel-count")
            };
            for (key, ty, value) in [
                ("mime", "Ljava/lang/String;", id),
                (first, "I", *a),
                (second, "I", *b),
            ] {
                self.bundle_put(result, Member::new(FORMAT, key, ty), value.into())?;
            }
            return Ok(result.into());
        }
        if (name, sig) == ("<init>", "()V") {
            return Ok(0);
        }
        let (&key, rest) = tail.split_first().context("缺少媒體格式欄位")?;
        if key == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "媒體格式欄位不可為空");
        }
        let mut key = self.obj(key)?.text.clone();
        if name == "containsKey" && sig == "(Ljava/lang/String;)Z" {
            return Ok(self.obj(id)?.fields.keys().any(|k| k.name == key).into());
        }
        let ty = match name.get(3..) {
            Some("Integer") => "I",
            Some("Long") => "J",
            Some("Float") => "F",
            Some("String") => "Ljava/lang/String;",
            Some("ByteBuffer") => byte_buffer::TYPE,
            Some("FeatureEnabled") => {
                key.insert_str(0, "feature-");
                "Z"
            }
            _ => bail!("尚未支援此媒體格式欄位"),
        };
        if name.starts_with("set") && sig == format!("(Ljava/lang/String;{ty})V") {
            let value = if ty == "J" {
                api::pair(rest, 0)?
            } else {
                u64::from(*rest.first().context("缺少欄位值")?)
            };
            self.bundle_put(id, Member::new(FORMAT, &key, ty), value)?;
            return Ok(0);
        }
        ensure!(
            name.starts_with("get")
                && (sig == format!("(Ljava/lang/String;){ty}")
                    || sig == "(Ljava/lang/String;I)I" && ty == "I"),
            "媒體格式簽章不符"
        );
        let Some((field, &value)) = self.obj(id)?.fields.iter().find(|(k, _)| k.name == key) else {
            if let [default] = rest {
                return Ok((*default).into());
            }
            if ty.starts_with('L') {
                return Ok(0);
            }
            return self.exception(
                if ty == "Z" {
                    "Ljava/lang/IllegalArgumentException;"
                } else {
                    "Ljava/lang/NullPointerException;"
                },
                "缺少媒體格式欄位",
            );
        };
        if field.sig != ty {
            return self.exception("Ljava/lang/ClassCastException;", "媒體格式欄位型別不符");
        }
        Ok(value)
    }
}
