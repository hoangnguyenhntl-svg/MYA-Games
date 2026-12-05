#!/bin/bash
# qcc for libretro makefiles on Windows:
#  - qcc rejects -std=..., it must reach gcc as -Wc,-std=...; gcc 4.6 knows c++0x / gnu1x
#  - quoted defines (-DX="y") lose their quotes between qcc and cc1: they become -include of a
#    small generated header instead
#  - -munaligned-access is not known to gcc 4.6 (ARMv7 default anyway)
here="$(cd "$(dirname "$0")" && pwd)"
args=()
for a in "$@"; do
  case "$a" in
    -std=c++11|-std=c++14|-std=c++17) a="-Wc,-std=c++0x" ;;
    -std=gnu++11|-std=gnu++14|-std=gnu++17) a="-Wc,-std=gnu++0x" ;;
    -std=c11|-std=gnu11) a="-Wc,-std=gnu1x" ;;
    -std=*) a="-Wc,$a" ;;
    -munaligned-access|-mno-unaligned-access) continue ;;
    -D*=*\"*)
      def="${a#-D}"; name="${def%%=*}"; val="${def#*=}"
      mkdir -p "$here/defs"
      printf '#ifndef %s\n#define %s %s\n#endif\n' "$name" "$name" "$val" > "$here/defs/$name.h"
      args+=("-include" "$here/defs/$name.h"); continue ;;
  esac
  args+=("$a")
done
# gcc 4.6 crashes (internal compiler error) on a few FBNeo files at -O3: build them at -O1
low=0
for a in "${args[@]}"; do
  case "$a" in *mips3.cpp) low=2 ;; *d_djboy.cpp|*d_hvyunit.cpp|*d_cloak.cpp|*d_halleys.cpp|*d_galaxian.cpp) low=1 ;; esac
done
if [ $low != 0 ]; then for i in "${!args[@]}"; do case "${args[$i]}" in -O2|-O3|-Ofast) args[$i]=$([ $low = 2 ] && echo -O0 || echo -O1) ;; esac; done; fi   # mips3: ICE even at -O1
# C++: QNX math.h / stdlib.h break when first included inside extern "C" (FBNeo does that):
# include them up front, the later includes are then no-ops
for a in "${args[@]}"; do
  if [ "$a" = "-lang-c++" ]; then args=("${args[@]}" -include math.h -include stdlib.h -include string.h -include stdio.h); break; fi
done
exec qcc -Vgcc_ntoarmv7le "${args[@]}"
