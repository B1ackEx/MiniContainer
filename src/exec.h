#pragma once
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <sched.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include "security.h"
#include "state.h"
#include "syscall_filter.h"

// Run a command inside a container that is already running.
// Returns the command's exit code, like "docker exec" does.
inline int execInContainer(const std::string& id, char* cmd[]) {
    if (!checkId(id)) return 1;
    if (statusOf(id) != "running") {
        std::cerr << "container " << id << " is not running\n";
        return 1;
    }
    long target = std::atol(readText(stateDir(id) + "/child").c_str());
    if (target <= 0 || !isAlive(target)) {
        std::cerr << "container " << id << " has no running process yet\n";
        return 1;
    }

    // Use the same system call filter as the container itself
    std::string seccompMode = readText(stateDir(id) + "/seccomp");
    if (!seccompMode.empty() && seccompMode != "default") {
        std::string problem;
        if (!loadAllowList(seccompMode, g_allowList, problem)) {
            std::cerr << problem << "\n";
            return 1;
        }
        g_useAllowList = true;
    }

    // Open everything we need while we can still see the host's files.
    // O_CLOEXEC closes these descriptors when the new program starts, so it cannot keep them.
    const std::string proc = "/proc/" + std::to_string(target);
    int pidFd  = open((proc + "/ns/pid").c_str(), O_RDONLY | O_CLOEXEC);
    int utsFd  = open((proc + "/ns/uts").c_str(), O_RDONLY | O_CLOEXEC);
    int netFd  = open((proc + "/ns/net").c_str(), O_RDONLY | O_CLOEXEC);
    int mntFd  = open((proc + "/ns/mnt").c_str(), O_RDONLY | O_CLOEXEC);
    int rootFd = open((proc + "/root").c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int cgFd   = open((cgroupDir(id) + "/cgroup.procs").c_str(), O_WRONLY | O_CLOEXEC);
    if (pidFd == -1 || utsFd == -1 || netFd == -1 || mntFd == -1 || rootFd == -1 || cgFd == -1) {
        std::cerr << "could not open the container: " << std::strerror(errno) << " (are you using sudo?)\n";
        return 1;
    }

    // A PID namespace only applies to a process's future children, so join it here
    // and fork afterwards. The parent stays on the host to wait and report.
    if (setns(pidFd, CLONE_NEWPID) == -1) {
        std::cerr << "joining the PID namespace failed: " << std::strerror(errno) << "\n";
        return 1;
    }

    // Keep the terminal's TERM setting, but leave the rest of the host's environment behind
    const char* termValue = std::getenv("TERM");
    std::string term = termValue ? termValue : "xterm";

    // Ctrl+C should reach the program inside, not kill this waiting parent
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);

    pid_t pid = fork();
    if (pid == -1) {
        std::cerr << "fork failed: " << std::strerror(errno) << "\n";
        return 1;
    }
    if (pid == 0) {
        auto die = [](const char* what) {
            std::cerr << what << " failed: " << std::strerror(errno) << "\n";
            _exit(126);
        };
        if (setns(utsFd, CLONE_NEWUTS) == -1) die("joining the UTS namespace");
        if (setns(netFd, CLONE_NEWNET) == -1) die("joining the network namespace");
        if (setns(mntFd, CLONE_NEWNS) == -1) die("joining the mount namespace");
        // go to the container's root directory (and stay there)
        if (fchdir(rootFd) == -1 || chroot(".") == -1 || chdir("/") == -1) die("entering the container's root");
        if (write(cgFd, "0", 1) != 1) die("joining the cgroup");   // "0" means this process

        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        clearenv();
        setenv("PATH", "/bin", 1);
        setenv("HOME", "/tmp", 1);
        setenv("TERM", term.c_str(), 1);

        dropPrivileges();          // same restrictions as the container's own program
        applySyscallFilter();
        execvp(cmd[0], cmd);
        std::cerr << "exec failed: " << std::strerror(errno) << "\n";
        _exit(127);
    }

    close(pidFd); close(utsFd); close(netFd); close(mntFd); close(rootFd); close(cgFd);
    int status = 0;
    while (waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) return 1;
    }
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}
