//! 將 RFC 6068 郵件連結轉為內建郵件可以預填的純文字草稿。
use serde::Serialize;

const URI_LIMIT: usize = 4095;

#[derive(Debug, Serialize, PartialEq, Eq)]
pub struct Draft {
    pub to: String,
    pub subject: String,
    pub body: String,
}

pub fn parse(uri: &str) -> Option<Draft> {
    let (scheme, rest) = uri.split_once(':')?;
    if !scheme.eq_ignore_ascii_case("mailto")
        || uri.len() > URI_LIMIT
        || !uri
            .bytes()
            .all(|byte| byte.is_ascii_graphic() && byte != b'#')
    {
        return None;
    }
    let (address, query) = rest.split_once('?').unwrap_or((rest, ""));
    let mut to = if address.is_empty() {
        None
    } else {
        Some(decode(address)?)
    };
    let (mut subject, mut body) = (None, None);
    for field in query.split('&').filter(|field| !field.is_empty()) {
        let (key, value) = field.split_once('=')?;
        let value = decode(value)?;
        let target = match decode(key)?.to_ascii_lowercase().as_str() {
            "to" => &mut to,
            "subject" => &mut subject,
            "body" => &mut body,
            // 內建郵件目前只支援一位收件者，拒絕會遺失收件者的連結。
            "cc" | "bcc" if !value.is_empty() => return None,
            _ => continue,
        };
        if target.replace(value).is_some() {
            return None;
        }
    }
    let to = to.unwrap_or_default();
    let subject = subject.unwrap_or_default();
    let body = body.unwrap_or_default();
    if (!to.is_empty() && !email(&to))
        || subject.encode_utf16().count() > 240
        || subject.chars().any(char::is_control)
        || body
            .chars()
            .any(|ch| ch.is_control() && !matches!(ch, '\r' | '\n' | '\t'))
    {
        return None;
    }
    Some(Draft {
        to,
        subject,
        body: body.replace("\r\n", "\n").replace('\r', "\n"),
    })
}

fn decode(input: &str) -> Option<String> {
    let mut bytes = input.bytes();
    let mut result = Vec::with_capacity(input.len());
    while let Some(byte) = bytes.next() {
        result.push(if byte == b'%' {
            let high = (bytes.next()? as char).to_digit(16)? as u8;
            let low = (bytes.next()? as char).to_digit(16)? as u8;
            high << 4 | low
        } else {
            byte
        });
    }
    String::from_utf8(result).ok()
}

pub(crate) fn email(address: &str) -> bool {
    let Some((name, domain)) = address.rsplit_once('@') else {
        return false;
    };
    !name.is_empty()
        && address.len() <= 254
        && name.len() <= 64
        && name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b".!#$%&'*+-/=?^_`{|}~".contains(&byte))
        && !name.starts_with('.')
        && !name.ends_with('.')
        && !name.contains("..")
        && hostname(domain)
}

pub(crate) fn hostname(host: &str) -> bool {
    !host.is_empty()
        && host.len() <= 253
        && host.split('.').all(|part| {
            !part.is_empty()
                && part.len() <= 63
                && !part.starts_with('-')
                && !part.ends_with('-')
                && part
                    .bytes()
                    .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
        })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_only_supported_fields_and_decodes_once() {
        let draft = parse("MAILTO:?TO=user+tag@example.test&Subject=%E6%B8%AC%E8%A9%A6+%2520&body=a%0D%0Ab%0D%09&from=ignored@example.test").unwrap();
        assert_eq!(draft.to, "user+tag@example.test");
        assert_eq!(draft.subject, "測試+%20");
        assert_eq!(draft.body, "a\nb\n\t");
        assert_eq!(parse("mailto:").unwrap().to, "");
    }

    #[test]
    fn rejects_ambiguous_or_invalid_drafts() {
        for uri in [
            "https://example.test",
            "mailto:bad",
            "mailto:one@example.test,two@example.test",
            "mailto:one@example.test?to=two@example.test",
            "mailto:?subject=a&SUBJECT=b",
            "mailto:?cc=other@example.test",
            "mailto:?bcc=other@example.test",
            "mailto:?subject=a%0D%0ABcc%3Aevil@example.test",
            "mailto:?body=%00",
            "mailto:?body=%FF",
            "mailto:?body=%",
            "mailto:?subject=hello world",
            "mailto:?body=first#second",
        ] {
            assert!(parse(uri).is_none(), "{uri}");
        }
        assert!(parse(&format!("mailto:?subject={}", "a".repeat(241))).is_none());
        assert!(parse(&format!("mailto:?body={}", "a".repeat(4096))).is_none());
    }
}
