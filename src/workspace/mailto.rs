//! 將 RFC 6068 郵件連結轉為內建郵件可以預填的純文字草稿。
use serde::{Deserialize, Serialize};

const URI_LIMIT: usize = 4095;

#[derive(Debug, Default, Deserialize, Serialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Draft {
    pub to: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub cc: String,
    pub subject: String,
    pub body: String,
}

pub(crate) fn recipients(to: &str) -> Option<Vec<&str>> {
    if to.len() > 2048 || to.chars().any(char::is_control) {
        return None;
    }
    let list: Vec<_> = to.split(',').map(str::trim).collect();
    (list.len() <= 20 && list.iter().all(|address| email(address))).then_some(list)
}

pub(crate) struct Recipients<'a> {
    pub to: Vec<&'a str>,
    pub cc: Vec<&'a str>,
    pub bcc: Vec<&'a str>,
}

impl<'a> Recipients<'a> {
    pub fn parse(to: &'a str, cc: &'a str, bcc: &'a str) -> Option<Self> {
        fn field(raw: &str) -> Option<Vec<&str>> {
            if raw.is_empty() { Some(Vec::new()) } else { recipients(raw) }
        }
        let result = Self { to: field(to)?, cc: field(cc)?, bcc: field(bcc)? };
        let mut seen = std::collections::HashSet::new();
        for address in result.envelope() {
            if !seen.insert(address.to_ascii_lowercase()) || seen.len() > 20 {
                return None;
            }
        }
        Some(result)
    }

    pub fn envelope(&self) -> impl Iterator<Item = &'a str> + '_ {
        self.to.iter().chain(&self.cc).chain(&self.bcc).copied()
    }
}

fn normalized(mut draft: Draft) -> Option<Draft> {
    let recipients = Recipients::parse(&draft.to, &draft.cc, "")?;
    let (to, cc) = (recipients.to.join(","), recipients.cc.join(","));
    draft.to = to;
    draft.cc = cc;
    if draft.subject.encode_utf16().count() > 240
        || draft.subject.chars().any(char::is_control)
        || draft
            .body
            .chars()
            .any(|c| c.is_control() && !matches!(c, '\r' | '\n' | '\t'))
    {
        return None;
    }
    draft.body = draft.body.replace("\r\n", "\n").replace('\r', "\n");
    Some(draft)
}

fn encode(value: &str, address: bool) -> String {
    const HEX: &[u8] = b"0123456789ABCDEF";
    let mut result = String::new();
    for b in value.bytes() {
        if b.is_ascii_alphanumeric() || b"-._~".contains(&b) || (address && b"@,".contains(&b)) {
            result.push(b as char);
        } else {
            result.push('%');
            result.push(HEX[(b >> 4) as usize] as char);
            result.push(HEX[(b & 15) as usize] as char);
        }
    }
    result
}

