#!/usr/bin/env bash
# 安装 xv6-riscv 编译与运行环境（在 WSL Ubuntu 中执行）
set -e
echo "==> 更新软件源"
sudo apt update
echo "==> 安装编译工具、RISC-V 交叉工具链、QEMU"
sudo apt install -y git build-essential gcc-riscv64-linux-gnu \
    binutils-riscv64-linux-gnu qemu-system-misc
echo
echo "==> 版本检查"
riscv64-linux-gnu-gcc --version | head -1
qemu-system-riscv64 --version | head -1
echo "环境安装完成。"
