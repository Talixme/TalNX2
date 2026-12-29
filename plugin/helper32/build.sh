#!/bin/sh
# Builds the helper for 32-bit games with devkitARM, for example in the image devkitpro/devkitarm. The plugin has talnx2_helper32.nso in it.
set -e
cd "$(dirname "$0")"
B=${DEVKITARM:-/opt/devkitpro/devkitARM}/bin/arm-none-eabi-; O=$(mktemp -d)
F="-march=armv7-a -marm -O2 -fPIC -fvisibility=hidden -ffreestanding -fno-exceptions -fno-rtti -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-stack-protector -fno-threadsafe-statics -fno-tree-loop-distribute-patterns -std=gnu++20 -Wall -Iinclude"
# the code that a trace runs must not use the game's floating point registers
for f in code main runtime; do ${B}g++ $F -mfloat-abi=soft -c $f.cpp -o $O/$f.o; done
${B}g++ $F -mfloat-abi=softfp -mfpu=neon -ftree-vectorize -Wno-int-to-pointer-cast -c ../helper/ops.cpp -o $O/ops.o
${B}as -march=armv7-a start.s -o $O/start.o
${B}g++ -march=armv7-a -marm -mfloat-abi=softfp -mfpu=neon -shared -nostdlib -Wl,-T,link.ld -Wl,--hash-style=sysv -Wl,-Bsymbolic -Wl,-z,max-page-size=0x1000 -Wl,-init=HelperInit \
  -Wl,--build-id=none -Wl,-z,text -o $O/helper.elf $O/start.o $O/main.o $O/code.o $O/ops.o $O/runtime.o -lgcc
# talnx2-helper032
python3 make_nso.py $O/helper.elf talnx2_helper32.nso 74616c6e78322d68656c706572303332
rm -r $O
