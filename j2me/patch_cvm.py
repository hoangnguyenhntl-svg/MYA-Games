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

    # QNX declares gethostname() in <unistd.h> with a size_t length.
    ("src/linux/native/java/net/Inet4AddressImpl_md.c",
     "#ifndef __GLIBC__\n/* gethostname() is in libc.so",
     "#if !defined(__GLIBC__) && !defined(__QNX__)\n/* gethostname() is in libc.so"),
    # --- java.net: IPv4 TCP sockets and name lookup are built (online games need them).
    # Left out: IPv6, NetworkInterface, datagram sockets - their natives are looked up
    # lazily, so using them gives UnsatisfiedLinkError instead of a link failure. ---
    # Keep the portable share/ InetAddress natives (JCC links them directly);
    # the QNX build reports no IPv6, so net_util_md.c is not needed.
    ("src/share/native/java/net/net_util.c",
     "int IPv6_supported() ;\n",
     "#ifdef __QNX__\nstatic int IPv6_supported() { return 0; }\n#else\nint IPv6_supported() ;\n#endif\n"),
    ("build/linux/defs_cdc.mk",
     "\tInet4AddressImpl_md.o \\\n\tInet6AddressImpl_md.o \\\n"
     "\tInetAddressImplFactory.o \\\n\tNetworkInterface.o \\\n"
     "\ttimezone_md.o \\\n\tPlainDatagramSocketImpl_md.o \\\n\tnet_util_md.o",
     "\tInet4AddressImpl_md.o \\\n\tInetAddressImplFactory.o \\\n\ttimezone_md.o \\\n\tnet_util_md.o"),
    # --- Device run 0.1.0 died with SIGSEGV (ACCERR) before any output. ---
    # BB10 refuses writable+executable anonymous memory; no JIT, so drop EXEC.
    ("src/linux/javavm/runtime/memory_md.c",
     "#define PROT_ALL (PROT_READ|PROT_WRITE|PROT_EXEC)\n",
     "#ifdef __QNX__\n#define PROT_ALL (PROT_READ|PROT_WRITE)\n#else\n"
     "#define PROT_ALL (PROT_READ|PROT_WRITE|PROT_EXEC)\n#endif\n"),
    # Fault reporter: prints pc/lr/stack symbols (via dladdr) to stderr.
    ("src/linux/javavm/runtime/globals_md.c",
     "static CVMProperties props;\n",
     "#ifdef __QNX__\n"
     "#include <ucontext.h>\n"
     "static volatile int qnxInFault = 0;\n"
     "static void qnxDescribe(const char *tag, void *a)\n{\n"
     "    Dl_info di;\n"
     "    if (a != NULL && dladdr(a, &di) && di.dli_fname != NULL) {\n"
     "        fprintf(stderr, \"  %s %p = %s+0x%lx (%s+0x%lx)\\n\", tag, a, di.dli_fname,\n"
     "            (unsigned long)((char *)a - (char *)di.dli_fbase),\n"
     "            di.dli_sname ? di.dli_sname : \"?\",\n"
     "            di.dli_saddr ? (unsigned long)((char *)a - (char *)di.dli_saddr) : 0UL);\n"
     "    } else {\n"
     "        fprintf(stderr, \"  %s %p\\n\", tag, a);\n"
     "    }\n}\n"
     "static void qnxFault(int sig, siginfo_t *si, void *ctx)\n{\n"
     "    ucontext_t *uc = (ucontext_t *)ctx;\n"
     "    unsigned *gpr = (unsigned *)uc->uc_mcontext.cpu.gpr;\n"
     "    unsigned *sp = (unsigned *)gpr[ARM_REG_SP];\n"
     "    int i, n = 0;\n"
     "    if (qnxInFault++) _exit(99);\n"
     "    fprintf(stderr, \"*** CVM fatal signal %d code %d addr %p\\n\", sig, si->si_code, si->si_addr);\n"
     "    qnxDescribe(\"pc\", (void *)gpr[ARM_REG_PC]);\n"
     "    qnxDescribe(\"lr\", (void *)gpr[ARM_REG_LR]);\n"
     "    fprintf(stderr, \"  sp %p r0 %x r1 %x r2 %x r3 %x\\n\", (void *)sp, gpr[0], gpr[1], gpr[2], gpr[3]);\n"
     "    for (i = 0; i < 256 && n < 24; i++) {\n"
     "        Dl_info di;\n"
     "        if (dladdr((void *)sp[i], &di) && di.dli_sname != NULL) {\n"
     "            qnxDescribe(\"stk\", (void *)sp[i]);\n"
     "            n++;\n"
     "        }\n"
     "    }\n"
     "    fflush(stderr);\n"
     "    _exit(128 + sig);\n}\n"
     "__attribute__((constructor)) static void qnxInstallFault(void)\n{\n"
     "    struct sigaction sa;\n"
     "    memset(&sa, 0, sizeof sa);\n"
     "    sa.sa_sigaction = qnxFault;\n"
     "    sa.sa_flags = SA_SIGINFO;\n"
     "    sigaction(SIGSEGV, &sa, NULL);\n"
     "    sigaction(SIGBUS, &sa, NULL);\n"
     "    sigaction(SIGILL, &sa, NULL);\n"
     "    {\n"
     "        Dl_info di;\n"
     "        memset(&di, 0, sizeof di);\n"
     "        dladdr((void *)qnxInstallFault, &di);\n"
     "        fprintf(stderr, \"[cvm] fault reporter installed, cvm base %p\\n\", di.dli_fbase);\n"
     "    }\n}\n"
     "#endif\n\n"
     "static CVMProperties props;\n"),
    # Keep the reporter: CVM's own crash() handler only SIGSTOPs.
    ("src/linux/javavm/runtime/sync_md.c",
     "\t    {SIGSEGV, crash, 0},\n",
     "#ifndef __QNX__\n\t    {SIGSEGV, crash, 0},\n#endif\n"),
    ("src/linux/javavm/runtime/sync_md.c",
     "\t    {SIGBUS, crash, 0},\n\t    {SIGILL, crash, 0},\n",
     "#ifndef __QNX__\n\t    {SIGBUS, crash, 0},\n\t    {SIGILL, crash, 0},\n#endif\n"),
    ("src/linux/javavm/runtime/sync_md.c",
     "    kill(pid, SIGSTOP);\n",
     "#ifdef __QNX__\n    _exit(128 + sig);\n#else\n    kill(pid, SIGSTOP);\n#endif\n"),
    # QNX: no sigignore().
    ("src/linux/javavm/runtime/globals_md.c",
     "    sigignore(SIGFPE);\n",
     "    signal(SIGFPE, SIG_IGN);\n"),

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
    # BB10's loader refuses text relocations (DT_TEXTREL): the absolute
    # jump tables in invokeNative_arm.S crashed cvm at load time (SIGSEGV
    # writing ret_jumps). Use PC-relative branch tables instead.
    ("src/arm/javavm/runtime/invokeNative_arm.S",
     "ldr\tpc, [SWITCHBASE, SIGBYTE, lsl #2]",
     "add\tpc, SWITCHBASE, SIGBYTE, lsl #2", "all"),
    ("src/arm/javavm/runtime/invokeNative_arm.S",
     "ldr\tpc,[SWITCHBASE, RETTYPE, lsl #2]",
     "add\tpc, SWITCHBASE, RETTYPE, lsl #2"),
    # Device run 0.1.3 hung in Thread.join(): CVMmutexSetOwner copies a
    # locked glibc pthread_mutex_t, which is not valid for QNX kernel mutexes.
    # Without fast locks CVM never needs to set a mutex owner.
    ("src/linux/javavm/include/sync_md.h",
     "#ifndef CVM_FASTLOCK_TYPE\n",
     "#ifdef __QNX__\n#undef CVM_FASTLOCK_TYPE\n"
     "#define CVM_FASTLOCK_TYPE CVM_FASTLOCK_NONE\n#endif\n"
     "#ifndef CVM_FASTLOCK_TYPE\n"),
    # Device run 0.1.5: new threads died before Thread.startup() (silent
    # StackOverflowError). The stack top of a new thread came from an
    # unclamped RLIMIT_STACK, which is huge on QNX, so it wrapped above sp.
    # Give QNX threads an explicit 512 KB stack and use that size instead.
    ("src/portlibs/posix/posix_threads_md.c",
     "    if (stackSize != 0) {\n",
     "#ifdef __QNX__\n    if (stackSize == 0) {\n\tstackSize = 512 * 1024;\n    }\n#endif\n"
     "    if (stackSize != 0) {\n"),
    ("src/linux/javavm/runtime/threads_md.c",
     "        size = (CVMglobals.config.nativeStackSize != 0) ?\n"
     "\t       CVMglobals.config.nativeStackSize : rlim.rlim_cur;\n",
     "#ifdef __QNX__\n"
     "        size = (CVMglobals.config.nativeStackSize != 0) ?\n"
     "\t       CVMglobals.config.nativeStackSize : 512 * 1024;\n"
     "#else\n"
     "        size = (CVMglobals.config.nativeStackSize != 0) ?\n"
     "\t       CVMglobals.config.nativeStackSize : rlim.rlim_cur;\n"
     "#endif\n"),
] + [
    ("src/arm/javavm/runtime/invokeNative_arm.S",
     "WORD(%s)" % lbl, "b\t%s" % lbl, "all")
    for lbl in ("ret_void", "ret_s32", "ret_s64", "ret_f32", "ret_f64",
                "ret_obj", "arg_reload", "args_done", "arg_32", "arg_64",
                "arg_object")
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
