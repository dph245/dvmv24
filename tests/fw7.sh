#!/bin/bash
# Host tests and reproducible V2 builds only. No device commands.
set -euo pipefail
cd "$(dirname "$0")/.."
dest=out/fw7
mkdir -p "$dest"
exec > >(tee "$dest/results.txt") 2>&1
git rev-parse HEAD
gcc --version | sed -n '1p'
./tests/check.sh
./tests/soak.sh 1440
for name in first second; do
    ./build-v2.sh "$dest/$name" >"$dest/$name.log" 2>&1 || {
        tail -40 "$dest/$name.log"
        exit 1
    }
    (cd "$dest/$name"; sha256sum -c SHA256SUMS)
done
cmp "$dest/first/dvm-v24-v2.bin" "$dest/second/dvm-v24-v2.bin"
cmp "$dest/first/dvm-v24-v2.elf" "$dest/second/dvm-v24-v2.elf"
python3 - "$dest/first" <<'PY'
from pathlib import Path
import struct
import sys
root = Path(sys.argv[1])
data = (root / "dvm-v24-v2.bin").read_bytes()
sp, pc = struct.unpack_from("<II", data)
if not (0x20000000 < sp <= 0x20005000 and sp % 8 == 0 and pc & 1
        and 0x08000000 < pc < 0x08000000 + len(data) and len(data) <= 0xfc00):
    sys.exit("Invalid vectors or overlap with configuration page")
rev = (root / "REVISION").read_text().strip()[:8]
if f"DVM-V24-V2 FW V2.2.0-quantar.1 ({rev})".encode() not in data:
    sys.exit("Wrong firmware identity")
print("PASS: V2 identity, vectors, reserved page, reproducible BIN and ELF")
PY
cat "$dest/first/SHA256SUMS"
echo 'FW7 PASS'
