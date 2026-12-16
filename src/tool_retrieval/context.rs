//! 同一用途的必要概念可以分開出現，單獨出現的動詞不代表操作對象。
use super::contains_phrase;

struct Query<'a> {
    text: &'a str,
    compact: &'a str,
}

impl Query<'_> {
    fn any(&self, alternatives: &str) -> bool {
        alternatives.split('|').any(|term| {
            if term.is_ascii() {
                contains_phrase(self.text, term)
            } else {
                self.compact.contains(term)
            }
        })
    }

    // 僅辨識工具選擇所需的線索，實際條件仍交給檔案搜尋解析。
    fn filtered_search(&self) -> Option<&'static str> {
        let criteria = self.text.split(|c: char| {
            c.is_whitespace() || matches!(c, '\'' | '"' | '`' | '(' | ')' | ',' | '，' | '「' | '」')
        }).any(|token| {
            token.split_once(':').is_some_and(|(key, value)| {
                !value.is_empty() && match key {
                    "suffix" => matches!(value, "none" | "present"),
                    "storage" => matches!(value, "linked" | "compact"),
                    "perm" => matches!(value, "readonly" | "executable"),
                    "kind" => matches!(value, "file" | "folder" | "directory" | "link" | "symlink"),
                    "scope" => value == "volume",
                    "sort" => matches!(value, "size:asc" | "size:desc" | "modified:asc" | "modified:desc" | "name:asc" | "name:desc"),
                    "ext" | "-ext" | "dir" | "-dir" | "glob" | "-glob" | "modified" | "accessed" => !value.starts_with('/'),
                    _ => false,
                }
            })
        });
        let find = self.any("找|搜尋|查詢|列出|search|find|list|grep|検索|探す|검색|찾기|찾아");
        let storage = self.any("硬連結|稀疏檔|實佔較小|hard link|hard links|hardlink|hardlinks|sparse file|sparse files|ハードリンク|スパースファイル|하드링크|희소파일");
        let attributes = self.any(FILES)
            && self.any("唯讀|可執行|readonly|read-only|executable|読み取り専用|実行可能|읽기전용|실행가능");
        let suffix = self.any("無副檔名|沒有副檔名|有副檔名|extensionless|without an extension|without extensions|with extensions|拡張子なし|拡張子のない|拡張子がない|확장자없는|확장자가없는");
        if !criteria && !suffix && !(find && (storage || attributes)) {
            return None;
        }
        let content = self.any("內容|內文|文字|包含字串|grep|inside files|content|contents|containing|search text|find text|text in|内容|本文|文字列|내용|본문|문자열");
        Some(if content { "host_filtered_text_search" } else { "host_filtered_search" })
    }

    fn multiple_cities(&self) -> bool {
        crate::world_time::cities()
            .filter(|(_, labels)| {
                labels.iter().any(|label| {
                    if label.is_ascii() {
                        contains_phrase(self.text, &label.to_ascii_lowercase())
                    } else {
                        self.compact.contains(label)
                    }
                })
            })
            .nth(1)
            .is_some()
    }
}

const FILES: &str = "檔名|檔案|資料夾|文件名|filename|filenames|file|files|folder|folders|ファイル|フォルダ|파일|폴더";
const REMOVE: &str = "移除|刪除|去掉|去除|拿掉|remove|strip|delete|削除|取り除|제거|삭제";
const GIT: &str = "git|提交紀錄|提交歷史|commit|commits|コミット|커밋";
const SLIDES: &str = "簡報|投影片|powerpoint|pptx|slide|slides|スライド|슬라이드";

