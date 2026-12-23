//! SAX 使用工作階段內的串流。只處理記憶體中的文件，不解析外部實體。
use super::*;
pub(super) const FACTORY: &str = "Ljavax/xml/parsers/SAXParserFactory;";
pub(super) const PARSER: &str = "Ljavax/xml/parsers/SAXParser;";
pub(super) const READER: &str = "Lorg/xml/sax/XMLReader;";
pub(super) const SOURCE: &str = "Lorg/xml/sax/InputSource;";
pub(super) const DEFAULT: &str = "Lorg/xml/sax/helpers/DefaultHandler;";
pub(super) const ATTR: &str = "Lorg/xml/sax/Attributes;";
const CONTENT: &str = "Lorg/xml/sax/ContentHandler;";
const NS: u64 = 1;
const PREFIX: u64 = 2;
impl App {
    pub(super) fn sax_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let op = m.name.as_str();
        if m.owner == FACTORY && op == "newInstance" && args.is_empty() {
            return self.named(FACTORY, "");
        }
        let (&id, tail) = args.split_first().context("缺少 XML 解析器")?;
        match (m.owner.as_str(), op, m.sig.as_str(), tail) {
            (FACTORY, "newSAXParser", "()Ljavax/xml/parsers/SAXParser;", []) => {
                let parser = self.named(PARSER, "")?;
                let reader = self.named(READER, "")?;
                let flags = self.obj(id)?.scalar;
                self.obj_mut(reader)?.scalar = flags;
                self.obj_mut(parser)?.scalar = flags;
                self.obj_mut(parser)?.listener = reader;
                return Ok(parser);
            }
            (PARSER, "getXMLReader", "()Lorg/xml/sax/XMLReader;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (FACTORY, "setNamespaceAware", "(Z)V", [enabled]) => {
                let v = self.obj_mut(id)?;
                v.scalar = (v.scalar & !NS) | u64::from(*enabled != 0);
            }
            (FACTORY | PARSER, "isNamespaceAware", "()Z", []) => {
                return Ok((self.obj(id)?.scalar & NS != 0).into());
            }
            (FACTORY | PARSER, "isValidating", "()Z", []) => return Ok(0),
            (FACTORY, "setValidating", "(Z)V", [0]) => (),
            (FACTORY | READER, "setFeature", "(Ljava/lang/String;Z)V", [key, _])
            | (FACTORY | READER, "getFeature", "(Ljava/lang/String;)Z", [key]) => {
                let flag = match self.obj(*key)?.text.as_str() {
                    "http://xml.org/sax/features/namespaces" => NS,
                    "http://xml.org/sax/features/namespace-prefixes" => PREFIX,
                    "http://xml.org/sax/features/validation"
                    | "http://xml.org/sax/features/external-general-entities"
                    | "http://xml.org/sax/features/external-parameter-entities" => 0,
                    _ => {
                        return self.exception(
                            "Lorg/xml/sax/SAXNotRecognizedException;",
                            "不認識的 XML 解析選項",
                        );
                    }
                };
                if op == "getFeature" {
                    return Ok((self.obj(id)?.scalar & flag != 0).into());
                }
                if tail[1] != 0 {
                    if flag == 0 {
                        return self.exception(
                            "Lorg/xml/sax/SAXNotSupportedException;",
                            "不支援驗證或載入外部實體",
                        );
                    }
                    self.obj_mut(id)?.scalar |= flag;
                } else {
                    self.obj_mut(id)?.scalar &= !flag;
                }
            }
            (READER, "setContentHandler", "(Lorg/xml/sax/ContentHandler;)V", [handler]) => {
                self.obj_mut(id)?.listener = *handler
            }
            (READER, "getContentHandler", "()Lorg/xml/sax/ContentHandler;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (SOURCE, "<init>", "()V", []) => (),
            (SOURCE, "<init>" | "setByteStream", "(Ljava/io/InputStream;)V", [stream]) => {
                self.obj_mut(id)?.listener = *stream
            }
            (SOURCE, "getByteStream", "()Ljava/io/InputStream;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (
                DEFAULT,
                "<init>"
                | "startDocument"
                | "endDocument"
                | "startElement"
                | "endElement"
                | "characters"
                | "startPrefixMapping"
                | "endPrefixMapping"
                | "processingInstruction"
                | "setDocumentLocator",
                _,
                _,
            ) => (),
            (ATTR, _, _, _) => return self.sax_attr(m, id, tail),
            (READER, "parse", "(Lorg/xml/sax/InputSource;)V", [source]) => {
                return self.sax_parse(
                    self.obj(*source)?.listener,
                    self.obj(id)?.listener,
                    self.obj(id)?.scalar,
                );
            }
            (
                PARSER,
                "parse",
                "(Ljava/io/InputStream;Lorg/xml/sax/helpers/DefaultHandler;)V",
                [stream, handler],
            ) => return self.sax_parse(*stream, *handler, self.obj(id)?.scalar),
            (
                "Landroid/util/Xml;",
                "parse",
                "(Ljava/io/InputStream;Landroid/util/Xml$Encoding;Lorg/xml/sax/ContentHandler;)V",
                [encoding, handler],
            ) => {
                if *encoding != 0
                    && !matches!(self.obj(*encoding)?.text.as_str(), "UTF_8" | "US_ASCII")
                {
                    return self
                        .exception("Ljava/io/UnsupportedEncodingException;", "僅支援 UTF-8 XML");
                }
                return self.sax_parse(id, *handler, NS);
            }
            _ => bail!("尚未支援此 SAX 操作"),
        }
        Ok(0)
    }
}
impl App {
    fn sax_attr(&mut self, m: &Member, id: u32, tail: &[u32]) -> Result<u32> {
        let attrs = &self.obj(id)?.items;
        let count = attrs.len() / 4;
        let name = m.name.as_str();
        if name == "getLength" {
            return Ok(count as u32);
        }
        let index = match tail {
            [i] if m.sig.starts_with("(I") => *i as usize,
            [key] => attrs
                .chunks_exact(4)
                .position(|a| self.equal(a[2], *key))
                .unwrap_or(usize::MAX),
            [uri, local] => attrs
                .chunks_exact(4)
                .position(|a| self.equal(a[0], *uri) && self.equal(a[1], *local))
                .unwrap_or(usize::MAX),
            _ => bail!("未知的 XML 屬性查詢"),
        };
        if name == "getIndex" {
            return Ok(index as u32);
        }
        if index >= count {
            return Ok(0);
        }
        Ok(match name {
            "getURI" => attrs[4 * index],
            "getLocalName" => attrs[4 * index + 1],
            "getQName" => attrs[4 * index + 2],
            "getValue" => attrs[4 * index + 3],
            "getType" => self.string("CDATA")?,
            _ => bail!("未知的 XML 屬性操作"),
        })
    }
    fn sax_event(&mut self, handler: u32, name: &str, sig: &str, params: &[u32]) -> Result<()> {
        if handler != 0 {
            let mut args = vec![handler];
            args.extend_from_slice(params);
            self.invoke(&Member::new(CONTENT, name, sig), &args, 0x72)?;
        }
        Ok(())
    }
    fn sax_parse(&mut self, stream: u32, handler: u32, flags: u64) -> Result<u32> {
        const ERROR: &str = "Lorg/xml/sax/SAXParseException;";
        if stream == 0 {
            return self.exception("Ljava/io/IOException;", "缺少 XML 位元組串流");
        }
        let mut data = Vec::new();
        let buffer = self.array("[B", 8192)?;
        let read = Member::new("Ljava/io/InputStream;", "read", "([BII)I");
        loop {
            self.tick()?;
            let n = self.invoke(&read, &[stream, buffer, 0, 8192], 0x6e)? as i32;
            if n == -1 {
                break;
            }
            if !(1..=8192).contains(&n) || data.len() + n as usize > 1024 * 1024 {
                return self.exception("Ljava/io/IOException;", "XML 串流長度不符或超限");
            }
            data.extend_from_slice(&self.obj(buffer)?.bytes[..n as usize]);
        }
        let Ok(xml) = std::str::from_utf8(&data) else {
            return self.exception(ERROR, "XML 需要 UTF-8 編碼");
        };
        let options = roxmltree::ParsingOptions {
            allow_dtd: false,
            nodes_limit: 16384,
            ..Default::default()
        };
        let Ok(doc) = roxmltree::Document::parse_with_options(xml, options) else {
            return self.exception(ERROR, "無效的 XML 或含有不支援的 DTD");
        };
        self.sax_event(handler, "startDocument", "()V", &[])?;
        for child in doc.root().children() {
            self.sax_node(child, xml, handler, flags, 0)?;
        }
        self.sax_event(handler, "endDocument", "()V", &[])?;
        Ok(0)
    }
    fn sax_node(
        &mut self,
        node: roxmltree::Node<'_, '_>,
        xml: &str,
        handler: u32,
        flags: u64,
        depth: usize,
    ) -> Result<()> {
        self.tick()?;
        if depth >= 96 {
            return self.exception("Lorg/xml/sax/SAXParseException;", "XML 巢狀過深");
        }
        if node.is_text() {
            let text = node.text().unwrap_or("");
            let len = text.encode_utf16().count();
            let array = self.array("[C", len)?;
            for (dest, ch) in self
                .obj_mut(array)?
                .items
                .iter_mut()
                .zip(text.encode_utf16())
            {
                *dest = u32::from(ch)
            }
            return self.sax_event(handler, "characters", "([CII)V", &[array, 0, len as u32]);
        }
        if let Some(pi) = node.pi() {
            let target = self.string(pi.target)?;
            let value = self.string(pi.value.unwrap_or(""))?;
            return self.sax_event(
                handler,
                "processingInstruction",
                "(Ljava/lang/String;Ljava/lang/String;)V",
                &[target, value],
            );
        }
        if !node.is_element() {
            return Ok(());
        }
        let aware = flags & NS != 0;
        let prefix = flags & PREFIX != 0 || !aware;
        let attrs = self.named(ATTR, "")?;
        let mut data = Vec::new();
        let mut declared = Vec::new();
        let empty = self.string("")?;
        let parent = node.parent_element();
        for ns in node.namespaces() {
            if parent.and_then(|p| p.lookup_namespace_uri(ns.name())) == Some(ns.uri()) {
                continue;
            }
            let name = self.string(ns.name().unwrap_or(""))?;
            let value = self.string(ns.uri())?;
            if aware {
                self.sax_event(
                    handler,
                    "startPrefixMapping",
                    "(Ljava/lang/String;Ljava/lang/String;)V",
                    &[name, value],
                )?;
                declared.push(name);
            }
            if prefix {
                let q = if let Some(p) = ns.name() {
                    self.string(&format!("xmlns:{p}"))?
                } else {
                    self.string("xmlns")?
                };
                data.extend([empty, empty, q, value]);
            }
        }
        for attr in node.attributes() {
            ensure!(data.len() < 4096, "XML 屬性過多");
            let uri = if aware {
                self.string(attr.namespace().unwrap_or(""))?
            } else {
                empty
            };
            let local = if aware {
                self.string(attr.name())?
            } else {
                empty
            };
            let q = self.string(&xml[attr.range_qname()])?;
            let value = self.string(attr.value())?;
            data.extend([uri, local, q, value]);
        }
        self.charge(data.len() * 4)?;
        self.obj_mut(attrs)?.items = data;
        let tag = node.tag_name();
        let uri = if aware {
            self.string(tag.namespace().unwrap_or(""))?
        } else {
            empty
        };
        let local = if aware {
            self.string(tag.name())?
        } else {
            empty
        };
        let raw = &xml[node.range().start + 1..];
        let end = raw
            .find(|c: char| c.is_ascii_whitespace() || c == '>' || c == '/')
            .context("元素名稱未結束")?;
        let q = self.string(&raw[..end])?;
        self.sax_event(
            handler,
            "startElement",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Lorg/xml/sax/Attributes;)V",
            &[uri, local, q, attrs],
        )?;
        for child in node.children() {
            self.sax_node(child, xml, handler, flags, depth + 1)?;
        }
        self.sax_event(
            handler,
            "endElement",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
            &[uri, local, q],
        )?;
        for name in declared.into_iter().rev() {
            self.sax_event(
                handler,
                "endPrefixMapping",
                "(Ljava/lang/String;)V",
                &[name],
            )?;
        }
        Ok(())
    }
}
