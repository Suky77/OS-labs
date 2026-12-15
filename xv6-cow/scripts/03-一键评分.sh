#!/usr/bin/env bash
# 写入 time.txt 并运行官方评分（在 WSL Ubuntu 中执行）
set -e
HOURS="${1:-12}"
DEST="$HOME/xv6-labs-2025"

if [ ! -d "$DEST" ]; then
    echo "找不到 $DEST，请先运行 02-解压并编译运行.sh" >&2
    exit 1
fi

cd "$DEST"
echo "$HOURS" > time.txt
echo "==> time.txt = $HOURS"
echo "==> 运行 make LAB=cow grade（约 2 分钟）"
make LAB=cow grade | tee "$HOME/grade-output.txt"
echo
echo "==> 完整日志：$HOME/grade-output.txt"
