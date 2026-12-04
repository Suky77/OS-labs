#!/usr/bin/env bash
# 解压完整源码并启动 xv6（在 WSL Ubuntu 中执行）
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
PKG="$(cd "$HERE/.." && pwd)"
TAR="$PKG/05-完整xv6源码/xv6-labs-2025.tar.gz"
DEST="$HOME/xv6-labs-2025"

if [ ! -f "$TAR" ]; then
    echo "找不到源码包：$TAR" >&2
    exit 1
fi

if [ ! -d "$DEST" ]; then
    echo "==> 解压源码到 $DEST"
    tar -xzf "$TAR" -C "$HOME"
else
    echo "==> 已存在 $DEST，跳过解压"
fi

cd "$DEST"
if [ ! -f time.txt ]; then
    echo 12 > time.txt
    echo "==> 已创建 time.txt（默认 12 小时，可按实际修改）"
fi

echo "==> 编译并启动 xv6"
make clean
make LAB=cow qemu
