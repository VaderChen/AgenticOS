//! 開啟或檢視 .aosapp 時使用同一份已驗證的檔案內容。
pub(super) use agenticos::apps::inspection::matches;
use agenticos::{LANGUAGES, apps};
use std::{
    io::{self, ErrorKind, Write},
    path::Path,
};

pub(super) fn inspect(path: &Path, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let apps::inspection::Inspection { summary, bytes } = match apps::inspection::inspect(path) {
        Ok(inspection) => inspection,
        Err(err) if ui && err.kind() == ErrorKind::FileTooLarge => {
            return writeln!(out, "E\tapp_manifest_limit");
        }
        Err(err) if ui && err.kind() == ErrorKind::InvalidData => {
            return writeln!(out, "E\tapp_manifest_invalid");
        }
        Err(err) if ui && err.kind() == ErrorKind::StaleNetworkFileHandle => {
            return writeln!(out, "E\tapp_manifest_changed");
        }
        Err(err) => return Err(err),
    };
    if ui {
        writeln!(
            out,
            "A\t{}\t{}\t{}\t{}",
            summary.id, summary.revision, summary.category as usize, summary.sha256
        )?;
        writeln!(out, "{}", summary.file)?;
        for language in LANGUAGES {
            writeln!(out, "{}", apps::localized(&summary.name, language))?;
        }
        out.write_all(&bytes)
    } else {
        serde_json::to_writer_pretty(&mut *out, &summary)?;
        writeln!(out)
    }
}
