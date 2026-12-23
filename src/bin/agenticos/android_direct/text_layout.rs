//! 共用單行與多行的 UTF-16 行號、基線和畫布繪製。
use super::*;
pub(super) const SPANNED: &str = "Landroid/text/SpannedString;";
pub(super) const SPANNABLE: &str = "Landroid/text/SpannableString;";
pub(super) const EDITABLE: &str = "Landroid/text/SpannableStringBuilder;";
use unicode_bidi::{Level, ParagraphBidiInfo};
use unicode_linebreak::{BreakOpportunity, linebreaks};
use unicode_segmentation::UnicodeSegmentation;

fn overlaps(lo: u32, hi: u32, from: u32, to: u32) -> bool {
    lo <= to && hi >= from && (lo == hi || from == to || (lo != to && hi != from))
}

pub(super) const BUILDER: &str = "Landroid/text/StaticLayout$Builder;";
pub(super) const STATIC: &str = "Landroid/text/StaticLayout;";
const ALIGN: &str = "Landroid/text/Layout$Alignment;";
const DIRECTION: &str = "Landroid/text/TextDirectionHeuristic;";
const LIMIT: usize = 16384;
const LAYOUT: &str = "Landroid/text/BoringLayout;";
const SHORT: &str = "(Ljava/lang/CharSequence;Landroid/text/TextPaint;ILandroid/text/Layout$Alignment;FFLandroid/text/BoringLayout$Metrics;Z)V";
const LONG: &str = "(Ljava/lang/CharSequence;Landroid/text/TextPaint;ILandroid/text/Layout$Alignment;FFLandroid/text/BoringLayout$Metrics;ZLandroid/text/TextUtils$TruncateAt;I)V";

#[derive(Clone, Copy)]
pub(super) struct Options {
    text: u32,
    start: u32,
    end: u32,
    paint: u32,
    width: u32,
    align: u32,
    direction: u32,
    pad: bool,
    add: f32,
    mult: f32,
    max: u32,
    truncate: u32,
    ellipsized: u32,
    indent: [u32; 2],
}

#[derive(Clone, Copy, Default)]
pub(super) struct Line {
    text: u32,
    start: u32,
    end: u32,
    visible: u32,
    advance: f32,
    left: f32,
    top: i32,
    baseline: i32,
    bottom: i32,
    rtl: bool,
    tab: bool,
    ellipsis_start: u32,
    ellipsis_count: u32,
}
const REPLACE: &str = "Landroid/text/style/ReplacementSpan;";
#[derive(Clone, Copy)]
struct Inline {
    tag: u32,
    from: u32,
    to: u32,
    metrics: [i32; 4],
    width: f32,
}
#[derive(Clone, Copy)]
struct Fragment {
    text: u32,
    x: f32,
    inline: Option<Inline>,
    color: Option<u32>,
}
pub(super) struct Layout {
    // 只替有行內圖形或著色區段的行保留片段，一般文字仍整行送入畫布。
    fragments: HashMap<usize, Vec<Fragment>>,
    // 每行依 UTF-16 原文順序記錄字素在畫面上的左右位置。
    carets: Vec<Vec<Caret>>,
    add: f32,
    mult: f32,
    text: u32,
    paint: u32,
    align: u32,
    width: u32,
    ellipsized: u32,
    top_padding: i32,
    bottom_padding: i32,
    rows: Vec<Line>,
}
#[derive(Clone, Copy)]
struct Cluster<'a> {
    s: &'a str,
    start: u32,
    end: u32,
    width: f32,
    can_break: bool,
    newline: bool,
    inline: Option<Inline>,
}
struct Caret {
    start: u32,
    end: u32,
    level: Level,
    leading: f32,
    trailing: f32,
}
fn caret_positions(
    chars: &[Cluster<'_>],
    bidi: &ParagraphBidiInfo<'_>,
    left: f32,
    spacing: f32,
) -> Vec<Caret> {
    let mut byte = 0;
    let levels: Vec<_> = chars
        .iter()
        .map(|c| {
            let l = bidi.levels[byte];
            byte += c.s.len();
            l
        })
        .collect();
    let mut out: Vec<_> = chars
        .iter()
        .zip(&levels)
        .map(|(c, &level)| Caret {
            start: c.start,
            end: c.end,
            level,
            leading: 0.,
            trailing: 0.,
        })
        .collect();
    let mut x = left;
    for i in unicode_bidi::BidiInfo::reorder_visual(&levels) {
        let end = x + chars[i].width;
        (out[i].leading, out[i].trailing) = if levels[i].is_rtl() {
            (end, x)
        } else {
            (x, end)
        };
        x = end + spacing;
    }
    out
}
fn clusters<'a>(s: &'a str, start: u32, measure: &impl Fn(&str) -> f32) -> Vec<Cluster<'a>> {
    let mut breaks = linebreaks(s).peekable();
    let mut offset = start;
    s.grapheme_indices(true)
        .map(|(i, g)| {
            let limit = i + g.len();
            while breaks.peek().is_some_and(|(idx, _)| *idx < limit) {
                breaks.next();
            }
            let can_break = breaks.peek().is_some_and(|(idx, _)| *idx == limit);
            let newline = can_break
                && breaks.peek().unwrap().1 == BreakOpportunity::Mandatory
                && (limit < s.len()
                    || g.ends_with(['\n', '\r', '\u{2028}', '\u{2029}', '\u{85}', '\x0b', '\x0c']));
            let start = offset;
            offset += g.encode_utf16().count() as u32;
            Cluster {
                s: g,
                start,
                end: offset,
                width: if newline { 0. } else { measure(g) },
                can_break,
                newline,
                inline: None,
            }
        })
        .collect()
}

// 先採用 Unicode 可換行位置。過長的單字可在完整字素之間分行。
fn next_break(input: &[Cluster], width: f32, spacing: f32) -> usize {
    let mut x = 0.;
    let mut last = 0;
    for (i, c) in input.iter().enumerate() {
        if c.newline {
            return i + 1;
        }
        x = if c.s == "\t" {
            ((x / 20f32).floor() + 1.) * 20.
        } else {
            x + c.width + if i == 0 { 0. } else { spacing }
        };
        if x > width && c.s != " " && i != 0 {
            return if last != 0 { last } else { i };
        }
        if c.can_break {
            last = i + 1;
        }
    }
    input.len()
}
fn left_edge(align: &str, rtl: bool, gap: f32) -> Result<f32> {
    Ok(match align {
        "ALIGN_NORMAL" => {
            if rtl {
                gap
            } else {
                0.
            }
        }
        "ALIGN_OPPOSITE" => {
            if rtl {
                0.
            } else {
                gap
            }
        }
        "ALIGN_LEFT" => 0.,
        "ALIGN_RIGHT" => gap,
        "ALIGN_CENTER" => (gap / 2.).floor(),
        _ => bail!("未知的文字對齊方式"),
    })
}

