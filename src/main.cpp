#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sched.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

// Stop with a message if a system call returned -1
static void check(long result, const char* what) {
    if (result == -1) {
        std::cerr << what << " failed: " << std::strerror(errno) << "\n";
        _exit(1);
    }
}

static void runChild(char* argv[]) {
    check(unshare(CLONE_NEWUTS | CLONE_NEWNS), "unshare");
    check(sethostname("minicontainer", 13), "sethostname");
    check(mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr), "private mounts");

    // Make rootfs the new "/" and remove Kali's files from view
    check(mount("rootfs", "rootfs", nullptr, MS_BIND | MS_REC, nullptr), "bind rootfs");
    check(chdir("rootfs"), "enter rootfs");
    check(syscall(SYS_pivot_root, ".", "."), "pivot_root");
    check(umount2(".", MNT_DETACH), "detach old root");
    check(chdir("/"), "chdir");

    check(mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr), "mount /proc");
    check(setenv("PATH", "/bin", 1), "set PATH");
    execvp(argv[1], &argv[1]);
    std::cerr << "exec failed: " << std::strerror(errno) << "\n";
    _exit(127);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: sudo ./minic <command>\n";
        return 1;
    }
    check(unshare(CLONE_NEWPID), "PID unshare");
    pid_t pid = fork();
    check(pid, "fork");
    if (pid == 0) runChild(argv);

    int status = 0;
    check(waitpid(pid, &status, 0), "waitpid");
    if (WIFEXITED(status)) std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
    return 0;
}
