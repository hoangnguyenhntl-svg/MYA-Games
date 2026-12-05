#!/bin/sh
# MYA Games (ex GBA10) local build: gpSP frontend + libretro cores (cores/build_cores.sh) + BAR.
export QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
export QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
export PATH="/c/bbndk/host_10_3_1_12/win32/x86/usr/bin:$PATH"
cd /c/Users/hoang/GBA10
make Device-Release -j8 -k > build.log 2>&1
echo "make exit $?"
grep -E "error|Error" build.log | head -60
