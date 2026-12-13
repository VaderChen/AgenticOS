#!/bin/sh
# 在隔離的 Linux 測試環境執行。使用自建版本庫，不連線。
set -eu
os=/opt/agenticos/agenticos
work=$(mktemp -d)
cd "$work"
export LC_ALL=C.UTF-8
svnadmin create repo
svn checkout -q "file://$work/repo" wc
printf '第一行\n共同\n最後一行\n' >'wc/文件 A'
svn add -q 'wc/文件 A'
svn propset -q svn:mime-type text/plain "wc/文件 A"
svn commit -m initial -q wc
"$os" --svn status "$work/wc" | grep '"text":""'
printf '附加\n' >>'wc/文件 A'
"$os" --svn status "$work/wc" | grep '文件 A'
"$os" --svn-ui diff "$work/wc" | grep '^+附加'
"$os" --svn-ui info "$work/wc" | grep '^Revision:'
if "$os" --svn status "$work" ;then exit 1;fi
if [ -x /svn-test ]; then /svn-test /fonts "$work/wc" "$work"; fi
git init -q sample
cp 'wc/文件 A' sample/file
"$os" --git-status "$work/sample" | grep 'file'
printf 'one\ntwo\nthree\n' >base
printf 'A\ntwo\nthree\n' >local
printf 'one\ntwo\nB\n' >incoming
sha256sum local base incoming >checks
"$os" --file-diff base local >delta && exit 1 || test "$?" -eq 1
patch -s -o patched base <delta
cmp patched local
"$os" --file-merge local base incoming >merged
printf 'A\ntwo\nB\n'|cmp - merged
sha256sum -c checks
printf 'B\ntwo\nthree\n' >incoming
"$os" --file-merge local base incoming >conflict && exit 1 || test "$?" -eq 1
grep '^<<<<<<< LOCAL' conflict
grep '^>>>>>>> INCOMING' conflict
echo '版本控制、差異檔及三方合併通過'