impl App {
    fn check_range(&self, text: u32, start: u32, end: u32) -> Result<()> {
        let s = &self.obj(text)?.text;
        ensure!(
            s.len() <= LIMIT && start <= end && end as usize <= s.encode_utf16().count(),
            "文字排版範圍超限"
        );
        Ok(())
    }
    // Java 的邊界索引是 UTF-16 單位。一次掃描建立分段表，避免對每次
    // following/preceding 重新切割整個字串或停在代理對與組合字中間。
    pub(super) fn break_iterator(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        if matches!(
            sig,
            "()Ljava/text/BreakIterator;" | "(Ljava/util/Locale;)Ljava/text/BreakIterator;"
        ) {
            let kind = match name {
                "getCharacterInstance" => 0,
                "getWordInstance" => 1,
                "getLineInstance" => 2,
                "getSentenceInstance" => 3,
                _ => bail!("未知的分段方式"),
            };
            if args == [0] {
                return self.exception("Ljava/lang/NullPointerException;", "缺少語系");
            }
            let id = self.named("Ljava/text/BreakIterator;", "")?;
            let v = self.obj_mut(id)?;
            v.listener = kind;
            v.items = vec![0];
            return Ok(id);
        }
        let (&id, rest) = args.split_first().context("缺少分段器")?;
        if let ("setText", "(Ljava/lang/String;)V" | "(Ljava/text/CharacterIterator;)V", [text]) =
            (name, sig, rest)
        {
            if *text == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少文字");
            }
            let snapshot;
            let (s, begin) = if sig == "(Ljava/text/CharacterIterator;)V" {
                // CharacterIterator 的有效範圍可以從非零位置開始。使用 APK 的實作取得 UTF-16 單位。
                let ty = "Ljava/text/CharacterIterator;";
                let start =
                    self.invoke(&Member::new(ty, "getBeginIndex", "()I"), &[*text], 0x72)? as u32;
                let end =
                    self.invoke(&Member::new(ty, "getEndIndex", "()I"), &[*text], 0x72)? as u32;
                ensure!(
                    start <= end && end <= i32::MAX as u32 && end - start <= 1_048_576,
                    "分段迭代範圍無效"
                );
                let seek = Member::new(ty, "setIndex", "(I)C");
                let mut units = Vec::with_capacity((end - start) as usize);
                for pos in start..end {
                    units.push(self.invoke(&seek, &[*text, pos], 0x72)? as u16);
                }
                self.invoke(&seek, &[*text, start], 0x72)?;
                snapshot = String::from_utf16_lossy(&units);
                (&snapshot, start)
            } else {
                (&self.obj(*text)?.text, 0)
            };
            ensure!(s.len() <= 1_048_576, "分段文字過長");
            let mut offsets = vec![begin];
            let mut prev = 0;
            let mut push = |at: usize| {
                if at > prev {
                    offsets
                        .push(offsets.last().unwrap() + s[prev..at].encode_utf16().count() as u32);
                    prev = at;
                }
            };
            match self.obj(id)?.listener {
                0 => s.grapheme_indices(true).for_each(|(at, _)| push(at)),
                1 => s.split_word_bound_indices().for_each(|(at, _)| push(at)),
                2 => linebreaks(s).for_each(|(at, _)| push(at)),
                3 => s
                    .split_sentence_bound_indices()
                    .for_each(|(at, _)| push(at)),
                _ => bail!("分段類型無效"),
            }
            push(s.len());
            self.charge(
                offsets
                    .capacity()
                    .saturating_sub(self.obj(id)?.items.capacity())
                    * 4,
            )?;
            let v = self.obj_mut(id)?;
            v.items = offsets;
            v.scalar = 0;
            return Ok(0);
        }
        let v = self.obj(id)?;
        let at = v.scalar as i64;
        let marks = &v.items;
        let last = marks.len().checked_sub(1).context("分段表無效")? as i64;
        let index = match (name, sig, rest) {
            ("first", "()I", []) => 0,
            ("last", "()I", []) => last,
            ("current", "()I", []) => at,
            ("next", "()I", []) => at + 1,
            ("previous", "()I", []) => at - 1,
            ("next", "(I)I", [delta]) => at + *delta as i32 as i64,
            ("following" | "preceding", "(I)I", [offset]) | ("isBoundary", "(I)Z", [offset]) => {
                if *offset < marks[0] || *offset > marks[last as usize] {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "文字位置超出範圍");
                }
                match name {
                    "preceding" => marks.partition_point(|x| x < offset) as i64 - 1,
                    "following" => marks.partition_point(|x| x <= offset) as i64,
                    _ => marks.partition_point(|x| x < offset) as i64,
                }
            }
            _ => bail!("尚未支援的分段操作 {name}{sig}"),
        };
        let cursor = index.clamp(0, last);
        let val = marks[cursor as usize];
        self.obj_mut(id)?.scalar = cursor as u64;
        Ok(if index != cursor {
            u32::MAX
        } else if name == "isBoundary" {
            u32::from(val == rest[0])
        } else {
            val
        })
    }

    pub(super) fn builder_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        ensure!(
            types::methods(BUILDER).any(|(n, s, _)| n == name && s == sig),
            "未知的文字排版方法簽章"
        );
        if name == "obtain"
            && let [text, start, end, paint, width] = *args
        {
            self.check_range(text, start, end)?;
            ensure!(
                width <= i32::MAX as u32 && self.is_type(paint, graphics::TEXT_PAINT)?,
                "排版寬度或畫筆無效"
            );
            let align = self.static_field(&Member::new(ALIGN, "ALIGN_NORMAL", ALIGN))? as u32;
            let direction = self.static_field(&Member::new(
                "Landroid/text/TextDirectionHeuristics;",
                "FIRSTSTRONG_LTR",
                DIRECTION,
            ))? as u32;
            let id = self.named(BUILDER, "")?;
            let opt = Options {
                text,
                start,
                end,
                paint,
                width,
                align,
                direction,
                pad: true,
                add: 0.,
                mult: 1.,
                max: i32::MAX as u32,
                truncate: 0,
                ellipsized: width,
                indent: [0, 0],
            };
            self.charge(std::mem::size_of::<Options>())?;
            self.graphics.builders.insert(id, opt);
            return Ok(id);
        }
        let (&id, rest) = args.split_first().context("缺少排版物件")?;
        let mut opt = *self
            .graphics
            .builders
            .get(&id)
            .context("未初始化或重複使用排版物件")?;
        match (name, rest) {
            ("build", []) => {
                self.graphics.builders.remove(&id);
                self.allocated -= std::mem::size_of::<Options>();
                return self.static_layout(opt);
            }
            ("setText", [text]) => {
                opt.text = *text;
                opt.start = 0;
                opt.end = self.obj(*text)?.text.encode_utf16().count() as u32;
                self.check_range(*text, 0, opt.end)?;
            }
            ("setAlignment", [v]) => opt.align = *v,
            ("setTextDirection", [v]) => opt.direction = *v,
            ("setIncludePad", [v]) => opt.pad = *v != 0,
            ("setMaxLines", [v]) if (1..=i32::MAX as u32).contains(v) => opt.max = *v,
            ("setEllipsize", [v]) => opt.truncate = *v,
            ("setEllipsizedWidth", [v]) if *v <= i32::MAX as u32 => opt.ellipsized = *v,
            ("setLineSpacing", [a, b]) => {
                opt.add = graphics::number(*a)?;
                opt.mult = graphics::number(*b)?;
            }
            ("setIndents", [l, r]) => {
                for id in [*l, *r] {
                    if id != 0 {
                        ensure!(self.obj(id)?.ty == "[I", "縮排陣列型別不符");
                    }
                }
                opt.indent = [*l, *r];
            }
            // 目前只有一個字型，支援簡單換行，沒有備援字型高度差、斷字字典或段落最佳化。
            ("setJustificationMode", [0])
            | ("setUseLineSpacingFromFallbacks", [_])
            | ("setBreakStrategy" | "setHyphenationFrequency", [0..=2]) => {}
            _ => bail!("不支援此排版設定"),
        }
        self.graphics.builders.insert(id, opt);
        Ok(id)
    }
    fn add_layout(&mut self, id: u32, layout: Layout) -> Result<u32> {
        ensure!(!self.graphics.lines.contains_key(&id), "重複初始化排版");
        self.charge(
            std::mem::size_of::<Layout>()
                + std::mem::size_of::<Line>() * layout.rows.capacity()
                + size_of::<Vec<Caret>>() * layout.carets.capacity()
                + layout
                    .carets
                    .iter()
                    .map(|r| size_of::<Caret>() * r.capacity())
                    .sum::<usize>(),
        )?;
        self.graphics.lines.insert(id, Rc::new(layout));
        Ok(0)
    }

    // 字串以 UTF-16 指定區間。先標記原文字素，然後按視覺順序合併同色片段，
    // 保留替換圖形的原始位置及行尾省略符。不因著色重新量測文字。
    // TextUtils.concat 直接沿用單一輸入。多段合併時，標記位置以 UTF-16
    // 碼元計算，輸出與來源不共用可修改的文字緩衝區。
    pub(super) fn concat_text(&mut self, array: u32) -> Result<u32> {
        if array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少文字序列");
        }
        let ids = &self.obj(array)?.items;
        if let [one] = ids.as_slice() {
            return Ok(*one);
        }
        ensure!(ids.len() <= 65536, "文字段數超限");
        let ids = ids.clone();
        let mut units = Vec::new();
        let mut spans = Vec::new();
        let mut seen = std::collections::HashSet::new();
        let mut styled = false;
        for id in ids {
            let start = units.len() as u32;
            if id == 0 {
                units.extend("null".encode_utf16());
            } else {
                units.extend(self.sequence_units(id)?);
                let o = self.obj(id)?;
                styled |=
                    matches!(o.ty.as_str(), SPANNED | SPANNABLE | EDITABLE) || !o.spans.is_empty();
                for &(tag, lo, hi, flags) in &o.spans {
                    if tag != 0 && seen.insert(tag) {
                        ensure!(
                            lo <= hi
                                && (hi as usize) <= units.len() - start as usize
                                && spans.len() < 4096,
                            "合併文字的樣式範圍無效"
                        );
                        spans.push((tag, start + lo, start + hi, flags));
                    }
                }
            }
            ensure!(units.len() <= 65536, "合併文字過長");
        }
        if !styled {
            return self.raw_utf16_string(units);
        }
        let out = self.named(SPANNED, "")?;
        self.store_builder(out, units)?;
        self.charge(16 * spans.capacity())?;
        self.view_mut(out)?.spans = spans;
        Ok(out)
    }
    fn foregrounds(&self, text: u32) -> Result<Vec<(u32, u32, u32)>> {
        let mut out = vec![];
        for &(tag, start, end, _) in &self.obj(text)?.spans {
            if tag != 0 && start < end && self.obj(tag)?.ty == text_style::FG {
                ensure!(out.len() < 2048, "文字著色區間過多");
                out.push((start, end, self.obj(tag)?.scalar as u32));
            }
        }
        Ok(out)
    }
    fn row_fragments(
        &mut self,
        visible: &[Cluster<'_>],
        carets: &[Caret],
        colors: &[(u32, u32, u32)],
        left: f32,
        spacing: f32,
    ) -> Result<Option<Vec<Fragment>>> {
        if visible.is_empty() || (colors.is_empty() && visible.iter().all(|c| c.inline.is_none())) {
            return Ok(None);
        }
        let mut fg = vec![None; visible.len()];
        for &(start, end, color) in colors {
            let lo = visible.partition_point(|c| c.end <= start);
            let hi = visible.partition_point(|c| c.start < end);
            if lo < hi {
                fg[lo..hi].fill(Some(color));
            }
        }
        if fg.iter().all(Option::is_none) && visible.iter().all(|c| c.inline.is_none()) {
            return Ok(None);
        }
        let levels: Vec<_> = carets.iter().map(|c| c.level).collect();
        let order = unicode_bidi::BidiInfo::reorder_visual(&levels);
        let mut row = Vec::new();
        // 以完整字素為單位重排，不能把邏輯順序的 UTF-8 位移套在視覺順序的字串。
        let mut run = String::new();
        let mut origin = left;
        let mut x = left;
        let mut last = None;
        for i in order {
            let c = &visible[i];
            if (c.inline.is_some() || last != fg[i]) && !run.is_empty() {
                row.push(Fragment {
                    text: self.string(&run)?,
                    x: origin,
                    inline: None,
                    color: last,
                });
                run.clear();
            }
            last = fg[i];
            if let Some(item) = c.inline {
                row.push(Fragment {
                    text: 0,
                    x,
                    inline: Some(item),
                    color: last,
                });
            } else {
                if run.is_empty() {
                    origin = x;
                }
                run.push_str(c.s);
            }
            x += c.width + spacing;
        }
        if !run.is_empty() {
            row.push(Fragment {
                text: self.string(&run)?,
                x: origin,
                inline: None,
                color: last,
            });
        }
        self.charge(64 + row.capacity() * size_of::<Fragment>())?;
        Ok(Some(row))
    }

    fn embed_spans(&mut self, text: u32, paint: u32, parts: &mut Vec<Cluster<'_>>) -> Result<()> {
        let Some(first) = parts.first() else {
            return Ok(());
        };
        let (start, end) = (first.start, parts.last().unwrap().end);
        let mut ranges = vec![];
        for (tag, l, r, _) in self.obj(text)?.spans.clone() {
            if l < r && r > start && l < end && self.is_type(tag, REPLACE)? {
                ranges.push((l.max(start), r.min(end), tag));
            }
        }
        if ranges.is_empty() {
            return Ok(());
        }
        ensure!(ranges.len() <= 2048, "內嵌範圍過多");
        ranges.sort_by_key(|(l, r, _)| (*l, *r));
        let fm = self.named(graphics::INT_METRICS, "")?;
        let mut next = end;
        for (left, right, tag) in ranges.into_iter().rev() {
            let right = right.min(next);
            if left >= right {
                continue;
            }
            let lo = parts.partition_point(|g| g.end <= left);
            let hi = parts.partition_point(|g| g.start < right);
            if lo >= hi || parts[lo..hi].iter().any(|g| g.newline) {
                continue;
            }
            let (from, to) = (parts[lo].start, parts[hi - 1].end);
            next = from;
            self.brush_api(
                &Member::new(
                    graphics::PAINT,
                    "getFontMetricsInt",
                    "(Landroid/graphics/Paint$FontMetricsInt;)I",
                ),
                &[paint, fm],
            )?;
            let width=self.invoke(&Member::new(REPLACE,"getSize","(Landroid/graphics/Paint;Ljava/lang/CharSequence;IILandroid/graphics/Paint$FontMetricsInt;)I"),&[tag,paint,text,from,to,fm],0x6e)? as i32;
            let fields = &self.obj(fm)?.fields;
            let metrics = ["top", "ascent", "descent", "bottom"].map(|k| {
                fields
                    .get(&Member::new(graphics::INT_METRICS, k, "I"))
                    .copied()
                    .unwrap_or_default() as i32
            });
            let width = width.max(0) as f32;
            let can_break = parts[hi - 1].can_break;
            parts[lo] = Cluster {
                s: "\u{fffc}",
                start: from,
                end: to,
                width,
                can_break,
                newline: false,
                inline: Some(Inline {
                    tag,
                    from,
                    to,
                    width,
                    metrics,
                }),
            };
            parts.drain(lo + 1..hi);
        }
        Ok(())
    }
    fn static_layout(&mut self, opt: Options) -> Result<u32> {
        self.check_range(opt.text, opt.start, opt.end)?;
        let units: Vec<_> = self.obj(opt.text)?.text.encode_utf16().collect();
        let s = String::from_utf16_lossy(&units[opt.start as usize..opt.end as usize]);
        let font = self.font_bytes(opt.paint);
        let (measure, spacing) = self.line_measure(opt.paint, font.as_deref())?;
        let mut parts = clusters(&s, opt.start, &measure);
        self.embed_spans(opt.text, opt.paint, &mut parts)?;
        let mut fragments = HashMap::new();
        let colors = self.foregrounds(opt.text)?;
        let mut carets = Vec::new();
        let metrics = self.brush_api(
            &Member::new(
                graphics::PAINT,
                "getFontMetricsInt",
                "()Landroid/graphics/Paint$FontMetricsInt;",
            ),
            &[opt.paint],
        )?;
        let fields = &self.obj(metrics)?.fields;
        let [top, asc, desc, bottom] = ["top", "ascent", "descent", "bottom"].map(|name| {
            fields
                .get(&Member::new(graphics::INT_METRICS, name, "I"))
                .copied()
                .unwrap_or(0) as i32
        });
        let align = self.obj(opt.align)?.text.clone();
        let direction = self.obj(opt.direction)?.text.clone();
        let truncate = if opt.truncate != 0 {
            self.obj(opt.truncate)?.text.clone()
        } else {
            String::new()
        };
        let ellipsized = if truncate.is_empty() {
            opt.width
        } else {
            opt.ellipsized
        };
        let mut rows = vec![];
        let mut cursor = 0;
        let mut y = 0i32;
        let mut rtl = false;
        loop {
            ensure!(rows.len() < 2048, "排版行數超限");
            let first = rows.is_empty();
            let rest = &parts[cursor..];
            let mut indent = [0.; 2];
            for (dst, id) in indent.iter_mut().zip(opt.indent) {
                if id != 0 {
                    let list = &self.obj(id)?.items;
                    *dst = list
                        .get(rows.len())
                        .or_else(|| list.last())
                        .copied()
                        .unwrap_or(0) as i32 as f32;
                }
            }
            if first || parts[cursor - 1].newline {
                rtl = configuration::direction(
                    &direction,
                    rest.iter()
                        .take_while(|p| !p.newline)
                        .flat_map(|p| p.s.encode_utf16()),
                )?;
            }
            let width = (opt.width as f32 - indent[0] - indent[1]).max(0.);
            let used = next_break(rest, width, spacing);
            let slice = &rest[..used];
            let start = slice.first().map_or(opt.end, |c| c.start);
            let mut end = slice.last().map_or(start, |c| c.end);
            let more = used < rest.len() || slice.last().is_some_and(|c| c.newline);
            let capped = rows.len() + 1 == opt.max as usize;
            let final_row = !more || capped;
            let mut visible = slice;
            while let Some((c, head)) = visible.split_last() {
                if !c.newline && !(more && matches!(c.s, " " | "\t")) {
                    break;
                }
                visible = head;
            }
            let mut rendered: String = visible.iter().map(|c| c.s).collect();
            let span_delta = |slice: &[Cluster]| {
                slice
                    .iter()
                    .filter_map(|c| c.inline.map(|i| i.width - measure(c.s)))
                    .sum::<f32>()
            };
            let mut advance = measure(&rendered) + span_delta(visible);
            let mut tail = None;
            let mut ellipsis_start = 0;
            let mut ellipsis_count = 0;
            let avail = (ellipsized as f32 - indent[0] - indent[1]).max(0.);
            if final_row && !truncate.is_empty() && (advance > avail || more) {
                ensure!(
                    matches!(truncate.as_str(), "END" | "END_SMALL"),
                    "尚未支援這種文字省略位置"
                );
                let ellipsis = if truncate == "END_SMALL" {
                    "‥"
                } else {
                    "…"
                };
                let mut room = avail - measure(ellipsis);
                let mut keep = 0;
                while let Some(c) = visible.get(keep) {
                    room -= c.width + spacing;
                    if room < 0. {
                        break;
                    }
                    keep += 1;
                }
                if more && keep == visible.len() && keep > 0 {
                    keep -= 1;
                }
                visible = &visible[..keep];
                rendered = visible.iter().map(|c| c.s).collect();
                ellipsis_start = visible.last().map_or(0, |c| c.end - start);
                end = opt.end;
                ellipsis_count = end - start - ellipsis_start;
                if measure(ellipsis) <= avail {
                    tail = Some(ellipsis);
                    rendered.push_str(ellipsis);
                }
                advance = measure(&rendered) + span_delta(visible);
            }
            let left = indent[0] + left_edge(&align, rtl, width - advance)?;
            let mut a = if first && opt.pad { top } else { asc };
            let mut b = if final_row && opt.pad { bottom } else { desc };
            for item in visible.iter().filter_map(|c| c.inline) {
                a = a.min(item.metrics[if first && opt.pad { 0 } else { 1 }]);
                b = b.max(item.metrics[if final_row && opt.pad { 3 } else { 2 }]);
            }
            let extra = if final_row {
                0
            } else {
                ((b as f32 - a as f32) * (opt.mult - 1.) + opt.add).round() as i32
            };
            let baseline = y.checked_sub(a).context("文字基線超限")?;
            let next = baseline
                .checked_add(b)
                .and_then(|v| v.checked_add(extra))
                .context("行高超限")?
                .max(y);
            let bidi = ParagraphBidiInfo::new(
                &rendered,
                Some(if rtl { Level::rtl() } else { Level::ltr() }),
            );
            // 省略號也參與雙向重排與著色，但不是原文的游標停駐位置。
            let mut clipped;
            let shaped = if let Some(tail) = tail {
                clipped = visible.to_vec();
                clipped.push(Cluster {
                    s: tail,
                    start: start + ellipsis_start,
                    end,
                    width: measure(tail),
                    can_break: false,
                    newline: false,
                    inline: None,
                });
                &clipped[..]
            } else {
                visible
            };
            let mut positions = caret_positions(shaped, &bidi, left, spacing);
            let visual = bidi.reorder_line(0..rendered.len());
            let text = self.string(&visual)?;
            if let Some(row) = self.row_fragments(shaped, &positions, &colors, left, spacing)? {
                fragments.insert(rows.len(), row);
            }
            positions.truncate(visible.len());
            carets.push(positions);
            rows.push(Line {
                text,
                start,
                end,
                visible: visible.last().map_or(start, |c| c.end),
                advance,
                left,
                top: y,
                baseline,
                bottom: next,
                rtl,
                tab: rendered.contains('\t'),
                ellipsis_start,
                ellipsis_count,
            });
            if final_row {
                break;
            }
            ensure!(used > 0, "文字排版未前進");
            cursor += used;
            y = next;
        }
        let id = self.named(STATIC, "")?;
        self.add_layout(
            id,
            Layout {
                fragments,
                carets,
                text: opt.text,
                paint: opt.paint,
                add: opt.add,
                mult: opt.mult,
                align: opt.align,
                width: opt.width,
                ellipsized,
                top_padding: if opt.pad { top.saturating_sub(asc) } else { 0 },
                bottom_padding: if opt.pad {
                    bottom.saturating_sub(desc)
                } else {
                    0
                },
                rows,
            },
        )?;
        Ok(id)
    }
    pub(super) fn ellipsize(&mut self, args: &[u32]) -> Result<u32> {
        let [source, paint, bits, mode, more @ ..] = args else {
            bail!("缺少文字省略參數")
        };
        if *source == 0 || *paint == 0 || *mode == 0 {
            return self.exception(
                "Ljava/lang/NullPointerException;",
                "缺少文字、畫筆或省略位置",
            );
        }
        let text = self.text(*source)?;
        ensure!(text.len() <= LIMIT, "量測字串過長");
        let mode = self.text(*mode)?;
        let avail = f32::from_bits(*bits);
        let font = self.font_bytes(*paint);
        let (measure, spacing) = self.line_measure(*paint, font.as_deref())?;
        let callback = more.get(1).copied().unwrap_or(0);
        let notify = |app: &mut Self, from: u32, to: u32| -> Result<()> {
            if callback != 0 {
                app.invoke(
                    &Member::new(
                        "Landroid/text/TextUtils$EllipsizeCallback;",
                        "ellipsized",
                        "(II)V",
                    ),
                    &[callback, from, to],
                    0x72,
                )?;
            }
            Ok(())
        };
        if measure(&text) <= avail {
            notify(self, 0, 0)?;
            return Ok(*source);
        }
        let mark = if mode == "END_SMALL" { "‥" } else { "…" };
        let room = avail - measure(mark);
        // 從保留端依完整字素取樣，回呼與樣式範圍則使用 Java UTF-16 索引。
        let mut left = 0;
        let mut right = text.len();
        let mut used = 0.;
        if matches!(mode.as_str(), "START" | "MIDDLE") {
            let share = if mode == "START" { room } else { room / 2. };
            for (at, part) in text.grapheme_indices(true).rev() {
                let next = used + measure(part) + spacing;
                if next > share {
                    break;
                }
                used = next;
                right = at;
            }
        }
        if mode != "START" {
            for part in text[..right].graphemes(true) {
                let next = used + measure(part) + spacing;
                if next > room {
                    break;
                }
                used = next;
                left += part.len();
            }
        }
        let from = text[..left].encode_utf16().count() as u32;
        let to = from + text[left..right].encode_utf16().count() as u32;
        notify(self, from, to)?;
        let preserve = more.first().is_some_and(|v| *v != 0);
        let mut out = text[..left].to_owned();
        let show = (left != 0 || right != text.len()) && to > from;
        if show {
            out.push_str(mark)
        }
        if preserve {
            out.extend(std::iter::repeat_n(
                '\u{feff}',
                (to - from) as usize - usize::from(show),
            ))
        }
        out.push_str(&text[right..]);
        let spans = &self.obj(*source)?.spans;
        if spans.is_empty() {
            return self.string(&out);
        }
        let mut updated = Vec::new();
        let delta = to - from - u32::from(show);
        for &(tag, mut lo, mut hi, flags) in spans {
            if !preserve {
                if from <= lo && hi <= to {
                    continue;
                }
                if lo >= to {
                    lo -= delta
                } else if lo > from {
                    lo = from + u32::from(show)
                }
                if hi >= to {
                    hi -= delta
                } else if hi > from {
                    hi = from
                }
            }
            updated.push((tag, lo, hi, flags));
        }
        self.charge(updated.len() * 16)?;
        let result = self.named(if preserve { SPANNABLE } else { EDITABLE }, &out)?;
        self.view_mut(result)?.spans = updated;
        Ok(result)
    }
    pub(super) fn copy_styled(
        &mut self,
        dst: u32,
        source: u32,
        start: u32,
        end: Option<u32>,
    ) -> Result<()> {
        if source == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少來源文字");
        }
        let text = self.sequence_slice(source, start, end)?;
        let value = self.obj(text)?.text.clone();
        let end = end.unwrap_or_else(|| value.encode_utf16().count() as u32 + start);
        let mut spans = Vec::new();
        for &(tag, lo, hi, flags) in &self.obj(source)?.spans {
            if overlaps(lo, hi, start, end) {
                spans.push((tag, lo.max(start) - start, hi.min(end) - start, flags));
            }
        }
        self.charge(value.len() + 16 * spans.len())?;
        self.obj_mut(dst)?.text = value;
        self.view_mut(dst)?.spans = spans;
        if self.obj(dst)?.ty != EDITABLE
            && let Some(Some(raw)) = self.string_units.get(&text).cloned()
        {
            self.charge(raw.len() * 2)?;
            self.string_units.insert(dst, Some(raw));
        }
        Ok(())
    }
    pub(super) fn span_hash(&mut self, id: u32) -> Result<u32> {
        let spans = self.obj(id)?.spans.clone();
        let fold = |n: u32, word: u32| n.wrapping_mul(31).wrapping_add(word);
        let mut h = self
            .sequence_units(id)?
            .into_iter()
            .fold(0u32, |a, c| fold(a, c as u32));
        h = fold(h, spans.len() as u32);
        for (item, from, to, flags) in spans {
            if item != id {
                h = fold(h, self.element_hash(item)?);
            }
            h = fold(fold(fold(h, from), to), flags);
        }
        Ok(h)
    }
    pub(super) fn span_same(&mut self, id: u32, other: u32) -> Result<bool> {
        if id == other {
            return Ok(true);
        }
        if other == 0 || !self.is_type(other, "Landroid/text/Spanned;")? {
            return Ok(false);
        }
        ensure!(self.platform_depth < 32, "文字樣式物件循環過深");
        let units = self.sequence_units(id)?;
        let a = self.obj(id)?.spans.clone();
        let b = if matches!(self.obj(other)?.ty.as_str(), SPANNED | SPANNABLE | EDITABLE) {
            if units != self.sequence_units(other)? {
                return Ok(false);
            }
            self.obj(other)?.spans.clone()
        } else {
            let text = self.invoke(
                &Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;"),
                &[other],
                0x6e,
            )? as u32;
            if units != self.sequence_units(text)? {
                return Ok(false);
            }
            let class = self.class_value("Ljava/lang/Object;")?;
            let tags = self.invoke(
                &Member::new(
                    "Landroid/text/Spanned;",
                    "getSpans",
                    "(IILjava/lang/Class;)[Ljava/lang/Object;",
                ),
                &[other, 0, units.len() as u32, class],
                0x72,
            )? as u32;
            if self.obj(tags)?.items.len() != a.len() {
                return Ok(false);
            }
            let mut b = Vec::new();
            for item in self.obj(tags)?.items.clone() {
                let mut values = [0; 3];
                for (i, key) in ["getSpanStart", "getSpanEnd", "getSpanFlags"]
                    .iter()
                    .enumerate()
                {
                    values[i] = self.invoke(
                        &Member::new("Landroid/text/Spanned;", key, "(Ljava/lang/Object;)I"),
                        &[other, item],
                        0x72,
                    )? as u32;
                }
                b.push((item, values[0], values[1], values[2]));
            }
            b
        };
        if a.len() != b.len() {
            return Ok(false);
        }
        for ((x, i, j, f), (y, k, l, g)) in a.into_iter().zip(b) {
            if (i, j, f) != (k, l, g)
                || if x == id {
                    y != other
                } else {
                    !self.element_equal(x, y)?
                }
            {
                return Ok(false);
            }
        }
        Ok(true)
    }
    pub(super) fn span_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少樣式文字")?;
        let name = m.name.as_str();
        match (name, m.sig.as_str(), rest) {
            ("nextSpanTransition", "(IILjava/lang/Class;)I", [from, limit, kind]) => {
                self.next_span(id, *from as i32, *limit as i32, *kind)
            }
            ("getSpanStart" | "getSpanEnd" | "getSpanFlags", "(Ljava/lang/Object;)I", [tag]) => {
                let found = self.obj(id)?.spans.iter().find(|s| s.0 == *tag);
                Ok(match name {
                    "getSpanStart" => found.map_or(u32::MAX, |s| s.1),
                    "getSpanEnd" => found.map_or(u32::MAX, |s| s.2),
                    _ => found.map_or(0, |s| s.3),
                })
            }
            ("removeSpan", "(Ljava/lang/Object;)V", [tag]) => {
                self.view_mut(id)?.spans.retain(|s| s.0 != *tag);
                Ok(0)
            }
            ("getSpans", "(IILjava/lang/Class;)[Ljava/lang/Object;", [from, to, kind]) => {
                let ty = if *kind == 0 {
                    "Ljava/lang/Object;".to_owned()
                } else {
                    self.obj(*kind)?.text.clone()
                };
                ensure!(ty.starts_with('L') || ty.starts_with('['), "無效的樣式類別");
                let mut result = Vec::new();
                for (tag, lo, hi, flags) in self.obj(id)?.spans.clone() {
                    // 零長度查詢或零長度標記包含交界點，其餘情形兩段必須有長度交集。
                    if !overlaps(lo, hi, *from, *to) {
                        continue;
                    }
                    if self.is_type(tag, &ty)? {
                        result.push((tag, flags & 0xff0000));
                    }
                }
                result.sort_by_key(|r| std::cmp::Reverse(r.1));
                let out = self.array(&format!("[{ty}"), result.len())?;
                for (dst, (tag, _)) in self.obj_mut(out)?.items.iter_mut().zip(result) {
                    *dst = tag;
                }
                Ok(out)
            }
            _ => bail!("尚未支援此文字樣式操作"),
        }
    }

    fn next_span(&mut self, id: u32, start: i32, mut limit: i32, kind: u32) -> Result<u32> {
        let ty = if kind == 0 {
            None
        } else {
            Some(self.obj(kind)?.text.clone())
        };
        let spans = self.obj(id)?.spans.clone();
        for (span, from, to, _) in spans {
            if let Some(ty) = &ty
                && !self.is_type(span, ty)?
            {
                continue;
            }
            for edge in [from as i32, to as i32] {
                if start < edge && edge < limit {
                    limit = edge;
                }
            }
        }
        Ok(limit as u32)
    }

    fn init_line(&mut self, id: u32, args: &[u32]) -> Result<u32> {
        let &[
            text,
            paint,
            width,
            align,
            mult,
            add,
            metrics,
            pad,
            ref more @ ..,
        ] = args
        else {
            bail!("缺少單行文字排版參數")
        };
        let metrics = self.obj(metrics)?;
        ensure!(
            metrics.ty == graphics::LINE_METRICS && width <= i32::MAX as u32,
            "單行文字量測或寬度無效"
        );
        let read = |ty: &str, field: &str| {
            metrics
                .fields
                .get(&Member::new(ty, field, "I"))
                .copied()
                .unwrap_or(0) as i32
        };
        let advance = read(graphics::LINE_METRICS, "width") as f32;
        let [top, ascent, descent, bottom] =
            ["top", "ascent", "descent", "bottom"].map(|key| read(graphics::INT_METRICS, key));
        let (ellipsized, truncate) = match more {
            [] | [0, _] => (width, false),
            [mode, _] if self.obj(*mode)?.text == "MARQUEE" => (width, false),
            [_, w] => (*w, true),
            _ => bail!("單行文字省略參數有誤"),
        };
        ensure!(
            !truncate || advance <= ellipsized as f32,
            "尚未支援單行文字省略"
        );
        let left = left_edge(&self.obj(align)?.text, false, width as f32 - advance)?;
        let (y1, y2) = if pad != 0 {
            (top, bottom)
        } else {
            (ascent, descent)
        };
        let end = self.obj(text)?.text.encode_utf16().count() as u32;
        let font = self.font_bytes(paint);
        let (measure, spacing) = self.line_measure(paint, font.as_deref())?;
        let source = self.obj(text)?.text.clone();
        let chars = clusters(&source, 0, &measure);
        let carets = vec![caret_positions(
            &chars,
            &ParagraphBidiInfo::new(&source, Some(Level::ltr())),
            left,
            spacing,
        )];
        let mut fragments = HashMap::new();
        let colors = self.foregrounds(text)?;
        if let Some(row) = self.row_fragments(&chars, &carets[0], &colors, left, spacing)? {
            fragments.insert(0, row);
        }
        let row = Line {
            text,
            advance,
            left,
            end,
            visible: end,
            baseline: y1.saturating_neg(),
            bottom: y2.saturating_sub(y1),
            ..Default::default()
        };
        self.add_layout(
            id,
            Layout {
                text,
                paint,
                width,
                align,
                ellipsized,
                add: graphics::number(add)?,
                mult: graphics::number(mult)?,
                top_padding: y1.saturating_sub(ascent),
                bottom_padding: y2.saturating_sub(descent),
                fragments,
                carets,
                rows: vec![row],
            },
        )
    }
    pub(super) fn layout_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        if m.owner == LAYOUT
            && name == "make"
            && [SHORT, LONG]
                .iter()
                .any(|init| sig.strip_suffix(LAYOUT) == init.strip_suffix('V'))
        {
            let id = self.named(LAYOUT, "")?;
            self.init_line(id, args)?;
            return Ok(id);
        }
        let (&id, params) = args.split_first().context("缺少文字排版物件")?;
        if m.owner == LAYOUT && name == "<init>" && matches!(sig, SHORT | LONG) {
            ensure!(self.is_type(id, LAYOUT)?, "單行排版物件型別不符");
            return self.init_line(id, params);
        }
        let layout = self
            .graphics
            .lines
            .get(&id)
            .context("沒有對應的排版")?
            .clone();
        let rows = &layout.rows;
        let last = rows.last().context("排版沒有文字行")?;
        let count = rows.len() as u32;
        match (name, sig, params) {
            ("getText", "()Ljava/lang/CharSequence;", []) => return Ok(layout.text),
            ("getPaint", "()Landroid/text/TextPaint;", []) => return Ok(layout.paint),
            ("getWidth", "()I", []) => return Ok(layout.width),
            ("getEllipsizedWidth", "()I", []) => return Ok(layout.ellipsized),
            ("getTopPadding", "()I", []) => return Ok(layout.top_padding as u32),
            ("getBottomPadding", "()I", []) => return Ok(layout.bottom_padding as u32),
            ("getSpacingAdd", "()F", []) => return Ok(layout.add.to_bits()),
            ("getSpacingMultiplier", "()F", []) => return Ok(layout.mult.to_bits()),
            ("getLineBounds", "(ILandroid/graphics/Rect;)I", [i, out]) => {
                let Some(l) = rows.get(*i as usize) else {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "文字行號越界");
                };
                if *out != 0 {
                    self.rect_api(
                        &Member::new("Landroid/graphics/Rect;", "set", "(IIII)V"),
                        &[*out, 0, l.top as u32, layout.width, l.bottom as u32],
                    )?;
                }
                return Ok(l.baseline as u32);
            }
            ("getLineCount", "()I", []) => return Ok(count),
            ("getHeight", "()I", []) => return Ok(last.bottom as u32),
            ("getLineTop", "(I)I", [i]) if *i == count => return Ok(last.bottom as u32),
            ("getLineStart", "(I)I", [i]) if *i == count => return Ok(last.end),
            ("getAlignment", "()Landroid/text/Layout$Alignment;", []) => return Ok(layout.align),
            ("isRtlCharAt" | "getPrimaryHorizontal" | "getSecondaryHorizontal", _, [off]) => {
                let line = rows.partition_point(|r| r.start <= *off).saturating_sub(1);
                let r = &rows[line];
                let cells = &layout.carets[line];
                let i = cells.partition_point(|v| v.end <= *off);
                let cell = cells.get(i);
                if name == "isRtlCharAt" {
                    return Ok(cell.is_some_and(|v| v.level.is_rtl()).into());
                }
                let leading = if r.rtl { r.left + r.advance } else { r.left };
                let trailing = if r.rtl { r.left } else { r.left + r.advance };
                let before = cells.get(i.wrapping_sub(1));
                let base = u8::from(r.rtl);
                let previous = before.map_or(base, |v| v.level.number());
                let current = cell.map_or(base, |v| v.level.number());
                let primary = name == "getPrimaryHorizontal";
                let x = if previous != current && ((previous < current) == primary) {
                    before.map_or(leading, |v| v.trailing)
                } else {
                    cell.map_or(trailing, |v| v.leading)
                };
                return Ok(x.to_bits());
            }
            ("getOffsetForHorizontal", "(IF)I", [line, x]) => {
                let Some(cells) = layout.carets.get(*line as usize) else {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "文字行號越界");
                };
                let x = graphics::number(*x)?;
                return Ok(cells
                    .iter()
                    .flat_map(|c| [(c.start, c.leading), (c.end, c.trailing)])
                    .min_by(|a, b| (a.1 - x).abs().total_cmp(&(b.1 - x).abs()))
                    .map_or(rows[*line as usize].start, |v| v.0));
            }
            ("getLineForOffset", "(I)I", [off]) => {
                return Ok(rows
                    .partition_point(|r| r.start as i32 <= *off as i32)
                    .saturating_sub(1) as u32);
            }
            ("getLineForVertical", "(I)I", [y]) => {
                return Ok(rows
                    .partition_point(|r| r.top <= *y as i32)
                    .saturating_sub(1) as u32);
            }
            ("draw", "(Landroid/graphics/Canvas;)V", [canvas])
            | (
                "draw",
                "(Landroid/graphics/Canvas;Landroid/graphics/Path;Landroid/graphics/Paint;I)V",
                [canvas, 0, _, _],
            ) => {
                let draw = Member::new(
                    graphics::CANVAS,
                    "drawText",
                    "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
                );
                for (n, l) in rows.iter().enumerate() {
                    if let Some(row) = layout.fragments.get(&n) {
                        for &Fragment {
                            text: part,
                            x,
                            inline,
                            color,
                        } in row
                        {
                            let saved = color.map(|c| self.replace_text_color(layout.paint, c));
                            let result = if let Some(item) = inline {
                                self.invoke(&Member::new(REPLACE,"draw","(Landroid/graphics/Canvas;Ljava/lang/CharSequence;IIFIIILandroid/graphics/Paint;)V"),
                                &[item.tag,*canvas,layout.text,item.from,item.to,x.to_bits(),l.top as u32,l.baseline as u32,l.bottom as u32,layout.paint],0x6e)
                            } else {
                                self.invoke(
                                    &draw,
                                    &[
                                        *canvas,
                                        part,
                                        x.to_bits(),
                                        (l.baseline as f32).to_bits(),
                                        layout.paint,
                                    ],
                                    0x6e,
                                )
                            };
                            if let Some(old) = saved {
                                self.replace_text_color(layout.paint, old);
                            }
                            result?;
                        }
                    } else if !self.obj(l.text)?.text.is_empty() {
                        // APK 可提供轉送到另一個畫布的 Canvas 子類別。
                        self.invoke(
                            &draw,
                            &[
                                *canvas,
                                l.text,
                                l.left.to_bits(),
                                (l.baseline as f32).to_bits(),
                                layout.paint,
                            ],
                            0x6e,
                        )?;
                    }
                }
                return Ok(0);
            }
            _ => (),
        }
        let [idx] = params else {
            bail!("尚未支援此文字排版操作")
        };
        let Some(l) = rows.get(*idx as usize) else {
            return self.exception("Ljava/lang/IndexOutOfBoundsException;", "文字行號越界");
        };
        Ok(match (name, sig) {
            ("getLineTop", "(I)I") => l.top as u32,
            ("getLineBottom", "(I)I") => l.bottom as u32,
            ("getParagraphDirection", "(I)I") => {
                if l.rtl {
                    u32::MAX
                } else {
                    1
                }
            }
            ("getLineDescent", "(I)I") => l.bottom.saturating_sub(l.baseline) as u32,
            ("getLineAscent", "(I)I") => l.top.saturating_sub(l.baseline) as u32,
            ("getLineBaseline", "(I)I") => l.baseline as u32,
            ("getLineStart", "(I)I") => l.start,
            ("getLineEnd", "(I)I") => l.end,
            ("getLineVisibleEnd", "(I)I") => l.visible,
            ("getParagraphLeft", "(I)I") => 0,
            ("getParagraphRight", "(I)I") => layout.width,
            ("getEllipsisCount", "(I)I") => l.ellipsis_count,
            ("getEllipsisStart", "(I)I") => l.ellipsis_start,
            ("getLineContainsTab", "(I)Z") => l.tab.into(),
            ("getLineMax" | "getLineWidth", "(I)F") => l.advance.to_bits(),
            ("getLineLeft", "(I)F") => l.left.to_bits(),
            ("getLineRight", "(I)F") => (l.left + l.advance).to_bits(),
            ("getParagraphAlignment", "(I)Landroid/text/Layout$Alignment;") => layout.align,
            _ => bail!("尚未支援此文字行操作"),
        })
    }
}
#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_text_layout() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let direction = "Landroid/text/TextDirectionHeuristic;";
    let mode = app.static_field(&Member::new(
        "Landroid/text/TextDirectionHeuristics;",
        "FIRSTSTRONG_LTR",
        direction,
    ))? as u32;
    let text = app.string("中🙂ب")?;
    assert_eq!(app.text_direction(mode, text, 0, 4, false)?, 0);
    assert_eq!(app.text_direction(mode, text, 3, 1, false)?, 1);
    let chars = app.array("[C", 4)?;
    app.obj_mut(chars)?.items = "中🙂ب".encode_utf16().map(u32::from).collect();
    assert_eq!(app.text_direction(mode, chars, 1, 3, true)?, 1);
    assert!(app.text_direction(mode, chars, u32::MAX, 1, true).is_err());

    let paint = app.named(graphics::TEXT_PAINT, "")?;
    app.api(
        &Member::new(graphics::TEXT_PAINT, "<init>", "()V"),
        &[paint],
    )?;
    let multi = app.string("Wi\ni")?;
    for item in [multi, text] {
        assert_eq!(app.single_line_metrics(item, paint, 0)?, 0);
    }
    let width = app.desired_width(multi, None, paint)?;
    assert_eq!(width, app.desired_width(multi, Some((0, 2)), paint)?);
    let label = app.string("Wi")?;
    let metrics = app.single_line_metrics(label, paint, 0)?;
    assert_ne!(metrics, 0);
    assert_eq!(app.single_line_metrics(label, paint, metrics)?, metrics);
    let alignment = "Landroid/text/Layout$Alignment;";
    let values = Member::new(alignment, "values", "()[Landroid/text/Layout$Alignment;");
    let first = app.api(&values, &[])?;
    let center = app.obj(first)?.items[2];
    app.obj_mut(first)?.items[2] = 0;
    let second = app.api(&values, &[])?;
    assert_eq!(app.obj(second)?.items[2], center);
    assert_eq!(app.obj(center)?.text, "ALIGN_CENTER");
    assert_eq!(
        app.api(&Member::new(alignment, "ordinal", "()I"), &[center])?,
        2
    );
    let layout = app.named(LAYOUT, "")?;
    app.api(
        &Member::new(LAYOUT, "<init>", SHORT),
        &[
            layout,
            label,
            paint,
            100,
            center,
            1f32.to_bits(),
            0,
            metrics,
            0,
        ],
    )?;
    let line = app.graphics.lines[&layout].rows[0];
    assert_eq!(line.advance, f32::from_bits(width).ceil());
    assert!(line.left > 0. && line.baseline > 0 && line.bottom >= line.baseline);
    let rect = app.named(graphics::RECT, "")?;
    app.api(
        &Member::new(
            graphics::TEXT_PAINT,
            "getTextBounds",
            "(Ljava/lang/String;IILandroid/graphics/Rect;)V",
        ),
        &[paint, label, 0, 2, rect],
    )?;
    let [l, t, r, b] = app.edges(rect)?;
    assert!(r > l && t < 0 && b >= 0);
    let bounds = Member::new(LAYOUT, "getLineBounds", "(ILandroid/graphics/Rect;)I");
    assert_eq!(app.api(&bounds, &[layout, 0, rect])?, line.baseline as u32);
    assert_eq!(app.edges(rect)?, [0, line.top, 100, line.bottom]);
    assert_eq!(app.api(&bounds, &[layout, 0, 0])?, line.baseline as u32);
    let canvas = app.named(graphics::CANVAS, "")?;
    app.graphics.canvas = canvas;
    app.graphics
        .stack
        .push(tiny_skia::Transform::identity().into());
    app.graphics.surface = tiny_skia::Pixmap::new(100, 64);
    app.api(
        &Member::new(LAYOUT, "draw", "(Landroid/graphics/Canvas;)V"),
        &[layout, canvas],
    )?;
    let image = app.graphics.surface.as_ref().unwrap();
    let ink: Vec<_> = image
        .pixels()
        .iter()
        .enumerate()
        .filter(|(_, p)| p.alpha() > 0)
        .map(|(i, _)| (i as i32 % 100, i as i32 / 100))
        .collect();
    assert!(!ink.is_empty());
    assert!(
        ink.iter()
            .all(|&(x, y)| (l..r).contains(&(x - line.left as i32))
                && (t..b).contains(&(y - line.baseline)))
    );
    let shadow = Member::new(graphics::TEXT_PAINT, "setShadowLayer", "(FFFI)V");
    let radius = Member::new(graphics::TEXT_PAINT, "getShadowLayerRadius", "()F");
    let draw = Member::new(LAYOUT, "draw", "(Landroid/graphics/Canvas;)V");
    app.api(
        &shadow,
        &[
            paint,
            2f32.to_bits(),
            24f32.to_bits(),
            8f32.to_bits(),
            0xffff0000,
        ],
    )?;
    assert_eq!(app.api(&radius, &[paint])?, 2f32.to_bits());
    app.api(&draw, &[layout, canvas])?;
    assert!(
        app.graphics
            .surface
            .as_ref()
            .unwrap()
            .pixels()
            .iter()
            .enumerate()
            .any(|(i, p)| i % 100 >= 60 && p.red() > 0 && p.green() == 0)
    );
    app.api(
        &Member::new(graphics::TEXT_PAINT, "clearShadowLayer", "()V"),
        &[paint],
    )?;
    assert_eq!(app.api(&radius, &[paint])?, 0);
    app.graphics.surface = tiny_skia::Pixmap::new(100, 64);
    app.api(&draw, &[layout, canvas])?;
    assert!(
        app.graphics
            .surface
            .as_ref()
            .unwrap()
            .pixels()
            .iter()
            .all(|p| p.red() == 0)
    );
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_static_layout() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let paint = app.named(graphics::TEXT_PAINT, "")?;
    app.api(
        &Member::new(graphics::TEXT_PAINT, "<init>", "()V"),
        &[paint],
    )?;
    let obtain = Member::new(
        BUILDER,
        "obtain",
        "(Ljava/lang/CharSequence;IILandroid/text/TextPaint;I)Landroid/text/StaticLayout$Builder;",
    );
    let build = Member::new(BUILDER, "build", "()Landroid/text/StaticLayout;");
    let s = app.string("!中🙂e\u{301}\nאב\n")?;
    let pending = app.api(&obtain, &[s, 1, 10, paint, 250])?;
    app.api(
        &Member::new(
            BUILDER,
            "setIncludePad",
            "(Z)Landroid/text/StaticLayout$Builder;",
        ),
        &[pending, 0],
    )?;
    let layout = app.api(&build, &[pending])?;
    assert!(app.api(&build, &[pending]).is_err());
    let rows = &app.graphics.lines[&layout].rows;
    assert_eq!(rows.len(), 3);
    assert_eq!((rows[0].start, rows[0].visible, rows[0].end), (1, 6, 7));
    assert!(rows[1].rtl && rows[1].left > 0.);
    assert_eq!(rows[2].start, 10);
    assert_eq!(rows[0].bottom, rows[1].top);
    let bottom = rows[2].bottom;
    let rtl = Member::new(STATIC, "isRtlCharAt", "(I)Z");
    assert_eq!(app.api(&rtl, &[layout, 3])?, 0);
    assert_eq!(app.api(&rtl, &[layout, 7])?, 1);
    let horizontal = Member::new(STATIC, "getPrimaryHorizontal", "(I)F");
    let x = f32::from_bits(app.api(&horizontal, &[layout, 7])?);
    let y = f32::from_bits(app.api(&horizontal, &[layout, 8])?);
    assert!(x > y);
    assert_eq!(
        app.api(
            &Member::new(STATIC, "getOffsetForHorizontal", "(IF)I"),
            &[layout, 1, y.to_bits()]
        )?,
        8
    );
    let get = Member::new(STATIC, "getLineTop", "(I)I");
    assert_eq!(app.api(&get, &[layout, 3])?, bottom as u32);
    let narrow = app.api(&obtain, &[s, 1, 6, paint, 1])?;
    let narrow = app.api(&build, &[narrow])?;
    assert_eq!(
        app.graphics.lines[&narrow]
            .rows
            .iter()
            .map(|l| (l.start, l.end))
            .collect::<Vec<_>>(),
        [(1, 2), (2, 4), (4, 6)]
    );
    let blank = app.api(&obtain, &[s, 1, 1, paint, 0])?;
    let blank = app.api(&build, &[blank])?;
    assert_eq!(app.graphics.lines[&blank].rows.len(), 1);
    let words = app.string("Test wrap across words")?;
    let limited = app.api(&obtain, &[words, 0, 22, paint, 62])?;
    let truncate = "Landroid/text/TextUtils$TruncateAt;";
    let end = app.static_field(&Member::new(truncate, "END", truncate))? as u32;
    app.api(
        &Member::new(
            BUILDER,
            "setEllipsize",
            "(Landroid/text/TextUtils$TruncateAt;)Landroid/text/StaticLayout$Builder;",
        ),
        &[limited, end],
    )?;
    app.api(
        &Member::new(
            BUILDER,
            "setMaxLines",
            "(I)Landroid/text/StaticLayout$Builder;",
        ),
        &[limited, 1],
    )?;
    let limited = app.api(&build, &[limited])?;
    let row = app.graphics.lines[&limited].rows[0];
    assert!(row.ellipsis_count > 0 && row.advance <= 62. && app.obj(row.text)?.text.ends_with('…'));
    assert_eq!(row.ellipsis_start + row.ellipsis_count, 22);
    Ok(())
}

#[cfg(test)]
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_spans() -> Result<()> {
    let mut app = super::compatibility_tests::fixture()?;
    let ty = "Landroid/text/SpannableString;";
    let text = app.named(ty, "abcd")?;
    let a = app.string("a")?;
    let b = app.string("b")?;
    let c = app.named("Ljava/lang/Object;", "")?;
    let set = Member::new(ty, "setSpan", "(Ljava/lang/Object;III)V");
    let query = Member::new(ty, "getSpans", "(IILjava/lang/Class;)[Ljava/lang/Object;");
    let class = app.class_value("Ljava/lang/String;")?;
    for (id, lo, hi, flags) in [(a, 0, 2, 0), (b, 2, 2, 1 << 16), (c, 2, 4, 0)] {
        app.api(&set, &[text, id, lo, hi, flags])?;
    }
    for (lo, hi, kind, expected) in [
        (0, 2, 0, vec![b, a]),
        (2, 2, 0, vec![b, a, c]),
        (2, 4, class, vec![b]),
    ] {
        let list = app.api(&query, &[text, lo, hi, kind])?;
        assert_eq!(app.obj(list)?.items, expected);
    }
    Ok(())
}
