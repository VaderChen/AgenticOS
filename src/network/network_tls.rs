//! 使用系統信任根診斷伺服器的 TLS 握手與憑證。
use crate::{
    network::host_lookup::probe_address,
    network::network_tcp::{self, check_cancel, wait_socket},
};
use anyhow::Result;
use der::{
    DateTime, Decode, Reader, SliceReader, Tag, TagNumber, Tagged,
    asn1::{AnyRef, GeneralizedTime, UtcTime},
};
use rustix::{event::PollFlags, io::Errno};
use rustls::{
    CertificateError, ClientConfig, ClientConnection, DigitallySignedStruct, Error as TlsError,
    ProtocolVersion, RootCertStore, SignatureScheme,
    client::{
        WebPkiServerVerifier,
        danger::{HandshakeSignatureValid, ServerCertVerified, ServerCertVerifier},
    },
    pki_types::{CertificateDer, ServerName, UnixTime},
};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{
    borrow::Cow,
    io::ErrorKind,
    net::TcpStream,
    sync::{Arc, OnceLock, atomic::AtomicBool},
    time::{Duration, Instant},
};

const DIAL_LIMIT: Duration = Duration::from_secs(8);
const HANDSHAKE_LIMIT: Duration = Duration::from_secs(4);
const MAX_HANDSHAKE_BYTES: usize = 512 * 1024;

#[derive(Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum State {
    Trusted,
    TcpFailed,
    TrustStoreEmpty,
    TimedOut,
    UnknownIssuer,
    NameMismatch,
    Expired,
    NotYetValid,
    InvalidCertificate,
    HandshakeFailed,
}

impl State {
    pub fn key(self) -> &'static str {
        match self {
            Self::Trusted => "trusted",
            Self::TcpFailed => "tcp_failed",
            Self::TrustStoreEmpty => "trust_store_empty",
            Self::TimedOut => "timed_out",
            Self::UnknownIssuer => "unknown_issuer",
            Self::NameMismatch => "name_mismatch",
            Self::Expired => "expired",
            Self::NotYetValid => "not_yet_valid",
            Self::InvalidCertificate => "invalid_certificate",
            Self::HandshakeFailed => "handshake_failed",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Trusted => "憑證通過驗證",
            Self::TcpFailed => "無法建立 TCP 連線",
            Self::TrustStoreEmpty => "系統未載入信任根憑證",
            Self::TimedOut => "TLS 握手逾時",
            Self::UnknownIssuer => "憑證簽發者不受信任",
            Self::NameMismatch => "憑證與主機名稱不符",
            Self::Expired => "憑證已過期",
            Self::NotYetValid => "憑證尚未生效",
            Self::InvalidCertificate => "憑證未通過驗證",
            Self::HandshakeFailed => "無法完成 TLS 握手",
        }
    }
}

#[derive(Clone, Debug, Serialize)]
pub struct Certificate {
    pub sha256: String,
    pub not_before: Option<String>,
    pub not_after: Option<String>,
}

#[derive(Serialize)]
pub struct Report {
    pub tcp: network_tcp::Report,
    pub state: State,
    pub protocol: Option<&'static str>,
    pub cipher: Option<String>,
    pub alpn: Option<String>,
    pub handshake_us: Option<u64>,
    pub leaf_certificate: Option<Certificate>,
}

fn endpoint_with_default_port(input: &str) -> Cow<'_, str> {
    let value = input.trim();
    if !value.contains(':') || (value.starts_with('[') && value.ends_with(']')) {
        Cow::Owned(format!("{value}:443"))
    } else {
        Cow::Borrowed(value)
    }
}

fn certificate_time<'a>(reader: &mut impl Reader<'a>) -> der::Result<DateTime> {
    if reader.peek_tag()? == Tag::UtcTime {
        Ok(reader.decode::<UtcTime>()?.to_date_time())
    } else {
        Ok(reader.decode::<GeneralizedTime>()?.to_date_time())
    }
}

