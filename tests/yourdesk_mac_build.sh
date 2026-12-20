#!/bin/sh
# 使用原生 macOS 剪貼簿程式。測試只能讀寫隨機命名的獨立剪貼簿。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
upstream=$(cd "${1:?請指定 YourDesk 原始碼目錄}" && pwd -P)
out=${2:?請指定測試程式輸出路徑}
work=$(mktemp -d "$TMPDIR/agenticos-mac-paste.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cp tests/yourdesk_mac_paste.go.in "$work/main.go"
cp "$upstream/go.sum" "$work/"
python3 - "$upstream/internal/clipboard/native_darwin.go" "$work" <<'PY'
import json,sys,uuid,os
from pathlib import Path
src,work=map(Path,sys.argv[1:])
text=src.read_text()
assert '[NSPasteboard generalPasteboard]' in text
# 兩站同時使用同一份測試執行檔時，不可互相觸發新一輪剪貼簿同步。
board=f'[NSString stringWithFormat:@"{uuid.uuid4()}-%d", [[NSProcessInfo processInfo] processIdentifier]]'
text=text.replace('[NSPasteboard generalPasteboard]',f'[NSPasteboard pasteboardWithName:{board}]')
assert 'generalPasteboard' not in text
native=work/'testboard.go'
native.write_text(text+"""
func TestPasteboard(b []byte) error {return writeContent(content{Kind:"image",Data:b})}
func TestPasteFile(path string) error {return writeContent(content{Kind:"files",Paths:[]string{path}})}
func (s *Sync) TestDelivered(file bool) bool {
 // 檔案清單的 ACK 只會更新 current。內容另由 Linux 驗證雜湊與檔名。
 if file {
  revision := nativeRevision()
  s.pull.Lock()
  defer s.pull.Unlock()
  snap := s.pull.snapshots[s.pull.current]
  return snap != nil && snap.revision == revision
 }
 s.nativeMu.Lock()
 defer s.nativeMu.Unlock()
 return s.sentValid && s.sent==nativeRevision()
}
func (s *Sync) TestReady() bool {return s.remote.Load() && s.newChannelReady()}
""")
replace={str(src):str(native)}
# 刻意讓檢視端較晚公告能力，驗證主機不會遺漏第一筆附件。
if os.getenv("AOS_TEST_LATE_HELLO")=="1":
    sync=src.with_name('sync.go')
    code=sync.read_text()
    start='func (s *Sync) watch(ctx context.Context) {'
    assert code.count(start)==1
    (work/'late.go').write_text(code.replace(start,start+'\n time.Sleep(1500*time.Millisecond)'))
    replace[str(sync)]=str(work/'late.go')
(work/'overlay.json').write_text(json.dumps({'Replace':replace}))
PY
(
 cd "$work"
 export GOWORK=off
 go mod init yourdesk/agenticos-mac-test
 go mod edit -go="$(awk '$1=="go" {print $2;exit}' "$upstream/go.mod")" -require=yourdesk@v0.0.0 -replace="yourdesk=$upstream"
 CGO_ENABLED=1 go build -mod=mod -overlay=overlay.json -o viewer main.go
)
install -m 755 "$work/viewer" "$out"
