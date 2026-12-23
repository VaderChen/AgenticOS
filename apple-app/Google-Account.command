#!/bin/bash
# 使用與 Waydroid.command 相同的持久環境，交由使用者在 Android 內登入。
set -eu
cd "$(dirname "$0")"
exec ./Waydroid.command --google-account
