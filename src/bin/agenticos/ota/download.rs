use anyhow::{Context, Result, bail, ensure};
use reqwest::{
    StatusCode, Url,
    blocking::Client,
    header::{ACCEPT_ENCODING, CONTENT_ENCODING, CONTENT_RANGE, RANGE},
};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, DirBuilder, File},
    io::{self, Read, Seek, Write},
    os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};

pub(super) fn prepare_cache(base: &Path, token: &str) -> Result<PathBuf> {
    let uid = unsafe { libc::geteuid() };
    let parent = fs::symlink_metadata(base)?;
    ensure!(
        parent.is_dir() && parent.uid() == uid && parent.mode() & 0o022 == 0,
        "更新資料目錄權限不符"
    );
    let root = base.join("download-cache");
    let mut private = DirBuilder::new();
    private.mode(0o700);
    match private.create(&root) {
        Ok(()) => {}
        Err(err) if err.kind() == io::ErrorKind::AlreadyExists => {}
        Err(err) => return Err(err.into()),
    }
    let metadata = fs::symlink_metadata(&root)?;
    ensure!(
        metadata.is_dir() && metadata.uid() == uid && metadata.mode() & 0o077 == 0,
        "更新暫存目錄權限不符"
    );
    // 更新鎖讓同一時間只有一個已確認的計畫可以使用暫存。
    let plan = root.join(token);
    for entry in fs::read_dir(&root)? {
        let entry = entry?;
        ensure!(entry.file_type()?.is_dir(), "更新暫存的計畫目錄無效");
        if entry.file_name() != token {
            fs::remove_dir_all(entry.path())?;
        }
    }
    private.recursive(true).create(&plan)?;
    Ok(plan)
}

