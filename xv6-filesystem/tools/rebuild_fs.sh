#!/usr/bin/env bash
# 仅重建 fs.img（保留已编译的内核与用户程序）。
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
SRC="$ROOT/xv6-lab9-v1"

cd "$SRC"
rm -f fs.img
make -j4 TOOLPREFIX=riscv32-unknown-elf- \
  CC="riscv32-unknown-elf-gcc -mabi=lp64" \
  LD="riscv32-unknown-elf-ld -m elf64lriscv" \
  fs.img
