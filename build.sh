#!/bin/sh
# Builds the plugin with nx2-imgui's own toolchain. Needs git and Docker.
set -e
cd "$(dirname "$0")"
rm -rf build && mkdir build
git clone --depth 1 -b v0.10.0 https://github.com/capibawa/nx2-imgui build/nx2-imgui
cp -r plugin build/nx2-imgui/plugins/talnx2
git -C build/nx2-imgui apply plugins/talnx2/nx2-imgui.patch
echo 'include plugins/talnx2/build.mk' >> build/nx2-imgui/Makefile
cd build/nx2-imgui
docker build -t nx2-imgui .
docker run --rm -v "$PWD:/work" nx2-imgui make -j4 talnx2.nso
mkdir -p ../../SD/kaihen/plugins/talnx2
cp talnx2.nso ../../SD/kaihen/plugins/talnx2/
