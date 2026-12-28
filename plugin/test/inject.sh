set -e
cd "$(dirname "$0")"; mkdir -p /tmp/tal; R=../../..
python3 -c "print(','.join(map(str,open('$R/build/overlay/talnx2_inject.bin','rb').read())))" > /tmp/tal/inject_bin.h
aarch64-linux-gnu-g++ -std=gnu++20 -O1 -g -Wall -Wno-missing-field-initializers -Wno-dangling-else -static -DTAL_HOST -Iinclude -I$R/include -Wl,-Ttext-segment=0x8000000 -march=armv8.2-a inject_test.cpp ../engine.cpp $R/src/plugin/game.cpp -lpthread -o /tmp/tal/inject
for m in 0 1 2 3 4 5 6 7 8; do timeout 40 qemu-aarch64 /tmp/tal/inject $m || echo "FAILED $m"; done
