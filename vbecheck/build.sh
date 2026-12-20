#!/bin/sh
set -eu
cd "$(dirname "$0")"
tools=${LLVM_BIN:-../../toolchain/bin}
"${tools}/clang" -target i386-none-elf -c j19vbe.S -o j19vbe.o
"${tools}/ld.lld" -m elf_i386 --image-base=0 -Ttext 0x100 --oformat binary -o j19vbe.com j19vbe.o
rm j19vbe.o
