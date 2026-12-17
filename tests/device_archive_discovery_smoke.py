"""以 Linux 完整工具目錄及受限的 MCP 工作階段，驗證應用程式查詢與呼叫。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

binary = sys.argv[1]


def lookup(query):
    page = subprocess.check_output([binary, "--find-tools", query, "--json", "--limit", "4"],
                                   text=True, timeout=15)
    return [m["tool"]["name"] for m in json.loads(page)["matches"]]


for expected, queries in {
    "host_archive_preview": ["預覽壓縮檔內文字", "app:Archive Manager preview", "app:アーカイブ管理 プレビュー", "app:압축 파일 관리자 미리보기"],
    "host_archive_list": ["列出壓縮檔裡有哪些檔案", "list archive contents", "app:アーカイブ管理 一覧"],
    "host_archive_search": ["搜尋 ZIP 裡的檔名", "幫我找壓縮檔裡的報表", "app:Archive Manager find file",
                            "app:압축 파일 관리자 파일 검색", "app:壓縮檔管理員 搜尋"],
    "host_archive_verify": ["壓縮檔有沒有壞掉", "app:壓縮檔管理員 測試", "app:Archive Manager test"],
    "uart_open": ["app:development.uart 授權連線","開啟 UART","app:UART Serial Monitor open serial monitor"],
    "uart_selftest": ["UART 自測","app:development.uart 虛擬迴路測試","app:development.uart loopback"],
    "uart_ports": ["查詢 USB 串列埠", "app:UART Serial Monitor list ports",
                   "app:UART 串列埠工具 重新掃描", "app:UART シリアルモニター ポート一覧",
                   "app:UART 직렬 모니터 포트 목록"],
}.items():
    for query in queries:
        result = lookup(query)
        assert result[:1] == [expected], (query, result)
assert lookup("app:壓縮檔管理員 multi:列出|搜尋|測試") == [
    "host_archive_list", "host_archive_search", "host_archive_verify"]
assert not lookup("app:development.uart cli.host_archive_search")

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "資料.zip"
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr("其他.txt", "a")
        archive.writestr("年度/報表.txt", "b")
    stamp=json.loads(subprocess.check_output([binary,"--files","archive-list-json",path]))["revision"]
    requests = [
        ("initialize", {"protocolVersion": "2025-11-25"}),
        ("notifications/initialized", {}),
        ("tools/call", {"name": "agenticos.search", "arguments": {"query": "app:壓縮檔管理員 搜尋"}}),
        ("tools/call", {"name": "agenticos.search", "arguments": {"query": "app:壓縮檔管理員 測試"}}),
        ("tools/call", {"name": "agenticos.call", "arguments": {"name": "host_archive_search",
                         "arguments": {"path": str(path), "query": "報表", "start": "0", "revision": ""}}}),
        ("tools/call", {"name":"agenticos.call","arguments":{"name":"host_archive_preview",
            "arguments":{"path":str(path),"index":"1","revision":stamp}}}),
    ]
    lines = "".join(json.dumps({"jsonrpc": "2.0", "method": method, "params": params,
                               **({} if i == 2 else {"id": i})}) + "\n"
                    for i, (method, params) in enumerate(requests, 1))
    stdout = subprocess.check_output([binary, "--mcp", "--defer-tools", "--allow",
                                      "host_archive_search,host_archive_list,host_archive_verify,host_archive_preview",
                                      "--deny", "host_archive_verify"], input=lines, text=True, timeout=20)
    pages = [json.loads(line)["result"]["structuredContent"] for line in stdout.splitlines()[1:]]
    assert [t["name"] for t in pages[0]["tools"]] == ["host_archive_search"]
    assert not pages[1]["tools"]
    assert pages[3]["text"]=="b" and pages[3]["revision"]==stamp
    assert pages[2]["total"] == 1 and pages[2]["entries"][0]["index"] == 1
print("四語系應用程式查詢、批次探索、MCP 權限與實際 ZIP 查詢通過")
