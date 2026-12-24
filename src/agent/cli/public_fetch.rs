//! 有上限的公開網頁讀取。每一跳各自查驗網址及解析結果，不使用 curl 的自動轉址。
use super::{MAX_TEXT_BYTES, configure_curl};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    process::Command,
    sync::{LazyLock, atomic::AtomicBool},
    time::{Duration, Instant},
};
use url::Url;

const PREFIX: usize = 256 * 1024;
const REDIRECTS: usize = 3;

fn capture(
    cmd: &mut Command,
    stop: Option<&AtomicBool>,
    deadline: Instant,
) -> Result<(Vec<u8>, bool)> {
    let mut bytes = Vec::new();
    let mut truncated = false;
    let result = crate::process::observe_output(
        cmd,
        &[],
        stop,
        2 * PREFIX as u64,
        Some(deadline),
        |chunk| {
            let count = chunk.len().min(PREFIX - bytes.len());
            bytes.extend_from_slice(&chunk[..count]);
            if count < chunk.len() {
                truncated = true;
                anyhow::bail!("已取得網頁預覽");
            }
            Ok(())
        },
    );
    if !truncated {
        let status = result?;
        ensure!(status.success(), "curl 讀取失敗，{status}");
    }
    Ok((bytes, truncated))
}

struct Page<'a> {
    status: u16,
    location: Option<String>,
    mime: String,
    body: &'a [u8],
}

fn parse(bytes: &[u8]) -> Result<Page<'_>> {
    parse_partial(bytes)?.context("HTTP 標頭不完整")
}

fn parse_partial(mut bytes: &[u8]) -> Result<Option<Page<'_>>> {
    loop {
        let Some(end) = bytes.windows(4).position(|b| b == b"\r\n\r\n") else {
            return Ok(None);
        };
        let header = String::from_utf8_lossy(&bytes[..end]);
        bytes = &bytes[end + 4..];
        let mut lines = header.lines();
        let mut line = lines.next().context("缺少 HTTP 回應")?.split_whitespace();
        ensure!(
            line.next().is_some_and(|v| v.starts_with("HTTP/")),
            "無效的 HTTP 回應"
        );
        let status: u16 = line.next().context("缺少 HTTP 狀態碼")?.parse()?;
        if (100..200).contains(&status) {
            continue;
        }
        let mut page = Page {
            status,
            location: None,
            mime: String::new(),
            body: bytes,
        };
        for field in lines {
            let Some((name, value)) = field.split_once(':') else {
                continue;
            };
            if name.eq_ignore_ascii_case("location") {
                ensure!(page.location.is_none(), "重複的轉址欄位");
                page.location = Some(value.trim().to_owned());
            } else if name.eq_ignore_ascii_case("content-type") {
                page.mime = value
                    .split(';')
                    .next()
                    .unwrap_or("")
                    .trim()
                    .to_ascii_lowercase();
            }
        }
        return Ok(Some(page));
    }
}

fn preview(page: &Page<'_>, partial: bool, hops: usize) -> Result<Value> {
    let mime = page.mime.as_str();
    let text = mime.is_empty()
        || mime.starts_with("text/")
        || mime.ends_with("+json")
        || mime.ends_with("+xml")
        || matches!(
            mime,
            "application/json" | "application/xml" | "application/javascript"
        );
    if !text || page.body.contains(&0) {
        return Ok(
            json!({"http_status":page.status,"error":"non_text_response","content_type":mime}),
        );
    }
    let source = String::from_utf8_lossy(page.body);
    let html = matches!(mime, "text/html" | "application/xhtml+xml");
    if html
        && [
            "Unfortunately, bots",
            "cf-chl-",
            "g-recaptcha-response",
            "Verify you are human",
        ]
        .iter()
        .any(|marker| source.contains(marker))
    {
        return Ok(
            json!({"http_status":page.status,"error":"verification_required","redirects":hops}),
        );
    }
    let mut body = source.into_owned();
    if html && (partial || body.len() > MAX_TEXT_BYTES) {
        static SKIP: LazyLock<regex::Regex> = LazyLock::new(|| {
            regex::Regex::new(
            r"(?is)<script\b[^>]*>.*?(?:</script\s*>|\z)|<style\b[^>]*>.*?(?:</style\s*>|\z)|<!--.*?(?:-->|\z)|<[^>]+>"
        ).unwrap()
        });
        body = SKIP
            .replace_all(&body, " ")
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" ");
    }
    let truncated = partial || body.len() > MAX_TEXT_BYTES;
    body.truncate(body.floor_char_boundary(MAX_TEXT_BYTES));
    let mut result =
        json!({"http_status":page.status,"body":body,"truncated":truncated,"redirects":hops});
    if page.status >= 400 {
        result["error"] = json!("http_error");
    }
    Ok(result)
}

