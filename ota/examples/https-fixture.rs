//! 實機 Smoke 專用。只對指定對端提供記憶體內的一個測試套件。
use anyhow::{Context, Result, ensure};
use rustls::{
    ServerConfig, ServerConnection, StreamOwned,
    pki_types::{CertificateDer, PrivatePkcs8KeyDer},
};
use std::{
    env, fs,
    io::{BufRead, BufReader, Read, Write},
    net::{IpAddr, TcpListener},
    sync::Arc,
    time::Duration,
};
fn main() -> Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    let [bind, peer, cert, key, pkg, portfile] = args.as_slice() else {
        anyhow::bail!("缺少 HTTPS 測試參數")
    };
    let allowed: IpAddr = peer.parse()?;
    let tls = Arc::new(
        ServerConfig::builder()
            .with_no_client_auth()
            .with_single_cert(
                vec![CertificateDer::from(fs::read(cert)?)],
                PrivatePkcs8KeyDer::from(fs::read(key)?).into(),
            )?,
    );
    let package = fs::read(pkg)?;
    let listener = TcpListener::bind((bind.parse::<IpAddr>()?, 0))?;
    fs::write(portfile, listener.local_addr()?.port().to_string())?;
    loop {
        let (socket, remote) = listener.accept()?;
        if remote.ip() != allowed {
            continue;
        }
        socket.set_read_timeout(Some(Duration::from_secs(8)))?;
        socket.set_write_timeout(Some(Duration::from_secs(8)))?;
        let mut tls = StreamOwned::new(ServerConnection::new(tls.clone())?, socket);
        let mut reader = BufReader::new((&mut tls).take(8192));
        let mut line = String::new();
        reader.read_line(&mut line)?;
        ensure!(line.trim_end() == "GET /candidate.aos HTTP/1.1", "路徑錯誤");
        loop {
            line.clear();
            ensure!(reader.read_line(&mut line)? > 0, "HTTP 標頭不完整");
            if line == "\r\n" {
                break;
            }
        }
        write!(
            tls,
            "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nContent-Type: application/octet-stream\r\nConnection: close\r\n\r\n",
            package.len()
        )?;
        tls.write_all(&package)?;
        tls.conn.send_close_notify();
        tls.flush().context("HTTPS 傳輸未完成")?;
        println!(
            "HTTPS 已由指定的平板網路位址直接取得 {} 位元組。",
            package.len()
        );
        return Ok(());
    }
}
