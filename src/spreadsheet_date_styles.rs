//! 為 ISO 日期與帶引號文字轉數值增補樣式。既有樣式索引與其他格式原樣保留。
use super::*;

#[derive(Default)]
pub(super) struct DateStyles {
    // (部件路徑、原始 XML、新樣式起始索引)
    source: Option<(String, String, usize)>,
    formats: BTreeMap<(usize, bool), usize>,
    quoted: HashSet<usize>,
    existing: HashMap<usize, usize>,
}

impl DateStyles {
    pub(super) fn new(archive: &mut Package, book: &Node, edits: &[Edit]) -> Result<Self> {
        let has_dates = edits.iter().any(|edit| iso(&edit.input));
        if !has_dates && !edits.iter().any(|e| super::super::paste::decimal_input(&e.input).is_some()) {
            return Ok(Self::default());
        }
        if has_dates && let Some(props) = book.child("workbookPr") {
            ensure!(
                !matches!(props.attr("date1904")?.as_deref(), Some("1" | "true")),
                "不支援寫入 1904 日期系統"
            );
        }
        let mut paths = relationships(archive, "xl/workbook.xml")?
            .into_values()
            .filter(|(kind, _)| kind == "styles");
        let Some((_, path)) = paths.next() else {
            return Ok(Self::default());
        };
        ensure!(paths.next().is_none(), "活頁簿含有多個樣式關聯");
        let xml = load_xml(archive, &path)?;
        let root = parse(&xml, MAIN)?;
        let mut dates = HashSet::new();
        if let Some(list) = root.child("numFmts") {
            for fmt in list.children.iter().filter(|n| n.named("numFmt")) {
                if fmt
                    .required("formatCode")?
                    .eq_ignore_ascii_case("yyyy-mm-dd")
                {
                    dates.insert(fmt.required("numFmtId")?);
                }
            }
        }
        let styles = root.child("cellXfs").context("缺少儲存格樣式")?;
        let mut quoted = HashSet::new();
        let mut signatures = Vec::new();
        let mut by_format = HashMap::new();
        for xf in styles.children.iter().filter(|n| n.named("xf")) {
            if matches!(xf.attr("quotePrefix")?.as_deref(), Some("1" | "true")) {
                quoted.insert(signatures.len());
            }
            let key = xf.wrap(
                &[("numFmtId", None), ("applyNumberFormat", None)],
                &xml[xf.inner..xf.close],
            )?;
            if xf.attr("numFmtId")?.is_some_and(|id| dates.contains(&id))
                && !matches!(
                    xf.attr("applyNumberFormat")?.as_deref(),
                    Some("0" | "false")
                )
            {
                by_format.entry(key.clone()).or_insert(signatures.len());
            }
            signatures.push(key);
        }
        let count = signatures.len();
        let existing = signatures
            .iter()
            .enumerate()
            .filter_map(|(i, key)| by_format.get(key).map(|&index| (i, index)))
            .collect();
        Ok(Self {
            existing,
            quoted,
            source: Some((path, xml, count)),
            formats: BTreeMap::new(),
        })
    }

    pub(super) fn cell(
        &mut self,
        original: Option<&Node>,
        result: &Node,
        edit: &Edit,
    ) -> Result<Option<String>> {
        let old = original
            .map(|c| c.attr("s"))
            .transpose()?
            .flatten()
            .unwrap_or_else(|| "0".into());
        if result.attr("s")?.as_deref().unwrap_or("0") == old {
            return Ok(None);
        }
        let base: usize = old.parse()?;
        let unquote = self.quoted.contains(&base)
            && super::super::paste::decimal_input(&edit.input).is_some();
        ensure!(
            (unquote || iso(&edit.input))
                && matches!(result.attr("t")?.as_deref(), None | Some("n"))
                && result.child("f").is_none()
                && result.child("v").is_some(),
            "此修改需要更新活頁簿樣式"
        );
        let (_, _, count) = self.source.as_ref().context("缺少活頁簿樣式")?;
        ensure!(base < *count, "來源樣式超出範圍");
        if !unquote && let Some(index) = self.existing.get(&base) {
            return Ok(Some(index.to_string()));
        }
        let next = count + self.formats.len();
        let index = *self.formats.entry((base, unquote)).or_insert(next);
        ensure!(index < 65536, "樣式數量過多");
        Ok(Some(index.to_string()))
    }

