use super::health::{Reporter, State};
use super::{Profile, ipmi, port_at, profile_at, redfish};
use crate::monitor::Protocol;
use anyhow::Result;
use std::{
    net::SocketAddr,
    path::{Path, PathBuf},
    time::Duration,
};
use tokio::{task::JoinSet, time::sleep};

#[derive(PartialEq, Eq)]
struct Endpoint {
    profile: Profile,
    address: SocketAddr,
}

fn configured(dir: &Path, protocol: &Protocol) -> Result<Option<Endpoint>> {
    if !protocol.enabled_in(dir)? {
        return Ok(None);
    }
    let Some(profile) = profile_at(dir, protocol)? else {
        return Ok(None);
    };
    let port = port_at(dir, protocol)?;
    profile.validate(protocol)?;
    Ok(Some(Endpoint {
        address: SocketAddr::new(profile.bind, port),
        profile,
    }))
}

pub(super) async fn watch(dir: PathBuf, protocol: Protocol, mut health: Reporter) {
    let mut current = None;
    let mut running = JoinSet::new();
    let mut previous_error = None;
    loop {
        let mut attempted_port = None;
        let mut reading_configuration = true;
        let result = async {
            let next = configured(&dir, &protocol)?;
            reading_configuration = false;
            if next == current && (next.is_some() || !health.has_report()) {
                match running.try_join_next() {
                    None => return Ok(()),
                    Some(Ok(Err(error))) => eprintln!("{} 監聽中斷。{error}", protocol.name()),
                    Some(Err(error)) => eprintln!("{} 工作程序中斷。{error}", protocol.name()),
                    Some(Ok(Ok(()))) => (),
                }
            }
            running.shutdown().await;
            current = None;
            if let Some(endpoint) = next {
                let profile = endpoint.profile.clone();
                let port = endpoint.address.port();
                attempted_port = Some(port);
                if let Err(error) = health.applying(port) {
                    eprintln!("無法更新管理服務狀態。{error}");
                }
                if let Err(error) = health.publish_scope(endpoint.address, &profile.clients) {
                    eprintln!("無法更新管理連線範圍。{error}");
                }
                match protocol {
                    Protocol::Ipmi => {
                        running.spawn(ipmi::open(endpoint.address, profile).await?);
                    }
                    Protocol::Redfish => {
                        running.spawn(redfish::open(endpoint.address, profile).await?);
                    }
                }
                if let Err(error) =
                    health.publish(Some(port), State::Listening, Some(endpoint.address))
                {
                    eprintln!("無法更新管理服務狀態。{error}");
                }
                eprintln!("{} 正在監聽 {}", protocol.name(), endpoint.address);
                current = Some(endpoint);
            } else if let Err(error) = health.clear() {
                eprintln!("無法移除管理服務狀態。{error}");
            }
            Ok::<_, anyhow::Error>(())
        }
        .await;
        if let Err(error) = result {
            running.shutdown().await;
            current = None;
            let message = error.to_string();
            if previous_error.as_deref() != Some(message.as_str()) {
                eprintln!("{} 無法監聽。{message}", protocol.name());
                previous_error = Some(message);
            }
            let state = if reading_configuration {
                if health.has_report()
                    && let Err(error) = health.clear_scope()
                {
                    eprintln!("無法移除管理連線範圍。{error}");
                }
                State::ConfigurationError
            } else {
                State::bind_failure(&error)
            };
            let port = attempted_port.or_else(|| port_at(&dir, &protocol).ok());
            if let Err(error) = health.publish(port, state, None) {
                eprintln!("無法更新管理服務狀態。{error}");
            }
        } else {
            previous_error = None;
        }
        sleep(Duration::from_secs(1)).await;
    }
}
