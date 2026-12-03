#!/bin/sh
# 在有 e2fsprogs 與 e2fsprogs-extra 的 Linux 上檢查離線映像副本。
set -eu
tool=$(readlink -f "${1:?請指定 agenticos-ext4-copy}")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p files/dir
printf 'AgenticOS test\n' >files/kept
chmod 640 files/kept
ln files/kept files/dir/hard
ln -s ../kept files/dir/sym
truncate -s 2M files/dir/sparse
printf tail | dd of=files/dir/sparse bs=1024 seek=1500 conv=notrunc 2>/dev/null
dd if=/dev/zero bs=1M count=8 2>/dev/null | tr '\000' Z >files/deleted
truncate -s 32M source.ext4
mke2fs -q -F -t ext4 -b 4096 -d files source.ext4
old=$(debugfs -R 'bmap /deleted 1' source.ext4 2>/dev/null)
debugfs -w -R 'ea_set /kept user.agenticos retained' source.ext4 2>/dev/null
debugfs -w -R 'rm /deleted' source.ext4 2>/dev/null
digest=$(sha256sum source.ext4)
reject() { if "$tool" "$1" "$2"; then echo '已接受應拒絕的映像或目的' >&2; exit 1; fi; }
( exec 9<>source.ext4; reject source.ext4 busy.ext4 )
( exec 9<source.ext4; reject source.ext4 busy.ext4 )
[ ! -e busy.ext4 ]
ln -s source.ext4 alias; reject alias output.ext4
ln -s missing destination; reject source.ext4 destination
[ -L destination ] && [ ! -e missing ]
cp source.ext4 dirty.ext4
debugfs -w -R 'ssv state 2' dirty.ext4 >/dev/null 2>&1
reject dirty.ext4 output.ext4
[ ! -e output.ext4 ]
cp source.ext4 damaged.ext4
debugfs -w -R 'freei /kept' damaged.ext4 >/dev/null 2>&1
reject damaged.ext4 output.ext4
[ ! -e output.ext4 ]
"$tool" --help | grep 'agenticos-ext4-copy SOURCE.ext4 NEW.ext4'
"$tool" source.ext4 output.ext4
before=$(sha256sum output.ext4)
reject source.ext4 output.ext4
[ "$(sha256sum output.ext4)" = "$before" ]
[ "$(sha256sum source.ext4)" = "$digest" ]
[ "$(stat -c %s source.ext4)" = "$(stat -c %s output.ext4)" ]
[ "$(stat -c %b source.ext4)" -gt "$(stat -c %b output.ext4)" ]
for fs in source output; do
    for path in /kept /dir/hard /dir/sym /dir/sparse; do debugfs -R "stat $path" "$fs.ext4" 2>/dev/null; done >"$fs.stat"
    debugfs -R 'ea_get /kept user.agenticos' "$fs.ext4" 2>/dev/null >"$fs.ea"
    debugfs -R "dump /dir/sparse $fs.sparse" "$fs.ext4" >/dev/null 2>&1
    debugfs -R "dump /kept $fs.kept" "$fs.ext4" >/dev/null 2>&1
    cmp files/dir/sparse "$fs.sparse"
    cmp files/kept "$fs.kept"
done
cmp source.stat output.stat
cmp source.ea output.ea
grep retained output.ea
dd if=source.ext4 bs=4096 count=1 skip="$old" 2>/dev/null >stale
[ "$(head -c 1 stale)" = Z ]
dd if=output.ext4 bs=4096 count=1 skip="$old" 2>/dev/null >released
dd if=/dev/zero bs=4096 count=1 2>/dev/null | cmp - released
echo EXT4_COPY_SMOKE_PASS
