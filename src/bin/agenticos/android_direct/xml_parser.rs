//! APK 中的二進位 XML 使用清單與版面共用的游標，不展開整棵 XML 樹。
use super::*;
pub(super) const TYPE: &str = "Landroid/content/res/XmlResourceParser;";
const PARSE_ERROR: &str = "Lorg/xmlpull/v1/XmlPullParserException;";

pub(super) struct Parser {
    bytes: std::rc::Rc<Vec<u8>>,
    cursor: xml::Cursor,
    started: bool,
}

impl Parser {
    fn charge(&self) -> usize {
        // 包含深度上限 128 層的元素堆疊，close 或 END_DOCUMENT 時歸還。
        self.bytes.len() + std::mem::size_of::<Self>() + 128 * std::mem::size_of::<(usize, usize)>()
    }
    fn find(&self, ns: &str, name: &str) -> Option<xml::Attribute<'_>> {
        (0..self.cursor.count)
            .filter_map(|i| self.cursor.attribute(&self.bytes, i))
            .find(|a| a.name().as_deref() == Some(name) && a.namespace().as_deref() == Some(ns))
    }
    pub(super) fn style(&self) -> u32 {
        self.find("", "style")
            .filter(|a| matches!(a.kind, 1 | 2))
            .map_or(0, |a| a.data)
    }
    pub(super) fn value(&self, key: u32) -> Result<Option<xml::Attr>> {
        if key == 0 {
            return Ok(None);
        }
        for i in 0..self.cursor.count {
            let a = self
                .cursor
                .attribute(&self.bytes, i)
                .context("XML 屬性無效")?;
            if a.id == key {
                return Ok(Some(a.value(true).context("XML 值無效")?));
            }
        }
        Ok(None)
    }
    fn advance(&mut self) -> Option<u32> {
        if !self.started {
            self.started = true;
            return Some(xml::DOCUMENT);
        }
        self.cursor.advance(&self.bytes)
    }
}

fn string_value(a: &xml::Attribute<'_>) -> Result<String> {
    if let Some(text) = a.raw() {
        return Ok(text);
    }
    let data = a.data;
    Ok(match a.kind {
        1 => format!("@{}", data as i32),
        2 => format!("?{}", data as i32),
        3 => a.value(true).and_then(|v| v.text).context("XML 文字無效")?,
        4 => format!("{:?}", f32::from_bits(data)),
        5 | 6 => {
            let radix = [1.0, 128.0, 32768.0, 8388608.0][(data >> 4 & 3) as usize];
            let value = ((data as i32) >> 8) as f32 / radix;
            let unit = (data & 15) as usize;
            if a.kind == 5 {
                let suffix = ["px", "dip", "sp", "pt", "in", "mm"]
                    .get(unit)
                    .context("未知尺寸單位")?;
                format!("{value:?}{suffix}")
            } else {
                let suffix = ["%", "%p"].get(unit).context("未知比例單位")?;
                format!("{:?}{suffix}", value * 100.0)
            }
        }
        17 => format!("0x{data:x}"),
        18 => (data != 0).to_string(),
        28..=31 => format!("#{data:x}"),
        16..=27 => (data as i32).to_string(),
        _ => bail!("無法將 XML 屬性轉為文字"),
    })
}

