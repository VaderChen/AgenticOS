//! 磁碟用量與檔案搜尋共用的副檔名分類。
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(usize)]
pub enum Category {
    Images,
    Audio,
    Video,
    Documents,
    Archives,
    Packages,
    DiskImages,
    Models,
    Code,
    HardLinks,
    Other,
    Metadata,
}

impl Category {
    pub const ALL: [(Self, &'static str); 12] = [
        (Self::Images, "images"),
        (Self::Audio, "audio"),
        (Self::Video, "video"),
        (Self::Documents, "documents"),
        (Self::Archives, "archives"),
        (Self::Packages, "packages"),
        (Self::DiskImages, "disk-images"),
        (Self::Models, "models"),
        (Self::Code, "code"),
        (Self::HardLinks, "hard-links"),
        (Self::Other, "other"),
        (Self::Metadata, "metadata"),
    ];

    pub fn key(self) -> &'static str {
        Self::ALL[self as usize].1
    }

    // 硬連結與中繼資料是空間統計項目，不是檔名類別。
    pub fn from_filter(value: &str) -> Option<Self> {
        Self::ALL.iter().find_map(|&(category, key)| {
            (key == value && !matches!(category, Self::HardLinks | Self::Metadata))
                .then_some(category)
        })
    }

    pub fn for_name(name: &[u8]) -> Self {
        let Some(dot) = name
            .iter()
            .rposition(|byte| *byte == b'.')
            .filter(|dot| *dot > 0)
        else {
            return Self::Other;
        };
        let ext = &name[dot + 1..];
        let mut lower = [0; 16];
        let Some(lower) = lower.get_mut(..ext.len()) else {
            return Self::Other;
        };
        lower.copy_from_slice(ext);
        lower.make_ascii_lowercase();
        match &*lower {
            b"png" | b"jpg" | b"jpeg" | b"gif" | b"webp" | b"svg" | b"bmp" | b"tif" | b"tiff"
            | b"heic" | b"heif" | b"avif" | b"ico" | b"dng" => Self::Images,
            b"mp3" | b"wav" | b"flac" | b"aac" | b"m4a" | b"ogg" | b"opus" | b"aiff" | b"alac" => {
                Self::Audio
            }
            b"mp4" | b"m4v" | b"mkv" | b"webm" | b"mov" | b"avi" | b"mpg" | b"mpeg" | b"wmv"
            | b"flv" | b"m2ts" | b"ogv" => Self::Video,
            b"txt" | b"md" | b"pdf" | b"rtf" | b"doc" | b"docx" | b"xls" | b"xlsx" | b"ppt"
            | b"pptx" | b"odt" | b"ods" | b"odp" | b"pages" | b"numbers" | b"key" | b"epub"
            | b"csv" | b"log" => Self::Documents,
            b"zip" | b"tar" | b"gz" | b"bz2" | b"xz" | b"zst" | b"7z" | b"rar" | b"tgz"
            | b"tbz2" | b"txz" => Self::Archives,
            b"apk" | b"aosapp" | b"deb" | b"rpm" | b"appimage" | b"flatpak" | b"msi" | b"pkg" => {
                Self::Packages
            }
            b"iso" | b"img" | b"dmg" | b"qcow" | b"qcow2" | b"vdi" | b"vmdk" | b"vhd" | b"vhdx"
            | b"ext4" | b"squashfs" | b"raw" => Self::DiskImages,
            b"gguf" | b"safetensors" | b"onnx" | b"tflite" | b"mlmodel" => Self::Models,
            b"c" | b"h" | b"cc" | b"cpp" | b"hpp" | b"rs" | b"zig" | b"go" | b"sh" | b"ps1"
            | b"js" | b"jsx" | b"ts" | b"tsx" | b"py" | b"rb" | b"php" | b"swift" | b"java"
            | b"kt" | b"cs" | b"html" | b"css" | b"sql" | b"json" | b"yaml" | b"yml" | b"toml"
            | b"xml" => Self::Code,
            _ => Self::Other,
        }
    }
}
