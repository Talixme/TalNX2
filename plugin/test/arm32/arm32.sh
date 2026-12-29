# in the container: builds the test. then: qemu-arm arm32_test
set -e
cd "$(dirname "$0")/../../helper32"; B=/opt/devkitpro/devkitARM/bin/arm-none-eabi-
${B}g++ -march=armv7-a -marm -O1 -g -ffreestanding -fno-exceptions -fno-rtti -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-threadsafe-statics -fno-tree-loop-distribute-patterns -std=gnu++20 -mfloat-abi=softfp -mfpu=neon -w -Iinclude -DTAL_TEST \
  ../test/arm32/test.cpp main.cpp code.cpp runtime.cpp ../helper/ops.cpp -nostdlib -static -Wl,-Ttext-segment=${2:-0x1100000} -Wl,--gc-sections -lgcc -o $1
