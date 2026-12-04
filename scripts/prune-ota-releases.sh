#!/bin/sh
# 在發布主機上執行。先移出已退役的 OTA，驗證 HTTPS 後，再清除輸出的備份目錄。
set -eu
test -d "${1:?缺少發布根目錄}"
test -f "${2:?缺少可信的驗章公鑰}"
root=$(realpath "$1")
key=$(realpath "$2")
shift 2
case "$root" in
    */website/apps/agenticos) archive=${root%/website/apps/agenticos};;
    *) echo '發布根目錄應以 website/apps/agenticos 結尾' >&2; exit 1;;
esac
export LC_ALL=C
cd "$root"
test -d releases
test -L stable
snapshot=$(realpath stable)
openssl dgst -sha256 -verify "$key" -signature "$snapshot/versions.json.sig" "$snapshot/versions.json" >/dev/null
keep=$(jq -er '
    select(.schema_version == 1 and (.releases | length >= 1 and length <= 5))
    | .latest as $latest
    | .releases | sort_by(.sequence)
    | select(.[-1].version == $latest and (map(.id) | length == (unique | length)))
    | .[].id | select(type == "string" and test("^0\\.[0-9]{2}\\.[0-9]{4}-build\\.[0-9]{4}$"))
    ' "$snapshot/versions.json")
count=$(jq -er '.releases | length' "$snapshot/versions.json")
test "$(printf '%s\n' "$keep" | wc -l)" -eq "$count"
for id in $keep; do
    test -d "releases/$id" && test ! -L "releases/$id"
done
latest=$(printf '%s\n' "$keep" | tail -n 1)
test "$snapshot" = "$root/releases/$latest"

# 已公開的安裝媒體獨立保管，原本的 HTTPS 路徑仍可使用。
for id do
    printf '%s\n' "$id" | grep -Eq '^0\.[0-9]{2}\.[0-9]{4}-build\.[0-9]{4}$'
    if printf '%s\n' "$keep" | grep -Fxq "$id"; then continue; fi
    for arch in ARM64 X64; do
        path="installer/$arch/standard/AgenticOS-$arch-standard.iso"
        src="releases/$id/$path"
        dest="installer-media/$id/$path"
        test -f "$src"
        mkdir -p "$(dirname "$dest")"
        if [ -e "$dest" ]; then
            cmp -s "$src" "$dest"
        else
            ln "$src" "$dest"
        fi
    done
done

backup="$archive/.agenticos-retired-$latest.bak"
mkdir -m 700 "$backup"
restore() {
    code=$?
    trap - EXIT
    if [ "$code" -ne 0 ]; then
        for entry in "$backup"/*; do
            [ -d "$entry" ] || continue
            name=${entry##*/}
            if [ -L "releases/$name" ]; then rm -- "releases/$name"; fi
            mv -- "$entry" "releases/$name"
        done
        rmdir "$backup"
    fi
    exit "$code"
}
trap restore EXIT
for entry in releases/*; do
    [ -d "$entry" ] && [ ! -L "$entry" ] || continue
    name=${entry##*/}
    printf '%s\n' "$name" | grep -Eq '^(0\.[0-9]{2}\.[0-9]{4}-build\.[0-9]{4}|0\.1\.0-r[0-9]+)$' || continue
    if printf '%s\n' "$keep" | grep -Fxq "$name"; then continue; fi
    if expr "$name" '>' "$latest" >/dev/null; then continue; fi
    test "$(realpath stable)" = "$snapshot"
    mv -- "$entry" "$backup/$name"
    for id do
        if [ "$name" = "$id" ]; then
            ln -s "../installer-media/$id" "$entry"
        fi
    done
    printf '已退役 %s\n' "$name"
done
printf '備份目錄 %s\n' "$backup"
