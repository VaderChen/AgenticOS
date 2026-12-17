#!/bin/sh
# 在開發機建置可放入 Alpine 的靜態引擎。輸出目錄須由呼叫者指定。
set -eu
out=${1:?請指定輸出目錄}
target=${2:-x86_64-unknown-linux-musl}
mkdir -p "$out"
out=$(cd "$out" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
rev=b611c3024924cf9fa20a048dfeaaafd3ce1e39c2
archive="$out/owly-$rev.tar.gz"
[ -f "$archive" ] || curl --fail --location --proto '=https' "https://codeload.github.com/t4t5/owly/tar.gz/$rev" -o "$archive"
echo "88b4fd9ec53ef4724df7806a6400543052ed25ff304fe063143395da15b0575e  $archive" | shasum -a 256 -c -
src=$(mktemp -d "$out/src.XXXXXXXX")
tar xzf "$archive" -C "$src" --strip-components=1
cd "$src"
patch -p1 <"$here/musl.patch"
patch -p1 <"$here/connected.patch"
patch -p1 <"$here/once.patch"
cargo zigbuild --locked --release -p owlyd -p owly-cli --target "$target" --target-dir "$out/target"
cp "$out/target/$target/release/owly" "$out/target/$target/release/owlyd" "$out/"
cp LICENSE "$out/owly.LICENSE"
cp packaging/io.github.t4t5.Owly.conf packaging/io.github.t4t5.Owly.policy "$out/"
cp "$here/owlyd.init" "$here/install.sh" "$out/"
cp "$here/agenticos.rules" "$here/mt7925-concurrent.toml" "$here/mt7925-exclusive.toml" "$out/"
