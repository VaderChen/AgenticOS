//! 使用 APK 內的字型檔與既有 Typeface 快取，量測和繪製採用同一字型。
use super::*;
const FONT: &str = "Landroid/graphics/fonts/Font;";
const BUILD: &str = "Landroid/graphics/fonts/Font$Builder;";
const FAMILY: &str = "Landroid/graphics/fonts/FontFamily;";
const GROUP: &str = "Landroid/graphics/fonts/FontFamily$Builder;";
const STYLE: &str = "Landroid/graphics/fonts/FontStyle;";
const FALLBACK: &str = "Landroid/graphics/Typeface$CustomFallbackBuilder;";
pub(in crate::android::direct) fn handles(ty: &str) -> bool {
    matches!(ty, FONT | BUILD | FAMILY | GROUP | STYLE | FALLBACK)
}
impl App {
    fn font_style_bits(&mut self, w: u32, s: u32) -> Result<u64> {
        if !(1..=1000).contains(&w) || s > 1 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "字重或斜體超出範圍");
        }
        Ok(u64::from((w << 1) | s))
    }
    pub(in crate::android::direct) fn font_builder_api(
        &mut self,
        m: &Member,
        args: &[u32],
    ) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少字型參數")?;
        match (m.owner.as_str(), m.name.as_str(), tail) {
            (STYLE, "<init>", []) => self.obj_mut(id)?.scalar = 800,
            (STYLE, "<init>", [w, s]) => self.obj_mut(id)?.scalar = self.font_style_bits(*w, *s)?,
            (STYLE, "getWeight", []) => return Ok((self.obj(id)?.scalar >> 1) as u32),
            (STYLE, "getSlant", []) => return Ok((self.obj(id)?.scalar & 1) as u32),
            (BUILD, "<init>", [res, resource])
                if m.sig == "(Landroid/content/res/Resources;I)V" =>
            {
                if *res == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少套件資源");
                }
                let face = self.api(
                    &Member::new(
                        "Landroid/content/res/Resources;",
                        "getFont",
                        "(I)Landroid/graphics/Typeface;",
                    ),
                    &[*res, *resource],
                )?;
                self.obj_mut(id)?.listener = face;
                self.obj_mut(id)?.scalar = self.obj(face)?.scalar;
            }
            (BUILD, "<init>", [pfd]) if m.sig == "(Landroid/os/ParcelFileDescriptor;)V" => {
                if *pfd == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字型描述符");
                }
                let fd = self.nio_api(
                    &Member::new(
                        "Landroid/os/ParcelFileDescriptor;",
                        "getFileDescriptor",
                        "()Ljava/io/FileDescriptor;",
                    ),
                    &[*pfd],
                )? as u32;
                let Some(data) = self.descriptor_bytes(fd, 16 * 1024 * 1024)? else {
                    return self.exception("Ljava/io/IOException;", "無法讀取字型描述符");
                };
                if Face::parse(&data, 0).is_err() {
                    return self.exception("Ljava/io/IOException;", "無效的字型資料");
                }
                ensure!(self.graphics.font_paths.len() < 128, "字型資源過多");
                self.charge(data.len())?;
                let face = self.decode_font(format!("descriptor:{id}"), data)?;
                self.obj_mut(id)?.listener = face;
                self.obj_mut(id)?.scalar = self.obj(face)?.scalar;
            }
            (BUILD, "<init>", [font]) if m.sig == "(Landroid/graphics/fonts/Font;)V" => {
                self.obj_mut(id)?.listener = self.obj(*font)?.listener;
                self.obj_mut(id)?.scalar = self.obj(*font)?.scalar;
            }
            (BUILD, "setWeight" | "setSlant", [value]) => {
                let old = self.obj(id)?.scalar as u32;
                let (w, s) = if m.name == "setWeight" {
                    (*value, old & 1)
                } else {
                    (old >> 1, *value)
                };
                self.obj_mut(id)?.scalar = self.font_style_bits(w, s)?;
                return Ok(id);
            }
            (BUILD, "setTtcIndex", [0]) => return Ok(id),
            (BUILD, "build", []) => {
                let face = self.obj(id)?.listener;
                ensure!(
                    self.graphics.asset_fonts.contains_key(&face),
                    "缺少本地字型檔"
                );
                let font = self.named(FONT, "")?;
                self.obj_mut(font)?.listener = face;
                self.obj_mut(font)?.scalar = self.obj(id)?.scalar;
                return Ok(font);
            }
            (FONT, "getStyle", []) => {
                let style = self.named(STYLE, "")?;
                self.obj_mut(style)?.scalar = self.obj(id)?.scalar;
                return Ok(style);
            }
            (FONT, "getTtcIndex", []) => return Ok(0),
            (GROUP, "<init>" | "addFont", [font]) => {
                let style = self.obj(*font)?.scalar;
                ensure!(self.obj(*font)?.ty == FONT, "字族需要字型");
                let entries = &self.obj(id)?.items;
                ensure!(entries.len() < 128, "字族成員過多");
                if entries
                    .iter()
                    .any(|&i| self.objects[i as usize].scalar == style)
                {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "字型樣式重複");
                }
                self.charge(4)?;
                self.obj_mut(id)?.items.push(*font);
                return Ok(if m.name == "addFont" { id } else { 0 });
            }
            (GROUP, "build", []) => {
                let group = self.named(FAMILY, "")?;
                self.charge(self.obj(id)?.items.len() * 4)?;
                self.obj_mut(group)?.items = self.obj(id)?.items.clone();
                return Ok(group);
            }
            (FAMILY, "getSize", []) => return Ok(self.obj(id)?.items.len() as u32),
            (FAMILY, "getFont", [at]) => {
                let Some(&font) = self.obj(id)?.items.get(*at as usize) else {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "字族索引越界");
                };
                return Ok(font);
            }
            (FALLBACK, "getMaxCustomFallbackCount", []) => return Ok(64),
            (FALLBACK, "<init>" | "addCustomFallback", [group]) => {
                ensure!(
                    self.obj(*group)?.ty == FAMILY && self.obj(id)?.items.len() < 64,
                    "字族無效或過多"
                );
                self.charge(4)?;
                self.obj_mut(id)?.items.push(*group);
                return Ok(if m.name == "<init>" { 0 } else { id });
            }
            (FALLBACK, "setStyle", [style]) => {
                self.obj_mut(id)?.scalar = self.obj(*style)?.scalar;
                return Ok(id);
            }
            (FALLBACK, "setSystemFallback", [name]) => {
                self.obj_mut(id)?.text = self.text(*name)?;
                return Ok(id);
            }
            (FALLBACK, "build", []) => {
                // 目前文字畫筆只使用主要字族。依字重與斜體選擇最接近的本地檔案。
                let builder = self.obj(id)?;
                let group = *builder.items.first().context("缺少主要字族")?;
                let req = if builder.scalar == 0 {
                    800
                } else {
                    builder.scalar
                };
                let &best = self
                    .obj(group)?
                    .items
                    .iter()
                    .min_by_key(|&&font| {
                        let style = self.objects[font as usize].scalar;
                        (style >> 1).abs_diff(req >> 1) / 100 + ((style ^ req) & 1) * 2
                    })
                    .context("主要字族沒有字型")?;
                let face = self.obj(best)?.listener;
                let bytes = self
                    .graphics
                    .asset_fonts
                    .get(&face)
                    .cloned()
                    .context("字型內容遺失")?;
                let family = self.obj(face)?.text.clone();
                return self.font_variant(&family, (req >> 1) as u32, req & 1 != 0, Some(bytes));
            }
            _ => bail!("尚未支援此字型操作"),
        }
        Ok(0)
    }
}
