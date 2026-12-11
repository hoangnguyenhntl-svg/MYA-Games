#!/bin/bash
# Build phoneME Advanced CVM for BB10 and stage the MYA J2ME Test app.
# Runs in MSYS2 bash on the GitHub Windows runner (see .github/workflows/j2me-cvm.yml).
#   $1 = path to the bittboy-j2me checkout
# Needs: BB10 NDK in C:\bbndk, JAVA_HOME = JDK 8, MSYS2 make/zip/unzip.
set -eo pipefail

REPO=$(cd "$(dirname "$0")/.." && pwd)
REF=$(cd "$1" && pwd)
CDC=$REF/phoneme_advanced_mr2/cdc
J2ME=$REPO/j2me
STAGE=$J2ME/stage

export QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
export QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
NDKBIN=/c/bbndk/host_10_3_1_12/win32/x86/usr/bin
# NDK bin goes LAST: it ships its own uname/sed/etc. that confuse the CDC makefiles
export PATH="$PATH:$NDKBIN"
JDK=$(cygpath -u "$JAVA_HOME")

echo "== toolchain =="
ls "$NDKBIN" | grep -E '^(nto|arm).*-(gcc|ar|ranlib)(-[0-9.]+)?(\.exe)?$' || true
pick() { for n in "$@"; do [ -e "$NDKBIN/$n.exe" ] && { echo "$NDKBIN/$n"; return; }; done; echo "MISSING:$1"; }
CC=$(pick ntoarmv7-gcc arm-unknown-nto-qnx8.0.0eabi-gcc)
AR=$(pick ntoarmv7-ar arm-unknown-nto-qnx8.0.0eabi-ar)
RANLIB=$(pick ntoarmv7-ranlib arm-unknown-nto-qnx8.0.0eabi-ranlib)
echo "CC=$CC  AR=$AR  RANLIB=$RANLIB"
"$CC" -v 2>&1 | tail -n 1
"$JDK/bin/javac" -version

echo "== patch CVM for QNX =="
python "$J2ME/patch_cvm.py" "$CDC"
mkdir -p "$CDC/build/linux-arm-bb10"
cp "$J2ME/cdc-bb10/GNUmakefile" "$CDC/build/linux-arm-bb10/"

echo "== build CVM =="
cd "$CDC/build/linux-arm-bb10"
make -k UNAME_OS=CYGWIN_NT JDK_HOME="$JDK" TARGET_CC="$CC" TARGET_AR="$AR" TARGET_RANLIB="$RANLIB" \
     CVM_TARGET_TOOLS_PREFIX="$NDKBIN/ntoarmv7-"
ls -la bin lib
# BB10's loader cannot apply relocations inside read-only code: fail here
# instead of crashing on the device.
READELF="$NDKBIN/ntoarmv7-readelf"
if [ -x "$READELF" ] || [ -x "$READELF.exe" ]; then
    if "$READELF" -d bin/cvm | grep -q TEXTREL; then
        echo "ERROR: bin/cvm has text relocations (DT_TEXTREL)"
        exit 1
    fi
    echo "cvm: no text relocations"
else
    echo "WARNING: $READELF not found, TEXTREL check skipped"
fi

echo "== Hello + launcher =="
rm -rf "$STAGE" && mkdir -p "$STAGE/classes"
"$JDK/bin/javac" -source 1.4 -target 1.4 -nowarn -d "$STAGE/classes" "$J2ME/test/Hello.java"
(cd "$STAGE/classes" && "$JDK/bin/jar" cf ../hello.jar *.class)
rm -rf "$STAGE/classes"
"$NDKBIN/qcc" -Vgcc_ntoarmv7le -O2 -o "$STAGE/j2me_test" "$J2ME/test/j2me_test.c"

cp -r bin lib "$STAGE/"
cp "$REPO/media/mgs-icon.png" "$STAGE/icon.png"
echo "== staged =="
find "$STAGE" -maxdepth 2 | sort