pub(super) fn fetch(
    net: &Client,
    url: Url,
    path: &Path,
    size: u64,
    sha256: &str,
    mut progress: impl FnMut(u64) -> Result<()>,
) -> Result<()> {
    let mut out = File::options()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW)
        .open(path)?;
    let metadata = out.metadata()?;
    ensure!(metadata.is_file(), "更新暫存的套件檔案無效");
    let mut received = metadata.len();
    if received == size {
        let mut hash = Sha256::new();
        let checked = io::copy(&mut out, &mut hash)?;
        if checked == size && sha256.eq_ignore_ascii_case(&format!("{:x}", hash.finalize())) {
            return progress(size);
        }
    }
    if received >= size {
        out.set_len(0)?;
        out.rewind()?;
        received = 0;
    }

    let mut request = net.get(url).header(ACCEPT_ENCODING, "identity");
    if received > 0 {
        request = request.header(RANGE, format!("bytes={received}-"));
    }
    let mut response = request.send()?.error_for_status()?;
    let resuming = match response.status() {
        StatusCode::OK => false,
        StatusCode::PARTIAL_CONTENT if received > 0 => {
            let expected = format!("bytes {}-{}/{size}", received, size - 1);
            let mut ranges = response.headers().get_all(CONTENT_RANGE).iter();
            let range = ranges.next().and_then(|range| range.to_str().ok());
            ensure!(
                range.is_some_and(|range| range.eq_ignore_ascii_case(&expected))
                    && ranges.next().is_none(),
                "套件續傳位元組範圍不符"
            );
            true
        }
        code => bail!("套件下載回應無效（{code}）"),
    };
    let remaining = if resuming { size - received } else { size };
    ensure!(
        response.content_length().is_none_or(|len| len == remaining)
            && response
                .headers()
                .get_all(CONTENT_ENCODING)
                .iter()
                .all(|value| value.as_bytes().eq_ignore_ascii_case(b"identity")),
        "套件下載長度或編碼不符"
    );
    let mut hash = Sha256::new();
    if resuming {
        let checked = io::copy(&mut (&mut out).take(received), &mut hash)?;
        ensure!(checked == received, "暫存套件大小已變更");
    } else if received > 0 {
        out.set_len(0)?;
        received = 0;
    }
    progress(received)?;
    let mut buf = [0; 65536];
    loop {
        let n = response
            .read(&mut buf)
            .context("套件下載中斷，可重新確認更新以續傳")?;
        if n == 0 {
            break;
        }
        if n as u64 > size - received {
            fs::remove_file(path)?;
            bail!("套件超出公告大小");
        }
        out.write_all(&buf[..n])?;
        hash.update(&buf[..n]);
        received += n as u64;
        progress(received)?;
    }
    ensure!(received == size, "套件下載尚未完成，可重新確認更新以續傳");
    if !sha256.eq_ignore_ascii_case(&format!("{:x}", hash.finalize())) {
        fs::remove_file(path)?;
        bail!("套件 SHA-256 校驗失敗");
    }
    out.sync_all()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        io::{BufRead, BufReader},
        net::TcpListener,
        os::unix::fs::symlink,
        thread::{self, JoinHandle},
        time::Duration,
    };

    fn reply(range: Option<&str>, response: &'static [u8]) -> (Url, JoinHandle<()>) {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let url = format!("http://{}/test.apk", listener.local_addr().unwrap())
            .parse()
            .unwrap();
        let range = range.map(str::to_owned);
        let thread = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            stream
                .set_read_timeout(Some(Duration::from_secs(3)))
                .unwrap();
            let mut reader = BufReader::new(&mut stream);
            let mut headers = String::new();
            loop {
                let mut line = String::new();
                assert_ne!(reader.read_line(&mut line).unwrap(), 0);
                if line == "\r\n" {
                    break;
                }
                headers.push_str(&line.to_ascii_lowercase());
            }
            assert!(
                headers.contains("accept-encoding: identity\r\n"),
                "{headers}"
            );
            let sent = headers
                .lines()
                .find_map(|line| line.strip_prefix("range: "));
            assert_eq!(sent, range.as_deref());
            stream.write_all(response).unwrap();
        });
        (url, thread)
    }

    fn client() -> Client {
        Client::builder()
            .no_proxy()
            .timeout(Duration::from_secs(3))
            .build()
            .unwrap()
    }

    fn transfer(net: &Client, url: Url, path: &Path) -> Result<()> {
        let digest = format!("{:x}", Sha256::digest(b"abcdef"));
        fetch(net, url, path, 6, &digest, |_| Ok(()))
    }

    #[test]
    fn interrupted_transfer_resumes_and_complete_archive_is_reused() -> Result<()> {
        let state = tempfile::tempdir()?;
        let path = prepare_cache(state.path(), "plan")?.join("test.apk");
        let net = client();
        let (url, first) = reply(
            None,
            b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nabc",
        );
        assert!(transfer(&net, url, &path).is_err());
        first.join().unwrap();
        assert_eq!(fs::read(&path)?, b"abc");
        let cache = prepare_cache(state.path(), "plan")?;
        assert_eq!(path.parent(), Some(cache.as_path()));
        let (url, tail) = reply(
            Some("bytes=3-"),
            b"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 3-5/6\r\nContent-Length: 3\r\n\r\ndef",
        );
        transfer(&net, url.clone(), &path)?;
        tail.join().unwrap();
        transfer(&net, url, &path)?;
        assert_eq!(fs::read(&path)?, b"abcdef");
        Ok(())
    }

    #[test]
    fn complete_http_response_replaces_partial_archive() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("test.apk");
        fs::write(&path, b"abc")?;
        let (url, server) = reply(
            Some("bytes=3-"),
            b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nabcdef",
        );
        transfer(&client(), url, &path)?;
        server.join().unwrap();
        assert_eq!(fs::read(&path)?, b"abcdef");
        Ok(())
    }

    #[test]
    fn invalid_range_keeps_prefix_but_corrupt_archive_is_discarded() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("test.apk");
        fs::write(&path, b"abc")?;
        let net = client();
        let (url, server) = reply(
            Some("bytes=3-"),
            b"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 2-4/6\r\nContent-Length: 3\r\n\r\ncde",
        );
        assert!(transfer(&net, url, &path).is_err());
        server.join().unwrap();
        assert_eq!(fs::read(&path)?, b"abc");
        let (url, server) = reply(
            Some("bytes=3-"),
            b"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 3-5/6\r\nContent-Length: 3\r\n\r\nzzz",
        );
        assert!(transfer(&net, url, &path).is_err());
        server.join().unwrap();
        assert!(!path.exists());
        fs::write(&path, b"badapk")?;
        let (url, server) = reply(None, b"HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nabcdef");
        transfer(&net, url, &path)?;
        server.join().unwrap();
        assert_eq!(fs::read(&path)?, b"abcdef");
        Ok(())
    }

    #[test]
    fn cache_keeps_only_current_plan_and_rejects_symbolic_link() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let cache = prepare_cache(dir.path(), "old")?;
        fs::write(cache.join("test.apk"), b"archive")?;
        let next = prepare_cache(dir.path(), "latest")?;
        assert!(!cache.exists());
        assert!(next.is_dir());
        assert_eq!(fs::metadata(&next)?.mode() & 0o077, 0);
        let outside = tempfile::tempdir()?;
        symlink(outside.path(), next.parent().unwrap().join("alias"))?;
        assert!(prepare_cache(dir.path(), "alias").is_err());
        assert!(outside.path().is_dir());
        Ok(())
    }
}
