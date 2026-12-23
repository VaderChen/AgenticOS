//! Java Pattern 與主機正規表示式的交集。回傳的位置使用 Java 的 UTF-16 單位。
use super::*;

// UCD 13.0 的區塊名稱忽略大小寫、連字號、底線及空白。以碼位區間
// 保留未指派字元，和只按文字系統 (Script) 或一般類別分類的結果不同。
fn block_key(name: &str) -> String {
    let key: String = name
        .bytes()
        .filter(|b| !b.is_ascii_whitespace() && !matches!(*b, b'_' | b'-'))
        .map(|b| b.to_ascii_lowercase() as char)
        .collect();
    // Java Character.UnicodeBlock 保留早期採用的區塊名稱。
    match key.as_str() {
        "greek" => "greekandcoptic".into(),
        "combiningmarksforsymbols" => "combiningdiacriticalmarksforsymbols".into(),
        "cyrillicsupplementary" => "cyrillicsupplement".into(),
        _ => key,
    }
}
fn unicode_blocks(expr: &str) -> String {
    use std::sync::LazyLock;
    static BLOCKS: LazyLock<HashMap<String, (&str, &str)>> = LazyLock::new(|| {
        include_str!("unicode/Blocks.txt")
            .lines()
            .filter(|l| !l.starts_with('#'))
            .filter_map(|line| {
                let (range, name) = line.split_once(';')?;
                let (lo, hi) = range.split_once("..")?;
                Some((block_key(name), (lo, hi)))
            })
            .collect()
    });
    let mut out = String::with_capacity(expr.len());
    let mut rest = expr;
    while let Some(i) = rest.find('\\') {
        out.push_str(&rest[..i]);
        rest = &rest[i + 1..];
        let Some(escape) = rest.chars().next() else {
            out.push('\\');
            break;
        };
        rest = &rest[escape.len_utf8()..];
        if matches!(escape, 'p' | 'P')
            && let Some(p) = rest.strip_prefix('{')
            && let Some((prop, tail)) = p.split_once('}')
            && let Some(block) = prop
                .strip_prefix("In")
                .or_else(|| prop.strip_prefix("blk="))
                .or_else(|| prop.strip_prefix("block="))
            && let Some(&(lo, hi)) = BLOCKS.get(&block_key(block))
        {
            // UTF-8 字串沒有獨立代理碼位。
            if matches!(lo, "D800" | "DB80" | "DC00") {
                out.push_str(if escape == 'p' { r"[^\s\S]" } else { r"[\s\S]" });
            } else {
                let neg = if escape == 'P' { "^" } else { "" };
                out.push_str(&format!(r"[{neg}\x{{{lo}}}-\x{{{hi}}}]"));
            }
            rest = tail;
        } else if escape.is_ascii_punctuation() || escape.is_whitespace() {
            // Java 可用反斜線將標點當成一般字元。十六進位表示法在字元集合
            // 內外與 COMMENTS 模式下都不會變成邊界、集合運算或註解。
            out.push_str(&format!(r"\x{{{:x}}}", escape as u32));
        } else {
            out.push('\\');
            out.push(escape);
        }
    }
    out.push_str(rest);
    out
}

