#!/bin/bash
# MYA J2ME step 2a: MIDPath (MIDP 2.0) on the CVM built by build_cvm.sh.
#   $1 = path to the bittboy-j2me checkout (prebuilt MIDPath jars + sdljava JNI sources)
# Expects j2me/stage/bin/cvm and j2me/stage/lib (build_cvm.sh, or unpacked from a CI BAR).
# Needs: BB10 NDK in C:\bbndk, JAVA_HOME = JDK 8. Runs in MSYS2 / Git Bash.
#
# Builds:
#   stage/midplib/libsdljava.so    BlackBerry SDL 1.2 (vendor/SDL) + TouchControlOverlay + the
#                                  sdljava JNI wrappers, in ONE shared library
#   stage/midp/dist/mya-patch.jar  our SDLBackend (BB10 event thread, keyboard -> keypad)
#   stage/midp/keytest.jar         picture + key test MIDlet
#   stage/mya_j2me                 launcher (execs cvm)
set -eo pipefail

REPO=$(cd "$(dirname "$0")/.." && pwd)
REF=$(cd "$1" && pwd)
J2ME=$REPO/j2me
STAGE=$J2ME/stage
MIDPATH=$REF/midpath
OBJ=$J2ME/obj-midp

export QNX_TARGET=C:/bbndk/target_10_3_1_995/qnx6
export QNX_HOST=C:/bbndk/host_10_3_1_12/win32/x86
NDKBIN=/c/bbndk/host_10_3_1_12/win32/x86/usr/bin
export PATH="$PATH:$NDKBIN"
JDK=$(cygpath -u "$JAVA_HOME")
QCC="$NDKBIN/qcc -Vgcc_ntoarmv7le"
QXX="$NDKBIN/qcc -Vgcc_ntoarmv7le -lang-c++"
win() { cygpath -m "$1"; }

[ -x "$STAGE/bin/cvm" ] || [ -f "$STAGE/bin/cvm" ] || { echo "ERROR: $STAGE/bin/cvm missing (run build_cvm.sh first)"; exit 1; }
rm -rf "$STAGE/midp" "$STAGE/midplib" "$OBJ"
mkdir -p "$STAGE/midplib" "$STAGE/midp/dist" "$OBJ/sdl" "$OBJ/tco" "$OBJ/wrap" "$OBJ/classes"

echo "== libsdljava.so: SDL + TCO + JNI wrappers =="
SDL=$REPO/vendor/SDL
TCO=$REPO/vendor/TCO
COMMON="-O2 -fPIC -fno-strict-aliasing -D__PLAYBOOK__ -D__QNXNTO__"
SDL_INC="-I$(win "$SDL/include") -I$(win "$TCO/public") -I$(win "$TCO/inc") -I$(win "$SDL/src") -I$(win "$SDL/src/video") -I$(win "$SDL/src/events") -I$(win "$SDL/src/audio") -I$(win "$SDL/src/thread") -I$(win "$SDL/src/timer")"
OBJS=""
for f in $(cat "$SDL/files.txt"); do
    o="$OBJ/sdl/$(echo "$f" | tr '/' '_' | sed 's/\.c$/.o/')"
    $QCC -c $COMMON -Wc,-std=gnu99 $SDL_INC -o "$(win "$o")" "$(win "$SDL/src/$f")"
    OBJS="$OBJS $(win "$o")"
