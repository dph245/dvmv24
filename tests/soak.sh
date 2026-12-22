#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
gcc -std=gnu11 -Wall -Wextra -Werror -O2 -DGIT_HASH='"hosttest"' -Ihal -I../fw/v24/inc \
    soak.c ../fw/v24/src/fifo.c -o "$tmp/soak"
timeout 300 "$tmp/soak" "${1:-1440}"
