#!/bin/sh
set -eu

release=$1
tool=$2
manifest=$3
/usr/bin/python3 - "$release" "$tool" "$manifest" <<'PY'
import hashlib
import json
import sys
from pathlib import Path

release, tool, manifest = map(Path, sys.argv[1:])
data = {
    "format": 1,
    "systemID": "agenticos",
    "systemName": "AgenticOS",
    "architecture": "arm64",
    "launcher": "agenticos-desktop",
    "version": release.read_text(encoding="utf-8").strip(),
    "linuxToolSHA256": hashlib.sha256(tool.read_bytes()).hexdigest(),
}
manifest.write_text(json.dumps(data, sort_keys=True) + "\n", encoding="utf-8")
PY
