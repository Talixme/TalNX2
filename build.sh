#!/bin/sh
# Builds the plugin with nx2-imgui's own toolchain. Needs git and Docker.
set -e
cd "$(dirname "$0")"
rm -rf build && mkdir build
git clone --depth 1 -b v0.11.0 https://github.com/capibawa/nx2-imgui build/nx2-imgui
cp -r plugin build/nx2-imgui/plugins/talnx2
cp -r ultrahand build/nx2-imgui/src/ultrahand
git -C build/nx2-imgui apply src/ultrahand/nx2-imgui.patch
printf 'include plugins/talnx2/build.mk\ninclude src/ultrahand/build.mk\n' >> build/nx2-imgui/Makefile
cd build/nx2-imgui
docker build -t nx2-imgui .
docker run --rm -v "$PWD:/work" nx2-imgui make -j4 talnx2.nso talnx2.ovl
mkdir -p ../../SD/kaihen/plugins/talnx2 ../../SD/switch/.overlays
cp talnx2.nso ../../SD/kaihen/plugins/talnx2/
cp talnx2.ovl ../../SD/switch/.overlays/