done
for f in "$TCO"/src/*.cpp; do
    o="$OBJ/tco/$(basename "$f" .cpp).o"
    $QXX -c $COMMON -I"$(win "$TCO/public")" -I"$(win "$TCO/inc")" -o "$(win "$o")" "$(win "$f")"
    OBJS="$OBJS $(win "$o")"
done
WRAP=$MIDPATH/external/sdljava-cldc/native
# GNU Classpath JNI headers; its jni_md.h is a symlink (a plain text file on Windows): copy the real one
mkdir -p "$OBJ/jni"
cp "$REF/classpath-0.99/include/jni.h" "$OBJ/jni/jni.h"
cp "$REF/classpath-0.99/include/jni_md-x86-linux-gnu.h" "$OBJ/jni/jni_md.h"
JNI_INC="-I$(win "$OBJ/jni")"
for m in SDLMain SDLVideo SDLEvent SDLAudio SDLJoystick SDLCdrom; do
    o="$OBJ/wrap/${m}_wrap.o"
    $QCC -c $COMMON -w $JNI_INC -I"$(win "$SDL/include")" -o "$(win "$o")" "$(win "$WRAP/${m}_wrap.c")"
    OBJS="$OBJS $(win "$o")"
done
# our native pixel loops for the software toolkit (see midp/native/mya_blit.c)
$QCC -c $COMMON -Wc,-std=gnu99 $JNI_INC -o "$(win "$OBJ/wrap/mya_blit.o")" "$(win "$J2ME/midp/native/mya_blit.c")"
OBJS="$OBJS $(win "$OBJ/wrap/mya_blit.o")"
# MMAPI sound through the BB10 media renderer (see midp/native/mya_sound.c)
$QCC -c $COMMON -Wc,-std=gnu99 $JNI_INC -Wc,-marm -Wc,-mfpu=neon -Wc,-mfloat-abi=softfp -I"$(win "$SDL/include")" -I"$(win "$REPO/vendor/tsf")" -o "$(win "$OBJ/wrap/mya_sound.o")" "$(win "$J2ME/midp/native/mya_sound.c")"
OBJS="$OBJS $(win "$OBJ/wrap/mya_sound.o")"
# the way back to MYA Games (see midp/native/mya_host.c)
$QCC -c $COMMON -Wc,-std=gnu99 $JNI_INC -I"$(win "$SDL/include")" -o "$(win "$OBJ/wrap/mya_host.o")" "$(win "$J2ME/midp/native/mya_host.c")"
OBJS="$OBJS $(win "$OBJ/wrap/mya_host.o")"
$QXX -shared -o "$(win "$STAGE/midplib/libsdljava.so")" $OBJS \
     -lmmrndclient -lstrm -lbps -lscreen -lEGL -lGLESv2 -lGLESv1_CM -lasound -lxml2 -lpng14 -lz -lm -lsocket
READELF="$NDKBIN/ntoarmv7-readelf"
if "$READELF" -d "$(win "$STAGE/midplib/libsdljava.so")" | grep -q TEXTREL; then
    echo "ERROR: libsdljava.so has text relocations (BB10 refuses them)"; exit 1
fi
ls -la "$STAGE/midplib"

echo "== MIDPath jars + configuration =="
cp "$MIDPATH"/dist/*.jar "$STAGE/midp/dist/"
rm -f "$STAGE/midp/dist/midpath-demos.jar" "$STAGE/midp/dist/jsr226-svg-awt.jar"
cp -r "$MIDPATH/configuration" "$STAGE/midp/"
# General MIDI instrument set for our MIDI synthesiser (TimGM6mb, GPL v2)
cp "$REPO/media/soundfont/TimGM6mb.sf2" "$STAGE/midp/gm.sf2"

echo "== mya-patch.jar (SDLBackend for BB10) + keytest.jar =="
D="$(win "$STAGE/midp/dist")"
BCP="$D/cldc1.1.jar;$D/midpath.jar;$D/microbackend.jar;$D/sdljava-cldc.jar"
JFLAGS="-source 1.4 -target 1.4 -nowarn -encoding UTF-8"
# MIDPath's Graphics.fillTriangle is a stub ("not yet implemented"): put our scanline version
# into a copy of its source and ship the recompiled class in the patch jar
GSRC="$OBJ/patchsrc/javax/microedition/lcdui/Graphics.java"
mkdir -p "$(dirname "$GSRC")"
cp "$MIDPATH/components/core/src/javax/microedition/lcdui/Graphics.java" "$GSRC"
FT="$J2ME/midp/patch/fillTriangle.java.txt" perl -0pi -e '
    open(F, "<", $ENV{FT}) or die "fillTriangle.java.txt: $!"; local $/; my $new = <F>; close F;
    s/[ \t]*public void fillTriangle\(int x1, int y1,.*?not yet implemented"\);\s*\}[ \t\r]*\n/$new/s
        or die "fillTriangle stub not found in Graphics.java\n";' "$GSRC"
# MIDPath's PNG decoder: Chunk_iTXt.copy() does new String(null) on the registered prototype, so
# every PNG with an iTXt (text) chunk fails with a NullPointerException (0.2.3: a game lost all
# its pictures). Copy the fields null-safely.
ISRC="$OBJ/patchsrc/org/thenesis/microbackend/ui/image/png/Chunk_iTXt.java"
mkdir -p "$(dirname "$ISRC")"
cp "$MIDPATH/components/microbackend/org/thenesis/microbackend/ui/image/png/Chunk_iTXt.java" "$ISRC"
perl -pi -e 's/new String\((language|translated)\)/($1 == null ? null : new String($1))/' "$ISRC"
grep -q "language == null" "$ISRC" || { echo "ERROR: Chunk_iTXt patch did not apply"; exit 1; }
# Keys like a Nokia phone. MIDPath gives the fire / select key the code 10 ('\n'); games written
# for real phones test keyCode == -5. The value is a compile-time constant, so every class that
# uses it is recompiled from a patched copy. getGameAction() also learns the number pad
# (2 4 6 8 = up left right down, 5 = fire), as on every MIDP phone.
CORE="$MIDPATH/components/core/src"
KSRC=""
for f in $(cd "$CORE" && grep -rl "KEYCODE_SELECT" --include=*.java .); do
    mkdir -p "$OBJ/patchsrc/$(dirname "$f")"
    cp "$CORE/$f" "$OBJ/patchsrc/$f"
    KSRC="$KSRC $(win "$OBJ/patchsrc/$f")"
done
perl -pi -e "s/KEYCODE_SELECT = '\\\\n';.*/KEYCODE_SELECT = -5; \/\/ MYA Games: Nokia fire key/" \
    "$OBJ/patchsrc/com/sun/midp/configurator/Constants.java"
