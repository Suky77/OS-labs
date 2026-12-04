#!/usr/bin/env bash
# 检查环境、源码与 time.txt 是否就绪（在 WSL Ubuntu 中执行）
echo "===== 1. 基本环境 ====="
uname -a || true
echo

echo "===== 2. 工具链 ====="
for c in gcc riscv64-linux-gnu-gcc riscv64-linux-gnu-ld qemu-system-riscv64 git make tar; do
    if command -v "$c" >/dev/null 2>&1; then
        printf "  [OK]   %-28s %s\n" "$c" "$(command -v "$c")"
    else
        printf "  [缺失] %-28s 请运行 01-安装环境.sh\n" "$c"
    fi
done
echo

echo "===== 3. 源码目录 ====="
DEST="$HOME/xv6-labs-2025"
if [ -d "$DEST" ]; then
    echo "  [OK] $DEST"
    cd "$DEST" || exit 1
    echo "  当前分支: $(git branch --show-current 2>/dev/null || echo '非 git 目录')"
    echo "  time.txt : $([ -f time.txt ] && cat time.txt || echo '缺失')"
    echo
    echo "  已修改文件:"
    git status --short 2>/dev/null || true
else
    echo "  [缺失] $DEST —— 请运行 02-解压并编译运行.sh"
fi
echo

echo "===== 4. 结论 ====="
echo "若上面都是 [OK]，直接运行："
echo "  cd ~/xv6-labs-2025 && make LAB=cow qemu"
echo "评分：make LAB=cow grade   （期望 Score: 130/130）"
