#include <cerrno>
#include <cstring>
#include <iostream>
#include <sched.h>       // unshare
#include <sys/mount.h>   // mount
#include <sys/wait.h>    // waitpid
#include <unistd.h>      // fork, execvp, sethostname

// Print what failed and why
static void printError(const char* what) {
    std::cerr << what << " failed: " << std::strerror(errno) << "\n";
}

// Everything the child does before running your command
static void runChild(char* argv[]) {
    // Own hostname and own list of mounts
    if (unshare(CLONE_NEWUTS | CLONE_NEWNS) == -1) {
        printError("unshare");
        _exit(1);
    }
    if (sethostname("minicontainer", 13) == -1) {
        printError("sethostname");
        _exit(1);
    }
    // Stop our mount changes from spreading to Kali
    if (mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) == -1) {
        printError("making mounts private");
        _exit(1);
    }
    // Fresh /proc that shows only this PID namespace
    if (mount("proc", "/proc", "proc",
              MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr) == -1) {
        printError("mounting /proc");
        _exit(1);
    }
    execvp(argv[1], &argv[1]);
    printError("exec");
    _exit(127);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: sudo ./minic <command>\n";
        return 1;
    }
    // Must come BEFORE fork: only new children enter the PID namespace
    if (unshare(CLONE_NEWPID) == -1) {
        printError("PID unshare");
        return 1;
    }
    pid_t pid = fork();
    if (pid == -1) {
        printError("fork");
        return 1;
    }
    if (pid == 0) {
        runChild(argv);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) == -1) {
        printError("waitpid");
        return 1;
    }
    if (WIFEXITED(status)) {
        std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
    }
    return 0;
}