pub(super) fn matches(name: &str, text: &str, compact: &str) -> bool {
    let q = Query { text, compact };
    match name {
        "host_filtered_search" | "host_filtered_text_search" => q.filtered_search() == Some(name),
        "host_rename_preview" => {
            q.any(FILES)
                && q.any("前綴|後綴|副檔名|字首|字尾|prefix|suffix|extension|extensions|先頭|末尾|拡張子|접두사|접미사|확장자")
                && (q.any(REMOVE) || q.any("加上|加入|新增|add|append|prepend|追加|추가"))
        }
        "uninstall_app" => {
            q.any("應用程式|應用程序|軟體套件|app|apps|application|package|アプリ|앱")
                && q.any(REMOVE)
                && !q.any(FILES)
        }
        "host_git_history_filter" => {
            q.any(GIT)
                && (q.any("no-merges|first-parent|max-parents=0|--merges|--merges-only")
                    || q.any("最早|起點|根提交|root|roots|initial|最初|起点|루트|최초")
                    || (q.any("合併|merge|merges|マージ|병합")
                        && q.any("排除|略過|僅列|只看|exclude|excluding|skip|without|only|除外|제외")))
        }
        "find_meeting_time" => {
            q.any("共同時段|共同時間|上班|開會|會議|meeting|overlap|business hours|会議|勤務時間|회의|근무시간")
                && (q.any("跨時區|時差|不同時區|各地|time zones|timezones|time zone|timezone|タイムゾーン|시간대|여러도시")
                    || q.multiple_cities())
        }
        _ => false,
    }
}

// 一次判定整個查詢的檔案類型與寫入意圖，避免操作關鍵字蓋過「預覽」或「另存」。
pub(super) fn document_tool(text: &str, compact: &str) -> Option<&'static str> {
    let q = Query { text, compact };
    let sheet = q.any("試算表|活頁簿|工作表|儲存格|excel|xlsx|spreadsheet|workbook|worksheet|表計算|ワークシート|エクセル|엑셀|스프레드시트|워크시트");
    let slides = q.any(SLIDES);
    let document = slides || q.any("docx|word document|word檔|word文件|ワード文書|워드문서")
        || (q.any("word|ワード|워드") && q.any("另存|寫回|覆寫|儲存|預覽|別名保存|名前を付けて保存|上書き|다른이름|덮어쓰기|段落|標題|頁面|取代|大綱|文件|paragraph|paragraphs|replace all|heading|headings|outline|置換|見出し|단락|바꾸기|제목"));
    if sheet == document || q.any("pdf|csv|tsv|列印|print|印刷|인쇄") {
        return None;
    }
    let preview = q.any("預覽|只讀|唯讀|不儲存|不要儲存|preview|read only|read-only|dry run|without saving|プレビュー|読み取り専用|미리보기|읽기전용");
    let copy = q.any("另存|儲存副本|存成副本|save as|save a copy|save a new copy|別名保存|名前を付けて保存|別名で保存|다른이름|복사본저장");
    let protect = q.any("不要覆寫|不要寫回|不覆寫|不寫回|不改原檔|保留原檔|do not write back|without overwriting|do not overwrite|don't overwrite|上書きしない|上書きせず|덮어쓰지");
    let update = q.any("寫回|更新原檔|覆寫|儲存原檔|存回原檔|in place|in-place|overwrite|update original|上書き|덮어쓰기|덮어써");
    let arrange = slides
        && q.any("物件|形狀|圖案|圖片|objects|shapes|pictures|オブジェクト|図形|개체|도형")
        && q.any("交換|互換|輪換|對齊|等距|等寬|等高|格線|網格|grid|グリッド|격자|swap|switch|cycle|align|distribute|入れ替え|整列|바꾸기|정렬");
    let numeric = sheet
        && q.any("轉數值|轉為數值|轉成數值|轉數字|轉為數字|轉成數字|to numbers|to a number|to numeric|数値に変換|숫자로변환");
    let tools = if sheet {
        ["spreadsheet_read", "spreadsheet_save", "spreadsheet_update"]
    } else {
        ["office_read", "office_save", "office_update"]
    };
    if preview {
        Some(tools[0])
    } else if copy {
        Some(tools[1])
    } else if protect {
        Some(tools[0])
    } else if update {
        Some(tools[2])
    } else if arrange || numeric {
        Some(tools[0])
    } else {
        None
    }
}
