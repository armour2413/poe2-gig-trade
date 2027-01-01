#!/bin/bash
# Prints the newest version in CHANGELOG.md, or with --notes what changed in it.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ ${1:-} == --notes ]]; then
  awk '/^## /{if (n++) exit; next} n' CHANGELOG.md
else
  sed -nE 's/^## (\S+) \(.*/\1/p' CHANGELOG.md | head -1
fi
