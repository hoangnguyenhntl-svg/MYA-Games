#!/bin/sh
# Builds the libretro cores as QNX shared objects (dlopen'd by the MYA Games frontend).
# Usage: sh cores/build_cores.sh [core-dir ...]   -> cores/out/<name>_libretro_qnx.so
export QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
export QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
export PATH="/c/bbndk/host_10_3_1_12/win32/x86/usr/bin:$PATH"
cd /c/Users/hoang/GBA10/cores
mkdir -p out
CC="qcc -Vgcc_ntoarmv7le"
CXX="qcc -Vgcc_ntoarmv7le -lang-c++"
ARM="-marm -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=softfp -O2"
DIRS="${*:-gambatte-libretro libretro-fceumm snes9x2010 Genesis-Plus-GX}"
for d in $DIRS; do
  echo "=== $d"
  ( cd $d && make -f Makefile.libretro platform=qnx CC="$CC" CXX="$CXX" AR="qcc -Vgcc_ntoarmv7le -A" \
      EXTRA_CFLAGS="$ARM" -j8 > ../out/$d.log 2>&1 ; echo "make exit $?" )
  grep -E " error|Error " out/$d.log | head -15
  cp $d/*_libretro_qnx.so out/ 2>/dev/null
done
ls -la out/*.so 2>/dev/null

# ---- PS1 / Arcade (MYA Games 2.3), built separately:
#  pcsx_rearmed: apply patches/pcsx_rearmed.patch, copy patches/pcsx_stdalign.h to include/stdalign.h,
#    make -f Makefile.libretro platform=qnx CC/CXX/AR as above EXTRA_LDFLAGS=-Wl,-z,text
#  FBNeo (src/burner/libretro): apply patches/fbneo.patch, then
#    make platform=qnx GIT_VERSION=unknown CC=cores/qcc_wrap.sh CXX="cores/qcc_wrap.sh -lang-c++" -j8 -k
#    the final link exceeds the Windows command line: ntoarmv7-ar the objects into libfbneo_all.a
#    (xargs -n 200) and link -shared -Wl,--whole-archive libfbneo_all.a -lcpp -lm
#    -Wl,--version-script=../../burner/libretro/link.T; strip --strip-unneeded into out/
