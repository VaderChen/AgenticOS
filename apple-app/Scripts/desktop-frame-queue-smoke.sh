#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-frame-queue.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -O2 -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
  -framework Python3 -Wl,-rpath,"$frameworks" -Wl,-dead_strip "$@" \
  Scripts/desktop-frame-queue-smoke.c -o "$work/check"
"$work/check"
