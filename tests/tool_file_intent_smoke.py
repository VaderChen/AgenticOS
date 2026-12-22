"""核對完整工具目錄和受限的延遲 MCP 目錄，僅查詢工具，不讀取使用者檔案。"""
import json
import subprocess
import sys

binary = sys.argv[1]
names = "host_filtered_search"
content = "host_filtered_text_search"
queries = {
    "desktop_file_select_filter": ["依擁有者勾選檔案", "select files by owner", "所有者でファイルを選択", "소유자로 파일 선택", "select group:primary", "選取今天建立的檔案", "select files created today", "作成日でファイルを選択", "생성일로 파일 선택"],
    names: ["owner:me", "OWNER:other", "owner:1000", "group:primary", "group:42", "依擁有者搜尋檔案",
            "find files by owner", "所有者でファイルを検索", "소유자로 파일 검색", "created:today", "找今天建立的檔案", "find files by creation date", "作成日でファイルを検索", "생성일로 파일 검색",
            "allocated:0", "ALLOCATED:..1MiB", "找出已配置空間較大的檔案", "find files by size on disk",
            "ディスク上のサイズで検索", "할당된 공간 검색", "suffix:none", "SUFFIX:present", "找出無副檔名的檔案", "find extensionless files",
            "拡張子のないファイルを検索", "확장자 없는 파일 검색", "storage:linked", "PERM:readonly", "storage:compact", "搜尋硬連結",
            "找出稀疏檔案", "search sparse files", "find hard links", "ハードリンクを検索",
            "하드 링크 검색", "ext:pdf", "modified:thismonth", "kind:folder", "sort:size:desc",
            "cli:perm:executable", "搜尋唯讀檔案"],
    content: ["grep OWNER:me", "搜尋內容 group:other", "依群組搜尋檔案文字", "search file contents by owner",
              "所有者でファイルの本文検索", "소유자로 파일 내용 검색", "grep CREATED:today", "搜尋今天建立的檔案內容", "search text by creation date", "作成日で本文検索", "생성일로 본문 검색",
              "grep allocated:>0", "搜尋沒有副檔名的檔案內容", "grep suffix:none", "在硬連結中搜尋文字", "找出唯讀檔案中包含的文字", "search text in sparse files",
              "ハードリンクの内容を検索", "하드 링크 내용 검색", "搜尋內容 storage:linked",
              "grep perm:readonly", "find text in read-only files", "ext:log 搜尋文字"],
}


def search(query, limit=1):
    data = subprocess.check_output([binary, "--find-tools", query, "--json", "--limit", str(limit)],
                                   timeout=15)
    return [row["tool"]["name"] for row in json.loads(data)["matches"]]


errors = []
for expected, examples in queries.items():
    for text in examples:
        result = search(text)
        if result != [expected]:
            errors.append((text, result, expected))
assert not errors, errors
assert search("multi:kind:folder | grep perm:readonly", 2) == [names, content]
assert search("cli.host_filtered_search") == [names]
assert search("cli.host_filtered_text_search") == [content]
print("四語工具查詢、條件語法、分項排序與精確名稱通過")


def catalog(deny):
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for i, text in enumerate(["storage:compact", "在硬連結中搜尋文字", "하드 링크 내용 검색"], 2):
        messages.append(dict(id=i, method="tools/call", params=dict(name="agenticos.search",
                             arguments=dict(query=text))))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
    output = subprocess.check_output([binary, "--mcp", "--defer-tools", "--page-size", "1",
                                      "--allow", names + "," + content, *deny],
                                     text=True, input=wire, timeout=20)
    return {r["id"]: [t["name"] for t in r["result"]["structuredContent"]["tools"]]
            for r in map(json.loads, output.splitlines()) if r["id"] > 1}


assert catalog([]) == {2: [names], 3: [content], 4: [content]}
restricted = catalog(["--deny", content])
assert restricted[2] == [names] and all(content not in hits for hits in restricted.values())
print("延遲 MCP 搜尋的第一項排序與拒絕清單通過")
