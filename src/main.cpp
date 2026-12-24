#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <sched.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "security.h"
#include "syscall_filter.h"
#include "logger.h"

// Settings the user can change with --options
struct Options {
    std::string memory = "100M";
    int cpuPercent = 50;
    int pids = 20;
    std::string hostname = "minicontainer";
};

static void check(long result, const char* what) {
    if (result == -1) {
        std::cerr << what << " failed: " << std::strerror(errno) << "\n";
        _exit(1);
    }
}

// cgroup settings are just files we write text into
static void writeFile(const std::string& path, const std::string& value) {
    std::ofstream file(path);
    file << value << std::flush;
    check(file ? 0 : -1, path.c_str());
}

static void printUsage(std::ostream& out) {
    out << "Usage: sudo ./minic [options] <command> [args...]\n"
           "Options:\n"
           "  --memory SIZE    memory limit, e.g. 100M, 512K, 1G (default 100M)\n"
           "  --cpu PERCENT    CPU limit, 1-100 (default 50)\n"
           "  --pids COUNT     maximum processes, 1-4096 (default 20)\n"
           "  --hostname NAME  hostname inside the container (default minicontainer)\n";
}

static bool validMemory(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i == 0 || s[0] == '0') return false;
    if (i == s.size()) return true;                 // plain bytes
    return i + 1 == s.size() && std::strchr("KMG", s[i]) != nullptr;
}

static bool parseInt(const std::string& s, int low, int high, int& out) {
    if (s.empty() || s.size() > 6) return false;
    for (char c : s)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    out = std::atoi(s.c_str());
    return out >= low && out <= high;
}

static bool validHostname(const std::string& s) {
    if (s.empty() || s.size() > 63) return false;
    for (char c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') return false;
    return true;
}

// Reads the --options. On success, cmdIndex is where the command starts.
static bool parseArgs(int argc, char* argv[], Options& opts, int& cmdIndex) {
    int i = 1;
    for (; i < argc && std::strncmp(argv[i], "--", 2) == 0; ++i) {
        std::string flag = argv[i];
        if (flag == "--") { ++i; break; }
        if (flag == "--help") { printUsage(std::cout); std::exit(0); }
        if (i + 1 >= argc) {
            std::cerr << flag << " needs a value\n";
            return false;
        }
        std::string value = argv[++i];
        if (flag == "--memory") {
            if (!validMemory(value)) {
                std::cerr << "memory must look like 100M, 512K, 1G or a number of bytes\n";
                return false;
            }
            opts.memory = value;
        } else if (flag == "--cpu") {
            if (!parseInt(value, 1, 100, opts.cpuPercent)) {
                std::cerr << "cpu must be a number from 1 to 100\n";
                return false;
            }
        } else if (flag == "--pids") {
            if (!parseInt(value, 1, 4096, opts.pids)) {
                std::cerr << "pids must be a number from 1 to 4096\n";
                return false;
            }
        } else if (flag == "--hostname") {
            if (!validHostname(value)) {
                std::cerr << "hostname may use letters, digits and - (up to 63 characters)\n";
                return false;
            }
            opts.hostname = value;
        } else {
            std::cerr << "unknown option " << flag << "\n";
            return false;
        }
    }
    if (i >= argc) {
        printUsage(std::cerr);
        return false;
    }
    cmdIndex = i;
    return true;
}

static void setLimits(const Options& opts) {
    writeFile("/sys/fs/cgroup/cgroup.subtree_control", "+memory +cpu +pids");
    if (mkdir("/sys/fs/cgroup/minic", 0755) == -1 && errno != EEXIST) check(-1, "mkdir cgroup");
    writeFile("/sys/fs/cgroup/minic/memory.max", opts.memory);
    writeFile("/sys/fs/cgroup/minic/memory.swap.max", "0");
    writeFile("/sys/fs/cgroup/minic/cpu.max", std::to_string(opts.cpuPercent * 1000) + " 100000");
    writeFile("/sys/fs/cgroup/minic/pids.max", std::to_string(opts.pids));
}

static void runChild(const Options& opts, char* cmd[]) {
    writeFile("/sys/fs/cgroup/minic/cgroup.procs", "0");  // join the limited group
    check(unshare(CLONE_NEWUTS | CLONE_NEWNS), "unshare");
    check(sethostname(opts.hostname.c_str(), opts.hostname.size()), "sethostname");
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
    execvp(cmd[0], cmd);
    std::cerr << "exec failed: " << std::strerror(errno) << "\n";
    _exit(127);
}

int main(int argc, char* argv[]) {
    Options opts;
    int cmdIndex = 0;
    if (!parseArgs(argc, argv, opts, cmdIndex)) return 1;

    setLimits(opts);
    check(unshare(CLONE_NEWPID), "PID unshare");
    pid_t pid = fork();
    check(pid, "fork");
    if (pid == 0) runChild(opts, argv + cmdIndex);

    int status = 0;
    check(waitpid(pid, &status, 0), "waitpid");
    if (WIFEXITED(status)) std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
    if (WIFSIGNALED(status)) std::cout << "Killed by signal " << WTERMSIG(status) << "\n";
    logRun(argc, argv, status);
    rmdir("/sys/fs/cgroup/minic");  // clean up
    return 0;
}
