//! 僅在工作階段內處理 IP 位址值和未解析端點。不查詢主機 DNS 或網路介面。
use super::*;
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr};
pub(super) const IFACE: &str = "Ljava/net/NetworkInterface;";
pub(super) const ADDRESS: &str = "Ljava/net/InetAddress;";
pub(super) const V4: &str = "Ljava/net/Inet4Address;";
pub(super) const V6: &str = "Ljava/net/Inet6Address;";
pub(super) const SOCKET: &str = "Ljava/net/InetSocketAddress;";
const UNKNOWN: &str = "Ljava/net/UnknownHostException;";

fn ip(bytes: &[u8]) -> Option<IpAddr> {
    Some(match bytes.len() {
        4 => IpAddr::V4(Ipv4Addr::from(<[u8; 4]>::try_from(bytes).ok()?)),
        16 => IpAddr::V6(Ipv6Addr::from(<[u8; 16]>::try_from(bytes).ok()?)),
        _ => return None,
    })
}
fn literal(name: &str) -> Option<IpAddr> {
    if name.is_empty() || name.eq_ignore_ascii_case("localhost") {
        return Some(Ipv4Addr::LOCALHOST.into());
    }
    if let Some(addr) = name.strip_prefix('[').and_then(|s| s.strip_suffix(']')) {
        return addr.parse::<Ipv6Addr>().ok().map(IpAddr::V6);
    }
    name.parse().ok()
}
fn hash(bytes: &[u8]) -> u32 {
    if let Ok(raw) = <[u8; 4]>::try_from(bytes) {
        return u32::from_be_bytes(raw);
    }
    bytes.chunks_exact(4).fold(0u32, |sum, group| {
        sum.wrapping_add(
            group
                .iter()
                .fold(0u32, |v, &b| (v << 8).wrapping_add(b as i8 as u32)),
        )
    })
}
impl App {
    fn address_value(&mut self, ip: IpAddr, name: &str, scope: u32) -> Result<u32> {
        let (ty, bytes) = match ip {
            IpAddr::V4(v) => (V4, v.octets().to_vec()),
            IpAddr::V6(v) => (V6, v.octets().to_vec()),
        };
        let id = self.named(ty, name)?;
        self.charge(bytes.len())?;
        self.obj_mut(id)?.bytes = bytes;
        self.obj_mut(id)?.id = scope;
        Ok(id)
    }
    // 僅列舉工作階段自有的回送位址，不讀取主機的介面或硬體資訊。
    pub(super) fn network_interface(&mut self, m: &Member, a: &[u32]) -> Result<u32> {
        if self.services.loopback == 0 {
            self.services.loopback = self.named(IFACE, "lo")?;
        }
        let lo = self.services.loopback;
        match (m.name.as_str(), m.sig.as_str(), a) {
            (
                "getNetworkInterfaces" | "getInetAddresses" | "getSubInterfaces",
                "()Ljava/util/Enumeration;",
                _,
            ) => {
                let items = match m.name.as_str() {
                    "getNetworkInterfaces" => vec![lo],
                    "getInetAddresses" => vec![
                        self.address_value(Ipv6Addr::LOCALHOST.into(), "", 0)?,
                        self.address_value(Ipv4Addr::LOCALHOST.into(), "", 0)?,
                    ],
                    _ => vec![],
                };
                self.charge(items.len() * 4)?;
                let e = self.named("Ljava/util/Enumeration;", "")?;
                self.obj_mut(e)?.items = items;
                Ok(e)
            }
            ("getByName" | "getByInetAddress", _, [0]) => {
                self.exception("Ljava/lang/NullPointerException;", "網路介面查詢不可為空")
            }
            ("getByName", "(Ljava/lang/String;)Ljava/net/NetworkInterface;", [key]) => {
                Ok(if self.obj(*key)?.text == "lo" { lo } else { 0 })
            }
            ("getByIndex", "(I)Ljava/net/NetworkInterface;", [n]) => {
                if (*n as i32) < 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "負的介面編號");
                }
                Ok(if *n == 1 { lo } else { 0 })
            }
            ("getByInetAddress", "(Ljava/net/InetAddress;)Ljava/net/NetworkInterface;", [addr]) => {
                let ip = ip(&self.obj(*addr)?.bytes);
                Ok(
                    if ip == Some(Ipv4Addr::LOCALHOST.into())
                        || ip == Some(Ipv6Addr::LOCALHOST.into())
                    {
                        lo
                    } else {
                        0
                    },
                )
            }
            ("getName" | "getDisplayName", "()Ljava/lang/String;", [_]) => self.string("lo"),
            ("isLoopback" | "isUp", "()Z", [_]) | ("getIndex", "()I", [_]) => Ok(1),
            ("supportsMulticast" | "isPointToPoint" | "isVirtual", "()Z", [_])
            | ("getHardwareAddress", "()[B", [_])
            | ("getParent", "()Ljava/net/NetworkInterface;", [_]) => Ok(0),
            ("hashCode", "()I", [_]) => Ok(services::string_hash("lo")),
            ("equals", "(Ljava/lang/Object;)Z", [id, other]) => Ok((id == other).into()),
            ("toString", "()Ljava/lang/String;", [_]) => self.string("name:lo (lo)"),
            _ => bail!("不支援此網路介面操作"),
        }
    }
    pub(super) fn inet(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        let text = |id: u32| -> Result<String> {
            Ok(if id == 0 {
                String::new()
            } else {
                self.obj(id)?.text.clone()
            })
        };
        match (op, sig, args) {
            ("getByAddress", "([B)Ljava/net/InetAddress;", [_])
            | ("getByAddress", "(Ljava/lang/String;[B)Ljava/net/InetAddress;", [_, _])
            | (
                "getByAddress",
                "(Ljava/lang/String;[BI)Ljava/net/Inet6Address;"
                | "(Ljava/lang/String;[BLjava/net/NetworkInterface;)Ljava/net/Inet6Address;",
                [_, _, _],
            ) => {
                let host = if args.len() > 1 {
                    text(args[0])?
                } else {
                    String::new()
                };
                let id = args[usize::from(args.len() > 1)];
                if id == 0 {
                    return self.exception(UNKNOWN, "未提供位址");
                }
                let raw = self.obj(id)?;
                ensure!(raw.ty == "[B", "IP 位址需為位元組陣列");
                let Some(addr) = ip(&raw.bytes) else {
                    return self.exception(UNKNOWN, "位址長度應為 4 或 16");
                };
                let (addr, scope) = if args.len() == 3 {
                    if !addr.is_ipv6() {
                        return self.exception(UNKNOWN, "需要 IPv6 位址");
                    }
                    if sig.contains("NetworkInterface") && args[2] != 0 {
                        return self.exception(UNKNOWN, "網路介面不可用");
                    }
                    (addr, (args[2] as i32).max(0) as u32)
                } else {
                    (addr.to_canonical(), 0)
                };
                let host = host
                    .strip_prefix('[')
                    .and_then(|s| s.strip_suffix(']'))
                    .unwrap_or(&host);
                return self.address_value(addr, host, scope);
            }
            ("getLocalHost" | "getLoopbackAddress", "()Ljava/net/InetAddress;", []) => {
                return self.address_value(Ipv4Addr::LOCALHOST.into(), "localhost", 0);
            }
            ("getByName", "(Ljava/lang/String;)Ljava/net/InetAddress;", [input])
            | ("getAllByName", "(Ljava/lang/String;)[Ljava/net/InetAddress;", [input]) => {
                let name = text(*input)?;
                let Some(addr) = literal(&name) else {
                    return self.exception(UNKNOWN, "工作階段沒有名稱解析服務");
                };
                let host = if name.is_empty() || name.eq_ignore_ascii_case("localhost") {
                    "localhost"
                } else {
                    ""
                };
                let id = self.address_value(addr.to_canonical(), host, 0)?;
                if op == "getByName" {
                    return Ok(id);
                }
                let all = self.array("[Ljava/net/InetAddress;", 1)?;
                self.obj_mut(all)?.items[0] = id;
                return Ok(all);
            }
            ("createUnresolved", "(Ljava/lang/String;I)Ljava/net/InetSocketAddress;", [_, _])
            | ("<init>", "(Ljava/net/InetAddress;I)V" | "(Ljava/lang/String;I)V", [_, _, _])
            | ("<init>", "(I)V", [_, _]) => {
                let port = *args.last().unwrap();
                if port > 65535 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "連接埠超出範圍");
                }
                let create = op == "createUnresolved";
                let (addr, host) = if sig.starts_with("(Ljava/lang/String;") {
                    let key = args[usize::from(!create)];
                    if key == 0 {
                        return self.exception(
                            "Ljava/lang/IllegalArgumentException;",
                            "主機名稱不得為空參照",
                        );
                    }
                    let host = text(key)?;
                    let addr = if !create && let Some(addr) = literal(&host) {
                        self.address_value(addr.to_canonical(), &host, 0)?
                    } else {
                        0
                    };
                    (addr, host)
                } else {
                    let addr = if sig == "(I)V" || args[1] == 0 {
                        self.address_value(Ipv4Addr::UNSPECIFIED.into(), "", 0)?
                    } else {
                        args[1]
                    };
                    (addr, self.obj(addr)?.text.clone())
                };
                let id = if create {
                    self.named(SOCKET, "")?
                } else {
                    args[0]
                };
                self.charge(host.len())?;
                let data = if addr == 0 {
                    Vec::new()
                } else {
                    self.obj(addr)?.bytes.clone()
                };
                let target = self.obj_mut(id)?;
                target.scalar = port.into();
                target.listener = addr;
                target.bytes = data;
                target.text = host;
                return Ok(if create { id } else { 0 });
            }
            ("equals", "(Ljava/lang/Object;)Z", [a, b]) => return Ok(self.equal(*a, *b).into()),
            _ => (),
        }
        let [id] = args else {
            bail!("未支援此位址操作")
        };
        let value = self.obj(*id)?;
        let socket = value.ty == SOCKET;
        let host = value.text.clone();
        if socket {
            match (op, sig) {
                ("getPort", "()I") => return Ok(value.scalar as u32),
                ("isUnresolved", "()Z") => return Ok((value.listener == 0).into()),
                ("getAddress", "()Ljava/net/InetAddress;") => return Ok(value.listener),
                _ => (),
            }
        }
        if op == "hashCode" && sig == "()I" {
            let h = if value.bytes.is_empty() {
                services::string_hash(&host.to_ascii_lowercase())
            } else {
                hash(&value.bytes)
            };
            return Ok(h.wrapping_add(value.scalar as u32));
        }
        let addr = ip(&value.bytes);
        let scope = if socket && value.listener != 0 {
            self.obj(value.listener)?.id
        } else {
            value.id
        };
        let mut num = addr.map(|a| a.to_string()).unwrap_or_default();
        if scope != 0 {
            num.push_str(&format!("%{scope}"))
        }
        let name = if host.is_empty() { &num } else { &host };
        match (op, sig) {
            ("getHostName" | "getCanonicalHostName" | "getHostString", "()Ljava/lang/String;") => {
                self.string(name)
            }
            ("getHostAddress", "()Ljava/lang/String;") => self.string(&num),
            ("getScopeId", "()I") => Ok(scope),
            ("toString", "()Ljava/lang/String;") => {
                let s = if !socket {
                    format!("{host}/{num}")
                } else if addr.is_none() {
                    format!("{host}:{}", value.scalar)
                } else if value.bytes.len() == 16 {
                    format!("{host}/[{num}]:{}", value.scalar)
                } else {
                    format!("{host}/{num}:{}", value.scalar)
                };
                self.string(&s)
            }
            ("getAddress", "()[B") => {
                let data = value.bytes.clone();
                let a = self.array("[B", data.len())?;
                self.obj_mut(a)?.bytes = data;
                Ok(a)
            }
            ("isAnyLocalAddress", "()Z") => Ok(addr.is_some_and(|a| a.is_unspecified()).into()),
            ("isLoopbackAddress", "()Z") => Ok(addr.is_some_and(|a| a.is_loopback()).into()),
            ("isMulticastAddress", "()Z") => Ok(addr.is_some_and(|a| a.is_multicast()).into()),
            ("isLinkLocalAddress", "()Z") => Ok(match addr {
                Some(IpAddr::V4(v)) => v.is_link_local(),
                Some(IpAddr::V6(v)) => v.is_unicast_link_local(),
                None => false,
            }
            .into()),
            ("isSiteLocalAddress", "()Z") => Ok(match addr {
                Some(IpAddr::V4(v)) => v.is_private(),
                Some(IpAddr::V6(v)) => v.segments()[0] & 0xffc0 == 0xfec0,
                None => false,
            }
            .into()),
            _ => bail!("尚未支援此位址查詢"),
        }
    }
}