impl App {
    fn regex(&mut self, expr: &str, flags: u32, op: &str) -> Result<regex::Regex> {
        let key = format!("{flags}:{op}:{expr}");
        if let Some(re) = self.patterns.get(&key) {
            return Ok(re.clone());
        }
        ensure!(expr.len() <= 4096, "正規表示式大小或數量超限");
        // Android 預設依 Unicode 比較大小寫。LITERAL 模式跳脫中繼字元。
        let literal = flags & 16 != 0;
        let source = if literal {
            regex::escape(expr)
        } else {
            unicode_blocks(expr)
        };
        let source = match op {
            "matches" => format!(r"\A(?:{source})\z"),
            "lookingAt" => format!(r"\A(?:{source})"),
            _ => source,
        };
        let mut builder = regex::RegexBuilder::new(&source);
        builder
            .case_insensitive(flags & 2 != 0)
            .ignore_whitespace(!literal && flags & 4 != 0)
            .multi_line(!literal && flags & 8 != 0)
            .dot_matches_new_line(!literal && flags & 32 != 0)
            .dfa_size_limit(128 * 1024);
        // 重複的 Unicode 字元類可能展開為大型狀態表。以每次編譯的大小上限計費，
        // 保持原有 64 × 256 KiB 的快取總預算，避免改變字元類的意義。
        let mut limit = 256 * 1024;
        let re = loop {
            if self.patterns.len() >= 64 || self.pattern_budget + limit > 16 * 1024 * 1024 {
                self.patterns.clear();
                self.pattern_budget = 0;
            }
            match builder.size_limit(limit).build() {
                Ok(re) => break re,
                Err(regex::Error::CompiledTooBig(_)) if limit < 4 * 1024 * 1024 => limit *= 2,
                Err(e) => return Err(e).context("主機不支援此正規表示式"),
            }
        };
        self.pattern_budget += limit;
        self.patterns.insert(key, re.clone());
        Ok(re)
    }
    fn expand_replacement<'s>(
        &mut self,
        output: &mut String,
        template: &str,
        re: &regex::Regex,
        count: usize,
        lookup: impl Fn(usize) -> Option<&'s str>,
    ) -> Result<()> {
        let mut chars = template.chars().peekable();
        while let Some(c) = chars.next() {
            match c {
                '\\' => {
                    let Some(escaped) = chars.next() else {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "缺少跳脫字元");
                    };
                    output.push(escaped)
                }
                '$' => {
                    let group = match chars.next() {
                        Some('{') => {
                            let mut name = String::new();
                            loop {
                                match chars.next() {
                                    Some('}') => break,
                                    Some(c) if c.is_ascii_alphanumeric() => name.push(c),
                                    _ => {
                                        return self.exception(
                                            "Ljava/lang/IllegalArgumentException;",
                                            "無效的群組名稱",
                                        );
                                    }
                                }
                            }
                            let Some(i) = re.capture_names().position(|n| n == Some(name.as_str()))
                            else {
                                return self.exception(
                                    "Ljava/lang/IllegalArgumentException;",
                                    "找不到群組",
                                );
                            };
                            i
                        }
                        Some(n) if n.is_ascii_digit() => {
                            let mut i = n as usize - '0' as usize;
                            while let Some(&digit) = chars.peek().filter(|d| d.is_ascii_digit()) {
                                let next = i * 10 + (digit as usize - '0' as usize);
                                if next >= count {
                                    break;
                                }
                                i = next;
                                chars.next();
                            }
                            if i >= count {
                                return self.exception(
                                    "Ljava/lang/IndexOutOfBoundsException;",
                                    "群組超出範圍",
                                );
                            }
                            i
                        }
                        _ => {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "無效的群組參照",
                            );
                        }
                    };
                    if let Some(g) = lookup(group) {
                        output.push_str(g)
                    }
                }
                _ => output.push(c),
            }
            ensure!(output.len() <= STREAM_TEXT_LIMIT, "替換後的字串過長");
        }
        Ok(())
    }
    fn regex_replace(
        &mut self,
        id: u32,
        pattern: u32,
        replacement: u32,
        first: bool,
    ) -> Result<u32> {
        if pattern == 0 || replacement == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少樣式或替換文字");
        }
        let source = self.obj(pattern)?;
        let re = self.regex(&source.text.clone(), source.scalar as u32, "find")?;
        let matcher = self.obj(id)?.ty == "Ljava/util/regex/Matcher;";
        let value = self.obj(id)?.text.clone();
        let template = self.obj(replacement)?.text.clone();
        let mut output = String::new();
        let (mut pos, mut last) = (0, 0);
        let mut work = 0usize;
        let mut result = vec![];
        while pos <= value.len() {
            let Some(groups) = re.captures_at(&value, pos) else {
                break;
            };
            let entire = groups.get(0).context("比對結果無效")?;
            work = work.saturating_add(template.len() + groups.len());
            ensure!(work <= 4 * STREAM_TEXT_LIMIT, "正規表示式替換工作量過大");
            output.push_str(&value[last..entire.start()]);
            self.expand_replacement(&mut output, &template, &re, groups.len(), |i| {
                groups.get(i).map(|g| g.as_str())
            })?;
            last = entire.end();
            pos = if entire.is_empty() {
                last + value[last..].chars().next().map_or(1, char::len_utf8)
            } else {
                last
            };
            if first {
                if matcher {
                    for entry in groups.iter() {
                        result.extend(
                            entry.map_or([u32::MAX; 2], |g| [g.start() as u32, g.end() as u32]),
                        );
                    }
                }
                break;
            }
        }
        if matcher {
            let state = self.obj_mut(id)?;
            state.scalar = if result.is_empty() {
                value.len() + 1
            } else {
                pos
            } as u64;
            state.id = last as u32;
            state.items = result
        }
        if !matcher && work == 0 {
            return Ok(id);
        }
        output.push_str(&value[last..]);
        self.string(&output)
    }
    pub fn pattern(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let arg = |i: usize| args.get(i).copied().context("正規表示式參數不足");
        let this = arg(0)?;
        match (m.name.as_str(), m.sig.as_str()) {
            (
                "split",
                "(Ljava/lang/String;)[Ljava/lang/String;"
                | "(Ljava/lang/String;I)[Ljava/lang/String;"
                | "(Ljava/lang/CharSequence;)[Ljava/lang/String;"
                | "(Ljava/lang/CharSequence;I)[Ljava/lang/String;",
            ) => {
                let (pattern, input, flags) = if m.owner == "Ljava/util/regex/Pattern;" {
                    (this, arg(1)?, self.obj(this)?.scalar as u32)
                } else {
                    (arg(1)?, this, 0)
                };
                if pattern == 0 || input == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少分割樣式或輸入文字");
                }
                let regex = self.regex(&self.obj(pattern)?.text.clone(), flags, "find")?;
                let value = self.text(input)?;
                let limit = args.get(2).copied().unwrap_or(0) as i32;
                let mut parts = vec![];
                let mut prev = 0;
                for found in regex.find_iter(&value) {
                    if found.end() == 0 {
                        continue;
                    }
                    if limit > 0 && parts.len() + 1 >= limit as usize {
                        break;
                    }
                    ensure!(parts.len() < 65536, "分割結果過多");
                    parts.push(&value[prev..found.start()]);
                    prev = found.end();
                }
                parts.push(&value[prev..]);
                if limit == 0 && prev != 0 {
                    while parts.last() == Some(&"") {
                        parts.pop();
                    }
                }
                let id = self.array("[Ljava/lang/String;", parts.len())?;
                for (i, text) in parts.into_iter().enumerate() {
                    let item = self.string(text)?;
                    self.obj_mut(id)?.items[i] = item;
                }
                Ok(id)
            }
            (
                "compile",
                "(Ljava/lang/String;)Ljava/util/regex/Pattern;"
                | "(Ljava/lang/String;I)Ljava/util/regex/Pattern;",
            ) => {
                if this == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少正規表示式");
                }
                let flags = args.get(1).copied().unwrap_or_default();
                if flags & !0x1ff != 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "無效的正規表示式旗標",
                    );
                }
                if flags & 128 != 0 {
                    return self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "未支援 CANON_EQ",
                    );
                }
                let expr = self.obj(this)?.text.clone();
                self.regex(&expr, flags, "find")?;
                let id = self.named("Ljava/util/regex/Pattern;", &expr)?;
                self.obj_mut(id)?.scalar = flags.into();
                Ok(id)
            }
            ("pattern" | "toString", "()Ljava/lang/String;")
                if m.owner == "Ljava/util/regex/Pattern;" =>
            {
                self.string(&self.obj(this)?.text.clone())
            }
            ("pattern", "()Ljava/util/regex/Pattern;") => Ok(self.obj(this)?.listener),
            ("flags", "()I") => Ok(self.obj(this)?.scalar as u32),
            (
                "matches",
                "(Ljava/lang/String;Ljava/lang/CharSequence;)Z" | "(Ljava/lang/String;)Z",
            ) => {
                let (expr, input) = if m.owner == "Ljava/lang/String;" {
                    (arg(1)?, this)
                } else {
                    (this, arg(1)?)
                };
                if expr == 0 || input == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少字串");
                }
                let re = self.regex(&self.obj(expr)?.text.clone(), 0, "matches")?;
                Ok(re.is_match(&self.obj(input)?.text).into())
            }
            (
                op @ ("replaceAll" | "replaceFirst"),
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
            ) => self.regex_replace(this, arg(1)?, arg(2)?, op == "replaceFirst"),
            (op @ ("replaceAll" | "replaceFirst"), "(Ljava/lang/String;)Ljava/lang/String;") => {
                self.regex_replace(
                    this,
                    self.obj(this)?.listener,
                    arg(1)?,
                    op == "replaceFirst",
                )
            }
            ("quoteReplacement", "(Ljava/lang/String;)Ljava/lang/String;") => {
                let escaped = self
                    .obj(this)?
                    .text
                    .replace('\\', "\\\\")
                    .replace('$', "\\$");
                self.string(&escaped)
            }
            ("groupCount", "()I") => {
                let p = self.obj(self.obj(this)?.listener)?;
                Ok(self
                    .regex(&p.text.clone(), p.scalar as u32, "find")?
                    .captures_len() as u32
                    - 1)
            }
            (op @ ("appendReplacement" | "appendTail"), sig)
                if matches!(
                    sig,
                    "(Ljava/lang/StringBuffer;Ljava/lang/String;)Ljava/util/regex/Matcher;"
                        | "(Ljava/lang/StringBuilder;Ljava/lang/String;)Ljava/util/regex/Matcher;"
                        | "(Ljava/lang/StringBuffer;)Ljava/lang/StringBuffer;"
                        | "(Ljava/lang/StringBuilder;)Ljava/lang/StringBuilder;"
                ) =>
            {
                let target = arg(1)?;
                if target == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少文字緩衝區");
                }
                let state = self.obj(this)?;
                // 上一次附加的結尾與下一次搜尋的起點分開保存，零長度匹配也不能吃掉字元。
                let start = state.id as usize;
                let replacing = op == "appendReplacement";
                let mut out;
                let end;
                if replacing {
                    if state.items.len() < 2 {
                        return self
                            .exception("Ljava/lang/IllegalStateException;", "尚未找到匹配項目");
                    }
                    let pos = state.items.clone();
                    end = pos[1];
                    let value = state.text.clone();
                    out = value
                        .get(start..pos[0] as usize)
                        .context("替換範圍越界")?
                        .to_owned();
                    let src = self.obj(state.listener)?;
                    let re = self.regex(&src.text.clone(), src.scalar as u32, "find")?;
                    let template = arg(2)?;
                    if template == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少替換文字");
                    }
                    self.expand_replacement(
                        &mut out,
                        &self.obj(template)?.text.clone(),
                        &re,
                        pos.len() / 2,
                        |i| value.get(pos[i * 2] as usize..pos[2 * i + 1] as usize),
                    )?;
                } else {
                    out = state.text.get(start..).context("附加範圍越界")?.to_owned();
                    end = state.id;
                }
                let text = self.string(&out)?;
                let ty = self.obj(target)?.ty.clone();
                ensure!(
                    matches!(
                        ty.as_str(),
                        "Ljava/lang/StringBuilder;" | "Ljava/lang/StringBuffer;"
                    ),
                    "需要文字緩衝區"
                );
                self.api(
                    &Member::new(&ty, "append", &format!("(Ljava/lang/String;){ty}")),
                    &[target, text],
                )?;
                self.obj_mut(this)?.id = end;
                Ok(if replacing { this } else { target })
            }
            ("find", "(I)Z") => {
                let offset = arg(1)? as usize;
                let s = &self.obj(this)?.text;
                let mut total = 0;
                let mut byte = 0;
                for ch in s.chars() {
                    if total >= offset {
                        break;
                    }
                    total += ch.len_utf16();
                    byte += ch.len_utf8();
                }
                if total != offset {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "字串起點越界");
                }
                let state = self.obj_mut(this)?;
                state.id = 0;
                state.scalar = byte as u64;
                self.pattern(
                    &Member::new("Ljava/util/regex/Matcher;", "find", "()Z"),
                    &[this],
                )
            }
            ("reset", "()Ljava/util/regex/Matcher;") => {
                let state = self.obj_mut(this)?;
                state.items.clear();
                state.id = 0;
                state.scalar = 0;
                Ok(this)
            }
            ("matcher", "(Ljava/lang/CharSequence;)Ljava/util/regex/Matcher;") => {
                let id = self.named(
                    "Ljava/util/regex/Matcher;",
                    &self.obj(arg(1)?)?.text.clone(),
                )?;
                self.obj_mut(id)?.listener = this;
                Ok(id)
            }
            (op @ ("find" | "matches" | "lookingAt"), "()Z") => {
                let owner = self.obj(this)?.listener;
                let pattern = self.obj(owner)?;
                let re = self.regex(&pattern.text.clone(), pattern.scalar as u32, op)?;
                let state = self.obj_mut(this)?;
                let start = if op == "find" {
                    state.scalar as usize
                } else {
                    0
                };
                state.items.clear();
                if start > state.text.len() {
                    return Ok(0);
                }
                let Some(captures) = re.captures_at(&state.text, start) else {
                    state.scalar = if op == "find" {
                        state.text.len() as u64 + 1
                    } else {
                        0
                    };
                    return Ok(0);
                };
                let whole = captures.get(0).context("缺少比對結果")?;
                state.scalar = if whole.is_empty() {
                    whole.end()
                        + state.text[whole.end()..]
                            .chars()
                            .next()
                            .map(char::len_utf8)
                            .unwrap_or(1)
                } else {
                    whole.end()
                } as u64;
                for group in captures.iter() {
                    state.items.extend(
                        group.map_or([u32::MAX; 2], |g| [g.start() as u32, g.end() as u32]),
                    );
                }
                Ok(1)
            }
            (name @ ("group" | "start" | "end"), _) => {
                let state = self.obj(this)?;
                let at = args.get(1).copied().unwrap_or_default() as usize * 2;
                let pair = state.items.get(at..at + 2).context("無有效的比對群組")?;
                if pair[0] == u32::MAX {
                    return Ok(if name == "group" { 0 } else { u32::MAX });
                }
                let (s, e) = (pair[0] as usize, pair[1] as usize);
                if name == "group" {
                    let text = state.text.get(s..e).context("比對群組越界")?.to_owned();
                    return self.string(&text);
                }
                Ok(state
                    .text
                    .get(..if name == "start" { s } else { e })
                    .context("比對位置越界")?
                    .encode_utf16()
                    .count() as u32)
            }
            _ => bail!("尚未支援此正規表示式操作"),
        }
    }
}
