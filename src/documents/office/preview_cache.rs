//! 桌面視窗持有一個匿名記憶體檔，僅供同一份 Office 文件 的排版預覽使用。
use super::Request;
use sha2::{Digest, Sha256};
use std::{
    fs::File,
    io::{self, Read, Write},
    os::{fd::FromRawFd, unix::fs::FileExt},
    path::Path,
};

const LIMIT: u64 = 16 * 1024 * 1024;
const HEADER: usize = 64;

pub(super) struct Cache {
    file: File,
    key: [u8; 32],
}

impl Cache {
    pub(super) fn open(
        dir: &Path,
        extension: &str,
        revision: &str,
        request: &Request,
    ) -> Option<Self> {
        let fd: i32 = std::env::var("AGENTICOS_OFFICE_CACHE_FD")
            .ok()?
            .parse()
            .ok()?;
        if fd < 3
            || std::fs::read_link(format!("/proc/self/fd/{fd}")).ok()?
                != Path::new("/memfd:agenticos-office (deleted)")
        {
            return None;
        }
        // SAFETY: 只接管新複製的描述元，原始描述元不傳入 LibreOffice。
        let file = unsafe {
            if libc::fcntl(fd, libc::F_GET_SEALS) < 0
                || libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC) < 0
            {
                return None;
            }
            if !request.preview {
                return None;
            }
            let copy = libc::fcntl(fd, libc::F_DUPFD_CLOEXEC, 3);
            if copy < 0 {
                return None;
            }
            File::from_raw_fd(copy)
        };
        // 只排除不影響排版的分頁參數，新增的編輯欄位預設納入雜湊。
        let mut state = serde_json::to_value(request).ok()?;
        for field in [
            "revision",
            "part",
            "offset",
            "page",
            "preview_pages",
            "preview_max_edge",
            "initial_preview",
            "preview_only",
        ] {
            state.as_object_mut()?.remove(field);
        }
        let mut hash = Sha256::new();
        hash.update(b"office-pdf-v2");
        hash.update(extension.as_bytes());
        hash.update(Sha256::digest(revision.as_bytes()));
        hash.update(Sha256::digest(serde_json::to_vec(&state).ok()?));
        io::copy(
            &mut File::open(dir.join(format!("source.{extension}"))).ok()?,
            &mut hash,
        )
        .ok()?;
        Some(Self {
            file,
            key: hash.finalize().into(),
        })
    }

    pub(super) fn restore(&self, dir: &Path) -> io::Result<bool> {
        let size = self.file.metadata()?.len();
        if size <= HEADER as u64 || size > LIMIT + HEADER as u64 {
            return Ok(false);
        }
        let mut header = [0; HEADER];
        self.file.read_exact_at(&mut header, 0)?;
        if header[..32] != self.key {
            return Ok(false);
        }
        let mut pdf = vec![0; size as usize - HEADER];
        self.file.read_exact_at(&mut pdf, HEADER as u64)?;
        if Sha256::digest(&pdf)[..] != header[32..] {
            return Ok(false);
        }
        let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
        tmp.write_all(&pdf)?;
        tmp.persist(dir.join("render.pdf"))?;
        Ok(true)
    }

    pub(super) fn store(&self, dir: &Path) -> io::Result<()> {
        let pdf = File::open(dir.join("render.pdf"))?;
        if pdf.metadata()?.len() > LIMIT {
            return Ok(());
        }
        let mut data = Vec::new();
        pdf.take(LIMIT + 1).read_to_end(&mut data)?;
        if data.len() as u64 > LIMIT || !crate::documents::pdf_preview::matches(&data) {
            return Ok(());
        }
        // 最後才寫入識別碼，中斷時下一次會重新排版。
        self.file.set_len(0)?;
        self.file.write_all_at(&data, HEADER as u64)?;
        self.file.write_all_at(&Sha256::digest(&data), 32)?;
        self.file.write_all_at(&self.key, 0)
    }
}
