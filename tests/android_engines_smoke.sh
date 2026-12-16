#!/bin/sh
# 隔離的 ARM64 Linux 容器，兩份上游原始碼唯讀掛載於 /opt，尚未安裝 ART。
set -eu
test "$(id -u)" != 0
export HOME=$(mktemp -d)
trap 'rm -rf "$HOME"' EXIT
cli=/opt/agenticos/agenticos
"$cli" --android --status --json > "$HOME/status"
"$cli" --android --shiraz-inspect "/sample file.apk" > "$HOME/sample"
"$cli" --android --check /netflix.apk --json > "$HOME/netflix"
python3 - "$HOME" <<'PY'
from pathlib import Path
import json, sys
def read(name):
    return json.loads((Path(sys.argv[1]) / name).read_text())
status = read("status")
for engine in ("shiraz", "a4l"):
    info = status["optional_engines"][engine]
    assert info["entry_present"] and info["missing"] and not info["components_present"]
assert "com.example.adaptiveicondemo" in json.dumps(read("sample")["manifest"])
data = read("netflix")
assert data["elf_issues_by_abi"] == {"x86_64": 7}
assert data["native_abi_matches"] is True
assert len(data["elf_issue_examples"]) == 7
assert all(i["actual"] == "x86" for i in data["elf_issue_examples"])
PY
"$cli" --android --set-engine auto
for engine in a4l shiraz invalid; do
    if "$cli" --android --set-engine "$engine"; then exit 1; fi
    test "$(cat "$HOME/.config/agenticos/android-engine")" = auto
done
echo '上游清單解析、引擎缺件、設定保留及 ELF 架構核對通過'
