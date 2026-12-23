//! 以資源 ID 定位表格，不假設資源檔名，優先使用預設語系。
use super::*;

// 不同 APK 常有相同的 0x7f 資源編號，檔案和索引必須一起綁定。
pub(super) struct External {
    pub(super) package: package::Package,
    pub(super) table: Option<Table>,
}
impl App {
    pub(super) fn app_resources(&mut self, key: u32) -> Result<u32> {
        if key == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
        }
        let obj = self.obj(key)?;
        let name = if obj.ty == services::APP_INFO {
            let value = obj
                .fields
                .get(&Member::new(
                    services::APP_INFO,
                    "packageName",
                    "Ljava/lang/String;",
                ))
                .copied()
                .unwrap_or_default();
            self.obj(value as u32)?.text.clone()
        } else {
            obj.text.clone()
        };
        let ty = "Landroid/content/res/Resources;";
        if self.package.metadata["package"].as_str() == Some(&name) {
            return self.api(
                &Member::new(
                    "Landroid/content/Context;",
                    "getResources",
                    "()Landroid/content/res/Resources;",
                ),
                &[self.application],
            );
        }
        if name == "android" {
            return self.api(
                &Member::new(ty, "getSystem", "()Landroid/content/res/Resources;"),
                &[],
            );
        }
        if !self.services.installed.contains_key(&name) {
            return self.exception(
                "Landroid/content/pm/PackageManager$NameNotFoundException;",
                &name,
            );
        }
        if let Some((&id, _)) = self
            .services
            .extra_resources
            .iter()
            .find(|(_, s)| **s == name)
        {
            return Ok(id);
        }
        let id = self.named(ty, "")?;
        self.services.extra_resources.insert(id, name);
        Ok(id)
    }
    pub(super) fn external_resource(&mut self, pkg: &str, m: &Member, args: &[u32]) -> Result<u32> {
        let source = self.services.installed[pkg].resources.clone();
        let mut data = source.try_borrow_mut().context("重複進入資源查詢")?;
        if data.table.is_none() {
            if data
                .package
                .archive
                .index_for_name("resources.arsc")
                .is_none()
            {
                if m.name == "getIdentifier" {
                    return Ok(0);
                }
                return self.exception(
                    "Landroid/content/res/Resources$NotFoundException;",
                    "此套件沒有資源表",
                );
            }
            let bytes = package::read(&mut data.package.archive, "resources.arsc", TABLE_BYTES)?;
            self.charge(bytes.len())?;
            data.table = Some(Table::new(bytes, &self.locale)?);
        }
        // 僅執行同步的資源表查詢，不交換套件身分，不在切換期間回呼 DEX。
        std::mem::swap(&mut self.table, &mut data.table);
        let result = match m.name.as_str() {
            "getIdentifier"
            | "getResourceEntryName"
            | "getResourceTypeName"
            | "getResourcePackageName"
            | "getResourceName"
            | "getInteger"
            | "getBoolean"
            | "getStringArray"
            | "getQuantityText"
            | "getQuantityString"
            | "getString"
            | "getText" => self.api_local(m, args),
            "openRawResource" if args.len() == 2 => (|| {
                let path = self.res_text(args[1])?;
                let bytes = Self::resource_file(&mut data.package, &path)?;
                self.charge(bytes.len())?;
                let stream = self.named("Ljava/io/ByteArrayInputStream;", "")?;
                self.obj_mut(stream)?.bytes = bytes;
                Ok(stream)
            })(),
            _ => Err(anyhow::anyhow!("未支援跨套件資源 {}", m.name)),
        };
        std::mem::swap(&mut self.table, &mut data.table);
        result
    }
}

const TABLE_BYTES: u64 = 96 * 1024 * 1024;
struct ResourceNames {
    package: String,
    types: std::ops::Range<usize>,
    keys: std::ops::Range<usize>,
    offset: u32,
}
pub struct Table {
    locales: std::collections::BTreeSet<String>,
    names: HashMap<u32, ResourceNames>,
    reverse: HashMap<u32, HashMap<String, u32>>,
    reverse_bytes: usize,
    bytes: Vec<u8>,
    pool: std::ops::Range<usize>,
    entries: HashMap<u32, (usize, usize, u32)>,
    specs: HashMap<u32, std::ops::Range<usize>>,
}

fn chunk(b: &[u8], at: usize) -> Result<(usize, usize, &[u8])> {
    let head = u16at(b, at + 2)?;
    let n = u32at(b, at + 4)? as usize;
    ensure!(head >= 8 && n >= head, "資源區塊大小無效");
    Ok((
        u16at(b, at)?,
        head,
        b.get(at..at + n).context("資源區塊截斷")?,
    ))
}
// Android 把三字母語言與三位數地區以三組 5 位元壓進兩個位元組。
fn locale_code(raw: &[u8], wanted: &str, base: u8) -> bool {
    let [a, b] = *raw else { return false };
    if a & 0x80 == 0 {
        return raw == wanted.as_bytes();
    }
    let bits = u16::from_be_bytes([a, b]);
    [0, 5, 10].map(|shift| base + ((bits >> shift) & 31) as u8) == wanted.as_bytes()
}
// 同時保留未被當前語系選取的資源語言，供 AssetManager 列舉。
fn resource_locale(config: &[u8]) -> Option<String> {
    fn decode(raw: &[u8], base: u8) -> Option<String> {
        let [a, b] = *raw else { return None };
        let bits = u16::from_be_bytes([a, b]);
        let decoded = [0, 5, 10].map(|s| base + ((bits >> s) & 31) as u8);
        let bytes = if a & 0x80 != 0 { &decoded[..] } else { raw };
        bytes
            .iter()
            .all(u8::is_ascii_alphanumeric)
            .then(|| String::from_utf8_lossy(bytes).into_owned())
    }
    let mut tag = decode(config.get(4..6)?, b'a')?;
    if let Some(script) = config
        .get(32..36)
        .filter(|s| s.iter().all(u8::is_ascii_alphabetic))
    {
        tag.push('-');
        tag.push_str(std::str::from_utf8(script).ok()?);
    }
    if let Some(region) = config.get(6..8).and_then(|s| decode(s, b'0')) {
        tag.push('-');
        tag.push_str(&region);
    }
    Some(tag)
}
fn chinese_script(country: &[u8]) -> &[u8] {
    match country {
        b"TW" | b"HK" | b"MO" => b"Hant",
        b"CN" | b"SG" => b"Hans",
        _ => b"",
    }
}
// config 從 ResTable_config.size 之後起算。相同設定選取不高於 SDK_INT 的最高版本。
fn config_score(config: &[u8], locale: &configuration::Locale) -> Option<u32> {
    let sdk = config
        .get(20..22)
        .map_or(0, |s| u16::from_le_bytes([s[0], s[1]]) as u32);
    if sdk > 28 {
        return None;
    }
    // ResTable_config 扣除 size 後，語言、地區各佔兩個位元組。精確地區
    // 優於同語言通用資源，最後才用未指定語系的項目。
    let lang = config.get(4..6).unwrap_or(&[0, 0]);
    let region = config.get(6..8).unwrap_or(&[0, 0]);
    let script = config.get(32..36).unwrap_or(&[0; 4]);
    let has_script = script != [0; 4];
    let java_lang = locale.java.split('_').next().unwrap_or_default();
    let rank = if lang == [0, 0] {
        if has_script || region != [0, 0] {
            return None;
        }
        5
    } else if locale_code(lang, &locale.language, b'a') || locale_code(lang, java_lang, b'a') {
        let mut requested = locale.script().as_bytes();
        let mut candidate: &[u8] = if has_script { script } else { b"" };
        if lang == b"zh" {
            if requested.is_empty() {
                requested = chinese_script(locale.country.as_bytes());
            }
            if candidate.is_empty() {
                candidate = chinese_script(region);
            }
        }
        if !candidate.is_empty() && requested != candidate {
            return None;
        }
        if locale_code(region, &locale.country, b'0') {
            u32::from(!has_script)
        } else if region == [0, 0] {
            if has_script { 2 } else { 4 }
        } else if !requested.is_empty() && requested == candidate {
            3
        } else {
            return None;
        }
    } else {
        return None;
    };
    let other = config.iter().enumerate().any(|(i, &v)| {
        v != 0 && !(4..8).contains(&i) && !(20..22).contains(&i) && !(32..36).contains(&i)
    });
    Some(64 * rank + 32 * u32::from(other) + 28 - sdk)
}
#[test]
fn resource_sdk() {
    let mut cfg = [0u8; 60];
    let locale = configuration::Locale::default();
    let default = config_score(&cfg, &locale).unwrap();
    cfg[20] = 11;
    assert!(config_score(&cfg, &locale).unwrap() < default);
    cfg[20] = 29;
    assert_eq!(config_score(&cfg, &locale), None);
    cfg[20] = 21;
    cfg[4] = b'e';
    assert_eq!(config_score(&cfg, &locale), None);
    let tw = configuration::Locale::parse("zh-TW").unwrap();
    cfg[4..6].copy_from_slice(b"zh");
    let any = config_score(&cfg, &tw).unwrap();
    assert!(any < default);
    cfg[6..8].copy_from_slice(b"TW");
    assert_eq!(resource_locale(&cfg).as_deref(), Some("zh-TW"));
    assert!(config_score(&cfg, &tw).unwrap() < any);
    assert_eq!(config_score(&cfg, &locale), None);
    cfg[6..8].copy_from_slice(b"CN");
    assert_eq!(config_score(&cfg, &tw), None);
    cfg[6..8].fill(0);
    cfg[32..36].copy_from_slice(b"Hant");
    assert_eq!(resource_locale(&cfg).as_deref(), Some("zh-Hant"));
    assert!(config_score(&cfg, &tw).unwrap() < any);
    assert_eq!(
        config_score(&cfg, &configuration::Locale::parse("zh-CN").unwrap()),
        None
    );
    cfg[32..36].fill(0);
    // fil 與 419，並確定 fil 不會誤選 fi。
    let fil = configuration::Locale::parse("fil-419").unwrap();
    cfg[4..8].copy_from_slice(&[0xad, 0x05, 0xa4, 0x24]);
    assert!(config_score(&cfg, &fil).is_some());
    assert_eq!(resource_locale(&cfg).as_deref(), Some("fil-419"));
    cfg[4..6].copy_from_slice(b"fi");
    assert_eq!(config_score(&cfg, &fil), None);
}