// DatagramPacket 描述原陣列中的一個區段，建立封包時不建立通訊端。
pub(super) const PACKET: &str = "Ljava/net/DatagramPacket;";
impl App {
    fn packet_region(&mut self, data: u32, off: u32, len: u32) -> Result<()> {
        if data == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "未提供封包資料");
        }
        let b = self.obj(data)?;
        ensure!(b.ty == "[B", "封包資料需為位元組陣列");
        if (off as usize).saturating_add(len as usize) > b.bytes.len() {
            return self.exception("Ljava/lang/IllegalArgumentException;", "封包範圍越界");
        }
        Ok(())
    }
    pub(super) fn packet(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少封包物件")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let [mut bytes, mut offset, mut len, mut address, mut port]: [u32; 5] = if name == "<init>"
        {
            [0, 0, 0, 0, u32::MAX]
        } else {
            self.obj(id)?
                .items
                .as_slice()
                .try_into()
                .context("未建立封包")?
        };
        let mut endpoint = None;
        let mut check_port = false;
        match (name, sig, rest) {
            ("<init>" | "setData", "([BII)V", [b, o, n]) => {
                bytes = *b;
                offset = *o;
                len = *n;
            }
            ("<init>", "([BI)V", [b, n]) => {
                bytes = *b;
                len = *n;
            }
            ("<init>", "([BILjava/net/InetAddress;I)V", [b, n, a, p])
            | ("<init>", "([BIILjava/net/InetAddress;I)V", [b, _, n, a, p]) => {
                bytes = *b;
                len = *n;
                address = *a;
                port = *p;
                check_port = true;
                if rest.len() == 5 {
                    offset = rest[1]
                }
            }
            ("<init>", "([BILjava/net/SocketAddress;)V", [b, n, s])
            | ("<init>", "([BIILjava/net/SocketAddress;)V", [b, _, n, s]) => {
                bytes = *b;
                len = *n;
                endpoint = Some(*s);
                if rest.len() == 4 {
                    offset = rest[1]
                }
            }
            ("setSocketAddress", "(Ljava/net/SocketAddress;)V", [s]) => endpoint = Some(*s),
            ("getData", "()[B", []) => return Ok(bytes),
            ("getLength", "()I", []) => return Ok(len),
            ("getOffset", "()I", []) => return Ok(offset),
            ("getAddress", "()Ljava/net/InetAddress;", []) => return Ok(address),
            ("getPort", "()I", []) => return Ok(port),
            ("getSocketAddress", "()Ljava/net/SocketAddress;", []) => {
                let s = self.named(SOCKET, "")?;
                self.inet(
                    &Member::new(SOCKET, "<init>", "(Ljava/net/InetAddress;I)V"),
                    &[s, address, port],
                )?;
                return Ok(s);
            }
            ("setLength", "(I)V", [n]) => len = *n,
            ("setAddress", "(Ljava/net/InetAddress;)V", [a]) => address = *a,
            ("setPort", "(I)V", [p]) => {
                port = *p;
                check_port = true;
            }
            ("setData", "([B)V", [b]) => {
                bytes = *b;
                offset = 0;
                len = if bytes == 0 {
                    0
                } else {
                    self.obj(bytes)?.bytes.len() as u32
                }
            }
            _ => bail!("尚未支援此封包操作"),
        }
        self.packet_region(bytes, offset, len)?;
        if let Some(s) = endpoint {
            if s == 0 || self.obj(s)?.ty != SOCKET || self.obj(s)?.listener == 0 {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "封包需要已解析的端點",
                );
            }
            address = self.obj(s)?.listener;
            port = self.obj(s)?.scalar as u32;
            check_port = true;
        }
        if check_port && port > 65535 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "連接埠超出範圍");
        }
        if address != 0 {
            ensure!(self.is_type(address, ADDRESS)?, "封包位址型別錯誤")
        }
        if name == "<init>" {
            self.charge(20)?
        }
        self.obj_mut(id)?.items = vec![bytes, offset, len, address, port];
        Ok(0)
    }
}
