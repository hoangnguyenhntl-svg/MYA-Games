#!/usr/bin/env python3
"""Patch phoneME Advanced (CDC/CVM, from pthalin/bittboy-j2me) so it builds for BlackBerry 10 (QNX 6.6, armv7).

Usage: python patch_cvm.py <path to phoneme_advanced_mr2/cdc>

Every edit is an exact text replacement. Line endings are normalised to LF first, and the script
stops with an error if a piece of text is not found, so an upstream change can't slip through.
"""
import sys, os

CDC = sys.argv[1]

EDITS = [
    # --- build system -------------------------------------------------------------------------
    # MSYS2 / Git-Bash on the Windows runner report MSYS_NT / MINGW64_NT; treat them as Cygwin
    # (both ship cygpath, which the makefiles use to convert paths for javac/java).
    ("build/share/defs.mk",
     "ifeq ($(findstring CYGWIN, $(UNAME_OS)), CYGWIN)",
     "ifeq ($(findstring MSYS, $(UNAME_OS)), MSYS)\n"
     "UNAME_OS := CYGWIN_NT\n"
     "endif\n"
     "ifeq ($(findstring MINGW, $(UNAME_OS)), MINGW)\n"
     "UNAME_OS := CYGWIN_NT\n"
     "endif\n"
     "ifeq ($(findstring CYGWIN, $(UNAME_OS)), CYGWIN)"),
    # QNX has pthreads and dlopen in libc: there is no libpthread or libdl.
    ("build/share/defs.mk",
     "LINKLIBS     \t+= -lpthread -ldl $(LINK_ARCH_LIBS)",
     "ifeq ($(TARGET_DEVICE),bb10)\n"
     "LINKLIBS     \t+= $(LINK_ARCH_LIBS)\n"
     "else\n"
     "LINKLIBS     \t+= -lpthread -ldl $(LINK_ARCH_LIBS)\n"
     "endif"),

    # Test/demo class rules pass POSIX paths joined with ';' to javac.exe, which can't read them.
    ("build/share/rules.mk",
     "$(CVM_BUILDTIME_CLASSESZIP)$(PS)$(LIB_CLASSESDIR)",
     "$(call POSIX2HOST,$(CVM_BUILDTIME_CLASSESZIP))$(PS)$(call POSIX2HOST,$(LIB_CLASSESDIR))",
     "all"),
    ("build/share/rules.mk",
     "-classpath $(CVM_TEST_CLASSESDIR)$(PS)$(TEST_JARFILES) \\",
     "-classpath $(call POSIX2HOST,$(CVM_TEST_CLASSESDIR))$(PS)$(TEST_JARFILES) \\"),

    ("build/share/jcc.mk",
     "@CLASSPATH=$(CVM_JCC_CLASSPATH)$(PS)$(CVM_JCC_SRCPATH)$(PS)$(CVM_DERIVEDROOT)/javavm/runtime;",
     "@CLASSPATH=$(call POSIX2HOST,$(CVM_JCC_CLASSPATH))$(PS)$(call POSIX2HOST,$(CVM_JCC_SRCPATH))$(PS)$(call POSIX2HOST,$(CVM_DERIVEDROOT)/javavm/runtime);"),

    # --- ARM: multi-core safe atomics (CVM_MP_SAFE=true uses ldrex/strex, not swp). The memory
    # barriers use the ARMv6 CP15 form, which user mode may not be allowed to run on ARMv7: use dmb.
    ("src/arm/javavm/runtime/atomic_arm.S",
     "mcr	p15, 0, r0, c7, c10, 4 /* data synchronization barrier */",
     "dmb /* ARMv7 data memory barrier */"),
    ("src/linux-arm/javavm/include/sync_arch.h",
     '"mcr p15, 0, %0, c7, c10, 5;"',
     '"dmb;"'),
    ("src/linux-arm/javavm/include/sync_arch.h",
     '"mcr p15, 0, %1, c7, c10, 5"',
     '"dmb"'),

    # --- OS layer (src/linux) -----------------------------------------------------------------
    ("src/linux/javavm/include/path_md.h",
     "#include <linux/limits.h>",
     "#ifndef __QNX__\n#include <linux/limits.h>\n#endif"),
    # java.home is found from the path of the cvm binary. QNX has no /proc/self/exe symlink;
    # /proc/self/exefile is a plain file holding the path.
    ("src/linux/javavm/runtime/globals_md.c",
     '\t    int l = readlink("/proc/self/exe", buf, sizeof buf - 1);',
     "#ifdef __QNX__\n"
     "\t    int l = -1;\n"
     "\t    {\n"
     '\t\tint fd = open("/proc/self/exefile", O_RDONLY);\n'
     "\t\tif (fd != -1) {\n"
     "\t\t    l = read(fd, buf, sizeof buf - 1);\n"
     "\t\t    close(fd);\n"
     "\t\t    while (l > 0 && (buf[l-1] == '\\0' || buf[l-1] == '\\n')) l--;\n"
     "\t\t    if (l <= 0) l = -1;\n"
     "\t\t}\n"
     "\t    }\n"
     "#else\n"
     '\t    int l = readlink("/proc/self/exe", buf, sizeof buf - 1);\n'
     "#endif"),
    # QNX: no SA_RESTART flag (interrupted calls return EINTR).
    ("src/linux/javavm/runtime/sync_md.c",
     "#include <sys/wait.h>\n",
     "#include <sys/wait.h>\n#ifndef SA_RESTART\n#define SA_RESTART 0\n#endif\n"),
    # QNX: no glibc <features.h>.
    ("src/linux/native/java/io/UnixFileSystem_md.c",
     "#include <features.h>\n",
     "#ifndef __QNX__\n#include <features.h>\n#endif\n"),
    # QNX: <wait.h> is <sys/wait.h>.
    ("src/linux/native/java/lang/UNIXProcess_md.c",
     "#include <wait.h>\n",
     "#include <sys/wait.h>\n"),
    # QNX: no <langinfo.h>; empty codeset -> default ISO8859_1 converter.
    ("src/linux/javavm/runtime/java_props_md.c",
     "#include <langinfo.h>           /* For nl_langinfo */\n",
     "#ifdef __QNX__\n#define CODESET 0\n#define nl_langinfo(x) \"\"\n"
     "#else\n#include <langinfo.h>           /* For nl_langinfo */\n#endif\n"),
    # QNX: FIONBIO comes from <sys/ioctl.h>, no <sys/filio.h>.
    ("src/linux/native/java/net/PlainSocketImpl_md.c",
     "#ifndef __linux__\n#include <sys/filio.h>",
     "#ifdef __QNX__\n#include <sys/ioctl.h>\n#elif !defined(__linux__)\n#include <sys/filio.h>"),

    # --- Step 1: leave java.net natives out (Linux/Solaris-only code; J2ME
    # games rarely use sockets). Natives are looked up lazily, so using
    # java.net gives UnsatisfiedLinkError instead of a link failure. ---
    # Keep the portable share/ InetAddress natives (JCC links them directly);
    # the QNX build reports no IPv6, so net_util_md.c is not needed.
    ("src/share/native/java/net/net_util.c",
     "int IPv6_supported() ;\n",
     "#ifdef __QNX__\nstatic int IPv6_supported() { return 0; }\n#else\nint IPv6_supported() ;\n#endif\n"),
    ("build/linux/defs_cdc.mk",
     "\tInet4AddressImpl_md.o \\\n\tInet6AddressImpl_md.o \\\n"
     "\tInetAddressImplFactory.o \\\n\tNetworkInterface.o \\\n"
     "\ttimezone_md.o \\\n\tPlainDatagramSocketImpl_md.o \\\n\tnet_util_md.o",
     "\tInetAddressImplFactory.o \\\n\ttimezone_md.o"),
    # QNX: no sigignore().
    ("src/linux/javavm/runtime/globals_md.c",
     "    sigignore(SIGFPE);\n",
     "    signal(SIGFPE, SIG_IGN);\n"),
    ("build/linux/defs_foundation.mk",
     "\tSocketInputStream_md.o \\\n\tSocketOutputStream_md.o \\\n\tPlainSocketImpl_md.o \\\n",
     ""),

    # QNX: has stat64 semantics in plain stat; use the Linux branches.
    ("src/linux/native/java/io/UnixFileSystem_md.c",
     "#if !defined(_LFS_LARGEFILE) || !_LFS_LARGEFILE\n",
     "#ifdef __QNX__\n#define stat64 stat\n#endif\n"
     "#if !defined(__QNX__) && (!defined(_LFS_LARGEFILE) || !_LFS_LARGEFILE)\n"),
    ("src/linux/native/java/io/UnixFileSystem_md.c",
     "#ifdef __linux__\n", "#if defined(__linux__) || defined(__QNX__)\n", "all"),
    # QNX: use the Linux time zone code (TZ env, /etc/localtime).
    ("src/linux/javavm/runtime/timezone_md.c",
     "#ifdef __linux__\n", "#if defined(__linux__) || defined(__QNX__)\n", "all"),

    # Windows host: javazic paths must be Windows paths for javac/java.
    ("build/share/rules_zoneinfo.mk",
     "\t\t\t-d $(ZONEINFO_CLASSES_DIR)\t\t\t\\\n"
     "\t\t\t@$(ZONEINFO_CLASSES_DIR)/.classes.list ;\t\\\n",
     "\t\t\t-d $(call POSIX2HOST,$(ZONEINFO_CLASSES_DIR))\t\\\n"
     "\t\t\t@$(call POSIX2HOST,$(ZONEINFO_CLASSES_DIR))/.classes.hlist ;\t\\\n"),
    ("build/share/rules_zoneinfo.mk",
     "\t     echo \"Compiling zic classes... \";\t\t\t\t\\\n",
     "\t     echo \"Compiling zic classes... \";\t\t\t\t\\\n"
     "\t     $(POSIX2HOST_FILTER) < $(ZONEINFO_CLASSES_DIR)/.classes.list"
     " > $(ZONEINFO_CLASSES_DIR)/.classes.hlist ;\t\\\n"),
    ("build/share/rules_zoneinfo.mk",
     "$(CVM_JAVA) -classpath $(ZONEINFO_CLASSES_DIR) \\\n",
     "$(CVM_JAVA) -classpath $(call POSIX2HOST,$(ZONEINFO_CLASSES_DIR)) \\\n"),
    ("build/share/rules_zoneinfo.mk",
     "-V \"$(TZDATA_VER)\" -d $(ZONEINFO_WORKDIR) $(TZFILES)",
     "-V \"$(TZDATA_VER)\" -d $(call POSIX2HOST,$(ZONEINFO_WORKDIR)) $(call POSIX2HOST,$(TZFILES))"),
]


def main():
    failed = 0
    for e in EDITS:
        rel, old, new = e[:3]
        count = -1 if len(e) > 3 and e[3] == "all" else 1
        path = os.path.join(CDC, rel)
        with open(path, "rb") as f:
            s = f.read().decode("latin-1").replace("\r\n", "\n")
        if old not in s:
            print("PATCH FAILED: %s: text not found:\n  %s" % (rel, old.splitlines()[0]))
            failed += 1
            continue
        s = s.replace(old, new, count)
        with open(path, "wb") as f:
            f.write(s.encode("latin-1"))
        print("patched %s" % rel)
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