impl Table {
    fn new(bytes: Vec<u8>, locale: &configuration::Locale) -> Result<Self> {
        let (kind, mut pos, b) = chunk(&bytes, 0)?;
        ensure!(kind == 2 && bytes.len() == b.len(), "無效的 resources.arsc");
        let mut entries = HashMap::new();
        let mut specs = HashMap::new();
        let mut locales = std::collections::BTreeSet::new();
        let mut names = HashMap::new();
        let mut pool = 0..0;
        let mut budget = 4_000_000usize;
        while pos < b.len() {
            let (kind, mut off, pkg) = chunk(b, pos)?;
            if kind == 1 {
                pool = pos..pos + pkg.len()
            }
            if kind == 0x200 {
                ensure!(off >= 284 && u32at(pkg, 8)? <= 255, "資源套件標頭錯誤");
                let package = u32at(pkg, 8)? << 24;
                let extra = if off >= 288 { u32at(pkg, 284)? } else { 0 };
                let pool_range = |at| -> Result<std::ops::Range<usize>> {
                    let start = u32at(pkg, at)? as usize;
                    if start == 0 {
                        return Ok(0..0);
                    }
                    let (ty, _, pool) = chunk(pkg, start)?;
                    ensure!(ty == 1 && start >= off, "套件名稱池錯誤");
                    Ok(pos + start..pos + start + pool.len())
                };
                let raw: Vec<_> = pkg[12..268]
                    .chunks_exact(2)
                    .map(|c| u16::from_le_bytes([c[0], c[1]]))
                    .take_while(|v| *v != 0)
                    .collect();
                let info = ResourceNames {
                    package: String::from_utf16(&raw)?,
                    types: pool_range(268)?,
                    keys: pool_range(276)?,
                    offset: extra,
                };
                names.insert(package, info);
                while off < pkg.len() {
                    let (kind, h, t) = chunk(pkg, off)?;
                    if kind == 0x202 {
                        // ResTable_typeSpec 每筆資源保留一個配置遮罩。只索引檔內範圍。
                        ensure!(h >= 16, "資源配置表標頭過短");
                        let ty = u32::from(t[8]).checked_add(extra).context("資源型別錯誤")?;
                        let count = u32at(t, 12)? as usize;
                        ensure!(
                            ty > 0 && ty <= 255 && count <= 65536 && h + count * 4 <= t.len(),
                            "資源配置表越界"
                        );
                        let start = pos + off + h;
                        specs.insert(package | ty << 16, start..start + count * 4);
                    }
                    if kind == 0x201 {
                        ensure!(h >= 28, "資源型別標頭錯誤");
                        let ty = u32::from(t[8]).checked_add(extra).context("資源型別錯誤")?;
                        let count = u32at(t, 12)? as usize;
                        let start = u32at(t, 16)? as usize;
                        let config = t.get(24..h).context("資源設定錯誤")?;
                        if let Some(tag) = resource_locale(config) {
                            locales.insert(tag);
                            ensure!(locales.len() <= 4096, "資源語系數量過多");
                        }
                        let Some(score) = config_score(config, locale) else {
                            off += t.len();
                            continue;
                        };
                        budget = budget.checked_sub(count).context("資源表過大")?;
                        ensure!(count <= 65536 && start <= t.len(), "資源索引錯誤");
                        for i in 0..count {
                            let (id, offset) = if t[9] & 1 != 0 {
                                (u16at(t, h + i * 4)?, 4 * u16at(t, h + i * 4 + 2)?)
                            } else if t[9] & 2 != 0 {
                                let n = u16at(t, h + i * 2)?;
                                if n == 65535 {
                                    continue;
                                }
                                (i, n * 4)
                            } else {
                                let n = u32at(t, h + i * 4)?;
                                if n == u32::MAX {
                                    continue;
                                }
                                (i, n as usize)
                            };
                            ensure!(start + offset + 8 <= t.len(), "資源項目越界");
                            let key = package | ty << 16 | id as u32;
                            let slot = entries.entry(key).or_insert((0, 0, u32::MAX));
                            if score < slot.2 {
                                *slot = (pos + off + start + offset, pos + off + t.len(), score)
                            }
                        }
                    }
                    off += t.len();
                }
            }
            pos += pkg.len();
        }
        Ok(Self {
            locales,
            bytes,
            pool,
            names,
            reverse: HashMap::new(),
            reverse_bytes: 0,
            entries,
            specs,
        })
    }
    fn entry_name(&self, id: u32) -> Option<String> {
        let names = self.names.get(&(id & 0xff000000))?;
        let &(at, end, _) = self.entries.get(&id)?;
        let bytes = self.bytes.get(at..end)?;
        let index = if u16at(bytes, 2).ok()? & 8 != 0 {
            u16at(bytes, 0).ok()?
        } else {
            u32at(bytes, 4).ok()? as usize
        };
        xml::resource_string(&self.bytes[names.keys.clone()], index)
    }
    fn name(&self, id: u32) -> Option<(String, String, String)> {
        let names = self.names.get(&(id & 0xff000000))?;
        let idx = ((id >> 16) & 255)
            .checked_sub(names.offset)?
            .checked_sub(1)?;
        let kind = xml::resource_string(&self.bytes[names.types.clone()], idx as usize)?;
        Some((names.package.clone(), kind, self.entry_name(id)?))
    }
    fn identifier(&mut self, package: &str, kind: &str, key: &str) -> Result<u32> {
        let Some((&pkg, names)) = self.names.iter().find(|(_, n)| n.package == package) else {
            return Ok(0);
        };
        let types = &self.bytes[names.types.clone()];
        let Some(ty) = (0..255_u32.saturating_sub(names.offset))
            .find(|&i| xml::resource_string(types, i as usize).as_deref() == Some(kind))
        else {
            return Ok(0);
        };
        let prefix = pkg | (ty + names.offset + 1) << 16;
        // 僅索引真正查詢的型別。混淆後相同的名稱採用最小的有效 ID。
        if !self.reverse.contains_key(&prefix) {
            let mut row = HashMap::new();
            let mut size = self.reverse_bytes;
            for &id in self.entries.keys().filter(|&&id| id & 0xffff0000 == prefix) {
                if let Some(name) = self.entry_name(id) {
                    size += name.len() + 48;
                    ensure!(size <= 16 * 1024 * 1024, "資源反查索引過大");
                    row.entry(name)
                        .and_modify(|prev: &mut u32| *prev = (*prev).min(id))
                        .or_insert(id);
                }
            }
            self.reverse_bytes = size;
            self.reverse.insert(prefix, row);
        }
        Ok(self.reverse[&prefix].get(key).copied().unwrap_or(0))
    }
    // ActivityInfo.configNativeToJava 的旗標順序與 resources.arsc 不同。
    fn changes(&self, mut key: u32) -> Result<u32> {
        let mut mask = 0;
        for _ in 0..16 {
            if let Some(range) = self.specs.get(&(key & 0xffff0000)) {
                mask |= u32at(&self.bytes[range.clone()], (key & 0xffff) as usize * 4)?;
            }
            let Some(&(at, end, _)) = self.entries.get(&key) else {
                break;
            };
            let data = &self.bytes[at..end];
            let flags = u16at(data, 2)?;
            if flags & 1 != 0 {
                break;
            }
            let (ty, start) = if flags & 8 != 0 {
                ((flags >> 8) as u8, 0)
            } else {
                let start = u16at(data, 0)?;
                (*data.get(start + 3).context("資源配置值截斷")?, start)
            };
            if ty != 1 {
                break;
            }
            key = u32at(data, start + 4)?;
        }
        let mut java = 0;
        for (i, native) in [1, 0, 2, 3, 4, 5, 6, 7, 11, 12, 9, 13, 8, 14, 15]
            .into_iter()
            .enumerate()
        {
            if mask & (1 << native) != 0 {
                java |= 1 << i;
            }
        }
        Ok(java)
    }
    // ResTable_map_entry 的 parent 和 name 皆為資源 ID，不是字串池索引。
    fn style(&self, mut style: u32, key: u32) -> Result<Option<xml::Attr>> {
        for _ in 0..32 {
            if style == 0 || style >> 24 == 1 {
                return Ok(framework_style(style, key));
            }
            let &(start, end, _) = self
                .entries
                .get(&style)
                .with_context(|| format!("缺少主題資源 {style:#x}"))?;
            let b = &self.bytes[start..end];
            ensure!(
                u16at(b, 2)? & 1 != 0 && u16at(b, 0)? >= 16,
                "主題不是樣式集合"
            );
            let count = u32at(b, 12)? as usize;
            ensure!(count <= 4096, "主題項目過多");
            for i in 0..count {
                let k = u16at(b, 0)? + 12 * i;
                if u32at(b, k)? == key {
                    let kind = *b.get(k + 7).context("主題項目截斷")?;
                    let data = u32at(b, k + 8)?;
                    let text = if kind == 3 {
                        Some(
                            xml::resource_string(&self.bytes[self.pool.clone()], data as usize)
                                .context("主題字串錯誤")?,
                        )
                    } else {
                        None
                    };
                    return Ok(Some(xml::Attr { kind, data, text }));
                }
            }
            style = u32at(b, 8)?;
        }
        bail!("主題繼承過深")
    }
    // Android 的參照解析遇到複合資源時保留其 ID。集合可能沒有直接成員，
    // 或僅從父樣式繼承。第一個成員不能代表集合本身。
    fn scalar(&self, id: u32) -> Result<xml::Attr> {
        let &(start, end, _) = self
            .entries
            .get(&id)
            .with_context(|| format!("缺少資源 {id:#x}"))?;
        let b = &self.bytes[start..end];
        if u16at(b, 2)? & 1 != 0 {
            let size = u16at(b, 0)?;
            let count = u32at(b, 12)? as usize;
            ensure!(
                size >= 16 && count <= 4096 && size + 12 * count <= b.len(),
                "複合資源格式錯誤"
            );
            return Ok(xml::Attr {
                kind: 1,
                data: id,
                text: None,
            });
        }
        self.value(id)?.into_iter().next().context("空白資源")
    }
    fn value(&self, id: u32) -> Result<Vec<xml::Attr>> {
        let &(start, end, _) = self
            .entries
            .get(&id)
            .with_context(|| format!("缺少資源 {id:#x}"))?;
        let b = &self.bytes[start..end];
        let flags = u16at(b, 2)?;
        let complex = flags & 1 != 0;
        let count = if complex { u32at(b, 12)? as usize } else { 1 };
        ensure!(count <= 4096, "資源陣列過大");
        let mut values = Vec::new();
        let mut bytes_left = 4 * 1024 * 1024usize;
        for i in 0..count {
            let (kind, data) = if flags & 8 != 0 {
                ((flags >> 8) as u8, u32at(b, 4)?)
            } else {
                let pos = u16at(b, 0)? + if complex { 4 + i * 12 } else { 0 };
                (*b.get(pos + 3).context("資源截斷")?, u32at(b, pos + 4)?)
            };
            let text = if kind == 3 {
                Some(
                    xml::resource_string(&self.bytes[self.pool.clone()], data as usize)
                        .context("資源字串無效")?,
                )
            } else {
                None
            };
            bytes_left = bytes_left
                .checked_sub(text.as_ref().map_or(0, String::len))
                .context("單筆資源過大")?;
            values.push(xml::Attr { kind, data, text })
        }
        Ok(values)
    }
}

