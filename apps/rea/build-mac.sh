#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
. scripts/build-env.sh
cargo build --release --locked --bin agenticos -p agenticos
dest="$PWD/build/rea/REA.app/Contents"
mkdir -p "$dest/MacOS" "$dest/Resources"
swiftc -O -module-cache-path "$PWD/build/rea/modules" apps/rea/main.swift -o "$dest/MacOS/REA"
cp target/release/agenticos "$dest/MacOS/agenticos"
sed 's@src="/app.js"@src="app.js"@' apps/rea/index.html >"$dest/Resources/index.html"
cp apps/rea/app.js "$dest/Resources/"
cp -R apps/rea/licenses "$dest/Resources/"
cat >"$dest/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleName</key><string>REA</string>
<key>CFBundleExecutable</key><string>REA</string>
<key>CFBundleIdentifier</key><string>org.agenticos.rea</string>
<key>CFBundleVersion</key><string>1</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
codesign --force --sign - "$dest/MacOS/agenticos"
codesign --force --sign - "$dest/.."
codesign --verify --strict --deep "$dest/.."
