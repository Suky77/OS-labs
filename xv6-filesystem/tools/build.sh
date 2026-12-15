#!/usr/bin/env bash
# 完整构建 xv6-lab9-v1：先 make clean，再编译内核与 fs.img。
# 需在已配置 RISC-V 工具链的环境中执行（原实验为 MSYS2 UCRT64 + 便携 MSYS2）。
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
SRC="$ROOT/xv6-lab9-v1"

cd "$SRC"
make clean
make -j4 TOOLPREFIX=riscv32-unknown-elf- \
  CC="riscv32-unknown-elf-gcc -mabi=lp64" \
  LD="riscv32-unknown-elf-ld -m elf64lriscv" \
  kernel/kernel fs.img
