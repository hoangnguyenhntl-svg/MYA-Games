/*
 * MYA J2ME Test (step 1): runs app/native/bin/cvm on Hello and writes everything it prints to
 * /accounts/1000/shared/misc/j2me_test.log (Files > misc on the phone).
 */
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LOG_DIR  "/accounts/1000/shared/misc"
#define LOG_PATH LOG_DIR "/j2me_test.log"
#define CVM      "app/native/bin/cvm"
#define TIMEOUT_S 60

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
            printf("\n*** TIMEOUT: cvm still running after %d s, killing it\n", TIMEOUT_S);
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
