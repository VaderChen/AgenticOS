//! 用獨立連線讀取外部合成器的公告。不碰啟動器繼承給應用的單次連線。
use super::*;
use rustix::net::{AddressFamily, SocketAddrUnix, SocketFlags, SocketType, connect, socket_with};
use std::time::Instant;

#[derive(Default)]
pub(super) struct Registry {
    compositor: bool,
    shell: bool,
    dmabuf: u32,
    subcompositor: bool,
}
impl Registry {
    pub(super) fn supported(&self) -> bool {
        self.compositor && self.shell && self.dmabuf >= 2
    }
    pub(super) fn info(&self) -> Value {
        json!({"wl_compositor":self.compositor,"xdg_wm_base":self.shell,
            "linux_dmabuf_version":self.dmabuf,"wl_subcompositor":self.subcompositor,
            "gpu_protocols":self.supported()})
    }
}

pub(super) fn registry() -> Result<Registry> {
    ensure!(
        env::var_os("WAYLAND_SOCKET").is_none(),
        "保留繼承的 Wayland 連線"
    );
    let mut path = std::path::PathBuf::from(
        env::var_os("WAYLAND_DISPLAY").context("缺少外部 Wayland 工作階段")?,
    );
    if !path.is_absolute() {
        let dir = env::var_os("XDG_RUNTIME_DIR").context("缺少 Wayland 執行目錄")?;
        ensure!(
            Path::new(&dir).is_absolute() && path.components().count() == 1,
            "Wayland 路徑無效"
        );
        path = Path::new(&dir).join(path);
    }
    let socket = socket_with(
        AddressFamily::UNIX,
        SocketType::STREAM,
        SocketFlags::NONBLOCK | SocketFlags::CLOEXEC,
        None,
    )?;
    connect(&socket, &SocketAddrUnix::new(path.as_path())?)?;
    let mut stream = UnixStream::from(socket);
    stream.set_nonblocking(false)?;
    stream.set_write_timeout(Some(Duration::from_millis(100)))?;
    // wl_display.get_registry(new_id=2)，接著 wl_display.sync(new_id=3)。
    let request = [1_u32, 12 << 16 | 1, 2, 1, 12 << 16, 3].map(u32::to_ne_bytes);
    stream.write_all(request.as_flattened())?;
    let deadline = Instant::now() + Duration::from_millis(350);
    let mut read = |mut buf: &mut [u8]| -> Result<()> {
        while !buf.is_empty() {
            let remaining = deadline.saturating_duration_since(Instant::now());
            ensure!(!remaining.is_zero(), "Wayland 公告逾時");
            stream.set_read_timeout(Some(remaining))?;
            let n = stream.read(buf)?;
            ensure!(n > 0, "Wayland 公告中斷");
            buf = &mut buf[n..];
        }
        Ok(())
    };
    let mut registry = Registry::default();
    let mut buf = [0u8; 1024];
    let word = |v: &[u8]| u32::from_ne_bytes([v[0], v[1], v[2], v[3]]);
    for _ in 0..512 {
        read(&mut buf[..8])?;
        let id = word(&buf);
        let code = word(&buf[4..]);
        let size = (code >> 16) as usize;
        ensure!(
            size >= 8 && size <= buf.len() && size % 4 == 0,
            "Wayland 封包長度錯誤"
        );
        let body = &mut buf[8..size];
        read(body)?;
        match (id, code & 65535) {
            (3, 0) if body.len() == 4 => return Ok(registry),
            (2, 0) if body.len() >= 16 => {
                let len = word(&body[4..]) as usize;
                ensure!(
                    len > 0
                        && len <= body.len() - 12
                        && len.next_multiple_of(4) + 12 == body.len()
                        && body[7 + len] == 0,
                    "Wayland 介面名稱錯誤"
                );
                let version = word(&body[body.len() - 4..]);
                match &body[8..7 + len] {
                    b"wl_compositor" => registry.compositor = true,
                    b"xdg_wm_base" => registry.shell = true,
                    b"zwp_linux_dmabuf_v1" => registry.dmabuf = registry.dmabuf.max(version),
                    b"wl_subcompositor" => registry.subcompositor = true,
                    _ => (),
                }
            }
            (1, 1) | (2, 1) => (),
            _ => bail!("Wayland 公告失敗"),
        }
    }
    bail!("Wayland 公告超過上限")
}