// SDK 的公開單值資源依 ID 排序，APK 也可以直接參照這些 ID。
// SDK 36 內建 Material 項目背景。僅在系統資源命名空間解讀這些編號。
const ITEM_BACKGROUND: u32 = 0x01080655;
const ITEM_BORDERLESS: u32 = 0x01080650;
pub(super) fn item_background(id: u32) -> bool {
    matches!(id, ITEM_BACKGROUND | ITEM_BORDERLESS)
}
// Android SDK 的 themes_material.xml 和 styles_material.xml。系統字級保留
// COMPLEX_UNIT_SP，文字顏色再透過目前主題查詢，使應用覆寫的顏色優先。
fn material_text_style(style: u32) -> Option<(u32, u32, &'static str)> {
    Some(match style {
        0x010301ed | 0x010301f0 => (14, 0x01010036, "sans-serif"),
        0x010301ef => (14, 0x01010036, "sans-serif-medium"),
        0x010301f9 => (22, 0x01010036, "sans-serif"),
        0x010301fb => (18, 0x01010038, "sans-serif"),
        0x01030206 => (14, 0x01010212, "sans-serif"),
        _ => return None,
    })
}
fn framework_style(style: u32, key: u32) -> Option<xml::Attr> {
    let (size, color, font) = material_text_style(style)?;
    let (kind, data, text) = match key {
        0x01010095 => (5, size << 8 | 2, None),
        0x01010098 => (2, color, None),
        0x010103ac => (3, 0, Some(font.to_owned())),
        _ => return None,
    };
    Some(xml::Attr { kind, data, text })
}
fn default_theme(key: u32) -> Option<xml::Attr> {
    let (kind, data) = match key {
        0x01010034 => (1, 0x010301ed),
        0x01010040 => (1, 0x010301f9),
        0x01010041 => (1, 0x010301fb),
        0x01010042 => (1, 0x01030206),
        0x0101030e => (1, ITEM_BACKGROUND),
        0x0101045c => (1, ITEM_BORDERLESS),
        0x01010036 | 0x01010351 => (1, 0x0106006d),
        0x01010038 | 0x01010212 => (1, 0x01060076),
        _ => return None,
    };
    Some(xml::Attr {
        kind,
        data,
        text: None,
    })
}
fn framework(id: u32) -> Option<xml::Attr> {
    if material_text_style(id).is_some() {
        return Some(xml::Attr {
            kind: 1,
            data: id,
            text: None,
        });
    }
    if item_background(id) {
        let name = if id == ITEM_BACKGROUND {
            "item_background_material"
        } else {
            "item_background_borderless_material"
        };
        return Some(xml::Attr {
            kind: 3,
            data: 0,
            text: Some(format!("res/drawable/{name}.xml")),
        });
    }
    type Row = (u32, &'static str, &'static str);
    static TABLE: std::sync::OnceLock<Vec<Row>> = std::sync::OnceLock::new();
    let rows = TABLE.get_or_init(|| {
        include_str!("../../../../assets/android-resources.tsv")
            .lines()
            .map(|line| {
                let mut cols = line.splitn(4, '\t');
                let id = u32::from_str_radix(cols.next().unwrap(), 16).unwrap();
                let ty = cols.next().unwrap();
                (id, ty, cols.nth(1).unwrap())
            })
            .collect()
    });
    let (_, kind, value) = rows[rows.binary_search_by_key(&id, |row| row.0).ok()?];
    match kind {
        "string" => Some(xml::Attr {
            kind: 3,
            data: 0,
            text: Some(value.to_owned()),
        }),
        "color" | "integer" | "bool" | "dimen" => Some(xml::Attr {
            kind: match kind {
                "integer" => 16,
                "bool" => 18,
                "dimen" => 5,
                _ => 28,
            },
            data: u32::from_str_radix(value, 16).ok()?,
            text: None,
        }),
        _ => None,
    }
}
#[test]
fn sdk_values() {
    assert_eq!(framework(0x0104000a).unwrap().text.as_deref(), Some("OK"));
    assert_eq!(framework(0x0106000b).unwrap().data, u32::MAX);
    assert_eq!(framework(0x010e0000).unwrap().data, 200);
    assert_eq!(framework(0x01110000).unwrap().kind, 18);
    assert_eq!(framework(0x01050000).unwrap().data, 48 << 8 | 1);
    assert!(framework(0x7f04000a).is_none());
}
pub(super) fn framework_names() -> &'static [(u32, &'static str, &'static str)] {
    static NAMES: std::sync::OnceLock<Vec<(u32, &str, &str)>> = std::sync::OnceLock::new();
    NAMES.get_or_init(|| {
        include_str!("../../../../assets/android-resource-names.tsv")
            .lines()
            .map(|row| {
                let (id, rest) = row.split_once('\t').unwrap();
                let (ty, entry) = rest.split_once('\t').unwrap();
                (u32::from_str_radix(id, 16).unwrap(), ty, entry)
            })
            .collect()
    })
}
impl App {
    pub(super) fn resource_name(&mut self, op: &str, id: u32) -> Result<u32> {
        let parts = if id >> 24 == 1 {
            let rows = framework_names();
            rows.binary_search_by_key(&id, |r| r.0).ok().map(|i| {
                (
                    "android".to_owned(),
                    rows[i].1.to_owned(),
                    rows[i].2.to_owned(),
                )
            })
        } else if self.table.is_some()
            || self
                .package
                .archive
                .index_for_name("resources.arsc")
                .is_some()
        {
            self.table()?.name(id)
        } else {
            None
        };
        let Some((package, ty, entry)) = parts else {
            return self.exception(
                "Landroid/content/res/Resources$NotFoundException;",
                &format!("資源編號 {id:#x}"),
            );
        };
        let name = match op {
            "getResourceEntryName" => entry,
            "getResourcePackageName" => package,
            "getResourceTypeName" => ty,
            _ => format!("{package}:{ty}/{entry}"),
        };
        self.string(&name)
    }
    pub(super) fn resource_id(&mut self, name: u32, ty: u32, pkg: u32) -> Result<u32> {
        if name == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少資源名稱");
        }
        let name = self.obj(name)?.text.clone();
        if let Ok(number) = name.parse::<i32>() {
            return Ok(number as u32);
        }
        let default_type = if ty == 0 {
            String::new()
        } else {
            self.obj(ty)?.text.clone()
        };
        let default_package = if pkg == 0 {
            String::new()
        } else {
            self.obj(pkg)?.text.clone()
        };
        let (package, rest) = name.split_once(':').unwrap_or((&default_package, &name));
        let (kind, key) = rest.split_once('/').unwrap_or((&default_type, rest));
        if package == "android" {
            return Ok(framework_names()
                .iter()
                .find(|&&(_, t, k)| kind == t && k == key)
                .map_or(0, |r| r.0));
        }
        if package.is_empty()
            || kind.is_empty()
            || self.table.is_none()
                && self
                    .package
                    .archive
                    .index_for_name("resources.arsc")
                    .is_none()
        {
            return Ok(0);
        }
        self.table()?;
        self.table.as_mut().unwrap().identifier(package, kind, key)
    }
    pub(super) fn asset_locales(&mut self) -> Result<u32> {
        if self.table.is_none()
            && self
                .package
                .archive
                .index_for_name("resources.arsc")
                .is_none()
        {
            return self.array("[Ljava/lang/String;", 0);
        }
        let tags = self.table()?.locales.clone();
        let out = self.array("[Ljava/lang/String;", tags.len())?;
        for (i, tag) in tags.iter().enumerate() {
            let value = self.string(tag)?;
            self.obj_mut(out)?.items[i] = value;
        }
        Ok(out)
    }
    fn table(&mut self) -> Result<&Table> {
        if self.table.is_none() {
            self.table = Some(Table::new(
                package::read(&mut self.package.archive, "resources.arsc", TABLE_BYTES)?,
                &self.locale,
            )?)
        }
        self.table.as_ref().context("缺少資源表")
    }
    fn theme_owner(&self, mut ctx: u32) -> Result<u32> {
        for _ in 0..32 {
            if ctx == self.activity || self.services.themes.contains_key(&ctx) {
                return Ok(ctx);
            }
            let obj = self.obj(ctx)?;
            if obj.base_context == 0
                || ctx == self.application
                || self.services.theme_overrides.contains_key(&ctx)
            {
                return Ok(ctx);
            }
            ctx = obj.base_context;
        }
        bail!("環境包裝過深")
    }
    pub(super) fn context_theme(&mut self, ctx: u32) -> Result<u32> {
        let ctx = self.theme_owner(ctx)?;
        if let Some(&theme) = self.services.themes.get(&ctx) {
            return Ok(theme);
        }
        let base = self.obj(ctx)?.base_context;
        let initial = if ctx == self.activity {
            vec![self.active_theme()]
        } else if base != 0 && ctx != self.application {
            self.theme_styles(base)?
        } else {
            vec![
                self.package.metadata["application_theme"]
                    .as_u64()
                    .unwrap_or(0) as u32,
            ]
        };
        let res = self.api(
            &Member::new(
                "Landroid/content/Context;",
                "getResources",
                "()Landroid/content/res/Resources;",
            ),
            &[ctx],
        )?;
        let id = self.named("Landroid/content/res/Resources$Theme;", "")?;
        self.charge(32 + initial.len() * 4)?;
        self.obj_mut(id)?.items = initial;
        self.obj_mut(id)?.listener = res;
        self.services.themes.insert(ctx, id);
        if let Some(v) = self.services.theme_overrides.get(&ctx).copied()
            && v != 0
        {
            self.obj_mut(id)?.items.insert(0, v);
        }
        if ctx == self.activity {
            self.theme = id
        }
        Ok(id)
    }
    pub(super) fn set_context_theme(&mut self, id: u32, style: u32) -> Result<()> {
        let theme = self.context_theme(id)?;
        let styles = &mut self.obj_mut(theme)?.items;
        if style != 0 && styles.first() != Some(&style) {
            styles.retain(|s| *s != style);
            ensure!(styles.len() < 128, "主題樣式過多");
            styles.insert(0, style);
            self.charge(4)?;
        }
        Ok(())
    }
    pub(super) fn active_theme(&self) -> u32 {
        if let Ok(theme) = self.obj(self.theme)
            && let Some(&style) = theme.items.first()
        {
            return style;
        }
        let meta = &self.package.metadata;
        let Ok(activity) = self.obj(self.activity) else {
            return meta["theme"].as_u64().unwrap_or(0) as u32;
        };
        let name = activity
            .ty
            .trim_start_matches('L')
            .trim_end_matches(';')
            .replace('/', ".");
        if meta["launcher_activity"].as_str() == Some(&name) {
            return meta["theme"].as_u64().unwrap_or(0) as u32;
        }
        meta["activity_themes"][&name]
            .as_u64()
            .or_else(|| meta["application_theme"].as_u64())
            .unwrap_or(0) as u32
    }
    fn style_attr(&mut self, style: u32, key: u32) -> Result<Option<xml::Attr>> {
        let value = if style == 0 || style >> 24 == 1 {
            framework_style(style, key)
        } else {
            self.table()?.style(style, key)?
        };
        if let Some(xml::Attr { kind: 2, data, .. }) = value {
            let styles = if self.theme == 0 {
                vec![self.active_theme()]
            } else {
                self.theme_styles(self.theme)?
            };
            return self.themed(&styles, data);
        }
        Ok(value)
    }
    pub(super) fn text_appearance(&mut self, view: u32, context: u32, style: u32) -> Result<()> {
        let tv = "Landroid/widget/TextView;";
        let mut face = None;
        let mut weight = None;
        for key in [
            0x1010095, 0x1010097, 0x1010098, 0x101009a, 0x101038c, 0x10103ac, 0x10104b6,
        ] {
            let Some(raw) = self.style_attr(style, key)? else {
                continue;
            };
            let val = self.resolve_attr(raw)?;
            match (key, val.kind) {
                (0x1010095, 5) => {
                    let size = Self::dimension(&val, "getDimension")?;
                    self.api(&Member::new(tv, "setTextSize", "(IF)V"), &[view, 0, size])?;
                }
                (0x1010097, 16..=31) => weight = Some(val.data),
                (0x1010098 | 0x101009a, 3 | 28..=31) => {
                    let (color, list) = if val.kind == 3 {
                        let list = self.load_color_list(val, context, 0)?;
                        (self.obj(list)?.background, list)
                    } else {
                        (Some(val.data), 0)
                    };
                    self.view_mut(view)?.text_colors[usize::from(key == 0x101009a)] = list;
                    if key == 0x1010098 {
                        self.view_mut(view)?.color = color;
                    } else {
                        self.view_mut(view)?.hint_color = color;
                    }
                }
                (0x101038c, 16..=31) => {
                    self.api(
                        &Member::new(tv, "setAllCaps", "(Z)V"),
                        &[view, (val.data != 0).into()],
                    )?;
                }
                (0x10103ac, 3) => face = val.text,
                (0x10104b6, 4) => {
                    self.api(
                        &Member::new(tv, "setLetterSpacing", "(F)V"),
                        &[view, val.data],
                    )?;
                }
                _ => (),
            }
        }
        if weight.is_some() || face.is_some() {
            let flags = weight.unwrap_or(0);
            let id = self.typeface(
                face.as_deref().unwrap_or("sans-serif"),
                if flags & 1 != 0 { 700 } else { 400 },
                flags & 2 != 0,
            )?;
            self.api(
                &Member::new(tv, "setTypeface", "(Landroid/graphics/Typeface;)V"),
                &[view, id],
            )?;
        }
        self.invalidate_frame();
        Ok(())
    }
    pub(super) fn drawable_color(&mut self, mut a: xml::Attr) -> Result<u32> {
        if a.kind == 2 {
            a = self
                .style_attr(self.active_theme(), a.data)?
                .context("主題未定義圖像色彩")?;
        }
        let c = self.resolve_attr(a)?;
        ensure!((28..=31).contains(&c.kind), "不支援的圖像色彩");
        Ok(c.data)
    }
    pub(super) fn theme_styles(&self, id: u32) -> Result<Vec<u32>> {
        let o = self.obj(id)?;
        if o.ty == "Landroid/content/res/Resources$Theme;" {
            return Ok(o.items.clone());
        }
        let mut layers = Vec::new();
        let mut ctx = id;
        for _ in 0..32 {
            ctx = self.theme_owner(ctx)?;
            if let Some(&theme) = self.services.themes.get(&ctx) {
                layers.extend_from_slice(&self.obj(theme)?.items);
                ensure!(layers.len() <= 128, "主題樣式過多");
                return Ok(layers);
            }
            if let Some(&style) = self.services.theme_overrides.get(&ctx) {
                if style != 0 {
                    layers.push(style)
                }
                let base = self.obj(ctx)?.base_context;
                if base != 0 {
                    ctx = base;
                    continue;
                }
            }
            layers.push(self.active_theme());
            return Ok(layers);
        }
        bail!("主題環境包裝過深")
    }
    pub(super) fn themed(&mut self, styles: &[u32], key: u32) -> Result<Option<xml::Attr>> {
        let mut key = key;
        for _ in 0..16 {
            let mut value = None;
            for &style in styles {
                if style != 0 {
                    value = if style >> 24 == 1 {
                        framework_style(style, key)
                    } else {
                        self.table()?.style(style, key)?
                    };
                    if value.is_some() {
                        break;
                    }
                }
            }
            match value {
                Some(xml::Attr { kind: 2, data, .. }) => key = data,
                None if !styles.is_empty() => return Ok(default_theme(key)),
                _ => return Ok(value),
            }
        }
        bail!("主題屬性參照過深")
    }
    pub(super) fn resolve_theme(
        &mut self,
        id: u32,
        key: u32,
        out: u32,
        resolve: bool,
    ) -> Result<u32> {
        let styles = self.theme_styles(id)?;
        let Some(mut value) = self.themed(&styles, key)? else {
            return Ok(0);
        };
        let resource = if value.kind == 1 { value.data } else { 0 };
        if resource != 0 && resolve {
            value = self.resolve_attr(value)?
        }
        self.write_typed_value(out, resource, value)?;
        Ok(1)
    }
    pub(super) fn styled_attributes(
        &mut self,
        sig: &str,
        args: &[u32],
        themed: bool,
    ) -> Result<u32> {
        let (keys, style, attr, set) = match (sig, args) {
            ("([I)Landroid/content/res/TypedArray;", [_, keys]) => (*keys, 0, 0, 0),
            ("(I[I)Landroid/content/res/TypedArray;", [_, style, keys]) => (*keys, *style, 0, 0),
            ("(Landroid/util/AttributeSet;[I)Landroid/content/res/TypedArray;", [_, set, keys]) => {
                (*keys, 0, 0, *set)
            }
            (
                "(Landroid/util/AttributeSet;[III)Landroid/content/res/TypedArray;",
                [_, set, keys, attr, style],
            ) => (*keys, *style, *attr, *set),
            _ => bail!("樣式查詢參數不符"),
        };
        let explicit = if set == 0 || !themed {
            0
        } else if let Some(parser) = self.xml_parsers.get(&set) {
            parser.style()
        } else {
            bail!("無效的 XML 屬性集")
        };
        let array = self.obj(keys)?;
        ensure!(
            array.ty == "[I" && array.items.len() <= 512,
            "樣式屬性清單無效"
        );
        let keys = array.items.clone();
        let styles = if themed {
            self.theme_styles(args[0])?
        } else {
            Vec::new()
        };
        let style = if attr != 0
            && let Some(a) = self.themed(&styles, attr)?
            && a.kind == 1
        {
            a.data
        } else {
            style
        };
        let mut entries = Vec::with_capacity(keys.len());
        for key in keys {
            let mut value = if let Some(parser) = self.xml_parsers.get(&set) {
                parser.value(key)?
            } else {
                None
            };
            if themed && let Some(xml::Attr { kind: 2, data, .. }) = value {
                value = self.themed(&styles, data)?;
            }
            if value.is_none() && explicit != 0 {
                value = self.style_attr(explicit, key)?;
            }
            if value.is_none() {
                value = self.style_attr(style, key)?;
            }
            if value.is_none() {
                value = self.themed(&styles, key)?;
            }
            self.charge(
                40 + value
                    .as_ref()
                    .and_then(|a| a.text.as_ref())
                    .map_or(0, String::len),
            )?;
            entries.push(value.filter(|v| v.kind != 0 && (v.kind != 1 || v.data != 0)));
        }
        let id = self.named("Landroid/content/res/TypedArray;", "")?;
        // 保存來源，讓 getResources 沿用原 Context、Theme 或 Resources 的設定。
        self.obj_mut(id)?.listener = args[0];
        self.typed_arrays.insert(id, entries);
        Ok(id)
    }
    // 與 DisplayMetrics 一致，桌面採用 160 dpi，density / scaledDensity 皆為 1。
    pub(super) fn dimension(attr: &xml::Attr, op: &str) -> Result<u32> {
        Self::scaled_dimension(attr, op, [1., 1., 160.])
    }
    pub(super) fn complex_scalar(bits: u32) -> f32 {
        let scale = [1., 128., 32768., 8388608.][(bits >> 4 & 3) as usize];
        ((bits as i32) >> 8) as f32 / scale
    }
    pub(super) fn fraction_value(bits: u32, base: f32, parent: f32) -> u32 {
        let value = Self::complex_scalar(bits);
        match bits & 15 {
            0 => value * base,
            1 => value * parent,
            _ => 0.,
        }
        .to_bits()
    }
    pub(super) fn scaled_dimension(
        attr: &xml::Attr,
        op: &str,
        [density, scaled, xdpi]: [f32; 3],
    ) -> Result<u32> {
        if op == "getLayoutDimension" && matches!(attr.kind, 16 | 17) {
            return Ok(attr.data);
        }
        ensure!(attr.kind == 5, "樣式值不是尺寸");
        let v = Self::complex_scalar(attr.data);
        let px = match attr.data & 15 {
            0 => v,
            1 => v * density,
            2 => v * scaled,
            3 => v * xdpi / 72.,
            4 => v * xdpi,
            5 => v * xdpi / 25.4,
            _ => bail!("尺寸單位無效"),
        };
        Ok(match op {
            "getDimension" => px.to_bits(),
            "getDimensionPixelOffset" => px as i32 as u32,
            _ => {
                let rounded = px.round() as i32;
                if rounded == 0 && v != 0. {
                    v.signum() as i32 as u32
                } else {
                    rounded as u32
                }
            }
        })
    }
    pub(super) fn typed_array(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 TypedArray")?;
        let Some(values) = self.typed_arrays.get(&id) else {
            return self.exception("Ljava/lang/RuntimeException;", "樣式陣列已回收");
        };
        let op = m.name.as_str();
        let sig = m.sig.as_str();
        match (op, sig, params) {
            ("getResources", "()Landroid/content/res/Resources;", []) => {
                let source = self.obj(id)?.listener;
                let owner = match self.obj(source)?.ty.as_str() {
                    "Landroid/content/res/Resources;" => return Ok(source),
                    "Landroid/content/res/Resources$Theme;" => {
                        "Landroid/content/res/Resources$Theme;"
                    }
                    _ => "Landroid/content/Context;",
                };
                return self.api(&Member::new(owner, "getResources", sig), &[source]);
            }
            ("length", "()I", []) => return Ok(values.len() as u32),
            ("getChangingConfigurations", "()I", []) => {
                let mut changes = 0;
                if let Some(table) = &self.table {
                    for v in values.iter().flatten().filter(|v| v.kind == 1) {
                        changes |= table.changes(v.data)?;
                    }
                }
                return Ok(changes);
            }
            ("recycle", "()V", []) => {
                self.allocated -= values
                    .iter()
                    .map(|a| {
                        40 + a
                            .as_ref()
                            .and_then(|a| a.text.as_ref())
                            .map_or(0, String::len)
                    })
                    .sum::<usize>();
                self.typed_arrays.remove(&id);
                return Ok(0);
            }
            ("getIndexCount", "()I", []) => return Ok(values.iter().flatten().count() as u32),
            ("getIndex", "(I)I", [i]) => {
                return values
                    .iter()
                    .enumerate()
                    .filter(|(_, a)| a.is_some())
                    .nth(*i as usize)
                    .map(|(n, _)| n as u32)
                    .context("樣式索引越界");
            }
            _ => (),
        }
        let slot = *params.first().context("缺少屬性索引")? as usize;
        let Some(value) = values.get(slot).cloned() else {
            return self.exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "樣式索引越界");
        };
        let resource = value.as_ref().filter(|v| v.kind == 1).map_or(0, |v| v.data);
        match (op, sig, params) {
            ("hasValue", "(I)Z", [_]) => return Ok(value.is_some().into()),
            ("getTextArray", "(I)[Ljava/lang/CharSequence;", [_]) => {
                return if resource == 0 {
                    Ok(0)
                } else {
                    self.string_array(resource)
                };
            }
            ("getResourceId", "(II)I", [_, default]) => {
                return Ok(if resource != 0 { resource } else { *default });
            }
            ("getDrawable", "(I)Landroid/graphics/drawable/Drawable;", [_]) if resource != 0 => {
                return self.image_drawable(resource);
            }
            _ => (),
        }
        let value = value.map(|v| self.resolve_attr(v)).transpose()?;
        match (op, sig, params) {
            (
                "getDimensionPixelSize" | "getDimensionPixelOffset" | "getLayoutDimension",
                "(II)I",
                [_, d],
            )
            | ("getDimension", "(IF)F", [_, d]) => match value {
                None => Ok(*d),
                Some(a) => Self::dimension(&a, op),
            },
            ("getFraction", "(IIIF)F", [_, base, parent, default]) => match value {
                Some(v) if v.kind == 6 => Ok(Self::fraction_value(
                    v.data,
                    *base as i32 as f32,
                    *parent as i32 as f32,
                )),
                Some(_) => self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "屬性不是比例值",
                ),
                None => Ok(*default),
            },
            ("getFloat", "(IF)F", [_, d]) => match value {
                None => Ok(*d),
                Some(v) if v.kind == 4 => Ok(v.data),
                Some(v) if (16..=31).contains(&v.kind) => Ok((v.data as i32 as f32).to_bits()),
                Some(v) => Ok(v.text.context("屬性不是浮點數")?.parse::<f32>()?.to_bits()),
            },
            ("getFont", "(I)Landroid/graphics/Typeface;", [_]) => {
                let Some(attr) = value else { return Ok(0) };
                let Some(file) = attr.text else {
                    return self.exception(
                        "Landroid/content/res/Resources$NotFoundException;",
                        "樣式項目不是字型",
                    );
                };
                self.resource_font(&file)
            }
            ("getColorStateList", "(I)Landroid/content/res/ColorStateList;", [_]) => {
                let Some(v) = value else { return Ok(0) };
                self.load_color_list(v, 0, 0)
            }
            ("getBoolean", "(IZ)Z", [_, d])
            | ("getColor" | "getInt" | "getInteger", "(II)I", [_, d]) => {
                let Some(v) = value else { return Ok(*d) };
                if op == "getColor" && v.kind == 3 {
                    let list = self.load_color_list(v, 0, 0)?;
                    return self.obj(list)?.background.context("缺少預設顏色");
                }
                ensure!((16..=31).contains(&v.kind), "屬性不是整數");
                Ok(if op == "getBoolean" {
                    (v.data != 0).into()
                } else {
                    v.data
                })
            }
            ("getString", "(I)Ljava/lang/String;", [_])
            | ("getText", "(I)Ljava/lang/CharSequence;", [_]) => match value {
                Some(v) => self.string(&v.text.context("屬性不是文字")?),
                None => Ok(0),
            },
            ("getType", "(I)I", [_]) => Ok(value.map_or(0, |v| v.kind as u32)),
            ("peekValue", "(I)Landroid/util/TypedValue;", [_]) => {
                let Some(v) = value else { return Ok(0) };
                let out = self.named("Landroid/util/TypedValue;", "")?;
                self.write_typed_value(out, resource, v)?;
                Ok(out)
            }
            ("getValue", "(ILandroid/util/TypedValue;)Z", [_, out]) => {
                if let Some(v) = value {
                    self.write_typed_value(*out, resource, v)?;
                    Ok(1)
                } else {
                    Ok(0)
                }
            }
            ("getDrawable", "(I)Landroid/graphics/drawable/Drawable;", [_]) => {
                let Some(v) = value else { return Ok(0) };
                ensure!((28..=31).contains(&v.kind), "無效的圖像屬性");
                let id = self.named("Landroid/graphics/drawable/ColorDrawable;", "")?;
                self.view_mut(id)?.background = Some(v.data);
                Ok(id)
            }
            _ => bail!("此樣式讀取操作未實作"),
        }
    }
    pub(super) fn resource_entry(&mut self, id: u32, resolve: bool) -> Result<xml::Attr> {
        if resolve || id >> 24 == 1 {
            return self.resource(id);
        }
        self.table()?.scalar(id)
    }
    pub(super) fn write_typed_value(
        &mut self,
        out: u32,
        resource: u32,
        value: xml::Attr,
    ) -> Result<()> {
        let text = if let Some(s) = value.text {
            self.string(&s)?
        } else {
            0
        };
        let ty = "Landroid/util/TypedValue;";
        let changes = if let Some(t) = self.table.as_ref().filter(|_| resource != 0) {
            t.changes(resource)?
        } else {
            0
        };
        let object = self.obj_mut(out)?;
        ensure!(object.ty == ty, "目標需為 TypedValue");
        for (n, s, v) in [
            ("type", "I", u32::from(value.kind)),
            ("data", "I", value.data),
            ("resourceId", "I", resource),
            ("changingConfigurations", "I", changes),
            ("string", "Ljava/lang/CharSequence;", text),
        ] {
            object.fields.insert(Member::new(ty, n, s), v.into());
        }
        Ok(())
    }
    pub fn resolve_attr(&mut self, mut attr: xml::Attr) -> Result<xml::Attr> {
        for _ in 0..16 {
            if attr.kind == 1 && attr.data == 0 {
                attr.kind = 0;
                attr.text = None;
            }
            if attr.kind != 1 {
                return Ok(attr);
            }
            if attr.data >> 24 == 1 {
                return framework(attr.data)
                    .with_context(|| format!("缺少系統資源 {:#x}", attr.data));
            }
            let prev = attr.data;
            attr = self.table()?.scalar(prev)?;
            if attr.kind == 1 && attr.data == prev {
                return Ok(attr);
            }
        }
        bail!("循環資源參照")
    }
    pub fn resource(&mut self, id: u32) -> Result<xml::Attr> {
        self.resolve_attr(xml::Attr {
            kind: 1,
            data: id,
            text: None,
        })
    }
    pub(super) fn quantity_text(&mut self, id: u32, quantity: i32) -> Result<String> {
        // 使用單一複數類別的語言只選 OTHER。ResTable_map 的複數鍵與 XML 順序無關。
        const OTHER: u32 = 0x01000004;
        const ONE: u32 = 0x01000006;
        let lookup = (|| -> Result<String> {
            let group = self.resource(id)?;
            ensure!(group.kind == 1, "預期複合資源");
            let invariant = matches!(
                self.locale.language.as_str(),
                "zh" | "ja" | "ko" | "th" | "vi" | "id" | "ms"
            );
            let table = self.table()?;
            let one = if !invariant && quantity.unsigned_abs() == 1 {
                table.style(group.data, ONE)?
            } else {
                None
            };
            let value = match one {
                Some(item) => item,
                None => table
                    .style(group.data, OTHER)?
                    .context("沒有預設數量文字")?,
            };
            self.resolve_attr(value)?.text.context("不是數量文字")
        })();
        match lookup {
            Ok(s) => Ok(s),
            Err(_) => self.exception(
                "Landroid/content/res/Resources$NotFoundException;",
                "缺少對應的數量文字",
            ),
        }
    }
    pub fn res_text(&mut self, id: u32) -> Result<String> {
        self.resource(id)?.text.context("資源不是字串")
    }
    pub(super) fn obtain_array(&mut self, source: u32, mut id: u32) -> Result<u32> {
        for _ in 0..32 {
            let table = self.table()?;
            let Some(&(at, end, _)) = table.entries.get(&id) else {
                return self.exception(
                    "Landroid/content/res/Resources$NotFoundException;",
                    "沒有陣列資源",
                );
            };
            if u16at(&table.bytes[at..end], 2)? & 1 == 0 {
                let alias = table.scalar(id)?;
                if alias.kind != 1 {
                    return self.exception(
                        "Landroid/content/res/Resources$NotFoundException;",
                        "資源並非陣列",
                    );
                }
                id = alias.data;
                continue;
            }
            let values = table.value(id)?;
            let mut entries = Vec::with_capacity(values.len());
            for v in values {
                let value = (v.kind != 0 && (v.kind != 1 || v.data != 0)).then_some(v);
                self.charge(
                    40 + value
                        .as_ref()
                        .and_then(|v| v.text.as_ref())
                        .map_or(0, String::len),
                )?;
                entries.push(value);
            }
            let array = self.named("Landroid/content/res/TypedArray;", "")?;
            self.obj_mut(array)?.listener = source;
            self.typed_arrays.insert(array, entries);
            return Ok(array);
        }
        bail!("陣列參照過深")
    }
    pub fn string_array(&mut self, id: u32) -> Result<u32> {
        let values = self.table()?.value(id)?;
        let result = self.array("[Ljava/lang/String;", values.len())?;
        for (i, v) in values.into_iter().enumerate() {
            let text = self.resolve_attr(v)?.text.context("陣列不是字串")?;
            let item = self.string(&text)?;
            self.obj_mut(result)?.items[i] = item;
        }
        Ok(result)
    }
    pub fn file(&mut self, name: &str) -> Result<Vec<u8>> {
        Self::resource_file(&mut self.package, name)
    }
    fn resource_file(pkg: &mut package::Package, name: &str) -> Result<Vec<u8>> {
        ensure!(name.starts_with("res/"), "非資源路徑");
        let archive = std::iter::once(&mut pkg.archive)
            .chain(pkg.splits.iter_mut().map(|(_, a)| a))
            .find(|a| a.index_for_name(name).is_some())
            .context("APK 缺少資源檔")?;
        package::read(archive, name, 4 * 1024 * 1024)
    }
    pub fn inflate(&mut self, id: u32, level: usize) -> Result<u32> {
        let inflater = self.layout_inflater(self.activity)?;
        self.inflate_with(inflater, id, level, 0)
    }
    pub(super) fn inflate_with(
        &mut self,
        inflater: u32,
        id: u32,
        level: usize,
        parent: u32,
    ) -> Result<u32> {
        self.inflate_layout(inflater, id, level, parent, false, false)
    }

    pub(super) fn inflate_layout(
        &mut self,
        inflater: u32,
        id: u32,
        level: usize,
        parent: u32,
        override_root: bool,
        allow_merge: bool,
    ) -> Result<u32> {
        ensure!(level < 12, "版面巢狀過深");
        let path = self.res_text(id)?;
        let bytes = std::rc::Rc::new(self.file(&path)?);
        let mut tags = Vec::new();
        xml::walk_layout(&bytes, |tag| {
            if tags.len() >= 512 || tag.depth > 32 {
                return None;
            }
            tags.push(tag);
            Some(())
        })
        .context("版面 XML 無效")?;
        let mut stack = vec![];
        let merged = tags.first().is_some_and(|tag| tag.name == "merge");
        if merged {
            if parent == 0 || !allow_merge {
                return self.exception(
                    "Landroid/view/InflateException;",
                    "merge 需要立即掛接的父容器",
                );
            }
            // 父容器只作為深度起點，原有的樹不應再次收到 onFinishInflate。
            stack.push(parent);
        }
        for mut tag in tags.into_iter().skip(usize::from(merged)) {
            ensure!(
                tag.name != "merge" && (!merged || tag.depth > 1),
                "merge 必須位於最外層"
            );
            while stack.len() >= tag.depth {
                self.finish_inflated_child(&mut stack)?;
            }
            if tag.name == "requestFocus" {
                self.focus = *stack.last().context("缺少焦點控制項")?;
                continue;
            }
            let container = stack.last().copied().unwrap_or(parent);
            let mut attributes = 0;
            let include = tag.name == "include";
            let override_params = include
                && tag.attrs.contains_key("layout_width")
                && tag.attrs.contains_key("layout_height");
            let view = if include {
                ensure!(!stack.is_empty(), "include 必須位於父容器內");
                let child = self.inflate_layout(
                    inflater,
                    tag.data("layout").context("缺少 include 版面")?,
                    level + 1,
                    container,
                    override_params,
                    true,
                )?;
                if child == container {
                    continue;
                }
                // 每個 include 對同一份 XML 產生獨立實例，保留未覆寫的原始屬性。
                if let Some(id) = tag.data("id") {
                    self.obj_mut(child)?.id = id;
                }
                if let Some(vis) = tag.data("visibility") {
                    let v = self.view_mut(child)?;
                    v.hidden = matches!(vis, 1 | 2 | 4 | 8);
                    v.invisible = matches!(vis, 1 | 4);
                }
                child
            } else {
                let ty = match tag.name.as_str() {
                    "view" => descriptor(tag.text("class").context("缺少 View 類別")?),
                    name if name.contains('.') => descriptor(name),
                    // 依 SDK 型別表選取實際的框架類別，否則保留既有控制項處理。
                    name => ["widget", "webkit", "app", "view"]
                        .iter()
                        .map(|ns| format!("Landroid/{ns}/{name};"))
                        .find(|ty| {
                            types::class_flags(ty).is_some()
                                && self
                                    .subtype(ty.clone(), "Landroid/view/View;")
                                    .unwrap_or(false)
                        })
                        .unwrap_or_else(|| format!("Landroid/widget/{name};")),
                };
                let attrs = if !Self::platform(&ty) || self.obj(inflater)?.click.is_some() {
                    self.xml_attributes(&tag, &bytes)?
                } else {
                    0
                };
                attributes = attrs;
                let provided = self.factory_view(
                    inflater,
                    stack.last().copied().unwrap_or(parent),
                    tag.text("class").unwrap_or(&tag.name),
                    attrs,
                )?;
                // Factory 與自訂建構子仍取得原始 AttributeSet。由框架套用的屬性則
                // 先沿 LayoutInflater 的 Context 查詢主題，再解開資源參照。
                if tag.attrs.values().any(|a| a.kind == 2) {
                    let context = self.obj(inflater)?.listener;
                    let styles =
                        self.theme_styles(if context != 0 { context } else { self.activity })?;
                    for attr in tag.attrs.values_mut().filter(|a| a.kind == 2) {
                        if let Some(value) = self.themed(&styles, attr.data)? {
                            *attr = value;
                        }
                    }
                }
                let custom = provided == 0 && !Self::platform(&ty);
                let text = tag
                    .attrs
                    .get("text")
                    .map(|a| self.resolve_attr(a.clone()))
                    .transpose()?
                    .and_then(|v| v.text)
                    .unwrap_or_default();
                let description = if let Some(value) = tag.attrs.get("contentDescription") {
                    let text = self.resolve_attr(value.clone())?.text.unwrap_or_default();
                    self.string(&text)?
                } else {
                    0
                };
                let title = if let Some(a) = tag.attrs.get("accessibilityPaneTitle") {
                    let text = self.resolve_attr(a.clone())?.text;
                    Some(text.map(|s| self.string(&s)).transpose()?.unwrap_or(0))
                } else {
                    None
                };
                if custom {
                    self.initialize(&ty)?;
                }
                let view = if provided == 0 {
                    self.named(&ty, &text)?
                } else {
                    if tag.attrs.contains_key("text") {
                        self.charge(text.len())?;
                        self.obj_mut(provided)?.text = text;
                    }
                    provided
                };
                if custom {
                    ensure!(
                        self.is_type(view, "Landroid/view/View;")?,
                        "自訂 XML 類別未繼承 View {ty}"
                    );
                }
                let mut color = |key: &str| -> Option<u32> {
                    let attr = self.resolve_attr(tag.attrs.get(key)?.clone()).ok()?;
                    (28..=31).contains(&attr.kind).then_some(attr.data)
                };
                let background = color("background");
                let foreground = color("textColor");
                let hint_color = color("textColorHint");
                let hint = tag
                    .attrs
                    .get("hint")
                    .map(|a| self.resolve_attr(a.clone()))
                    .transpose()?
                    .and_then(|a| a.text);
                if let Some(s) = &hint {
                    self.charge(s.len())?;
                }
                let input = tag
                    .attrs
                    .get("inputType")
                    .map(|a| self.resolve_attr(a.clone()))
                    .transpose()?;
                let transition = if tag.data("animateLayoutChanges").is_some_and(|v| v != 0) {
                    let id = self.named("Landroid/animation/LayoutTransition;", "")?;
                    self.transition_init(id)?;
                    id
                } else {
                    0
                };
                let activity = self.activity;
                if let Some(id) = tag.data("id") {
                    self.obj_mut(view)?.id = id;
                }
                if let Some(attr) = tag.attrs.get("imeOptions") {
                    let ime = self.resolve_attr(attr.clone())?.data;
                    self.view_mut(view)?.ime = ime;
                }
                if let Some(kind) = input {
                    self.obj_mut(view)?.fields.insert(
                        Member::new("Landroid/view/View;", "InputType", "I"),
                        kind.data.into(),
                    );
                }
                let mut padding_dim = |name: &str| -> Option<u32> {
                    let a = self.resolve_attr(tag.attrs.get(name)?.clone()).ok()?;
                    Self::dimension(&a, "getDimensionPixelSize").ok()
                };
                let all = padding_dim("padding");
                let horizontal = padding_dim("paddingHorizontal").or(all);
                let vertical = padding_dim("paddingVertical").or(all);
                let edges = [
                    padding_dim("paddingLeft").or(horizontal),
                    padding_dim("paddingTop").or(vertical),
                    padding_dim("paddingRight").or(horizontal),
                    padding_dim("paddingBottom").or(vertical),
                ];
                let relative = [padding_dim("paddingStart"), padding_dim("paddingEnd")];
                // TextView 的 width 和 height 同時指定內容尺寸上下限，
                // 不同於父容器使用的 layout_width 和 layout_height。
                let exact = [padding_dim("width"), padding_dim("height")];
                let limits = [
                    ("MinWidth", exact[0].or_else(|| padding_dim("minWidth"))),
                    ("MaxWidth", exact[0].or_else(|| padding_dim("maxWidth"))),
                    ("MinHeight", exact[1].or_else(|| padding_dim("minHeight"))),
                    ("MaxHeight", exact[1].or_else(|| padding_dim("maxHeight"))),
                ];
                if limits.iter().any(|(_, n)| n.is_some())
                    && self.is_type(view, "Landroid/widget/TextView;")?
                {
                    for (name, value) in limits {
                        if let Some(px) = value {
                            self.obj_mut(view)?
                                .fields
                                .insert(Member::new("Landroid/view/View;", name, "I"), px.into());
                        }
                    }
                }
                let is_editor = self.is_type(view, "Landroid/widget/EditText;")?;
                let v = self.view_mut(view)?;
                if is_editor {
                    v.custom_editor = true;
                    if provided == 0 {
                        v.focusable = 1;
                        v.focusable_in_touch = true;
                    }
                }
                if let Some(focusable) = tag.data("focusable") {
                    v.focusable = if focusable == 16 {
                        16
                    } else {
                        u32::from(focusable != 0)
                    };
                    if v.focusable == 0 {
                        v.focusable_in_touch = false
                    }
                }
                if let Some(touch) = tag.data("focusableInTouchMode") {
                    v.focusable_in_touch = touch != 0;
                    if touch != 0 {
                        v.focusable = 1
                    }
                }
                for (idx, dim) in edges.iter().enumerate() {
                    if let Some(value) = dim {
                        v.padding[idx] = *value;
                    }
                }
                if relative != [None; 2] {
                    v.relative_padding = relative;
                }
                if let Some(layout) = tag.data("layoutDirection") {
                    v.layout_direction = Some(layout & 3);
                }
                if ty == view_stub::TY {
                    v.hidden = true;
                    v.stub.layout = tag.data("layout").unwrap_or(v.stub.layout);
                    v.stub.inflated_id = tag.data("inflatedId").or(v.stub.inflated_id);
                    v.stub.inflater = inflater;
                }
                if transition != 0 {
                    v.transition = transition;
                }
                if description != 0 {
                    v.description = description;
                }
                if let Some(title) = title {
                    v.pane_title = title;
                }
                if let Some(n) = tag.data("accessibilityLiveRegion") {
                    v.live_region = n & 3;
                }
                for (name, mask) in [("clipChildren", 1), ("clipToPadding", 2)] {
                    if let Some(value) = tag.data(name) {
                        if value == 0 {
                            v.no_clip |= mask;
                        } else {
                            v.no_clip &= !mask;
                        }
                    }
                }
                if let Some(n) = tag.data("accessibilityHeading") {
                    v.heading = n != 0;
                }
                if let Some(n) = tag.data("screenReaderFocusable") {
                    v.screen_reader_focusable = n != 0;
                }
                if let Some(n) = tag.data("importantForAccessibility") {
                    v.accessibility = n;
                }
                v.traversal_before = tag
                    .data("accessibilityTraversalBefore")
                    .or(v.traversal_before);
                v.traversal_after = tag
                    .data("accessibilityTraversalAfter")
                    .or(v.traversal_after);
                v.label_for = tag.data("labelFor").or(v.label_for);
                v.horizontal = (provided != 0 && v.horizontal)
                    || tag.name == "TableRow"
                    || ((tag.name == "LinearLayout" || custom)
                        && tag.data("orientation").unwrap_or(0) == 0);
                if tag.attrs.contains_key("background") {
                    v.background = background;
                    v.background_res = 0;
                }
                if background.is_none()
                    && let Some(a) = tag
                        .attrs
                        .get("background")
                        .filter(|a| a.kind == 1 && a.data >> 24 > 1)
                {
                    v.background_res = a.data;
                }
                if foreground.is_some() {
                    v.text_colors[0] = 0;
                }
                if hint_color.is_some() {
                    v.text_colors[1] = 0;
                }
                v.color = foreground.or(v.color);
                if let Some(hint) = hint {
                    v.hint = hint;
                }
                v.hint_color = hint_color.or(v.hint_color);
                if let Some(flags) = tag.data("scrollbars") {
                    v.scrollbars = [Some(flags & 0x100 != 0), Some(flags & 0x200 != 0)];
                }
                if let Some(mode) = tag.data("textAlignment") {
                    v.text_alignment = mode;
                }
                if let Some(mode) = tag.data("textDirection") {
                    v.text_direction = mode;
                }
                if let Some(pad) = tag.data("includeFontPadding") {
                    v.omit_font_padding = pad == 0;
                }
                if let Some(fade) = tag.data("fadeScrollbars") {
                    v.fixed_scrollbars = fade == 0;
                }
                if let Some(gravity) = tag.data("gravity") {
                    v.gravity = Some(api::view_gravity(gravity));
                }
                if let Some(vis) = tag.data("visibility") {
                    v.hidden = matches!(vis, 1 | 2 | 4 | 8);
                    v.invisible = matches!(vis, 1 | 4);
                }
                if let Some(method) = tag.text("onClick") {
                    v.click = Some((activity, method.to_owned()));
                }
                if let Some(a) = tag
                    .attrs
                    .get("src")
                    .filter(|a| a.kind == 1 && a.data >> 24 != 1)
                {
                    v.image_object = 0;
                    v.image = a.data
                }
                if let Some(scale @ 0..=7) = tag.data("scaleType") {
                    v.image_scale = Some(scale as u8);
                }
                if let Some(raw) = tag.attrs.get("alpha") {
                    let a = self.resolve_attr(raw.clone())?;
                    let alpha = match a.kind {
                        4 => Some(a.data),
                        16 | 17 => Some((a.data as i32 as f32).to_bits()),
                        _ => None,
                    };
                    if let Some(bits) = alpha {
                        self.view_property(
                            &Member::new("Landroid/view/View;", "setAlpha", "(F)V"),
                            &[view, bits],
                        )?;
                    }
                }
                if custom {
                    // XML 載入使用雙參數建構子，控制項建構時可以再載入子版面。
                    self.lifecycle(
                        view,
                        "<init>",
                        "(Landroid/content/Context;Landroid/util/AttributeSet;)V",
                        &[view, activity, attrs],
                    )?;
                }
                view
            };
            let need_params = container != 0
                && !(override_root && stack.is_empty())
                && (!include || override_params);
            // LayoutInflater 呼叫父容器的虛擬方法。保留 DEX 自訂的 LayoutParams 子型別和屬性。
            if need_params && self.obj(view)?.layout_params == 0 {
                let mut generate = Member::new(
                    &self.obj(container)?.ty,
                    "generateLayoutParams",
                    "(Landroid/util/AttributeSet;)Landroid/view/ViewGroup$LayoutParams;",
                );
                if self.resolve(&mut generate)? {
                    if attributes == 0 {
                        attributes = self.xml_attributes(&tag, &bytes)?
                    }
                    let params = self.call(generate, &[container, attributes])? as u32;
                    ensure!(
                        params != 0 && self.is_type(params, layout_params::BASE)?,
                        "父容器回傳的版面參數型別不符"
                    );
                    self.view_mut(view)?.layout_params = params;
                }
            }
            if need_params && self.obj(view)?.layout_params == 0 {
                let ty = if self.is_type(container, "Landroid/widget/LinearLayout;")? {
                    "Landroid/widget/LinearLayout$LayoutParams;"
                } else if self.is_type(container, "Landroid/widget/FrameLayout;")? {
                    "Landroid/widget/FrameLayout$LayoutParams;"
                } else if self.is_type(container, "Landroid/widget/RelativeLayout;")? {
                    layout_params::RELATIVE
                } else {
                    "Landroid/view/ViewGroup$MarginLayoutParams;"
                };
                let params = self.named(ty, "")?;
                let mut dim = |key: &str, default: u32| -> Result<u32> {
                    let Some(a) = tag.attrs.get(key) else {
                        return Ok(default);
                    };
                    let Some(v) = self.resolve_attr(a.clone()).ok() else {
                        return Ok(default);
                    };
                    Ok(Self::dimension(&v, "getLayoutDimension").unwrap_or(default))
                };
                let width = dim("layout_width", (-2i32) as u32)?;
                let height = dim("layout_height", (-2i32) as u32)?;
                let all = dim("layout_margin", 0)?;
                let left = dim("layout_marginLeft", all)?;
                let right = dim("layout_marginRight", all)?;
                let margins = [
                    dim("layout_marginStart", left)?,
                    dim("layout_marginTop", all)?,
                    dim("layout_marginEnd", right)?,
                    dim("layout_marginBottom", all)?,
                ];
                self.api(
                    &Member::new(ty, "<init>", "(II)V"),
                    &[params, width, height],
                )?;
                self.api(
                    &Member::new(ty, "setMargins", "(IIII)V"),
                    &[params, margins[0], margins[1], margins[2], margins[3]],
                )?;
                if ty == layout_params::RELATIVE {
                    let align = tag.data("layout_alignWithParentIfMissing").unwrap_or(0) != 0;
                    self.put_instance_field(
                        params,
                        &Member::new(ty, "alignWithParent", "Z"),
                        align.into(),
                    )?;
                    self.init_relative_rules(
                        params,
                        layout_params::RULE_NAMES.map(|name| tag.data(name).unwrap_or(0)),
                    )?;
                }
                if matches!(ty, layout_params::LINEAR | layout_params::FRAME)
                    && let Some(gravity) = tag.data("layout_gravity")
                {
                    self.obj_mut(params)?
                        .fields
                        .insert(Member::new(ty, "gravity", "I"), gravity.into());
                }
                if let Some(weight) = tag.data("layout_weight") {
                    self.obj_mut(params)?
                        .fields
                        .insert(Member::new(ty, "weight", "F"), weight.into());
                }
                self.view_mut(view)?.layout_params = params;
            }
            // 內層已完成 onFinishInflate，外層只需掛入父容器。
            if include {
                self.insert_inflated_child(container, view)?;
            } else {
                stack.push(view)
            }
        }
        let root = stack.first().copied().context("空白版面")?;
        while stack.len() > usize::from(merged) {
            self.finish_inflated_child(&mut stack)?;
        }
        Ok(root)
    }
    fn insert_inflated_child(&mut self, parent: u32, child: u32) -> Result<()> {
        // XML 與程式建立的子檢視都需經過容器覆寫的 addView。
        // 覆寫可能延後或改變掛入方式，交給它決定何時呼叫父類別。
        let ty = &self.obj(parent)?.ty;
        if !Self::platform(ty) {
            let params = self.obj(child)?.layout_params;
            let mut method = Member::new(
                ty,
                "addView",
                "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V",
            );
            if self.resolve(&mut method)? {
                self.call(method, &[parent, child, params])?;
                return Ok(());
            }
            // ViewGroup 的雙參數版本還會呼叫可覆寫的帶索引版本。
            method = Member::new(
                &self.obj(parent)?.ty,
                "addView",
                "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)V",
            );
            if self.resolve(&mut method)? {
                self.call(method, &[parent, child, u32::MAX, params])?;
                return Ok(());
            }
        }
        self.charge(4)?;
        self.view_mut(parent)?.children.push(child);
        self.hierarchy_changed(parent, child, true)
    }
    fn finish_inflated_child(&mut self, stack: &mut Vec<u32>) -> Result<()> {
        let child = stack.pop().context("版面巢狀錯誤")?;
        if !Self::platform(&self.obj(child)?.ty) {
            self.lifecycle(child, "onFinishInflate", "()V", &[child])?;
        }
        if let Some(&parent) = stack.last() {
            self.insert_inflated_child(parent, child)?;
        }
        Ok(())
    }
    pub fn find_view(&self, root: u32, id: u32) -> Result<u32> {
        if root == 0 || id == u32::MAX {
            return Ok(0);
        }
        let mut queue = vec![root];
        let mut count = 0;
        while let Some(node) = queue.pop() {
            count += 1;
            ensure!(count <= 2048, "版面過大或循環");
            let v = self.obj(node)?;
            if v.id == id {
                return Ok(node);
            }
            queue.extend(v.children.iter().rev().copied())
        }
        Ok(if id == 0x01020002 && root != self.decor {
            root
        } else {
            0
        })
    }
}