/// 與桌面網址入口共用欄位及長度限制。正文在 URI 中使用 CRLF。
pub fn link(request: &str) -> anyhow::Result<String> {
    use anyhow::{Context, ensure};
    ensure!(request.len() <= 32768, "草稿要求過長");
    let input: Draft = serde_json::from_str(request)
        .map_err(|_| anyhow::anyhow!("請提供 to、cc、subject、body 字串，不接受其他欄位"))?;
    let draft = normalized(input).context("收件者、主旨或正文格式錯誤")?;
    let mut uri = format!("mailto:{}", encode(&draft.to, true));
    let mut separator = '?';
    for (name, value) in [
        ("cc", draft.cc),
        ("subject", draft.subject),
        ("body", draft.body.replace('\n', "\r\n")),
    ] {
        if !value.is_empty() {
            uri.push(separator);
            uri.push_str(name);
            uri.push('=');
            uri.push_str(&encode(&value, name == "cc"));
            separator = '&';
        }
    }
    ensure!(
        uri.len() <= URI_LIMIT,
        "編碼後的郵件連結超過 4095 位元組，請縮短內容"
    );
    Ok(uri)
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
    let (mut cc, mut subject, mut body) = (None, None, None);
    for field in query.split('&').filter(|field| !field.is_empty()) {
        let (key, value) = field.split_once('=')?;
        let value = decode(value)?;
        let target = match decode(key)?.to_ascii_lowercase().as_str() {
            "to" => &mut to,
            "cc" => &mut cc,
            "subject" => &mut subject,
            "body" => &mut body,
            // 密件副本只接受撰寫畫面輸入，避免出現在可分享的連結。
            "bcc" if !value.is_empty() => return None,
            _ => continue,
        };
        if target.replace(value).is_some() {
            return None;
        }
    }
    let to = to.unwrap_or_default();
    normalized(Draft {
        to,
        cc: cc.unwrap_or_default(),
        subject: subject.unwrap_or_default(),
        body: body.unwrap_or_default(),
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

#[cfg(target_os = "linux")]
pub(crate) fn compose(
    raw: &str,
    until: Option<std::time::Instant>,
    stop: Option<&std::sync::atomic::AtomicBool>,
) -> anyhow::Result<serde_json::Value> {
    use serde_json::json;
    use std::time::{Duration, Instant};
    let skipped = |error: &str| json!({"error":error,"execution_state":"not_dispatched","dispatched":false,"sent":false});
    if let Err(e) = link(raw) {
        return Ok(skipped(&e.to_string()));
    }
    let Ok((mut command, _)) = crate::desktop::desktop_account::command() else {
        return Ok(skipped("desktop_account_unavailable"));
    };
    command.args(["--mail", "--compose"]);
    let deadline = Instant::now() + Duration::from_secs(8);
    let result = crate::process::bounded_output(
        &mut command,
        raw.as_bytes(),
        stop,
        4096,
        Some(until.map_or(deadline, |t| t.min(deadline))),
    );
    match result {
        Ok((status, bytes)) if status.success() => {
            if let Ok(reply) = serde_json::from_slice::<serde_json::Value>(&bytes)
                && reply["sent"] == false
                && (reply["desktop_acknowledged"] == true || reply["error"].is_string())
            {
                return Ok(reply);
            }
        }
        Err(e) if e.is::<crate::process::BeforeSpawn>() => {
            return Ok(skipped("desktop_mail_unavailable"));
        }
        _ => (),
    }
    Ok(
        json!({"error":"desktop_mail_request_unconfirmed","execution_state":"outcome_unknown","sent":false,"hint":"請先核對郵件視窗，不要自動重送。"}),
    )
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
    fn draft_link_roundtrip_and_limits() {
        let request = serde_json::json!({"to":"one+tag@example.test, two@example.test","subject":"中文 &?#%","body":"一\r二\r\n三\n&bcc=other"});
        let uri = link(&request.to_string()).unwrap();
        assert!(uri.contains("%0D%0A") && !uri.contains("&bcc"));
        let draft = parse(&uri).unwrap();
        assert_eq!(draft.to, "one+tag@example.test,two@example.test");
        assert_eq!(draft.subject, "中文 &?#%");
        assert_eq!(draft.body, "一\n二\n三\n&bcc=other");
        assert_eq!(
            parse("mailto:one@example.test,two@example.test")
                .unwrap()
                .to,
            "one@example.test,two@example.test"
        );
        for value in [
            serde_json::json!({"to":vec!["a@b.test";21].join(",")}),
            serde_json::json!({"subject":"x\r\nBcc: y"}),
            serde_json::json!({"body":"中".repeat(500)}),
            serde_json::json!({"bcc":"hidden@example.test"}),
            serde_json::json!({"op":"send"}),
        ] {
            assert!(link(&value.to_string()).is_err());
        }
    }

    #[test]
    fn copied_recipients_roundtrip_and_share_the_limit() {
        let raw = r#"{"to":"a@example.test","cc":"b+tag@example.test, c@example.test"}"#;
        let uri = link(raw).unwrap();
        assert_eq!(uri, "mailto:a@example.test?cc=b%2Btag@example.test,c@example.test");
        assert_eq!(parse(&uri).unwrap().cc, "b+tag@example.test,c@example.test");
        let many = (0..19).map(|n| format!("{n}@example.test")).collect::<Vec<_>>().join(",");
        assert!(Recipients::parse(&many, "b@example.test", "").is_some());
        assert!(Recipients::parse(&many, "b@example.test", "c@example.test").is_none());
        assert!(Recipients::parse("", "a@example.test", "A@example.test").is_none());
    }

    #[test]
    fn rejects_ambiguous_or_invalid_drafts() {
        for uri in [
            "https://example.test",
            "mailto:bad",
            "mailto:one@example.test,,two@example.test",
            "mailto:one@example.test,%0Atwo@example.test",
            "mailto:one@example.test?to=two@example.test",
            "mailto:?subject=a&SUBJECT=b",
            "mailto:?cc=other@example.test&CC=a@example.test",
            "mailto:one@example.test?cc=ONE@example.test",
            "mailto:?cc=a@example.test%0D%0ABcc%3Ab@example.test",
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
