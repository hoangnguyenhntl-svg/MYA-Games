#
# phoneME Advanced (CVM) for BlackBerry 10: QNX 6.6, armv7 little-endian, softfp EABI.
# Copied by j2me/build_cvm.sh into phoneme_advanced_mr2/cdc/build/linux-arm-bb10/.
# The directory name gives TARGET_OS=linux (we reuse the Linux OS layer, patched for QNX by
# j2me/patch_cvm.py), TARGET_CPU_FAMILY=arm, TARGET_DEVICE=bb10.
#
# The toolchain (TARGET_CC, TARGET_AR, TARGET_RANLIB) and JDK_HOME are passed on the make
# command line by build_cvm.sh.
#
USE_VERBOSE_MAKE ?= true

ASM_ARCH_FLAGS		= -marm
CC_ARCH_FLAGS		= -marm -O2 -fno-strict-aliasing -D_GNU_SOURCE -D_QNX_SOURCE
CC_ARCH_FLAGS_FDLIB	=
CC_ARCH_FLAGS_LOOP 	=
LINK_ARCH_FLAGS		=
LINK_ARCH_LIBS		= -lsocket -lm

USE_GCC2		= false
USE_AAPCS		= true

# Step 1: interpreter only. The JIT needs a QNX SIGSEGV handler (segvhandler_arch.c is
# Linux-specific); it comes later, once Hello runs on the device.
CVM_JIT			= false
CVM_JIT_USE_FP_HARDWARE	= false
CVM_JVMTI		= false
CVM_DEBUG		= false

# Passport is multi-core: ldrex/strex atomics + dmb barriers.
CVM_MP_SAFE		= true

# The compiler is arm-unknown-nto-qnx8.0.0eabi, not linux: skip the -dumpmachine check.
CVM_COMPILER_INCOMPATIBLE = false

J2ME_CLASSLIB		= foundation

include ../share/top.mk
