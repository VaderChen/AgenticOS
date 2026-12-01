//! 將台灣華語與夾雜的英文轉成 PrimeTTS 的音素、聲調和語言編號。
use anyhow::{Context, Result, bail};
use serde::Deserialize;
use std::{
    collections::HashMap,
    env, fs,
    io::{self, BufRead, Write},
    path::Path,
};

const ENGLISH: &str = "AA AE AH AO AW AY B CH D DH EH ER EY F G HH IH IY JH K L M N NG OW OY P R S SH T TH UH UW V W Y Z ZH";
const DIGITS: [char; 10] = ['零', '一', '二', '三', '四', '五', '六', '七', '八', '九'];
#[derive(Deserialize)]
struct Lexicon {
    characters: HashMap<char, String>,
    phrases: HashMap<String, Vec<String>>,
}
type Phone = (u8, u8, u8);
fn syllable(s: &str, phones: &mut Vec<Phone>) {
    let tone = s
        .as_bytes()
        .last()
        .and_then(|b| b.checked_sub(b'0'))
        .filter(|t| *t <= 5)
        .unwrap_or(0);
    let start = phones.len();
    for c in s.chars().filter(|c| ('ㄅ'..='ㄩ').contains(c)) {
        phones.push(((c as u32 - 'ㄅ' as u32 + 4) as u8, tone, 0));
    }
    if phones.len() == start + 1 && s.starts_with(['ㄓ', 'ㄔ', 'ㄕ', 'ㄖ', 'ㄗ', 'ㄘ', 'ㄙ'])
    {
        phones.push((87, tone, 0));
    }
}
fn number(s: &str, individual: bool) -> String {
    let digits: Vec<usize> = s.bytes().map(|b| usize::from(b - b'0')).collect();
    if individual || digits.len() > 12 || digits.first() == Some(&0) {
        return digits.iter().map(|&d| DIGITS[d]).collect();
    }
    let mut out = String::new();
    let mut zero = false;
    let mut group = false;
    for (i, &d) in digits.iter().enumerate() {
        let place = digits.len() - i - 1;
        if d == 0 {
            zero = true;
        } else {
            if zero && !out.is_empty() {
                out.push('零');
            }
            zero = false;
            if !(d == 1 && place % 4 == 1 && out.is_empty()) {
                out.push(DIGITS[d]);
            }
            if let Some(unit) = [None, Some('十'), Some('百'), Some('千')][place % 4] {
                out.push(unit);
            }
            group = true;
        }
        if place % 4 == 0 && group {
            if place >= 4 {
                out.push(if place == 8 { '億' } else { '萬' });
            }
            group = false;
        }
    }
    out
}
fn expand_numbers(s: &str) -> String {
    let mut out = String::new();
    let mut chars = s.char_indices().peekable();
    while let Some((i, c)) = chars.next() {
        if !c.is_ascii_digit() {
            out.push(c);
            continue;
        }
        while chars.next_if(|(_, c)| c.is_ascii_digit()).is_some() {}
        let end = chars.peek().map_or(s.len(), |(i, _)| *i);
        out.push_str(&number(
            &s[i..end],
            out.ends_with('點') && i > 0 && s[..i].ends_with('.'),
        ));
        if s[end..].starts_with('.') && s.as_bytes().get(end + 1).is_some_and(u8::is_ascii_digit) {
            chars.next();
            out.push('點');
        }
    }
    out
}
fn english(word: &str, dict: &HashMap<String, Vec<Phone>>, out: &mut Vec<Phone>) {
    let word = word.to_ascii_lowercase();
    if let Some(phones) = dict.get(&word) {
        out.extend(phones);
        return;
    }
    for ch in word.chars() {
        if let Some(phones) = dict.get(&ch.to_string()) {
            out.extend(phones);
        }
    }
}
fn write_clause(out: &mut impl Write, phones: &mut Vec<Phone>) -> Result<()> {
    if phones
        .iter()
        .any(|(p, _, _)| (4..80).contains(p) || *p == 87)
    {
        for (p, t, l) in phones.drain(..) {
            write!(out, "{p}:{t}:{l} ")?;
        }
        writeln!(out)?;
        out.flush()?;
    } else {
        phones.clear();
    }
    Ok(())
}
fn main() -> Result<()> {
    let dir = env::args_os().nth(1).context("缺少語音詞典路徑")?;
    let dir = Path::new(&dir);
    let lex: Lexicon = serde_json::from_slice(&fs::read(dir.join("lexicon.json"))?)?;
    let longest = lex.phrases.keys().map(String::len).max().unwrap_or(0);
    let mut dict = HashMap::new();
    for line in fs::read_to_string(dir.join("cmudict.dict"))?.lines() {
        let mut fields = line.split_ascii_whitespace();
        let Some(word) = fields.next() else { continue };
        if word.contains('(') {
            continue;
        }
        let mut phones = Vec::new();
        for token in fields.take_while(|s| !s.starts_with('#')) {
            let base = token.trim_end_matches(|c: char| c.is_ascii_digit());
            if let Some(i) = ENGLISH.split_ascii_whitespace().position(|p| p == base) {
                let stress = token[base.len()..].parse().unwrap_or(0);
                phones.push((41 + i as u8, stress, 1));
            }
        }
        dict.insert(word.to_owned(), phones);
    }
    let mut out = io::BufWriter::new(io::stdout().lock());
    for line in io::stdin().lock().lines() {
        let line = expand_numbers(&line?);
        let mut text = line.as_str();
        let mut phones = Vec::new();
        let mut first_clause = true;
        while let Some(c) = text.chars().next() {
            let mut n = c.len_utf8();
            if c.is_ascii_alphabetic() {
                n = text
                    .bytes()
                    .take_while(|b| b.is_ascii_alphabetic() || *b == b'\'')
                    .count();
                english(&text[..n], &dict, &mut phones);
            } else if let Some(reading) = lex.characters.get(&c) {
                let mut end = text.len().min(longest);
                while !text.is_char_boundary(end) {
                    end -= 1;
                }
                let mut phrase = None;
                while end > n {
                    if let Some(found) = lex.phrases.get(&text[..end]) {
                        phrase = Some(found);
                        n = end;
                        break;
                    }
                    end -= 1;
                    while !text.is_char_boundary(end) {
                        end -= 1;
                    }
                }
                if let Some(readings) = phrase {
                    for r in readings {
                        syllable(r, &mut phones);
                    }
                } else {
                    syllable(reading, &mut phones);
                }
            } else {
                let p = match c {
                    '，' | ',' | '、' | '：' | ':' | '；' | ';' => 80,
                    '。' | '.' => 81,
                    '？' | '?' => 82,
                    '！' | '!' => 83,
                    '…' => 84,
                    '-' | '—' => 85,
                    '\'' => 86,
                    _ => 3,
                };
                if !phones.is_empty() && phones.last() != Some(&(p, 0, 0)) {
                    phones.push((p, 0, 0));
                }
                if (81..=84).contains(&p)
                    || (p == 80 && ((first_clause && phones.len() >= 12) || phones.len() > 36))
                {
                    write_clause(&mut out, &mut phones)?;
                    first_clause = false;
                }
            }
            text = &text[n..];
            if phones.len() >= if first_clause { 36 } else { 72 } {
                first_clause = false;
                write_clause(&mut out, &mut phones)?;
            }
        }
        write_clause(&mut out, &mut phones)?;
    }
    if dict.is_empty() {
        bail!("英文讀音詞典為空");
    }
    out.flush()?;
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn numbers_and_taiwan_syllables() {
        assert_eq!(
            expand_numbers("攝氏23.05度、101萬、10001"),
            "攝氏二十三點零五度、一百零一萬、一萬零一"
        );
        let mut phones = Vec::new();
        syllable("ㄕ4", &mut phones);
        assert_eq!(phones.len(), 2);
        assert_eq!(phones[1], (87, 4, 0));
    }
}
