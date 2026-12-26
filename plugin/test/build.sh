set -e
cd "$(dirname "$0")"; mkdir -p /tmp/tal
R=../../..
aarch64-linux-gnu-g++ -std=gnu++20 -O2 -g -Wall -Wno-missing-field-initializers -static -DTAL_HOST -Wa,--defsym,TAL_HOST=1 -Iinclude -I$R/include -Wl,-Ttext-segment=0x8000000 -march=armv8.2-a \
  console.cpp game.s ../helper/ops.cpp ../helper/code.cpp ../helper/debug.cpp ../helper/trace.s ../engine.cpp ../trainer.cpp ../server.cpp ../install.cpp ../files.cpp ../scan.cpp $R/src/plugin/game.cpp -lpthread -o /tmp/tal/console
