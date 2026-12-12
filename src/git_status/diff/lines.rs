//! 從 Git 的統一差異讀取每行在比較兩側的位置。
#[derive(Default)]
pub(super) struct Position {
    pub(super) old: Option<u64>,
    pub(super) new: Option<u64>,
}

#[derive(Default)]
struct Range {
    line: u64,
    remaining: u64,
}

impl Range {
    fn parse(token: &str, sign: char) -> Option<Self> {
        let value = token.strip_prefix(sign)?;
        let (line, count) = value.split_once(',').unwrap_or((value, "1"));
        Some(Self {
            line: line.parse().ok()?,
            remaining: count.parse().ok()?,
        })
    }

    fn advance(&mut self) -> Option<u64> {
        if self.remaining == 0 || self.line == 0 {
            return None;
        }
        let line = self.line;
        self.line = line.checked_add(1)?;
        self.remaining -= 1;
        Some(line)
    }
}

struct Hunk {
    parents: usize,
    old: Option<Range>,
    new: Range,
}

impl Hunk {
    fn parse(line: &[u8]) -> Option<Self> {
        // 行尾的函式名稱可能不是 UTF-8，只驗證行號和分隔記號。
        let mut fields = line.split(|&byte| byte == b' ');
        let marker = fields.next()?;
        let parents = marker.len().checked_sub(1)?;
        if parents == 0 || !marker.iter().all(|&byte| byte == b'@') {
            return None;
        }
        let mut old = None;
        for _ in 0..parents {
            old = Some(Range::parse(
                std::str::from_utf8(fields.next()?).ok()?,
                '-',
            )?);
        }
        let new = Range::parse(std::str::from_utf8(fields.next()?).ok()?, '+')?;
        if fields.next()? != marker {
            return None;
        }
        Some(Self {
            parents,
            old: old.filter(|_| parents == 1),
            new,
        })
    }

    fn row(&mut self, line: &[u8]) -> (&'static str, Position) {
        let Some(prefix) = line.get(..self.parents) else {
            return ("header", Position::default());
        };
        if prefix.iter().any(|b| !matches!(b, b' ' | b'+' | b'-')) {
            return ("header", Position::default());
        }
        let deleted = prefix.contains(&b'-');
        let added = prefix.contains(&b'+');
        let old = if !added {
            self.old.as_mut().and_then(Range::advance)
        } else {
            None
        };
        let new = if !deleted { self.new.advance() } else { None };
        let kind = if deleted {
            "deletion"
        } else if added {
            "addition"
        } else {
            "context"
        };
        (kind, Position { old, new })
    }
}

#[derive(Default)]
pub(super) struct Rows {
    hunk: Option<Hunk>,
}

impl Rows {
    pub(super) fn read(&mut self, raw: &[u8]) -> (&'static str, Position) {
        if raw.starts_with(b"@@") {
            self.hunk = Hunk::parse(raw);
            return ("hunk", Position::default());
        }
        if raw.starts_with(b"diff --") {
            self.hunk = None;
        }
        self.hunk
            .as_mut()
            .map_or(("header", Position::default()), |hunk| hunk.row(raw))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn counts_both_sides_and_ignores_end_of_line_marker() {
        let mut hunk = Rows::default();
        for (text, expected) in [
            (b"@@ -25,3 +41,2 @@ plain".as_slice(), ("hunk", None, None)),
            (b" old", ("context", Some(25), Some(41))),
            (b"-gone", ("deletion", Some(26), None)),
            (b"-gone too", ("deletion", Some(27), None)),
            (b"+new", ("addition", None, Some(42))),
            (b"\\ No newline at end of file", ("header", None, None)),
            (b"@@ -0,0 +81 @@ \xff", ("hunk", None, None)),
            (b"+inserted", ("addition", None, Some(81))),
        ] {
            let (kind, line) = hunk.read(text);
            assert_eq!((kind, line.old, line.new), expected);
        }
    }

    #[test]
    fn combined_diff_has_one_result_line_for_each_retained_row() {
        let mut hunk = Rows::default();
        for (text, expected) in [
            (b"@@@ -1,3 -1,3 +1,4 @@@".as_slice(), ("hunk", None)),
            (b"  base", ("context", Some(1))),
            (b"- first old", ("deletion", None)),
            (b" -second old", ("deletion", None)),
            (b"++new for both", ("addition", Some(2))),
            (b"+ second parent", ("addition", Some(3))),
            (b"  end", ("context", Some(4))),
            (b"diff --git a/b b/b", ("header", None)),
        ] {
            let (kind, line) = hunk.read(text);
            assert_eq!((kind, line.new), expected);
            assert!(line.old.is_none());
        }
    }
}
