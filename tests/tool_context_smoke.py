"""完整 Linux 目錄的自然語言工具選擇，只查詢不執行。"""
import json
import subprocess
import sys

cases = {
    "host_rename_preview": ["移除檔名的前綴", "把所有檔案後綴去掉", "remove the prefix from filenames", "ファイル名の末尾を削除", "파일 이름 접두사 제거"],
    "host_git_history_filter": ["Git 歷史排除合併", "git log --no-merges", "第一父提交", "找 Git 最早的提交", "list root commits in git"],
    "find_meeting_time": ["台北和倫敦什麼時候都在上班", "找跨時區的共同時段", "find a meeting across time zones", "時差のある都市の会議時間", "여러 도시의 회의 시간"],
    "office_read": ["預覽兩個投影片物件交換位置", "swap the positions of two shapes in PowerPoint"],
    "office_save": ["簡報物件對齊之後另存"],
    "office_update": ["簡報物件互換並寫回", "swap shapes in PowerPoint in place"],
    "spreadsheet_read": ["預覽試算表向下填滿公式", "preview Excel fill right", "Excel 轉為數值",
                         "Excel の文字列を数値に変換してプレビュー", "엑셀 텍스트를 숫자로 변환 미리보기",
                         "試算表向下填滿但不要寫回", "preview Excel before overwriting", "preview Excel sort", "預覽試算表向下填滿公式後另存副本"],
    "spreadsheet_save": ["Excel 文字轉數值並另存副本", "Excel fill right save as copy",
                         "엑셀 텍스트를 숫자로 변환하고 다른 이름으로 저장", "Excel 別名で保存"],
    "spreadsheet_update": ["將試算表文字轉為數字並寫回", "convert Excel text to numbers in place",
                           "Excel の文字列を数値に変換して上書き", "엑셀 숫자로 변환하고 덮어쓰기",
                           "用 cli.spreadsheet_update 預覽試算表", "preview Excel spreadsheet_update", "循環填滿"],
    "spreadsheet_pdf": ["預覽將試算表匯出 PDF"],
    "split_bill": ["聚餐均分", "代墊", "割り勘", "더치페이"],
    "desktop_text_lines": ["移動選取行", "增加縮排"],
    "json_tools": ["JSON 欄轉列"],
    "table_query": ["欄轉列"],
    "uninstall_app": ["移除應用程式"],
}


cases["host_git_history_filter"] += ["搜尋 Git 提交訊息", "依作者搜尋 Git 提交", "git log --author",
                                     "git log --grep", "Git コミットメッセージ検索", "Git 커밋 메시지 검색"]
cases["office_read"] += ["preview sort slides by title", "preview sort Word paragraphs", "預覽 Word 全部取代", "預覽簡報更換標題", "預覽投影片物件互換並寫回"]
cases["office_save"] += ["Word 另存副本", "Word 全部取代後另存副本", "簡報更換標題並另存副本", "save a copy of report.docx"]
cases["office_update"] += ["段落不分頁", "將 Word 段落排序寫回原檔", "overwrite report.pptx"]


def lookup(query, limit=1):
    matches = json.loads(subprocess.check_output(
        [sys.argv[1], "--find-tools", query, "--limit", str(limit), "--json"],
        timeout=10))["matches"]
    return [row["tool"]["name"] for row in matches]


# 需要已提供 Git 和 Office 工具的 Linux 目錄。
misses = []
for expected, queries in cases.items():
    for query in queries:
        actual = lookup(query)
        if actual != [expected]:
            misses.append((query, actual, expected))
            print(query, actual, expected)
print("未命中", len(misses), "/", sum(map(len, cases.values())))
assert not misses
tasks = ["移除檔名的前綴", "找跨時區的共同時段", "Git 歷史排除合併"]
assert lookup("multi:" + " | ".join(tasks), 3) == [
    "host_rename_preview", "find_meeting_time", "host_git_history_filter"]
assert lookup("cli.host_git_history_filter_missing") == []
assert lookup("cli:移除檔名的前綴") == ["host_rename_preview"]
print("多用途交錯搜尋、精確 ID 和命名空間篩選通過")

# 從延遲載入的目錄取第一項，確認限制清單仍然生效。
def deferred(deny):
    queries = ["預覽試算表向下填滿公式", "簡報更換標題並另存副本", "convert Excel text to numbers in place"]
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for i, query in enumerate(queries, 2):
        messages.append(dict(id=i, method="tools/call", params=dict(name="agenticos.search",
                             arguments=dict(query=query))))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    out = subprocess.check_output([sys.argv[1], "--mcp", "--defer-tools", "--page-size", "1",
                                   "--allow", "office_save,spreadsheet_read,spreadsheet_update", *deny],
                                  text=True, input=wire, timeout=20)
    return {r["id"]: [t["name"] for t in r["result"]["structuredContent"]["tools"]]
            for r in map(json.loads, out.splitlines()) if r["id"] > 1}


assert deferred([]) == {2:["spreadsheet_read"], 3:["office_save"], 4:["spreadsheet_update"]}
assert all("office_save" not in page for page in deferred(["--deny", "office_save"]).values())
print("Office 預覽、另存、寫回與延遲 MCP 權限篩選通過")

for app, task, expected in [
    ("office.documents", "預覽 Word 全部取代", "office_read"),
    ("office.presentations", "簡報更換標題並另存副本", "office_save"),
    ("office.spreadsheet", "convert Excel text to numbers in place", "spreadsheet_update"),
]:
    query = f"cli:app:{app} param:request {task}"
    result = json.loads(subprocess.check_output(
        [sys.argv[1], "--local-tool", "desktop.list_tools", json.dumps(dict(query=query, offset="0"))],
        timeout=15))
    assert result["mcp_names"][:1] == [expected], (query, result["mcp_names"])

assert lookup("multi:預覽試算表向下填滿公式 | 簡報更換標題並另存副本 | 將 Word 段落排序寫回原檔", 3) == [
    "spreadsheet_read", "office_save", "office_update"]
print("桌面套件範圍、參數限定與跨文件分項搜尋通過")
