//! 開發時從 SDK 產生的型別與成員宣告。執行時不讀取 SDK、JAR 或原始碼。
use std::sync::OnceLock;

type Index = OnceLock<Vec<(&'static str, &'static str)>>;
fn row(table: &'static Index, data: &'static str, name: &str) -> Option<&'static str> {
    let table = table.get_or_init(|| {
        data.lines()
            .map(|row| row.split_once('\t').unwrap_or((row, "")))
            .collect()
    });
    table
        .binary_search_by_key(&name, |&(key, _)| key)
        .ok()
        .map(|i| table[i].1)
}
pub(super) const VM_STACK: &str = "Ldalvik/system/VMStack;";
pub fn lookup(name: &str) -> Option<&'static str> {
    if name == VM_STACK {
        return Some("Ljava/lang/Object;");
    }
    static TABLE: Index = Index::new();
    row(
        &TABLE,
        include_str!("../../../../assets/android-types.tsv"),
        name,
    )
}
// 選用程式庫的型別必須先依當前套件的清單判斷可見性。
pub(super) fn legacy_info(owner: &str, column: usize) -> Option<&'static str> {
    if !owner.starts_with("Lorg/apache/http/") {
        return None;
    }
    static TABLE: Index = Index::new();
    row(
        &TABLE,
        include_str!("../../../../assets/android-http-legacy.tsv"),
        owner,
    )?
    .split('|')
    .nth(column)
}
pub fn class_flags(owner: &str) -> Option<u32> {
    if owner == VM_STACK {
        return Some(0x11);
    }
    static TABLE: Index = Index::new();
    row(
        &TABLE,
        include_str!("../../../../assets/android-class-flags.tsv"),
        owner,
    )
    .or_else(|| legacy_info(owner, 0))
    .and_then(|s| u32::from_str_radix(s, 16).ok())
}
fn sdk_methods(owner: &str) -> impl Iterator<Item = (&'static str, &'static str, u32)> {
    static TABLE: Index = Index::new();
    row(
        &TABLE,
        include_str!("../../../../assets/android-methods.tsv"),
        owner,
    )
    .or_else(|| legacy_info(owner, 2))
    .into_iter()
    .flat_map(|s| s.split_terminator('\t'))
    .map(|item| {
        let (flags, member) = item.split_once(':').unwrap();
        let (name, sig) = member.split_at(member.find('(').unwrap());
        (name, sig, u32::from_str_radix(flags, 16).unwrap())
    })
}
pub fn methods(owner: &str) -> impl Iterator<Item = (&'static str, &'static str, u32)> {
    // SDK 公開表未列入的 Android 9 資產管理器入口，只連到工作階段檔案。
    sdk_methods(owner)
        .chain(
            (owner == "Landroid/content/res/AssetManager;")
                .then_some([
                    ("<init>", "()V", 1),
                    ("addAssetPath", "(Ljava/lang/String;)I", 1),
                ])
                .into_iter()
                .flatten(),
        )
        .chain((owner == VM_STACK).then_some(("getStackClass2", "()Ljava/lang/Class;", 0x109)))
}
pub fn fields(owner: &str) -> impl Iterator<Item = (&'static str, &'static str, u32)> {
    static TABLE: Index = Index::new();
    row(
        &TABLE,
        include_str!("../../../../assets/android-fields.tsv"),
        owner,
    )
    .or_else(|| legacy_info(owner, 3))
    .into_iter()
    .flat_map(|s| s.split_terminator('\t'))
    .map(|item| {
        let (flags, member) = item.split_once(':').unwrap();
        let (name, sig) = member.split_once(':').unwrap();
        (name, sig, u32::from_str_radix(flags, 16).unwrap())
    })
}
pub fn parents(name: &str) -> impl Iterator<Item = &'static str> {
    // 由平台工廠產生的私有實作不在 SDK 公開類別表，其公開父型別仍適用於轉型。
    use super::web::cronet;
    let parents = match name {
        cronet::COMPLETE => Some("Lorg/chromium/net/RequestFinishedInfo;"),
        cronet::METRICS => Some("Lorg/chromium/net/RequestFinishedInfo$Metrics;"),
        super::arrays::TREE_RANGE => Some("Ljava/util/NavigableMap;"),
        cronet::DELEGATE => Some("Lorg/chromium/net/ICronetEngineBuilder;"),
        cronet::ENGINE => Some("Lorg/chromium/net/ExperimentalCronetEngine;"),
        cronet::BUILDER => Some("Lorg/chromium/net/ExperimentalUrlRequest$Builder;"),
        cronet::REQUEST => Some("Lorg/chromium/net/ExperimentalUrlRequest;"),
        cronet::INFO => Some("Lorg/chromium/net/UrlResponseInfo;"),
        cronet::TASK => Some("Ljava/lang/Runnable;"),
        cronet::ERROR => Some("Lorg/chromium/net/NetworkException;"),
        cronet::SINK => Some("Lorg/chromium/net/UploadDataSink;"),
        super::service_loader::ITER => Some("Ljava/util/Iterator;"),
        super::concurrent::ADAPTER => Some("Ljava/util/concurrent/Callable;"),
        "Ljava/util/concurrent/Executors$DefaultThreadFactory;" => {
            Some("Ljava/util/concurrent/ThreadFactory;")
        }
        "Landroid/graphics/BlendMode;" => Some("Ljava/lang/Enum;"),
        "Landroid/graphics/BlendModeColorFilter;" => Some("Landroid/graphics/ColorFilter;"),
        "Lorg/xmlpull/v1/XmlPullParserException;" => Some("Ljava/lang/Exception;"),
        "Landroid/database/sqlite/SQLiteDirectCursorDriver;" => {
            Some("Landroid/database/sqlite/SQLiteCursorDriver;")
        }
        "Landroid/view/DisplayListCanvas;" | super::render_node::RECORDING => {
            Some("Landroid/graphics/Canvas;")
        }
        "Ljava/util/concurrent/ScheduledThreadPoolExecutor$ScheduledFutureTask;" => {
            Some("Ljava/util/concurrent/RunnableScheduledFuture;")
        }
        "Ljava/util/Collections$UnmodifiableMap;" => {
            Some("Ljava/util/Map;\tLjava/io/Serializable;")
        }
        "Ljava/util/Collections$UnmodifiableList;" => {
            Some("Ljava/util/List;\tLjava/io/Serializable;")
        }
        "Ljava/util/Collections$SetFromMap;" | "Ljava/util/Collections$UnmodifiableSet;" => {
            Some("Ljava/util/Set;\tLjava/io/Serializable;")
        }
        super::arrays::SUB_LIST => Some("Ljava/util/AbstractList;\tLjava/util/RandomAccess;"),
        "Ljava/util/Arrays$ArrayList;" => {
            Some("Ljava/util/AbstractList;\tLjava/util/RandomAccess;\tLjava/io/Serializable;")
        }
        _ => lookup(name).or_else(|| legacy_info(name, 1)),
    };
    parents.into_iter().flat_map(|s| s.split_terminator('\t'))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn sdk_signatures() {
        assert_eq!(class_flags("Ljava/util/List;").unwrap() & 0x200, 0x200);
        assert_eq!(class_flags("Ljava/lang/String;").unwrap() & 0x220, 0);
        for line in include_str!("../../../../assets/android-fields.tsv").lines() {
            let (owner, items) = line.split_once('\t').unwrap();
            assert!(lookup(owner).is_some());
            assert_eq!(fields(owner).count(), items.split('\t').count());
        }
        assert!(
            fields("Landroid/os/Build$VERSION;")
                .any(|(n, s, f)| n == "SDK_INT" && s == "I" && f & 8 != 0)
        );
        let rows = include_str!("../../../../assets/android-methods.tsv");
        for line in rows.lines() {
            let (owner, items) = line.split_once('\t').unwrap();
            assert!(lookup(owner).is_some());
            assert_eq!(sdk_methods(owner).count(), items.split('\t').count());
            assert!(
                methods(owner)
                    .take(sdk_methods(owner).count())
                    .eq(sdk_methods(owner))
            );
        }
        let assets = "Landroid/content/res/AssetManager;";
        let extra = methods(assets)
            .skip(sdk_methods(assets).count())
            .collect::<Vec<_>>();
        assert_eq!(
            extra,
            [
                ("<init>", "()V", 1),
                ("addAssetPath", "(Ljava/lang/String;)I", 1)
            ]
        );
        for method in extra {
            assert!(!sdk_methods(assets).any(|item| item == method));
        }
        assert!(
            methods("Ljava/lang/String;").any(|(name, sig, f)| name == "valueOf"
                && sig == "(I)Ljava/lang/String;"
                && f & 8 != 0)
        );
        assert!(
            !methods("Ljava/lang/String;").any(|(name, sig, _)| name == "length" && sig == "(I)I")
        );
    }
    #[test]
    fn sdk_inheritance() {
        let rows = include_str!("../../../../assets/android-types.tsv")
            .lines()
            .collect::<Vec<_>>();
        assert!(rows.windows(2).all(|pair| pair[0] < pair[1]));
        for line in rows {
            let mut parts = line.split('\t');
            let ty = parts.next().unwrap();
            assert!(lookup(ty).is_some());
            assert!(parents(ty).eq(parts));
        }
        assert!(parents("Ljava/io/FileNotFoundException;").any(|t| t == "Ljava/io/IOException;"));
        assert!(parents("Landroid/text/Editable;").any(|t| t == "Ljava/lang/CharSequence;"));
        assert!(!parents("Landroid/widget/ArrayAdapter;").any(|t| t == "Landroid/view/View;"));
    }
}
