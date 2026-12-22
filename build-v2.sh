#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export LC_ALL=C TZ=UTC
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)
export SOURCE_DATE_EPOCH
dest=${1:-out/v2}
mkdir -p "$dest"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cmake -S fw -B "$work" -DCMAKE_BUILD_TYPE=Release
cmake --build "$work" --target dvm-v24-v2 -j4
cp "$work"/dvm-v24-v2.{bin,elf} "$dest/"
git rev-parse HEAD > "$dest/REVISION"
arm-none-eabi-gcc --version | sed -n "1p" > "$dest/TOOLCHAIN"
(cd "$dest"; sha256sum dvm-v24-v2.{bin,elf} > SHA256SUMS)