grep -q "KEYCODE_SELECT = -5" "$OBJ/patchsrc/com/sun/midp/configurator/Constants.java" || { echo "ERROR: KEYCODE_SELECT patch did not apply"; exit 1; }
perl -0pi -e 's/(\t\telse if \(keyCode == Constants\.KEYCODE_UP\)\s*\n\s*return Canvas\.UP;\s*\n)(\s*else\s*\n\s*return -1;)/$1\t\telse if (keyCode == Canvas.KEY_NUM2)\n\t\t\treturn Canvas.UP;\n\t\telse if (keyCode == Canvas.KEY_NUM8)\n\t\t\treturn Canvas.DOWN;\n\t\telse if (keyCode == Canvas.KEY_NUM4)\n\t\t\treturn Canvas.LEFT;\n\t\telse if (keyCode == Canvas.KEY_NUM6)\n\t\t\treturn Canvas.RIGHT;\n\t\telse if (keyCode == Canvas.KEY_NUM5)\n\t\t\treturn Canvas.FIRE;\n$2/' \
    "$OBJ/patchsrc/org/thenesis/midpath/ui/toolkit/virtual/GenericEventMapper.java"
grep -q "KEY_NUM5" "$OBJ/patchsrc/org/thenesis/midpath/ui/toolkit/virtual/GenericEventMapper.java" || { echo "ERROR: number pad patch did not apply"; exit 1; }
GEM="$OBJ/patchsrc/org/thenesis/midpath/ui/toolkit/virtual/GenericEventMapper.java"
perl "$J2ME/midp/patch/gameaction.pl" < "$GEM" > "$GEM.new" && mv "$GEM.new" "$GEM"
# Speed: MIDPath fills rectangles and draws RGB arrays with per-pixel Java loops, which our
# interpreter-only CVM runs slowly. Route both to the C loops in MyaBlit (images: see our
# VirtualImage.java).
VSRC="$OBJ/patchsrc/org/thenesis/midpath/ui/toolkit/virtual/VirtualGraphics.java"
mkdir -p "$(dirname "$VSRC")"
cp "$CORE/org/thenesis/midpath/ui/toolkit/virtual/VirtualGraphics.java" "$VSRC"
perl -0pi -e '
    s/for \(int ry = 0; ry < h; ry\+\+\) \{\s*drawSpan\(surface\.data, \(y0 \+ ry\) \* surface\.width \+ x0, w\);\s*\}/MyaBlit.fill(surface.data, surface.width, x0, y0, x1, y1, internalColor);/
        or die "fillRect loop not found\n";
    s/(boolean processAlpha\) \{[ \t\r]*\n)/$1\t\tif (surface != null && rgbData != null && scanlength >= width) {\n\t\t\tMyaBlit.blit(rgbData, offset, scanlength, 0, 0, width, height, 0, surface.data, surface.width, x + transX, y + transY,\n\t\t\t\t\tclipRectangle.xmin, clipRectangle.ymin, clipRectangle.xmax, clipRectangle.ymax, processAlpha ? MyaBlit.ALPHA : MyaBlit.OPAQUE);\n\t\t\treturn;\n\t\t}\n/
        or die "drawRGB not found\n";' "$VSRC"
grep -q "MyaBlit.fill" "$VSRC" && grep -q "MyaBlit.blit" "$VSRC" || { echo "ERROR: VirtualGraphics patch did not apply"; exit 1; }

