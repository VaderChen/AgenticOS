#!/bin/sh
# 使用專案已解析的 llama.xcframework，無須下載模型或連線。
set -eu
cd "$(dirname "$0")/.."
xc=${1:?請指定 llama.xcframework 絕對路徑}
tmp=$(mktemp -d)
trap 'rm -f "$tmp/budget"; rmdir "$tmp"' EXIT
set -- Sources/AppleDisplayTools.swift Sources/Conversation.swift Sources/ResponsesClient.swift Sources/ProviderModels.swift Sources/LinuxRuntime.swift \
    Sources/LocalModels.swift Sources/LocalInference.swift Sources/NeuralEngineInference.swift \
    Scripts/inference-budget-smoke.swift
lib="$xc/macos-arm64_x86_64"
xcrun --sdk macosx swiftc -swift-version 5 -target "$(uname -m)-apple-macos14.0" \
    -F "$lib" -framework llama -Xlinker -rpath -Xlinker "$lib" -parse-as-library "$@" -o "$tmp/budget"
"$tmp/budget"
"${PYTHON:-python3}" Scripts/display-mcp-smoke.py "$tmp/budget"
xcrun --sdk iphoneos swiftc -typecheck -swift-version 5 -target arm64-apple-ios17.0 \
    -sdk "$(xcrun --sdk iphoneos --show-sdk-path)" -F "$xc/ios-arm64" -parse-as-library "$@"
