#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sched.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "security.h"
#include "syscall_filter.h"
#include "logger.h"

static void check(long result, const char* what) {
    if (result == -1) {
        std::cerr << what << " failed: " << std::strerror(errno) << "\n";
        _exit(1);
    }
}

// cgroup settings are just files we write text into
static void writeFile(const char* path, const char* value) {
    std::ofstream file(path);
    file << value << std::flush;
    check(file ? 0 : -1, path);
}

static void setLimits() {
    writeFile("/sys/fs/cgroup/cgroup.subtree_control", "+memory +cpu +pids");
    if (mkdir("/sys/fs/cgroup/minic", 0755) == -1 && errno != EEXIST) check(-1, "mkdir cgroup");
    writeFile("/sys/fs/cgroup/minic/memory.max", "100M");
    writeFile("/sys/fs/cgroup/minic/memory.swap.max", "0");
    writeFile("/sys/fs/cgroup/minic/cpu.max", "50000 100000");
    writeFile("/sys/fs/cgroup/minic/pids.max", "20");
}

static void runChild(char* argv[]) {
    writeFile("/sys/fs/cgroup/minic/cgroup.procs", "0");  // join the limited group
    check(unshare(CLONE_NEWUTS | CLONE_NEWNS), "unshare");
    check(sethostname("minicontainer", 13), "sethostname");
    check(mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr), "private mounts");
    check(mount("rootfs", "rootfs", nullptr, MS_BIND | MS_REC, nullptr), "bind rootfs");
    check(chdir("rootfs"), "enter rootfs");
    check(syscall(SYS_pivot_root, ".", "."), "pivot_root");
    check(umount2(".", MNT_DETACH), "detach old root");
    check(chdir("/"), "chdir");
    check(mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr), "mount /proc");
    check(setenv("PATH", "/bin", 1), "set PATH");
    dropPrivileges();
    applySyscallFilter();
    execvp(argv[1], &argv[1]);
    std::cerr << "exec failed: " << std::strerror(errno) << "\n";
    _exit(127);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: sudo ./minic <command>\n";
        return 1;
    }
    setLimits();
    check(unshare(CLONE_NEWPID), "PID unshare");
    pid_t pid = fork();
    check(pid, "fork");
    if (pid == 0) runChild(argv);

    int status = 0;
    check(waitpid(pid, &status, 0), "waitpid");
    if (WIFEXITED(status)) std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
    if (WIFSIGNALED(status)) std::cout << "Killed by signal " << WTERMSIG(status) << "\n";
    logRun(argc, argv, status);
    rmdir("/sys/fs/cgroup/minic");  // clean up
    return 0;
}
