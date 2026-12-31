#!/bin/bash
# Builds dist/poe2-gig-trade-x86_64.AppImage. Needs only Docker or Podman; run it again after any change.
set -euo pipefail
cd "$(dirname "$0")/.."
engine=$(command -v docker || command -v podman) || { echo "Install Docker or Podman first." >&2; exit 1; }
# With rootless Podman, root in the container is already you.
user=(--user "$(id -u):$(id -g)")
[[ $engine == *podman ]] && user=()

echo "Preparing the build environment (slow only the first time)"
"$engine" build -q -t poe2-gig-trade-build packaging/appimage >/dev/null
mkdir -p dist build/appimage
"$engine" run --rm "${user[@]}" -e HOME=/tmp -v "$PWD:/src:ro" -v "$PWD/build/appimage:/work" -v "$PWD/dist:/out" \
  poe2-gig-trade-build bash /src/packaging/appimage/inside.sh
ls -lh dist/*.AppImage