impl App {
    pub(super) fn open_xml(&mut self, resource: u32) -> Result<u32> {
        let Ok(path) = self.res_text(resource) else {
            return self.exception(
                "Landroid/content/res/Resources$NotFoundException;",
                &format!("無對應的 XML 資源 {resource:#010x}"),
            );
        };
        if !path.starts_with("res/") {
            return self.exception(
                "Landroid/content/res/Resources$NotFoundException;",
                "資源不是 XML 檔案",
            );
        }
        let bytes = self.file(&path)?;
        self.open_binary_xml(bytes)
    }
    // 同一版面的屬性集共享二進位 XML，各自記錄起始標籤的偏移。
    pub(super) fn xml_attributes(
        &mut self,
        tag: &xml::Tag,
        bytes: &std::rc::Rc<Vec<u8>>,
    ) -> Result<u32> {
        let cursor = tag.attributes.clone().context("缺少版面屬性游標")?;
        self.charge(
            std::mem::size_of::<Parser>()
                + if std::rc::Rc::strong_count(bytes) == 1 {
                    bytes.len()
                } else {
                    0
                },
        )?;
        let id = self.named("Landroid/util/AttributeSet;", "")?;
        self.xml_parsers.insert(
            id,
            Parser {
                bytes: bytes.clone(),
                cursor,
                started: true,
            },
        );
        Ok(id)
    }
    pub(super) fn open_binary_xml(&mut self, bytes: Vec<u8>) -> Result<u32> {
        let Some(cursor) = xml::Cursor::new(&bytes) else {
            return self.exception(
                "Landroid/content/res/Resources$NotFoundException;",
                "資源不是二進位 XML",
            );
        };
        let parser = Parser {
            bytes: std::rc::Rc::new(bytes),
            cursor,
            started: false,
        };
        self.charge(parser.charge())?;
        let id = self.named(TYPE, "")?;
        self.xml_parsers.insert(id, parser);
        Ok(id)
    }
    fn close_xml(&mut self, id: u32) {
        if let Some(p) = self.xml_parsers.remove(&id) {
            self.allocated -= p.charge();
        }
    }
    fn xml_next(&mut self, id: u32) -> Result<u32> {
        let Some(p) = self.xml_parsers.get_mut(&id) else {
            return Ok(xml::DONE);
        };
        match p.advance() {
            Some(xml::DONE) => {
                self.close_xml(id);
                Ok(xml::DONE)
            }
            Some(event) => Ok(event),
            None => {
                self.close_xml(id);
                self.exception(PARSE_ERROR, "二進位 XML 結構無效")
            }
        }
    }
    pub(super) fn parser_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 XML 解析器")?;
        let op = m.name.as_str();
        let sig = m.sig.as_str();
        let parser = self.xml_parsers.get(&id);
        if self.obj(id)?.ty == "Landroid/util/AttributeSet;" {
            ensure!(
                op.starts_with("getAttribute")
                    || matches!(
                        op,
                        "getClassAttribute"
                            | "getIdAttribute"
                            | "getIdAttributeResourceValue"
                            | "getStyleAttribute"
                            | "getPositionDescription"
                    ),
                "版面屬性集不可移動 XML 游標"
            );
        }
        match (op, sig, params) {
            ("close", "()V", []) => {
                self.close_xml(id);
                return Ok(0);
            }
            ("next" | "nextToken", "()I", []) => return self.xml_next(id),
            ("getEventType", "()I", []) => return Ok(parser.map_or(xml::DONE, |p| p.cursor.event)),
            ("getDepth", "()I", []) => return Ok(parser.map_or(0, |p| p.cursor.depth as u32)),
            ("getAttributeCount", "()I", []) => {
                return Ok(parser
                    .filter(|p| p.cursor.event == xml::START)
                    .map_or(u32::MAX, |p| p.cursor.count as u32));
            }
            ("getName" | "getText" | "getNamespace", "()Ljava/lang/String;", []) => {
                let text = parser.and_then(|p| match op {
                    "getText" => p.cursor.text(&p.bytes),
                    "getNamespace" => p.cursor.namespace(&p.bytes),
                    _ => p.cursor.name(&p.bytes),
                });
                return text.map_or(Ok(0), |s| self.string(&s));
            }
            ("nextTag", "()I", []) => {
                let mut ev = self.xml_next(id)?;
                if ev == xml::TEXT
                    && self
                        .xml_parsers
                        .get(&id)
                        .and_then(|p| p.cursor.text(&p.bytes))
                        .is_some_and(|t| t.trim().is_empty())
                {
                    ev = self.xml_next(id)?;
                }
                if !matches!(ev, xml::START | xml::END) {
                    return self.exception(PARSE_ERROR, "預期 XML 標籤");
                }
                return Ok(ev);
            }
            ("nextText", "()Ljava/lang/String;", []) => {
                if !parser.is_some_and(|p| p.cursor.event == xml::START) {
                    return self.exception(PARSE_ERROR, "讀取文字需要起始標籤");
                }
                let mut ev = self.xml_next(id)?;
                let mut text = String::new();
                if ev == xml::TEXT {
                    text = self
                        .xml_parsers
                        .get(&id)
                        .and_then(|p| p.cursor.text(&p.bytes))
                        .context("XML 文字無效")?;
                    ev = self.xml_next(id)?;
                }
                if ev != xml::END {
                    return self.exception(PARSE_ERROR, "讀取文字時遇到子標籤");
                }
                return self.string(&text);
            }
            _ => (),
        }
        let Some(p) = parser else {
            return self.exception("Ljava/lang/IllegalStateException;", "解析器已關閉");
        };
        let c = &p.cursor;
        let bytes = &p.bytes;
        match (op, sig, params) {
            ("getLineNumber", "()I", []) => return Ok(c.line),
            ("getColumnNumber", "()I", []) => return Ok(u32::MAX),
            ("getPositionDescription", "()Ljava/lang/String;", []) => {
                return self.string(&format!("Binary XML file line #{}", c.line));
            }
            ("getStyleAttribute", "()I", []) => return Ok(p.style()),
            ("isEmptyElementTag", "()Z", []) => return Ok(0),
            ("isWhitespace", "()Z", []) => {
                return Ok(c.text(bytes).is_some_and(|t| t.trim().is_empty()).into());
            }
            ("require", "(ILjava/lang/String;Ljava/lang/String;)V", [event, ns, name]) => {
                if *event != c.event
                    || *ns != 0 && c.namespace(bytes).as_ref() != Some(&self.obj(*ns)?.text)
                    || *name != 0 && c.name(bytes).as_ref() != Some(&self.obj(*name)?.text)
                {
                    return self.exception(PARSE_ERROR, "XML 標籤不符");
                }
                return Ok(0);
            }
            ("getIdAttributeResourceValue", "(I)I", [d]) => {
                return Ok(p
                    .find("http://schemas.android.com/apk/res/android", "id")
                    .filter(|a| a.kind == 1)
                    .map_or(*d, |a| a.data));
            }
            ("getClassAttribute" | "getIdAttribute", "()Ljava/lang/String;", []) => {
                let a = if op == "getClassAttribute" {
                    p.find("", "class")
                } else {
                    p.find("http://schemas.android.com/apk/res/android", "id")
                };
                let s = a.as_ref().map(string_value).transpose()?;
                return s.map_or(Ok(0), |v| self.string(&v));
            }
            _ => (),
        }
        ensure!(
            op.starts_with("getAttribute") || op == "isAttributeDefault",
            "尚未支援此 XML 操作"
        );
        let (attr, rest) = match params {
            [index, rest @ ..] if sig.starts_with("(I") => {
                let Some(a) = c.attribute(bytes, *index as usize) else {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "XML 屬性索引越界");
                };
                (Some(a), rest)
            }
            [namespace, name, rest @ ..]
                if sig.starts_with("(Ljava/lang/String;Ljava/lang/String;") =>
            {
                let ns = if *namespace == 0 {
                    ""
                } else {
                    &self.obj(*namespace)?.text
                };
                (p.find(ns, &self.obj(*name)?.text), rest)
            }
            _ => bail!("XML 屬性參數無效"),
        };
        match (op, rest) {
            (
                "getAttributeValue"
                | "getAttributeName"
                | "getAttributeNamespace"
                | "getAttributeType",
                [],
            ) => {
                let Some(a) = attr else { return Ok(0) };
                let value = match op {
                    "getAttributeValue" => string_value(&a)?,
                    "getAttributeName" => a.name().context("XML 屬性名稱無效")?,
                    "getAttributeType" => "CDATA".to_owned(),
                    _ => a.namespace().context("XML 屬性名稱空間無效")?,
                };
                self.string(&value)
            }
            ("isAttributeDefault", []) => Ok(0),
            ("getAttributeNameResource", []) => Ok(attr.map_or(0, |a| a.id)),
            (
                "getAttributeIntValue"
                | "getAttributeUnsignedIntValue"
                | "getAttributeBooleanValue"
                | "getAttributeResourceValue"
                | "getAttributeFloatValue",
                [fallback],
            ) => {
                let Some(a) = attr else { return Ok(*fallback) };
                Ok(match op {
                    "getAttributeResourceValue" if a.kind == 1 => a.data,
                    "getAttributeFloatValue" if a.kind == 4 => a.data,
                    "getAttributeBooleanValue" if (16..=31).contains(&a.kind) => {
                        (a.data != 0).into()
                    }
                    "getAttributeIntValue" | "getAttributeUnsignedIntValue"
                        if (16..=31).contains(&a.kind) =>
                    {
                        a.data
                    }
                    _ => *fallback,
                })
            }
            _ => bail!("尚未支援此 XML 屬性操作"),
        }
    }
}
