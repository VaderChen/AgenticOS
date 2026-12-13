//! 檔案管理員、命令列與 Agent 共用的開啟方式。
use std::ffi::OsStr;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum FileHandler {
    Preview,
    Text,
    Document,
    Media,
    Paint,
    Spreadsheet,
    Office,
    Table,
}

impl FileHandler {
    pub const fn wire(self) -> u8 {
        match self {
            Self::Preview => b'p',
            Self::Text => b't',
            Self::Document => b'd',
            Self::Media => b'm',
            Self::Paint => b'a',
            Self::Spreadsheet => b'L',
            Self::Office => b'E',
            Self::Table => b'1',
        }
    }

    pub const ALL: [Self; 8] = [
        Self::Preview,
        Self::Text,
        Self::Document,
        Self::Media,
        Self::Paint,
        Self::Spreadsheet,
        Self::Office,
        Self::Table,
    ];

    pub fn from_wire(code: u8) -> Option<Self> {
        Self::ALL.into_iter().find(|handler| handler.wire() == code)
    }

    pub fn from_name(name: &OsStr) -> Option<Self> {
        Self::ALL.into_iter().find(|handler| name == handler.name())
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::Preview => "preview",
            Self::Text => "text-editor",
            Self::Document => "document-editor",
            Self::Media => "media-player",
            Self::Paint => "paint",
            Self::Spreadsheet => "spreadsheet",
            Self::Office => "office",
            Self::Table => "table",
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn handler_names_and_wire_codes_round_trip() {
        for handler in FileHandler::ALL {
            assert!(FileHandler::from_wire(handler.wire()) == Some(handler));
            assert!(FileHandler::from_name(OsStr::new(handler.name())) == Some(handler));
        }
        assert!(FileHandler::from_wire(0).is_none());
        assert!(FileHandler::from_name(OsStr::new("")).is_none());
    }
}