fn follow_with(
    raw: &str,
    finish: impl Fn(&Page<'_>, bool, usize) -> Result<Value>,
    mut get: impl FnMut(&str) -> Result<(Url, Vec<u8>, bool)>,
) -> Result<Value> {
    let mut next = raw.to_owned();
    let mut seen = std::collections::HashSet::new();
    for hops in 0..=REDIRECTS {
        ensure!(seen.insert(next.clone()), "網頁轉址循環");
        let (base, bytes, partial) = get(&next)?;
        let page = parse(&bytes)?;
        if !matches!(page.status, 301 | 302 | 303 | 307 | 308) {
            return finish(&page, partial, hops);
        }
        ensure!(hops < REDIRECTS, "網頁轉址次數超過上限");
        let location = page
            .location
            .filter(|s| !s.is_empty())
            .context("缺少轉址目的地")?;
        let mut target = base.join(&location)?;
        target.set_fragment(None);
        next = target.into();
    }
    unreachable!()
}

fn follow(raw: &str, get: impl FnMut(&str) -> Result<(Url, Vec<u8>, bool)>) -> Result<Value> {
    follow_with(raw, preview, get)
}

pub(super) fn fetch(raw: &str, until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Value> {
    let max = Instant::now() + Duration::from_secs(12);
    let deadline = until.map_or(max, |end| end.min(max));
    let program = crate::process::executable("curl").context("裝置上找不到 curl")?;
    follow(raw, |url| {
        ensure!(Instant::now() < deadline, "網頁讀取逾時");
        let mut cmd = Command::new(&program);
        cmd.env_clear().env("LC_ALL", "C");
        let base = configure_curl(&mut cmd, url)?;
        let (bytes, partial) = capture(&mut cmd, stop, deadline)?;
        Ok((base, bytes, partial))
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn redirects_and_limits() -> Result<()> {
        let first = "https://1.1.1.1/start";
        let mut calls = 0;
        let result = follow(first, |url| {
            calls += 1;
            let base = configure_curl(&mut Command::new("curl"), url)?;
            if calls == 1 {
                return Ok((
                    base,
                    b"HTTP/2 302\r\nLocation: /final\r\n\r\n".to_vec(),
                    false,
                ));
            }
            assert_eq!(url, "https://1.1.1.1/final");
            Ok((base, format!("HTTP/2 103\r\n\r\nHTTP/2 200\r\ncontent-type: text/html\r\n\r\n<script>{}</script><p>測試</p>", "x".repeat(50000)).into_bytes(), false))
        })?;
        assert_eq!(result["body"], "測試");
        assert_eq!(result["redirects"], 1);
        for target in [
            "http://1.1.1.1/",
            "https://127.0.0.1/",
            "https://[::1]/",
            "https://10.0.0.1/",
            "https://user@1.1.1.1/",
            "https://1.1.1.1:81/",
            "/start",
        ] {
            let mut calls = 0;
            assert!(
                follow(first, |url| {
                    let base = configure_curl(&mut Command::new("curl"), url)?;
                    calls += 1;
                    Ok((
                        base,
                        format!("HTTP/1.1 307\r\nLocation: {target}\r\n\r\n").into_bytes(),
                        false,
                    ))
                })
                .is_err()
            );
            assert_eq!(calls, 1);
        }
        Ok(())
    }
    #[test]
    fn large_body_and_verification() -> Result<()> {
        let mut cmd = Command::new("sh");
        cmd.args(["-c","printf 'HTTP/2 200\\r\\nContent-Type: text/plain\\r\\n\\r\\n'; yes abcdefghijklmnopqrstuvwxyz"]);
        let (bytes, partial) = capture(&mut cmd, None, Instant::now() + Duration::from_secs(4))?;
        assert!(partial);
        let value = preview(&parse(&bytes)?, partial, 0)?;
        assert_eq!(value["body"].as_str().unwrap().len(), MAX_TEXT_BYTES);
        assert_eq!(value["truncated"], true);
        let challenge = parse(b"HTTP/2 202\r\nContent-Type: text/html\r\n\r\nUnfortunately, bots")?;
        assert_eq!(
            preview(&challenge, false, 0)?["error"],
            "verification_required"
        );
        Ok(())
    }
}

fn results(page: &Page<'_>, partial: bool, google: bool) -> Result<Value> {
    ensure!(page.status == 200, "搜尋服務回傳 HTTP {}", page.status);
    let html = String::from_utf8_lossy(page.body);
    static ROW: LazyLock<regex::Regex> = LazyLock::new(|| {
        regex::Regex::new(
            r#"(?is)<li>\s*<a href="(https://[^"]+)"[^>]*>(.*?)</a>\s*<div>(.*?)</div>\s*<em>"#,
        )
        .unwrap()
    });
    static GOOGLE: LazyLock<regex::Regex> = LazyLock::new(|| {
        regex::Regex::new(r#"(?is)<a\b[^>]*?\bhref="(https://[^"]+|/url\?[^"]+)"[^>]*>(?:[^<]|<(?:[^aA/][^>]*|/[^aA][^>]*)>)*?<h3\b[^>]*>(.*?)</h3>"#).unwrap()
    });
    static TAG: LazyLock<regex::Regex> = LazyLock::new(|| regex::Regex::new("<[^>]*>").unwrap());
    let decode = |s: &str| {
        let s = s.replace("&nbsp;", " ");
        quick_xml::escape::unescape(&s)
            .map(|v| v.into_owned())
            .unwrap_or(s)
    };
    let plain = |s: &str, n| {
        decode(&TAG.replace_all(s, ""))
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" ")
            .chars()
            .take(n)
            .collect::<String>()
    };
    let mut seen = std::collections::HashSet::new();
    let mut rows = Vec::new();
    let pattern = if google { &*GOOGLE } else { &*ROW };
    for row in pattern.captures_iter(&html) {
        let mut href = decode(&row[1]);
        if google && let Some(params) = href.strip_prefix("/url?") {
            let Some((_, dest)) = url::form_urlencoded::parse(params.as_bytes())
                .find(|(k, _)| k == "q" || k == "url")
            else {
                continue;
            };
            href = dest.into_owned();
        }
        let Ok(mut url) = Url::parse(&href) else {
            continue;
        };
        url.set_fragment(None);
        if url.scheme() != "https"
            || !url.username().is_empty()
            || url.password().is_some()
            || url.port().is_some()
            || url.as_str().len() > 2048
            || !matches!(url.host(),Some(url::Host::Domain(s)) if s.contains('.') && !s.ends_with(".local"))
        {
            continue;
        }
        let title = plain(&row[2], 150);
        if !title.is_empty() && seen.insert(url.to_string()) {
            rows.push(json!({"title":title,"url":url.as_str(),"snippet":row.get(3).map(|m|plain(m.as_str(),320)).unwrap_or_default()}));
            if rows.len() == 10 {
                break;
            }
        }
    }
    ensure!(
        !rows.is_empty(),
        "搜尋服務沒有可驗證的結果，可能無符合項目、要求驗證或頁面格式已改變"
    );
    Ok(
        json!({"provider":if google {"Google"} else {"Yahoo! JAPAN"},"results":rows,"truncated":partial}),
    )
}

pub(in super::super) fn search(
    query: &str,
    language: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Value> {
    let (locale, hl) = search_language(language);
    ensure!(
        !stop.is_some_and(|v| v.load(std::sync::atomic::Ordering::Relaxed)),
        "搜尋已停止"
    );
    let query = query.trim();
    ensure!(
        !query.is_empty() && query.len() <= 768 && !query.chars().any(char::is_control),
        "請提供簡短的公開搜尋關鍵字"
    );
    let max = Instant::now() + Duration::from_secs(16);
    let deadline = until.unwrap_or(max).min(max);
    let mut google = Url::parse("https://www.google.com/search")?;
    google
        .query_pairs_mut()
        .append_pair("q", query)
        .append_pair("hl", hl);
    let mut yahoo = Url::parse("https://search.yahoo.co.jp/search")?;
    yahoo.query_pairs_mut().append_pair("p", query);
    let run = |url: &Url, primary: bool, end: Instant| {
        follow_with(
            url.as_str(),
            |page, partial, _| results(page, partial, primary),
            |raw| {
                ensure!(
                    Url::parse(raw)?.host_str() == url.host_str(),
                    "搜尋服務轉往非預期的網站"
                );
                let mut cmd =
                    Command::new(crate::process::executable("curl").context("找不到 curl")?);
                cmd.env_clear().env("LC_ALL", "C");
                let base = configure_curl(&mut cmd, raw)?;
                cmd.arg("--header")
                    .arg(format!("Accept-Language: {locale}"));
                let (bytes, partial) = capture(&mut cmd, stop, end)?;
                Ok((base, bytes, partial))
            },
        )
    };
    let primary_deadline = deadline.min(Instant::now() + Duration::from_secs(6));
    let mut result = search_with(google.as_str(), |primary| {
        if primary {
            return google_api(query, locale, hl, primary_deadline)?
                .map_or_else(|| run(&google, true, primary_deadline), Ok);
        }
        ensure!(
            Instant::now() < deadline
                && !stop.is_some_and(|v| v.load(std::sync::atomic::Ordering::Relaxed)),
            "搜尋已停止"
        );
        run(&yahoo, false, deadline)
    })?;
    result["language"] = json!(locale);
    Ok(result)
}

fn search_with(link: &str, mut request: impl FnMut(bool) -> Result<Value>) -> Result<Value> {
    let mut result = match request(true) {
        Ok(value) => value,
        Err(_) => {
            let mut value = request(false).context("Google 與 Yahoo! JAPAN 均未取得可用結果")?;
            value["fallback_from"] = json!("Google");
            value
        }
    };
    result["google_search_url"] = json!(link);
    Ok(result)
}

// 只有明確配置搜尋專用金鑰及引擎時才呼叫 API。金鑰不放網址、命令列或錯誤訊息。
fn google_api(query: &str, locale: &str, hl: &str, deadline: Instant) -> Result<Option<Value>> {
    use std::io::Read;
    let port = std::env::var("AGENTICOS_SEARXNG_PORT").ok();
    let key = std::env::var("AGENTICOS_GOOGLE_SEARCH_KEY").ok();
    let cx = std::env::var("AGENTICOS_GOOGLE_SEARCH_CX").ok();
    if port.is_none() && (key.is_none() || cx.is_none()) {
        return Ok(None);
    }
    ensure!(Instant::now() < deadline, "Google 搜尋逾時");
    let client = reqwest::blocking::Client::builder()
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .timeout(deadline.saturating_duration_since(Instant::now()))
        .build()?;
    let request = if let Some(port) = &port {
        let port = port.parse::<u16>()?;
        ensure!(
            port > 0 && !query.split_whitespace().any(|s| s.starts_with(['!', '<'])),
            "不接受搜尋引擎切換指令"
        );
        client
            .get(format!("http://127.0.0.1:{port}/search"))
            .query(&[
                ("q", query),
                ("format", "json"),
                ("engines", "google cse"),
                ("language", locale),
            ])
    } else {
        client
            .get("https://customsearch.googleapis.com/customsearch/v1")
            .header("X-Goog-Api-Key", key.context("缺少搜尋金鑰")?)
            .query(&[
                ("q", query),
                ("hl", hl),
                ("cx", cx.as_deref().context("缺少搜尋引擎")?),
            ])
    };
    let response = request.send()?.error_for_status()?;
    let mut bytes = Vec::new();
    response.take(PREFIX as u64).read_to_end(&mut bytes)?;
    let data: Value = serde_json::from_slice(&bytes)?;
    Ok(Some(api_rows(&data, port.is_some())?))
}

fn search_language(language: &str) -> (&'static str, &'static str) {
    match language.split(['-', '_', '.']).next().unwrap_or_default() {
        "zh" => ("zh-TW", "zh-TW"),
        "ja" => ("ja-JP", "ja"),
        "ko" => ("ko-KR", "ko"),
        _ => ("en-US", "en"),
    }
}

fn api_rows(data: &Value, searx: bool) -> Result<Value> {
    let mut rows = Vec::new();
    let (list, link, summary) = if searx {
        ("results", "url", "content")
    } else {
        ("items", "link", "snippet")
    };
    for item in data[list]
        .as_array()
        .context("Google 無結果")?
        .iter()
        .take(10)
    {
        if searx && item["engine"] != "google cse" {
            continue;
        }
        let Some(title) = item["title"].as_str() else {
            continue;
        };
        let Ok(url) = Url::parse(item[link].as_str().unwrap_or_default()) else {
            continue;
        };
        if url.scheme() == "https"
            && url.username().is_empty()
            && url.password().is_none()
            && url.port().is_none()
            && url.as_str().len() <= 2048
            && url
                .domain()
                .is_some_and(|d| d.contains('.') && !d.ends_with(".local"))
        {
            rows.push(json!({"title":title.chars().take(150).collect::<String>(),"url":url.as_str(),"snippet":item[summary].as_str().unwrap_or_default().chars().take(320).collect::<String>()}));
        }
    }
    ensure!(!rows.is_empty(), "Google 無公開 HTTPS 結果");
    Ok(
        json!({"provider":"Google","via":if searx {"SearXNG"}else{"Google API"},"results":rows,"truncated":false}),
    )
}

#[cfg(any(target_os = "linux", test))]
fn filename(name: &str) -> Result<()> {
    ensure!(
        !name.is_empty()
            && name.len() <= 180
            && name.trim() == name
            && !name.starts_with('.')
            && !name.chars().any(|ch| ch.is_control()
                || matches!(ch,'/'|'\\'|'\u{202a}'..='\u{202e}'|'\u{2066}'..='\u{2069}')),
        "請提供單一可見檔名，不能包含路徑"
    );
    Ok(())
}

#[cfg(target_os = "linux")]
pub(super) use files::download;
#[cfg(target_os = "linux")]
mod files {
    use super::*;
    use sha2::{Digest, Sha256};
    use std::{
        ffi::CString,
        fs::File,
        io::{self, Write},
        os::{
            fd::{AsRawFd, FromRawFd},
            unix::fs::{MetadataExt, OpenOptionsExt},
        },
        path::PathBuf,
    };
    const LIMIT: u64 = 256 * 1024 * 1024;
    fn check(n: i32) -> io::Result<i32> {
        if n < 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(n)
        }
    }

    // 固定父目錄描述符，避免桌面帳號在下載時以符號連結替換路徑。
    fn directory() -> Result<(PathBuf, File)> {
        let uid = unsafe { libc::geteuid() };
        let (user, group, mut path) = crate::desktop::desktop_account::desktop_account()?;
        let flags = libc::O_DIRECTORY | libc::O_CLOEXEC | libc::O_NOFOLLOW;
        let mut dir = File::options().read(true).custom_flags(flags).open(&path)?;
        let owner = dir.metadata()?;
        ensure!(owner.uid() == user, "使用者目錄擁有者不符");
        for part in ["Downloads", "AgenticOS"] {
            let component = CString::new(part)?;
            let parent = dir.as_raw_fd();
            let created = match check(unsafe { libc::mkdirat(parent, component.as_ptr(), 0o700) }) {
                Ok(_) => true,
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => false,
                Err(e) => return Err(e.into()),
            };
            let fd = check(unsafe { libc::openat(parent, component.as_ptr(), flags) })?;
            dir = unsafe { File::from_raw_fd(fd) };
            if created && uid == 0 && dir.metadata()?.uid() == 0 {
                check(unsafe { libc::fchown(fd, user, group) })?;
            }
            let meta = dir.metadata()?;
            ensure!(
                meta.uid() == owner.uid() && meta.mode() & 0o022 == 0,
                "下載目錄權限不安全"
            );
            path.push(part);
        }
        Ok((path, dir))
    }

    pub(in super::super) fn download(
        raw: &str,
        name: &str,
        until: Option<Instant>,
        stop: Option<&AtomicBool>,
    ) -> Result<Value> {
        filename(name)?;
        let (path, dir) = directory()?;
        let fd = dir.as_raw_fd();
        let target = CString::new(name)?;
        let tmp = check(unsafe {
            libc::openat(
                fd,
                c".".as_ptr(),
                libc::O_WRONLY | libc::O_TMPFILE | libc::O_CLOEXEC,
                0o600 as libc::mode_t,
            )
        })
        .context("下載目錄無法建立匿名暫存檔")?;
        let mut file = unsafe { File::from_raw_fd(tmp) };
        let mut hash = Sha256::new();
        let mut size = 0u64;
        let max = Instant::now() + Duration::from_secs(120);
        let deadline = until.unwrap_or(max).min(max);
        let mut result = follow_with(
            raw,
            |page, _, hops| {
                ensure!(page.status == 200, "下載失敗，HTTP {}", page.status);
                Ok(json!({"http_status":200,"content_type":page.mime,"redirects":hops}))
            },
            |url| {
                let mut cmd =
                    Command::new(crate::process::executable("curl").context("找不到 curl")?);
                cmd.env_clear().env("LC_ALL", "C");
                let base = configure_curl(&mut cmd, url)?;
                cmd.args(["--max-time", "120", "--max-filesize", &LIMIT.to_string()]);
                let mut header = Vec::new();
                let mut ready = false;
                let mut skip = false;
                let status = crate::process::observe_output(
                    &mut cmd,
                    &[],
                    stop,
                    LIMIT + 65536,
                    Some(deadline),
                    |chunk| {
                        let mut write = |data: &[u8]| -> Result<()> {
                            size += data.len() as u64;
                            ensure!(size <= LIMIT, "檔案超過 256 MiB");
                            file.write_all(data)?;
                            hash.update(data);
                            Ok(())
                        };
                        if ready {
                            return write(chunk);
                        }
                        header.extend_from_slice(chunk);
                        let Some(page) = parse_partial(&header)? else {
                            ensure!(header.len() <= 65536, "HTTP 標頭過長");
                            return Ok(());
                        };
                        let end = header.len() - page.body.len();
                        ensure!(end <= 65536, "HTTP 標頭過長");
                        if page.status != 200 {
                            skip = true;
                            anyhow::bail!("停止接收非成功回應")
                        }
                        ensure!(
                            !matches!(page.mime.as_str(), "text/html" | "application/xhtml+xml")
                                || name.to_ascii_lowercase().ends_with(".html"),
                            "收到網頁而非指定檔案，請確認下載連結"
                        );
                        write(page.body)?;
                        header.truncate(end);
                        ready = true;
                        Ok(())
                    },
                );
                if !skip {
                    let status = status?;
                    ensure!(status.success(), "下載失敗，curl {status}，上限 256 MiB");
                    ensure!(ready, "缺少完整 HTTP 標頭");
                }
                Ok((base, header, false))
            },
        )?;
        file.sync_all()?;
        let meta = dir.metadata()?;
        if unsafe { libc::geteuid() } == 0 {
            check(unsafe { libc::fchown(tmp, meta.uid(), meta.gid()) })?;
        }
        let source = CString::new(format!("/proc/self/fd/{tmp}"))?;
        check(unsafe {
            libc::linkat(
                libc::AT_FDCWD,
                source.as_ptr(),
                fd,
                target.as_ptr(),
                libc::AT_SYMLINK_FOLLOW,
            )
        })
        .context("無法儲存檔案，請確認檔名沒有重複")?;
        result["path"] = json!(path.join(name));
        result["bytes"] = json!(size);
        result["sha256"] = json!(format!("{:x}", hash.finalize()));
        Ok(result)
    }
}

#[cfg(test)]
mod network_tests {
    use super::*;
    #[test]
    fn public_fetch_search_apis() -> Result<()> {
        for (lang, expected) in [
            ("zh-TW", ("zh-TW", "zh-TW")),
            ("en", ("en-US", "en")),
            ("ja", ("ja-JP", "ja")),
            ("ko", ("ko-KR", "ko")),
            ("zh_TW.UTF-8", ("zh-TW", "zh-TW")),
        ] {
            assert_eq!(search_language(lang), expected);
        }
        let result = api_rows(
            &json!({"results":[{"engine":"other","url":"https://ignored.example/","title":"wrong"},{"engine":"google cse","url":"https://example.org/","content":"摘要","title":"Example"}]}),
            true,
        )?;
        assert_eq!(result["via"], "SearXNG");
        assert_eq!(result["results"][0]["snippet"], "摘要");
        assert_eq!(result["results"].as_array().unwrap().len(), 1);
        let direct = api_rows(
            &json!({"items":[{"link":"https://example.org/","snippet":"摘要","title":"Example"}]}),
            false,
        )?;
        assert_eq!(direct["results"], result["results"]);
        assert!(
            api_rows(
                &json!({"results":[{"engine":"google cse","url":"file:///secret","title":"X"}]}),
                true
            )
            .is_err()
        );
        Ok(())
    }
    #[test]
    fn public_fetch_google_first() -> Result<()> {
        let page=parse(b"HTTP/2 200\r\n\r\n<a href=\"https://rust-lang.org/\"><span>Rust</span><h3 class=\"title\">Rust</h3></a><a href=\"/url?q=https%3A%2F%2Fexample.org%2F\"><h3>Example</h3></a>")?;
        let first = search_with("link", |g| {
            assert!(g);
            results(&page, false, g)
        })?;
        assert_eq!(first["provider"], "Google");
        assert_eq!(first["results"][1]["url"], "https://example.org/");
        let mut order = vec![];
        let second = search_with("link", |g| {
            order.push(g);
            ensure!(!g, "JS");
            Ok(json!({"provider":"Yahoo! JAPAN"}))
        })?;
        assert_eq!(order, [true, false]);
        assert_eq!(second["fallback_from"], "Google");
        assert_eq!(second["provider"], "Yahoo! JAPAN");
        Ok(())
    }
    #[test]
    fn public_fetch_search_rows() -> Result<()> {
        let row = r#"<li><a href="https://example.org/?a=1&amp;b=2" rel="noreferrer"><b>臺灣</b> &amp; Test</a><div>摘要&nbsp;資料</div><em>example.org</em></li>"#;
        let bytes = format!(
            "HTTP/2 200\r\n\r\n{row}{row}{}",
            row.replace("example.org", "127.0.0.1")
        );
        let result = results(&parse(bytes.as_bytes())?, false, false)?;
        assert_eq!(
            result["results"],
            json!([{"title":"臺灣 & Test","url":"https://example.org/?a=1&b=2","snippet":"摘要 資料"}])
        );
        assert!(results(&parse(b"HTTP/2 200\r\n\r\ncaptcha")?, false, false).is_err());
        Ok(())
    }
    #[test]
    fn public_fetch_filename_and_partial_headers() -> Result<()> {
        for name in [
            "",
            ".",
            "../escape",
            "a/b",
            "x\\y",
            ".hidden",
            "a\u{202e}txt",
            "a\n",
        ] {
            assert!(filename(name).is_err());
        }
        filename("公開 文件.pdf")?;
        assert!(parse_partial(b"HTTP/2 103\r\n\r\nHTTP/2 20")?.is_none());
        assert_eq!(
            parse(b"HTTP/2 103\r\n\r\nHTTP/2 200\r\n\r\n\0abc")?.body,
            b"\0abc"
        );
        Ok(())
    }
}
