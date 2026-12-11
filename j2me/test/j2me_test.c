/*
 * MYA J2ME Test (step 1): runs app/native/bin/cvm on Hello and writes everything it prints to
 * /accounts/1000/shared/misc/j2me_test.log (Files > misc on the phone).
 */
#define _LARGEFILE64_SOURCE 1
#include <devctl.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LOG_DIR  "/accounts/1000/shared/misc"
#define LOG_PATH LOG_DIR "/j2me_test.log"
#define CVM      "app/native/bin/cvm"
#define TIMEOUT_S 60

#define MAX_MAPS  256
#define STK_WORDS 1024

static procfs_mapinfo maps[MAX_MAPS];
static int nmaps;

static int in_exec_map(uint32_t a)
{
    int i;
    for (i = 0; i < nmaps; i++)
        if ((maps[i].flags & PROT_EXEC) && a >= maps[i].vaddr && a - maps[i].vaddr < maps[i].size)
            return i;
    return -1;
}

/*
 * Hang diagnosis: print every thread of the (stuck) child with its kernel state, pc, lr and
 * the code addresses found on its stack. Addresses are resolved offline against the cvm ELF
 * ("[cvm] ... cvm base" line printed by cvm itself).
 */
static void dump_threads(pid_t pid)
{
    char path[64];
    procfs_status st;
    int fd, n = 0, i;

    snprintf(path, sizeof path, "/proc/%d/as", (int)pid);
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("  dump: open %s: %s\n", path, strerror(errno));
        return;
    }
    if (devctl(fd, DCMD_PROC_STOP, &st, sizeof st, NULL) != EOK)
        printf("  dump: (could not stop process, continuing)\n");

    if (devctl(fd, DCMD_PROC_MAPINFO, maps, sizeof maps, &nmaps) != EOK)
        nmaps = 0;
    if (nmaps > MAX_MAPS)
        nmaps = MAX_MAPS;
    printf("  exec maps:\n");
    for (i = 0; i < nmaps; i++)
        if (maps[i].flags & PROT_EXEC)
            printf("    [%d] %08x size %08x off %08x\n", i, (unsigned)maps[i].vaddr,
                   (unsigned)maps[i].size, (unsigned)maps[i].offset);

    memset(&st, 0, sizeof st);
    st.tid = 1;
    while (n < 32 && devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) == EOK) {
        procfs_greg greg;
        int tid = st.tid, size = 0;
        static uint32_t stk[STK_WORDS];
        ssize_t got;
        int k, shown = 0;

        printf("  thread %d: state %d syscall %d ip %08x sp %08x blocked-on %08x\n",
               tid, st.state, st.syscall, (unsigned)st.ip, (unsigned)st.sp,
               (unsigned)st.blocked.sync.sync);
        if (devctl(fd, DCMD_PROC_CURTHREAD, &tid, sizeof tid, NULL) == EOK &&
            devctl(fd, DCMD_PROC_GETGREG, &greg, sizeof greg, &size) == EOK)
            printf("    pc %08x lr %08x r0 %08x r1 %08x\n",
                   (unsigned)greg.arm.gpr[ARM_REG_PC], (unsigned)greg.arm.gpr[ARM_REG_LR],
                   (unsigned)greg.arm.gpr[0], (unsigned)greg.arm.gpr[1]);

        got = -1;
        if (lseek64(fd, (off64_t)(uint32_t)st.sp, SEEK_SET) != -1)
            got = read(fd, stk, sizeof stk);
        printf("    stk:");
        for (k = 0; got > 0 && k < got / 4 && shown < 40; k++) {
            int m = in_exec_map(stk[k]);
            if (m >= 0) {
                printf(" %08x[%d]", (unsigned)stk[k], m);
                if (++shown % 6 == 0)
                    printf("\n        ");
            }
        }
        printf("\n");

        st.tid = tid + 1;
        n++;
    }
    close(fd);
}

static void show_file(const char *path)
{
    struct stat st;
    if (stat(path, &st) == 0)
        printf("  %-32s %8ld bytes  mode %o\n", path, (long)st.st_size, (unsigned)st.st_mode & 07777);
    else
        printf("  %-32s missing (%s)\n", path, strerror(errno));
}

int main(int argc, char **argv)
{
    char cwd[512] = "";
    time_t now = time(NULL);
    struct timespec t0, t1;
    pid_t pid;
    int status = 0, fd;

    mkdir(LOG_DIR, 0777);
    fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        fd = open("logs/j2me_test.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        dup2(fd, 1);
        dup2(fd, 2);
        close(fd);
    }
    setvbuf(stdout, NULL, _IONBF, 0);

    getcwd(cwd, sizeof cwd);
    printf("=== MYA J2ME Test (CVM step 1) ===\n");
    printf("time: %s", ctime(&now));
    printf("cwd:  %s\n", cwd);
    show_file(CVM);
    show_file("app/native/lib");
    show_file("app/native/hello.jar");
    printf("--- cvm output ---\n");

    clock_gettime(CLOCK_MONOTONIC, &t0);
    pid = fork();
    if (pid == 0) {
        execl(CVM, "cvm", "-Xms4m", "-Xmx64m", "-cp", "app/native/hello.jar", "Hello", (char *)NULL);
        printf("execl(%s) failed: %s\n", CVM, strerror(errno));
        _exit(127);
    }
    if (pid < 0) {
        printf("fork failed: %s\n", strerror(errno));
        return 1;
    }
    /* Wait up to TIMEOUT_S seconds, then kill cvm so the log always ends. */
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || (r < 0 && errno != EINTR))
            break;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (t1.tv_sec - t0.tv_sec >= TIMEOUT_S) {
            printf("\n*** TIMEOUT: cvm still running after %d s\n", TIMEOUT_S);
            printf("--- thread dump ---\n");
            dump_threads(pid);
            printf("--- killing cvm ---\n");
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
                ;
            break;
        }
        usleep(100 * 1000);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);

    printf("--- end ---\n");
    if (WIFEXITED(status))
        printf("cvm exit code %d", WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        printf("cvm killed by signal %d", WTERMSIG(status));
    else
        printf("cvm status 0x%x", status);
    printf(", %.2f s\n",
           (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9);
    return 0;
}
