"""以完整 CLI 目錄及兩種 MCP 權限目錄檢查用途搜尋，不執行候選工具。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def find(query):
    output = subprocess.check_output([binary, "--find-tools", query, "--json"], timeout=20)
    return [m["tool"]["name"] for m in json.loads(output)["matches"]]


cases = {
    "計算跨年夜班的工時": "timesheet_total",
    "工時季報": "timesheet_total",
    "年度工時": "timesheet_total",
    "rest   between\tshifts": "timesheet_total",
    "勤務時間の年次集計": "timesheet_total",
    "근무　시간  분기 보고서": "timesheet_total",
    "估算這趟的油錢": "trip_cost",
    "依行號篩選差異": "text_diff_select",
    "排除差異區塊": "text_diff_select",
    "app:JSON Tools list keys": "json_keys",
    "app:development.json compare records": "json_compare_records",
    "app:JSON 工具 尋找所有同名欄位": "json_find_key",
    "找出兩份訂單裡重複的品號": "compare_lists",
    "compare two spreadsheets by order number and SKU": "compare_lists",
    "2つの注文リストを照合": "compare_lists",
    "두 주문 목록 비교": "compare_lists",
}
queries = {}
if sys.platform == "linux":
    queries = {
        "只預覽批次更名，不要套用批次更名": "host_rename_preview",
        "preview batch rename without applying changes": "host_rename_preview",
        "ファイル名の一括変更をプレビュー": "host_rename_preview",
        "파일 이름 일괄 변경 미리보기": "host_rename_preview",
        "查看上次批次更名能否復原，不要執行更名復原": "host_rename_undo_status",
        "check if I can undo the last rename without undoing it": "host_rename_undo_status",
        "名前の変更を取り消せるか": "host_rename_undo_status",
        "이름 변경 취소 상태": "host_rename_undo_status",
        "查看上次復原的批次更名能否重做，不要執行更名重做": "host_rename_redo_status",
        "can I redo the last rename after undo": "host_rename_redo_status",
        "名前の変更をやり直せるか": "host_rename_redo_status",
        "이름 변경 다시 실행 상태": "host_rename_redo_status",
        "把第2和第4張投影片對調": "office_read",
        "swap slides 2 and 5": "office_read",
        "スライドを逆順にする": "office_read",
        "슬라이드 순서 뒤집기": "office_read",
        "app:office.spreadsheet read": "spreadsheet_read",
        "app:office.presentations read": "office_read",
        "app:office.documents save": "office_save",
        "只查看終端機分頁，不要切換": "terminal_tabs",
        "不要移動檔案管理員分頁，只顯示目前位置": "file_manager_tabs",
        "列出檔案管理員最近關閉的分頁，不要還原": "file_closed_tabs",
        "list terminal tabs without switching": "terminal_tabs",
        "show recently closed file manager tabs without reopening": "file_closed_tabs",
        "ターミナルのタブを切り替えずに一覧表示": "terminal_tabs",
        "파일 관리자에서 닫은 탭 목록": "file_closed_tabs",
        "最近關閉的終端機分頁": "terminal_reopen_status",
        "預覽 Excel 資料轉為數值，不要更新原檔": "spreadsheet_read",
        "preview sorting Word paragraphs without saving": "office_read",
    }
    cases.update(queries)
    cases.update({
        "反轉所選投影片後另存新檔": "office_save",
        "swap slides 2 and 5 in place": "office_update",
        "套用批次更名": "host_rename_apply",
        "執行更名復原": "host_rename_undo",
        "重做上次更名": "host_rename_redo",
        "redo last batch rename": "host_rename_redo",
        "更新簡報標題排序": "office_update",
        "更新 Word 段落排序": "office_update",
        "簡報標題排序，不要更新原檔": "office_read",
        "預覽 Word 段落排序": "office_read",
        "Word 段落排序另存新檔": "office_save",
        "幫我核對下載的 ISO 跟 SHA256SUMS": "host_verify_sha256_manifest",
        "generate a new SHA256SUMS file": "host_generate_sha256_manifest",
        "重開剛才關閉的檔案管理員分頁": "file_reopen_tab",
        "列出檔案總管目前開啟的分頁": "file_manager_tabs",
        "把終端機第三個分頁移到第一個": "terminal_place_tab",
        "關掉檔案總管的第三個分頁": "file_close_tab",
    })

for text, expected in cases.items():
    names = find(text)
    if text in queries:
        assert names == [expected], (text, names)
    assert names and names[0] == expected, (text, names)


def search(deferred, denied):
    allow = sorted(set(cases.values()) | {"data_checksums", "json_compare_records", "json_tools"})
    if queries:
        allow += ["terminal_open", "terminal_focus_tab", "file_duplicate_tab", "file_focus_tab",
                  "file_place_tab", "spreadsheet_save", "spreadsheet_update", "desktop_open_group"]
    opts = ["--defer-tools"] if deferred else []
    if not deferred:
        allow.append("desktop.find_tools")
    if denied:
        opts += ["--deny", denied]
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized")]
    for query in cases:
        name = "agenticos.search" if deferred else "desktop.find_tools"
        calls.append(dict(id=len(calls), method="tools/call",
                          params=dict(name=name, arguments=dict(query=query))))
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in calls)
    output = subprocess.check_output([binary, "--mcp", "--allow", ",".join(allow), *opts],
                                     text=True, input=raw, timeout=30)
    rows = output.splitlines()[1:]
    assert len(rows) == len(cases)
    for (query, expected), row in zip(cases.items(), rows):
        data = json.loads(row)["result"]["structuredContent"]
        hits = ([t["name"] for t in data["tools"]] if deferred else
                [t["mcp_name"] for t in data["matches"]])
        assert denied not in hits, (query, hits)
        if query in queries or query.startswith("app:"):
            assert hits == ([] if expected == denied else [expected]), (query, hits)
        if expected != denied:
            assert hits and hits[0] == expected, (query, hits)
        if expected in ("file_reopen_tab", "file_manager_tabs"):
            assert "file_close_tab" not in hits, (query, hits)


for mode in (False, True):
    search(mode, None)
    search(mode, "json_keys")
    search(mode, "json_compare_records")
    search(mode, "timesheet_total")
    if queries:
        for deny in set(queries.values()):
            search(mode, deny)
    search(mode, "file_reopen_tab" if sys.platform == "linux" else "compare_lists")
print(f"{len(cases)} 組用途的 CLI、一般與按需 MCP 搜尋及權限測試通過")