    pub(super) fn save(self, changed: &mut HashMap<String, String>) -> Result<()> {
        if self.formats.is_empty() {
            return Ok(());
        }
        let (path, xml, count) = self.source.context("缺少活頁簿樣式")?;
        let root = parse(&xml, MAIN)?;
        let xfs = root.child("cellXfs").context("缺少儲存格樣式")?;
        let styles: Vec<_> = xfs.children.iter().filter(|n| n.named("xf")).collect();
        let mut id = None;
        let mut used = HashSet::new();
        if let Some(list) = root.child("numFmts") {
            for item in list.children.iter().filter(|n| n.named("numFmt")) {
                let number = item.required("numFmtId")?.parse::<u32>()?;
                used.insert(number);
                if item
                    .required("formatCode")?
                    .eq_ignore_ascii_case("yyyy-mm-dd")
                {
                    id = Some(number);
                }
            }
        }
        for style in &styles {
            if let Some(value) = style.attr("numFmtId")? {
                used.insert(value.parse()?);
            }
        }
        let needs_date = self.formats.keys().any(|&(_, unquote)| !unquote);
        let new_id =
            id.unwrap_or_else(|| (164..65536).find(|v| !used.contains(v)).unwrap_or(65536));
        ensure!(!needs_date || new_id < 65536, "日期格式索引已用完");
        let mut body = xml[xfs.inner..xfs.close].to_owned();
        let mut ordered: Vec<_> = self.formats.into_iter().collect();
        ordered.sort_by_key(|&(_, index)| index);
        let total = count + ordered.len();
        for ((base, unquote), _) in ordered {
            let xf = styles[base];
            let date_id = new_id.to_string();
            let attrs = if unquote {
                &[("quotePrefix", None)][..]
            } else {
                &[
                    ("numFmtId", Some(date_id.as_str())),
                    ("applyNumberFormat", Some("1")),
                ][..]
            };
            body.push_str(&xf.wrap(attrs, &xml[xf.inner..xf.close])?);
            ensure!(body.len() <= XML_LIMIT, "儲存格樣式過大");
        }
        let mut output = xml.clone();
        output.replace_range(
            xfs.start..xfs.end,
            &xfs.wrap(&[("count", Some(&total.to_string()))], &body)?,
        );
        if needs_date && id.is_none() {
            let list = root.child("numFmts");
            let prefix = list.unwrap_or(&root).prefix();
            let fmt = format!(r#"<{prefix}numFmt numFmtId="{new_id}" formatCode="yyyy-mm-dd"/>"#);
            if let Some(list) = list {
                ensure!(list.end <= xfs.start, "格式部件順序錯誤");
                let n = list.children.iter().filter(|n| n.named("numFmt")).count() + 1;
                output.replace_range(
                    list.start..list.end,
                    &list.wrap(
                        &[("count", Some(&n.to_string()))],
                        &format!("{}{fmt}", &xml[list.inner..list.close]),
                    )?,
                );
            } else {
                output.insert_str(
                    root.inner,
                    &format!(r#"<{prefix}numFmts count="1">{fmt}</{prefix}numFmts>"#),
                );
            }
        }
        ensure!(output.len() <= XML_LIMIT, "樣式檔過大");
        changed.insert(path, output);
        Ok(())
    }
}

fn iso(input: &str) -> bool {
    input.len() == 10
        && chrono::NaiveDate::parse_from_str(input, "%Y-%m-%d")
            .is_ok_and(|d| d.to_string() == input)
}
