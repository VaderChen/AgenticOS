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
    fn has_file_filter(&self) -> bool {
        self.text.split(|c: char| {
            c.is_whitespace() || matches!(c, '\'' | '"' | '`' | '(' | ')' | ',' | '，' | '「' | '」')
        }).any(|token| {
            token.split_once(':').is_some_and(|(key, value)| {
                !value.is_empty() && match key {
                    "owner" | "group" => value == "other"
                        || (key == "owner" && value == "me")
                        || (key == "group" && value == "primary")
                        || value.bytes().all(|b| b.is_ascii_digit()),
                    "suffix" => matches!(value, "none" | "present"),
                    "allocated" | "size" => value.starts_with(|c: char| c.is_ascii_digit() || matches!(c, '.' | '<' | '>' | '=')),
                    "storage" => matches!(value, "linked" | "compact"),
                    "perm" => matches!(value, "readonly" | "executable"),
                    "kind" => matches!(value, "file" | "folder" | "directory" | "link" | "symlink"),
                    "scope" => value == "volume",
                    "sort" => matches!(value, "size:asc" | "size:desc" | "modified:asc" | "modified:desc" | "name:asc" | "name:desc"),
                    "ext" | "-ext" | "dir" | "-dir" | "glob" | "-glob" | "modified" | "accessed" | "created" => !value.starts_with('/'),
                    _ => false,
                }
            })
        })
    }

    fn filtered_search(&self, criteria: bool) -> Option<&'static str> {
        let find = self.any("找|搜尋|查詢|列出|search|find|list|grep|検索|探す|검색|찾기|찾아");
        let storage = self.any("已配置空間|磁碟佔用量|allocated space|size on disk|ディスク上のサイズ|할당된공간|硬連結|稀疏檔|實佔較小|hard link|hard links|hardlink|hardlinks|sparse file|sparse files|ハードリンク|スパースファイル|하드링크|희소파일");
        let attributes = self.any(FILES)
            && self.any("唯讀|可執行|readonly|read-only|executable|読み取り専用|実行可能|읽기전용|실행가능");
        let suffix = self.any("無副檔名|沒有副檔名|有副檔名|extensionless|without an extension|without extensions|with extensions|拡張子なし|拡張子のない|拡張子がない|확장자없는|확장자가없는");
        let creation = self.any(FILES)
            && self.any("建立日期|建立時間|建立的|新增的|creation date|date created|created|作成日|作成した|생성일|생성된");
        let select = self.any("勾選|選取|select|選択|선택");
        let ownership = self.any(FILES)
            && self.any("擁有者|所有者|群組|屬於我|我擁有|owner|owned by|ownership|group id|uid|gid|グループ|自分の|소유자|소유한|그룹");
        let refine = self.any("加選|縮小選取|取消勾選|加入選取|從選取移除|to selection|from selection|to the selection|from the selection|refine file selection|選択に追加|選択から除外|選択を絞|선택에추가|선택에서제외|선택항목좁히기")
            || self.any("勾選|選取|selected|selection|選択中|선택한")
                && self.any("只保留|僅保留|再加入|剔除|keep only|keep matching|絞り込|だけ残|남기기")
            || criteria && self.any("只保留|keep only|deselect|選択解除|선택해제");
        if refine && (criteria || self.any(FILES) || ownership || creation) {
            return Some("desktop_file_refine_selection");
        }
        if select && (criteria || creation || ownership) {
            return Some("desktop_file_select_filter");
        }
        if !criteria && !suffix && !(find && (storage || attributes || creation || ownership)) {
            return None;
        }
        let content = self.any("內容|內文|文字|包含字串|grep|inside files|content|contents|containing|search text|find text|text in|内容|本文|文字列|내용|본문|문자열");
        Some(if content { "host_filtered_text_search" } else { "host_filtered_search" })
    }

    // 先分辨分頁所屬的 App。還原請求常同時提到「關閉」，優先處理還原。
    fn tab_tool(&self) -> Option<&'static str> {
        if !self.any("分頁|頁籤|窗格|tab|tabs|pane|panes|タブ|ペイン|탭|창틀") {
            return None;
        }
        let files = self.any("檔案總管|檔案管理員|檔案瀏覽器|file manager|file explorer|finder|ファイルマネージャ|エクスプローラー|파일관리자|파일탐색기");
        let terminal = self.any("終端機|終端器|terminal|ターミナル|터미널");
        if files == terminal || self.any("配置|版面|工作目錄|工作資料夾|layout|working directory|レイアウト|레이아웃") {
            return None;
        }
        let restore = self.any("重開|重新開啟|還原|復原|恢復|reopen|restore|undo close|開き直|復元|再度開|다시열|복원");
        let recently_closed = self.any("剛關|剛才關閉|最近關閉|已關閉|recently closed|last closed|閉じた|닫은");
        // 先判斷唯讀需求，避免把否定句中的動作當作要求。
        let inspect = self.any("只看|只查|只顯示|只列|查看|查詢|列出|清單|有哪些|哪幾個|哪個分頁|目前的分頁|list|which|show all|show current|inspect|view only|read only|read-only|一覧|確認だけ|表示のみ|목록|조회|확인만");
        let no_change = self.any("不要|不用|別關|別動|別切|別移|勿關|勿切|勿移|不切換|不移動|不關閉|不還原|不要重開|do not|don't|don’t|without|no changes|せず|しない|ないで|ずに|하지말|지말고|지않고");
        if files && recently_closed && (!restore || no_change || inspect) {
            return Some("file_closed_tabs");
        }
        if terminal && (restore || recently_closed) {
            return Some("terminal_reopen_status");
        }
        if inspect || no_change {
            return Some(if files { "file_manager_tabs" } else { "terminal_tabs" });
        }
        if files && restore {
            return Some("file_reopen_tab");
        }
        if files && self.any("釘選|固定分頁|固定頁籤|取消固定|pin|unpin|タブを固定|固定解除|탭고정") {
            return Some("file_pin_tab");
        }
        if files && self.any("複製分頁|複製一個分頁|建立副本|duplicate|複製する|タブを複製|탭복제") {
            return Some("file_duplicate_tab");
        }
        if self.any("移動|移到|移至|排到|排列|調整順序|reorder|move|移す|並べ替|이동|순서변경") {
            return Some(if files { "file_place_tab" } else { "terminal_place_tab" });
        }
        if self.any("切換|切到|選中|聚焦|switch|focus|select|切り替|選択|전환|선택") {
            return Some(if files { "file_focus_tab" } else { "terminal_focus_tab" });
        }
        if files && !recently_closed && self.any("關閉|關掉|close|閉じる|閉じて|닫기|닫아") {
            return Some("file_close_tab");
        }
        None
    }

    // 更名計畫和已完成的更名紀錄各有自己的唯讀入口。
    fn rename_inspection(&self) -> Option<&'static str> {
        if !self.any("更名|重新命名|改檔名|改名|rename|renaming|名前の変更|名前を変更|ファイル名の一括変更|リネーム|이름변경|이름일괄변경") {
            return None;
        }
        if !self.any(FILES)
            && self.any("分頁|工作表|專案|分支|對話|tab|tabs|worksheet|sheet|branch|project|conversation|タブ|シート|탭|시트")
        {
            return None;
        }
        let redo = self.any("重做|重作|再次套用|redo|reapply|やり直|再実行|다시실행");
        let undo = self.any("復原|還原|撤銷|撤回|undo|restore|取り消|元に戻|취소|되돌");
        let inspect = self.any("預覽|只查|查看|狀態|能否|可否|是否|不要套用|不要執行|不要變更|先看|preview|dry run|dry-run|read only|read-only|status|can i|can we|check if|without applying|do not apply|don't apply|プレビュー|確認|取り消せる|やり直せる|미리보기|상태|가능");
        if !inspect {
            return None;
        }
        if redo {
            Some("host_rename_redo_status")
        } else if undo {
            Some("host_rename_undo_status")
        } else if self.any(FILES)
            || self.any("批次|批量|batch|bulk|一括|일괄")
        {
            Some("host_rename_preview")
        } else {
            None
        }
    }

    fn archive_tool(&self) -> Option<&'static str> {
        if !self.any("壓縮檔|封存檔|zip|tar|tgz|tzst|7z|txz|tbz|archive|アーカイブ|圧縮ファイル|압축파일")
            || self.any("sha256|sha256sums|checksum manifest|校驗清單|雜湊清單|zip code|郵遞區號|json zip")
        {
            return None;
        }
        if self.any("測試|驗證|完整性|損壞|損毀|壞掉|破損|crc|crc32|verify|test|integrity|corrupt|damaged|検証|テスト|무결성|손상|테스트") {
            return Some("host_archive_verify");
        }
        if self.any("預覽|讀取文字|preview|read text|プレビュー|미리보기") {
            return Some("host_archive_preview");
        }
        let inside = self.any("裡|內的|檔內|封存內|其中|inside|within|in the archive|in the zip|archive entries|アーカイブ内|圧縮ファイル内|압축파일안|압축파일내");
        let files = self.any("檔名|檔案名稱|filename|file name|entry name|ファイル名|파일명");
        if self.any("搜尋|找|尋找|find|search|検索|探す|찾기|검색") && (inside || files) {
            return Some("host_archive_search");
        }
        if self.any("列出|有哪些|有什麼|清單|list|contents|一覧|목록")
            && (inside || self.any("內容|項目|contents|entries|中身|内容|내용"))
        {
            return Some("host_archive_list");
        }
        None
    }

    fn data_tool(&self) -> Option<&'static str> {
        if self.any("sha256sums|校驗清單|雜湊清單|checksum manifest|sha256 manifest|チェックサム一覧|체크섬목록") {
            if self.any("驗證|核對|檢查|比對|verify|check|validate|照合|検証|검증|확인") {
                return Some("host_verify_sha256_manifest");
            }
            if self.any("產生|建立|產出|生成|generate|create|make|作成|생성") {
                return Some("host_generate_sha256_manifest");
            }
        }
        let lists = self.any("兩份|兩張|兩個清單|兩組|lists|spreadsheets|two sheets|two tables|two orders|2つの|二つの|두목록|두시트|두주문");
        if lists && !self.any("json|合併|聯結|串接|join|merge|結合|병합")
            && self.any("訂單|清單|名單|出貨單|試算表|表格|工作表|tsv|lists|orders|spreadsheets|sheets|tables|リスト|注文|シート|목록|주문|시트")
            && self.any("核對|比對|對帳|重複|缺漏|漏掉|差異|共有|compare|reconcile|duplicates|missing|照合|重複|突き合わせ|대조|비교|중복|누락")
        {
            return Some("compare_lists");
        }
        None
    }

    fn multiple_cities(&self) -> bool {
        crate::calc::world_time::cities()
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
        // 「指定 PID」只說明範圍。再依資源與量測方式區分限制、累計和速率。
        "process_limits" => {
            q.any("開檔|檔案描述元|檔案控制代碼|open files|open file|file descriptors|nofile|ファイル記述子|파일디스크립터")
                && q.any("上限|限制|limit|limits|maximum|上限値|制限|제한")
                && q.any("pid|程序|行程|process|プロセス|프로세스")
                && !q.any("全系統|系統開檔|systemwide|system wide|file-max")
        }
        "process_status" => {
            q.any("缺頁|分頁錯誤|page faults|page fault|minor faults|major faults|minflt|majflt|ページフォールト|페이지폴트")
                && q.any("累計|累積|總數|total|cumulative|lifetime|since startup|累計値|누적")
                && !q.any("每秒|缺頁率|排行|速率|rate|rates|per second|ranking|top|毎秒|초당")
        }
        "host_archive_list" | "host_archive_search" | "host_archive_preview" | "host_archive_verify" => {
            q.archive_tool() == Some(name)
        }
        "desktop_file_selection" => {
            q.any("選取|勾選|只選|select|選択|선택")
                && (q.any("隱藏項目|隱藏檔|hidden items|hidden files|dotfiles|隠し項目|숨김항목|符號連結|symbolic links|symlinks|シンボリックリンク|심볼릭링크")
                    || q.any(FILES) && q.any("今天修改|昨天修改|本週修改|modified this week|今週更新|이번주수정|上週修改|modified last week|先週更新|지난주수정|本月修改|modified this month|今月更新|이번달수정|上月修改|modified last month|先月更新|지난달수정|今日修改|昨日修改|modified today|modified yesterday|今日更新|昨日更新|오늘수정|어제수정|空檔|零位元組|無副檔名|沒有副檔名|empty|zero byte|extensionless|without extensions|空ファイル|拡張子のない|빈파일|확장자없는"))
        }
        "host_rename_preview" => {
            let add = q.any("加上|加入|新增|add|append|prepend|追加|추가");
            let affix = q.any("前綴|後綴|副檔名|字首|字尾|prefix|suffix|extension|extensions|先頭|末尾|拡張子|접두사|접미사|확장자");
            let date = add && q.any("檔名|文件名|filename|filenames|file name|file names|ファイル名|파일이름")
                && q.any("日期|修改時間|建立時間|date|timestamp|作成日|更新日|日付|생성일|수정일|날짜");
            date || (q.any(FILES) && affix && (q.any(REMOVE) || add))
        }
        "uninstall_app" => {
            q.any("應用程式|應用程序|軟體套件|app|apps|application|package|アプリ|앱")
                && q.any(REMOVE)
                && !q.any(FILES)
        }
        "host_git_history_filter" => {
            q.any(GIT)
                && (q.any("--grep|--author|no-merges|first-parent|max-parents=0|--merges|--merges-only")
                    || (q.any("作者|訊息|提交說明|author|message|メッセージ|작성자|메시지")
                        && q.any("搜尋|篩選|查詢|search|filter|検索|검색"))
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
// 只解析一次，讓名稱、內文與勾選共用同一組判斷。
pub(super) fn file_query(text: &str, compact: &str) -> (Option<&'static str>, bool) {
    let q = Query { text, compact };
    let criteria = q.has_file_filter();
    (q.filtered_search(criteria), criteria)
}

pub(super) fn preferred_tool(text: &str, compact: &str) -> Option<&'static str> {
    let q = Query { text, compact };
    q.tab_tool()
        .or_else(|| q.rename_inspection())
        .or_else(|| q.data_tool())
        .or_else(|| document_tool(text, compact))

}

fn document_tool(text: &str, compact: &str) -> Option<&'static str> {
    let q = Query { text, compact };
    let sheet = q.any("試算表|活頁簿|工作表|儲存格|excel|xlsx|spreadsheet|workbook|worksheet|表計算|スプレッドシート|ワークシート|エクセル|엑셀|스프레드시트|워크시트");
    let slides = q.any(SLIDES);
    let statistics = q.any("統計|字數|字元數|段落數|投影片數|總頁數|statistics|character count|slide count|page count|文字数|単語数|集計|スライド数|통계|글자수|단어수|슬라이드수");
    let page_preview = q.any("預覽圖|縮圖|頁面預覽|純預覽|thumbnail|thumbnails|page preview|preview pages|サムネイル|ページプレビュー|미리보기|썸네일");
    let inspect = statistics || page_preview || q.any("word count") || q.any("連續翻頁|相鄰頁|批次預覽|預讀頁面|adjacent pages|preview pages|連続ページ|인접페이지")
        || (sheet && q.any("範圍摘要|公式查詢|查看公式|讀取|summary|read|show formulas|数式を表示|수식보기"));
    let paragraph_sort = q.any("段落|paragraphs|단락") && q.any("排序|升冪|降冪|sort|並べ替え|정렬");
    let document = slides || paragraph_sort || q.any("docx|word document|word檔|word文件|ワード文書|워드문서")
        || (q.any("word|ワード|워드") && (statistics || page_preview || q.any("另存|寫回|覆寫|儲存|預覽|別名保存|名前を付けて保存|上書き|다른이름|덮어쓰기|段落|標題|頁面|取代|大綱|文件|paragraph|paragraphs|replace all|heading|headings|outline|置換|見出し|단락|바꾸기|제목")));
    if sheet == document || q.any("pdf|csv|tsv|列印|print|印刷|인쇄") {
        return None;
    }
    let preview = q.any("預覽|只讀|唯讀|只查看|不儲存|不要儲存|不要另存|preview|read only|read-only|dry run|without saving|do not save|don't save|プレビュー|読み取り専用|保存せず|미리보기|읽기전용|저장하지");
    let copy = q.any("另存|儲存副本|存成副本|save as|save a copy|save a new copy|別名保存|名前を付けて保存|別名で保存|다른이름|복사본저장");
    let protect = q.any("不要更新|不更新|禁止更新|不要覆寫|不要寫回|不覆寫|不寫回|不改原檔|保留原檔|do not write back|without overwriting|do not overwrite|don't overwrite|上書きしない|上書きせず|덮어쓰지");
    let sorting = document && q.any("排序|升冪|降冪|sort|並べ替え|정렬")
        && q.any("段落|標題|投影片|paragraphs|title|slides|タイトル|スライド|제목|슬라이드|단락");
    let reorder = slides
        && q.any("對調|調換|互換|反轉|倒排|調整順序|重新排列|前移|後移|swap|reverse|reorder|入れ替|逆順|並べ替|순서변경|뒤집기|맞바꾸")
        && !q.any("放映|播放|輪播|slideshow|slide show|再生|슬라이드쇼");
    let update = ((sorting || reorder) && q.any("更新|update")) || q.any("寫回|更新原檔|覆寫|儲存原檔|存回原檔|in place|in-place|overwrite|update original|上書き|덮어쓰기|덮어써");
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
    } else if inspect || arrange || numeric || sorting || reorder {
        Some(tools[0])
    } else {
        None
    }
}