# Sound: every audio type goes to our MyaPlayer (BB10 media renderer) when the sound engine in
# configuration.cfg is "MYA". MIDPath's Manager also handed out ONE shared player object per
# handler class; give each createPlayer() its own, so music and effects can coexist.
DSRC="$OBJ/patchsrc/org/thenesis/midpath/mmedia/DefaultConfiguration.java"
MSRC="$OBJ/patchsrc/javax/microedition/media/Manager.java"
mkdir -p "$(dirname "$DSRC")" "$(dirname "$MSRC")"
cp "$CORE/org/thenesis/midpath/mmedia/DefaultConfiguration.java" "$DSRC"
cp "$CORE/javax/microedition/media/Manager.java" "$MSRC"
perl -0pi -e '
    s/if \(soundEngineName\.equalsIgnoreCase\("SDL"\)\) \{/if (soundEngineName.equalsIgnoreCase("MYA")) {\n\t\tString[] myaTypes = { "audio\/midi", "audio\/mid", "audio\/x-midi", "audio\/x-mid", "audio\/sp-midi", "audio\/x-wav", "audio\/wav", "audio\/mpeg", "audio\/mp3", "audio\/amr", "audio\/ogg", "audio\/aac", "audio\/mp4" };\n\t\tfor (int myaI = 0; myaI < myaTypes.length; myaI++) {\n\t\t\thandlers.put(myaTypes[myaI], "org.thenesis.midpath.mmedia.MyaPlayer");\n\t\t\tsupportedProtocols.put(myaTypes[myaI], hfProtocols);\n\t\t}\n\t} else if (soundEngineName.equalsIgnoreCase("SDL")) {/
        or die "sound engine switch not found\n";' "$DSRC"
perl -0pi -e '
    s/if \(p == null\) \{(\s*p = \(BasicPlayer\) handlerClass\.newInstance\(\);)/{$1/
        or die "player reuse not found\n";' "$MSRC"
grep -q "MyaPlayer" "$DSRC" || { echo "ERROR: DefaultConfiguration patch did not apply"; exit 1; }

# Pictures loaded in a game's static initialiser (see midp/patch/uitoolkit.pl)
USRC="$OBJ/patchsrc/javax/microedition/lcdui/UIToolkit.java"
mkdir -p "$(dirname "$USRC")"
perl "$J2ME/midp/patch/uitoolkit.pl" < "$CORE/javax/microedition/lcdui/UIToolkit.java" > "$USRC"

VT="$J2ME/midp/java/org/thenesis/midpath/ui/toolkit/virtual"
# (the JDK runtime goes LAST: Manager uses java.util.List, which CVM has but cldc1.1.jar lacks)
"$JDK/bin/javac" $JFLAGS -bootclasspath "$BCP;$(win "$JDK/jre/lib/rt.jar")" -sourcepath "" -d "$(win "$OBJ/classes")" \
    "$(win "$J2ME/midp/java/org/thenesis/microbackend/ui/sdl/SDLBackend.java")" \
    "$(win "$VT/RawFontPeer.java")" "$(win "$VT/MyaBlit.java")" "$(win "$VT/VirtualImage.java")" "$(win "$VSRC")" \
    "$(win "$USRC")" "$(win "$J2ME/midp/java/mya/Host.java")" "$(win "$J2ME/midp/java/org/thenesis/midpath/mmedia/MyaPlayer.java")" "$(win "$DSRC")" "$(win "$MSRC")" \
    "$(win "$GSRC")" "$(win "$ISRC")" $KSRC

# Vietnamese font: rasterise Be Vietnam Pro on the host into /mya/font.bin (see FontGen.java)
mkdir -p "$OBJ/fontgen" "$OBJ/classes/mya"
"$JDK/bin/javac" -nowarn -encoding UTF-8 -d "$(win "$OBJ/fontgen")" "$(win "$J2ME/midp/tools/FontGen.java")"
"$JDK/bin/java" -Djava.awt.headless=true -cp "$(win "$OBJ/fontgen")" FontGen \
    "$(win "$REPO/media/fonts/BeVietnamPro-Regular.ttf")" "$(win "$REPO/media/fonts/BeVietnamPro-SemiBold.ttf")" \
    "$(win "$OBJ/classes/mya/font.bin")"
(cd "$OBJ/classes" && "$JDK/bin/jar" cf "$(win "$STAGE/midp/dist/mya-patch.jar")" org javax com mya)
mkdir -p "$OBJ/keytest"
"$JDK/bin/javac" $JFLAGS -bootclasspath "$BCP" -d "$(win "$OBJ/keytest")" "$(win "$J2ME/midp/test/KeyTest.java")"
cat > "$OBJ/keytest.mf" <<'EOF'
MIDlet-1: KeyTest, , KeyTest
MIDlet-Name: MYA KeyTest
MIDlet-Vendor: MYA
MIDlet-Version: 1.0
MicroEdition-Configuration: CLDC-1.1
MicroEdition-Profile: MIDP-2.0
EOF
(cd "$OBJ/keytest" && "$JDK/bin/jar" cfm "$(win "$STAGE/midp/keytest.jar")" "$(win "$OBJ/keytest.mf")" *.class)

echo "== launcher =="
$QCC -O2 -o "$(win "$STAGE/mya_j2me")" "$(win "$J2ME/midp/mya_j2me.c")"
[ -f "$STAGE/icon.png" ] || cp "$REPO/media/mgs-icon.png" "$STAGE/icon.png"

echo "== staged =="
find "$STAGE" -maxdepth 3 | sort
