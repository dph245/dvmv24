#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for suite in host faults soak; do
  gcc -std=gnu11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined \
    -no-pie -fno-sanitize-recover=all -DGIT_HASH='"hosttest"' -Ihal -I../fw/v24/inc \
    "$suite.c" ../fw/v24/src/fifo.c -o "$tmp/host"
  timeout 60 "$tmp/host"
done
gcc -std=gnu11 -Wall -Wextra -Werror -O2 -pthread -I../fw/v24/inc \
    fifo_threads.c ../fw/v24/src/fifo.c -o "$tmp/fifo"
timeout 20 "$tmp/fifo"
