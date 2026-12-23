#!/bin/sh
set -eu
app=$(cd "${1:?請提供 AgenticOS.app 路徑}" && pwd)
cd "$(dirname "$0")/.."
codesign --verify --deep --strict "$app"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
xcrun --sdk macosx swiftc -parse-as-library -O -swift-version 5 \
    Sources/DesktopOTA.swift Sources/DesktopInstallation.swift Scripts/installation-storage-smoke.swift \
    -o "$work/check-storage"
"$work/check-storage" "$app"