fn validity(leaf: &[u8]) -> der::Result<(DateTime, DateTime)> {
    let certificate = AnyRef::from_der(leaf)?;
    certificate.tag().assert_eq(Tag::Sequence)?;
    let tbs = SliceReader::new(certificate.value())?.decode::<AnyRef>()?;
    tbs.tag().assert_eq(Tag::Sequence)?;
    let mut fields = SliceReader::new(tbs.value())?;
    if fields.peek_tag()?
        == (Tag::ContextSpecific {
            constructed: true,
            number: TagNumber::N0,
        })
    {
        fields.decode::<AnyRef>()?;
    }
    // TBSCertificate 的版本欄可省略，有效期間依序跟在序號、簽章演算法與簽發者之後。
    for tag in [Tag::Integer, Tag::Sequence, Tag::Sequence] {
        fields.decode::<AnyRef>()?.tag().assert_eq(tag)?;
    }
    fields.sequence(|time| Ok((certificate_time(time)?, certificate_time(time)?)))
}

#[derive(Debug)]
struct CertificateObserver {
    verifier: Arc<WebPkiServerVerifier>,
    leaf: Arc<OnceLock<Certificate>>,
}

impl ServerCertVerifier for CertificateObserver {
    fn verify_server_cert(
        &self,
        end_entity: &CertificateDer<'_>,
        intermediates: &[CertificateDer<'_>],
        server_name: &ServerName<'_>,
        ocsp_response: &[u8],
        now: UnixTime,
    ) -> Result<ServerCertVerified, TlsError> {
        let leaf = end_entity.as_ref();
        let period = validity(leaf).ok();
        let _ = self.leaf.set(Certificate {
            sha256: format!("{:x}", Sha256::digest(leaf)),
            not_before: period.map(|(before, _)| before.to_string()),
            not_after: period.map(|(_, after)| after.to_string()),
        });
        self.verifier
            .verify_server_cert(end_entity, intermediates, server_name, ocsp_response, now)
    }

    fn verify_tls12_signature(
        &self,
        message: &[u8],
        cert: &CertificateDer<'_>,
        dss: &DigitallySignedStruct,
    ) -> Result<HandshakeSignatureValid, TlsError> {
        self.verifier.verify_tls12_signature(message, cert, dss)
    }

    fn verify_tls13_signature(
        &self,
        message: &[u8],
        cert: &CertificateDer<'_>,
        dss: &DigitallySignedStruct,
    ) -> Result<HandshakeSignatureValid, TlsError> {
        self.verifier.verify_tls13_signature(message, cert, dss)
    }

    fn supported_verify_schemes(&self) -> Vec<SignatureScheme> {
        self.verifier.supported_verify_schemes()
    }
}

fn tls_failure(error: TlsError) -> State {
    match error {
        TlsError::InvalidCertificate(error) => match error {
            CertificateError::UnknownIssuer => State::UnknownIssuer,
            CertificateError::NotValidForName | CertificateError::NotValidForNameContext { .. } => {
                State::NameMismatch
            }
            CertificateError::Expired | CertificateError::ExpiredContext { .. } => State::Expired,
            CertificateError::NotValidYet | CertificateError::NotValidYetContext { .. } => {
                State::NotYetValid
            }
            _ => State::InvalidCertificate,
        },
        TlsError::NoCertificatesPresented => State::InvalidCertificate,
        _ => State::HandshakeFailed,
    }
}

fn handshake(
    tls: &mut ClientConnection,
    socket: &mut TcpStream,
    deadline: Instant,
    stop: Option<&AtomicBool>,
) -> Result<State> {
    let mut received = 0;
    while tls.is_handshaking() || tls.wants_write() {
        let writing = tls.wants_write();
        let interest = if writing {
            PollFlags::OUT
        } else {
            PollFlags::IN
        };
        match wait_socket(socket, interest, deadline, stop)? {
            Ok(()) => (),
            Err(Errno::TIMEDOUT) => return Ok(State::TimedOut),
            Err(_) => return Ok(State::HandshakeFailed),
        }
        let transferred = if writing {
            tls.write_tls(socket)
        } else {
            tls.read_tls(socket)
        };
        match transferred {
            Ok(0) => return Ok(State::HandshakeFailed),
            Ok(bytes) if !writing => {
                received += bytes;
                if received > MAX_HANDSHAKE_BYTES {
                    return Ok(State::HandshakeFailed);
                }
                if let Err(error) = tls.process_new_packets() {
                    return Ok(tls_failure(error));
                }
            }
            Ok(_) => (),
            Err(error)
                if matches!(error.kind(), ErrorKind::WouldBlock | ErrorKind::Interrupted) =>
            {
                ()
            }
            Err(_) => return Ok(State::HandshakeFailed),
        }
    }
    check_cancel(stop)?;
    Ok(State::Trusted)
}

pub fn run(input: &str, until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Report> {
    let start = Instant::now();
    let dial_deadline = start + DIAL_LIMIT;
    let (tcp, socket) = network_tcp::dial(
        &endpoint_with_default_port(input),
        Some(until.map_or(dial_deadline, |limit| limit.min(dial_deadline))),
        stop,
        |_| Ok(()),
    )?;
    let mut report = Report {
        tcp,
        state: State::TcpFailed,
        protocol: None,
        cipher: None,
        alpn: None,
        handshake_us: None,
        leaf_certificate: None,
    };
    let Some(mut socket) = socket else {
        return Ok(report);
    };
    let mut roots = RootCertStore::empty();
    roots.add_parsable_certificates(rustls_native_certs::load_native_certs().certs);
    if roots.is_empty() {
        report.state = State::TrustStoreEmpty;
        return Ok(report);
    }
    let provider = Arc::new(rustls::crypto::ring::default_provider());
    let leaf = Arc::new(OnceLock::new());
    let observer = Arc::new(CertificateObserver {
        verifier: WebPkiServerVerifier::builder_with_provider(Arc::new(roots), provider.clone())
            .build()?,
        leaf: leaf.clone(),
    });
    let mut config = ClientConfig::builder_with_provider(provider)
        .with_safe_default_protocol_versions()?
        .dangerous()
        .with_custom_certificate_verifier(observer)
        .with_no_client_auth();
    config.alpn_protocols = vec![b"h2".to_vec(), b"http/1.1".to_vec()];
    let hostname = &report.tcp.hostname;
    let name = match probe_address(hostname) {
        Some(ip) => ServerName::IpAddress(ip.into()),
        None => ServerName::try_from(hostname.trim_end_matches('.').to_owned())?,
    };
    let mut connection = ClientConnection::new(Arc::new(config), name)?;
    let deadline = (Instant::now() + HANDSHAKE_LIMIT).min(start + DIAL_LIMIT + HANDSHAKE_LIMIT);
    let deadline = until.map_or(deadline, |limit| limit.min(deadline));
    let started = Instant::now();
    report.state = handshake(&mut connection, &mut socket, deadline, stop)?;
    report.handshake_us = Some(started.elapsed().as_micros() as u64);
    report.protocol = match connection.protocol_version() {
        Some(ProtocolVersion::TLSv1_3) => Some("TLS 1.3"),
        Some(ProtocolVersion::TLSv1_2) => Some("TLS 1.2"),
        _ => None,
    };
    report.cipher = connection
        .negotiated_cipher_suite()
        .map(|cipher| format!("{:?}", cipher.suite()));
    report.alpn = connection
        .alpn_protocol()
        .and_then(|value| std::str::from_utf8(value).ok())
        .map(str::to_owned);
    report.leaf_certificate = leaf.get().cloned();
    Ok(report)
}
