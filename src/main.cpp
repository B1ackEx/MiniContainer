#include <cctype>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <sstream>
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
#include "state.h"
#include "network.h"

#ifndef MINIC_VERSION
#define MINIC_VERSION "dev"
#endif
#include "overlay.h"
#include "exec.h"
#include "image.h"
#include "extras.h"

// Settings the user can change with --options
struct Options {
    std::string memory = "100M";
    int cpuPercent = 50;
    int pids = 20;
    std::string hostname = "minicontainer";
    bool detach = false;
    bool net = false;
    std::string seccomp = "default";
    std::string image = "base";
    std::vector<std::string> env;
    std::vector<Volume> volumes;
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
    out << "Usage:\n"
           "  sudo ./minic run [options] <command> [args...]\n"
           "  sudo ./minic ps [-a]\n"
           "  sudo ./minic logs <id>\n"
           "  sudo ./minic stats [-w]\n"
           "  sudo ./minic stop [-t seconds] <id>\n"
           "  sudo ./minic exec <id> [command]\n"
           "  sudo ./minic commit <id> <image>\n"
           "  sudo ./minic image ls | save <image> <file.tar> | load <file.tar> <image> | rm <image>\n"
           "  sudo ./minic rm <id>\n"
           "Run without sudo to get a rootless container (user namespace, loopback network only).\n"
           "Options for run:\n"
           "  -d, --detach     run in the background and print the container ID\n"
           "  --net            private network with internet access (default: loopback only)\n"
           "  --memory SIZE    memory limit, e.g. 100M, 512K, 1G (default 100M)\n"
           "  --cpu PERCENT    CPU limit, 1-100 (default 50)\n"
           "  --pids COUNT     maximum processes, 1-4096 (default 20)\n"
           "  --hostname NAME  hostname inside the container (default minicontainer)\n"
           "  --seccomp MODE   syscall filter: default (block-list), strict (allow-list) or a profile file\n"
           "  --image NAME     start from a saved image (default: base, the rootfs folder)\n"
           "  --env NAME=VALUE set a variable inside the container (can be repeated)\n"
           "  --volume H:C[:rw] show host folder H at C inside, read-only unless :rw (can be repeated)\n";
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

// Reads the options after "run". On success, cmdIndex is where the command starts.
static bool parseArgs(int argc, char* argv[], Options& opts, int& cmdIndex) {
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; ++i) {
        std::string flag = argv[i];
        if (flag == "--") { ++i; break; }
        if (flag == "--help") { printUsage(std::cout); std::exit(0); }
        if (flag == "-d" || flag == "--detach") { opts.detach = true; continue; }
        if (flag == "--net") { opts.net = true; continue; }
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
        } else if (flag == "--seccomp") {
            opts.seccomp = value;
        } else if (flag == "--env") {
            if (!validEnv(value)) {
                std::cerr << "env must look like NAME=value\n";
                return false;
            }
            opts.env.push_back(value);
        } else if (flag == "--volume") {
            Volume volume;
            std::string problem;
            if (!parseVolume(value, volume, problem)) {
                std::cerr << problem << "\n";
                return false;
            }
            opts.volumes.push_back(volume);
        } else if (flag == "--image") {
            if (value != "base" && !validImageName(value)) {
                std::cerr << "image names may use letters, digits, - _ . (up to 40 characters)\n";
                return false;
            }
            opts.image = value;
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

static std::string joinArgs(int argc, char* argv[], int from) {
    std::string text;
    for (int i = from; i < argc; ++i) {
        if (i > from) text += ' ';
        text += argv[i];
    }
    return text;
}

static void setLimits(const Options& opts, const std::string& id) {
    const std::string dir = cgroupDir(id);
    writeFile(CGROUP_ROOT + "/cgroup.subtree_control", "+memory +cpu +pids");
    if (mkdir(dir.c_str(), 0755) == -1 && errno != EEXIST) check(-1, "mkdir cgroup");
    writeFile(dir + "/memory.max", opts.memory);
    writeFile(dir + "/memory.swap.max", "0");
    writeFile(dir + "/cpu.max", std::to_string(opts.cpuPercent * 1000) + " 100000");
    writeFile(dir + "/pids.max", std::to_string(opts.pids));
}

// The cgroup can only be removed once its processes are fully gone
static void removeCgroup(const std::string& id) {
    for (int i = 0; i < 20; ++i) {
        if (rmdir(cgroupDir(id).c_str()) == 0 || errno != EBUSY) return;
        usleep(50000);
    }
}

// readyFd: we tell the parent our network namespace exists.
// goFd: the parent tells us the network is set up (or closes it if setup failed).
static void runChild(const Options& opts, const std::string& id, char* cmd[],
                     int readyFd, int goFd, const std::string& overlayOpts) {
    writeFile(cgroupDir(id) + "/cgroup.procs", "0");  // join the limited group
    check(unshare(CLONE_NEWUTS | CLONE_NEWNS | CLONE_NEWNET), "unshare");

    sendText(readyFd, "r");
    close(readyFd);
    char reply[128] = {0};
    ssize_t got = read(goFd, reply, sizeof reply - 1);
    close(goFd);
    if (got <= 0) _exit(1);                           // the parent could not set up the network
    std::istringstream words(reply);
    std::string gateway, ip;
    words >> gateway >> ip;                           // "none" gives only one word
    const std::string term = hostTerm();

    check(sethostname(opts.hostname.c_str(), opts.hostname.size()), "sethostname");
    check(mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr), "private mounts");
    // Stack this container's private layer on top of the read-only rootfs
    const std::string merged = mergedDir(id);
    check(mount("overlay", merged.c_str(), "overlay", 0, overlayOpts.c_str()), "mount overlay");
    if (!mountVolumes(merged, opts.volumes)) _exit(1);
    check(chdir(merged.c_str()), "enter root");
    check(syscall(SYS_pivot_root, ".", "."), "pivot_root");
    check(umount2(".", MNT_DETACH), "detach old root");
    check(chdir("/"), "chdir");
    check(mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr), "mount /proc");
    setContainerEnv(term, opts.env);
    if (!ip.empty()) {
        setenv("MINIC_GATEWAY", gateway.c_str(), 1);
        setenv("MINIC_IP", ip.c_str(), 1);
    }
    signal(SIGPIPE, SIG_DFL);
    dropPrivileges();
    applySyscallFilter();
    execvp(cmd[0], cmd);
    std::cerr << "exec failed: " << std::strerror(errno) << "\n";
    _exit(127);
}

static int runContainer(int argc, char* argv[]) {
    Options opts;
    int cmdIndex = 0;
    if (!parseArgs(argc, argv, opts, cmdIndex)) return 1;

    std::string id = newId();
    if (id.empty()) return 1;
    const std::string dir = stateDir(id);
    writeText(dir + "/command", joinArgs(argc, argv, cmdIndex));
    writeText(dir + "/started", std::to_string(std::time(nullptr)));

    // Resolve the seccomp profile now, while the host's files are still visible
    std::string profilePath = resolveProfile(opts.seccomp);
    if (profilePath == "!") {
        deleteState(id);
        return 1;
    }
    if (!profilePath.empty()) {
        std::string problem;
        if (!loadAllowList(profilePath, g_allowList, problem)) {
            std::cerr << problem << "\n";
            deleteState(id);
            return 1;
        }
        g_useAllowList = true;
    }
    writeText(dir + "/seccomp", profilePath.empty() ? "default" : profilePath);
    writeText(dir + "/image", opts.image);
    saveEnv(id, opts.env);

    // Filesystem layers: rootfs stays read-only underneath, changes go into a per-container layer
    const std::string base = baseImage(opts.image);
    if (base.empty() || !makeLayers(id)) {
        deleteState(id);
        return 1;
    }
    const std::string overlayOpts = overlayOptions(id, base);

    // Pick the subnet before any fork, so two containers never get the same one
    int subnet = 0;
    if (opts.net) {
        subnet = allocateSubnet(id);
        if (subnet == 0) {
            std::cerr << "no free network subnet\n";
            deleteState(id);
            return 1;
        }
    }

    if (opts.detach) {
        pid_t supervisor = fork();
        if (supervisor == -1) {
            std::cerr << "fork failed: " << std::strerror(errno) << "\n";
            unlink((dir + "/net").c_str());
            deleteState(id);
            return 1;
        }
        if (supervisor > 0) {                       // original process: report and leave
            writeText(dir + "/supervisor", std::to_string(supervisor));
            std::cout << id << "\n";
            return 0;
        }
        // From here on we are the background supervisor
        setsid();
        int out = open((dir + "/output.log").c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        int in = open("/dev/null", O_RDONLY);
        if (out == -1 || in == -1) _exit(1);
        dup2(in, 0);
        dup2(out, 1);
        dup2(out, 2);
        close(in);
        close(out);
    } else {
        writeText(dir + "/supervisor", std::to_string(getpid()));
    }

    setLimits(opts, id);

    int ready[2], go[2];
    check(pipe(ready), "pipe");
    check(pipe(go), "pipe");
    // clone() puts only the child in the new PID namespace, so the parent can still start programs later
    pid_t pid = syscall(SYS_clone, SIGCHLD | CLONE_NEWPID, nullptr, nullptr, nullptr, nullptr);
    check(pid, "fork");
    if (pid == 0) {
        close(ready[0]);
        close(go[1]);
        runChild(opts, id, argv + cmdIndex, ready[1], go[0], overlayOpts);
    }
    close(ready[1]);
    close(go[0]);
    writeText(dir + "/child", std::to_string(pid));

    // Wait until the child has its own network namespace, then set it up from outside
    std::string reply = "none";
    char byte;
    if (read(ready[0], &byte, 1) == 1) {
        if (!setupNetwork(id, pid, subnet)) {
            std::cerr << "network setup failed\n";
            reply.clear();                          // the child sees nothing and exits
        } else if (subnet > 0) {
            reply = hostIpOf(subnet) + " " + containerIpOf(subnet);
        }
    }
    if (!reply.empty()) sendText(go[1], reply);
    close(go[1]);
    close(ready[0]);

    int status = 0;
    check(waitpid(pid, &status, 0), "waitpid");
    removeLayers(id);
    teardownNetwork(id, subnet);                    // before "exit" is written, so stop waits for it

    std::string result = "exited ?";
    if (WIFEXITED(status)) {
        std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
        result = "exited " + std::to_string(WEXITSTATUS(status));
    }
    if (WIFSIGNALED(status)) {
        std::cout << "Killed by signal " << WTERMSIG(status) << "\n";
        result = "signal " + std::to_string(WTERMSIG(status));
    }
    writeText(dir + "/exit", result);
    // logRun skips argv[0], so hand it the list starting just before the command
    logRun(argc - (cmdIndex - 1), argv + (cmdIndex - 1), status);
    removeCgroup(id);
    if (!opts.detach) deleteState(id);   // background containers keep their record
    return 0;
}

// ---------------------------------------------------------------------------
// Rootless mode, used automatically when minic runs without sudo.
// The container gets its own user namespace, in which "root" is really your own user,
// so the other namespaces and the overlay mount are allowed without real root.
// ---------------------------------------------------------------------------

static bool enterRootlessMode() {
    g_rootless = true;
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    std::string base = (runtime && *runtime) ? std::string(runtime) + "/minic"
                                             : "/tmp/minic-" + std::to_string(getuid());
    if (mkdir(base.c_str(), 0700) == -1 && errno != EEXIST) {
        std::cerr << "cannot create " << base << ": " << std::strerror(errno) << "\n";
        return false;
    }
    struct stat info;
    if (lstat(base.c_str(), &info) == -1 || !S_ISDIR(info.st_mode) ||
        info.st_uid != getuid() || (info.st_mode & 077)) {
        std::cerr << base << " must be a private folder owned by you\n";
        return false;
    }
    STATE_DIR = base;
    return true;
}

// A new network namespace starts with its loopback interface down
static void bringUpLoopback() {
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == -1) return;
    struct ifreq request;
    std::memset(&request, 0, sizeof request);
    std::strncpy(request.ifr_name, "lo", IFNAMSIZ - 1);
    if (ioctl(sock, SIOCGIFFLAGS, &request) == 0) {
        request.ifr_flags |= IFF_UP;
        ioctl(sock, SIOCSIFFLAGS, &request);
    }
    close(sock);
}

// Without root we cannot write cgroup files, but the user's systemd can create a limited
// "scope" for us. Re-run ourselves inside one. Returns only if that is not possible.
static void reexecWithLimits(const Options& opts, int argc, char* argv[]) {
    if (std::getenv("MINIC_SCOPE")) return;   // already inside the scope
    char self[PATH_MAX];
    ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
    if (length <= 0) return;
    self[length] = '\0';

    std::vector<std::string> launch = {
        "systemd-run", "--user", "--scope", "--quiet",
        "-p", "MemoryMax=" + opts.memory, "-p", "MemorySwapMax=0",
        "-p", "CPUQuota=" + std::to_string(opts.cpuPercent) + "%",
        "-p", "TasksMax=" + std::to_string(opts.pids),
        "-p", "OOMPolicy=continue"};   // an out-of-memory kill must not take minic down with it
    // Newer systemd-run rewrites $ in arguments, but the command must arrive as typed.
    // Older versions do not know the option, so try again without it.
    launch.push_back("--expand-environment=no");
    std::vector<std::string> probe = launch;
    probe.insert(probe.end(), {"--", "true"});
    if (!runCommand(probe, true)) {
        launch.pop_back();
        probe = launch;
        probe.insert(probe.end(), {"--", "true"});
        if (!runCommand(probe, true)) return;   // no user systemd, or it cannot set these limits
    }

    launch.insert(launch.end(), {"--setenv=MINIC_SCOPE=1", "--", self});
    for (int i = 1; i < argc; ++i) launch.push_back(argv[i]);
    std::vector<char*> args;
    for (std::string& a : launch) args.push_back(a.data());
    args.push_back(nullptr);
    execvp("systemd-run", args.data());
}

static void runRootlessChild(const Options& opts, const std::string& id, char* cmd[],
                             const std::string& overlayOpts, uid_t uid, gid_t gid) {
    // "root" inside = our own user outside (one ID is all an unprivileged user may map)
    writeFile("/proc/self/setgroups", "deny");
    writeFile("/proc/self/uid_map", "0 " + std::to_string(uid) + " 1");
    writeFile("/proc/self/gid_map", "0 " + std::to_string(gid) + " 1");

    check(sethostname(opts.hostname.c_str(), opts.hostname.size()), "sethostname");
    bringUpLoopback();
    check(mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr), "private mounts");

    const std::string merged = mergedDir(id);
    const std::string options = overlayOpts + ",userxattr";
    check(mount("overlay", merged.c_str(), "overlay", 0, options.c_str()), "mount overlay");
    if (!mountVolumes(merged, opts.volumes)) _exit(1);
    // /proc must be mounted while the host's /proc is still visible: the kernel insists on that
    check(mount("proc", (merged + "/proc").c_str(), "proc",
                MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr), "mount /proc");
    check(chdir(merged.c_str()), "enter root");
    check(syscall(SYS_pivot_root, ".", "."), "pivot_root");
    check(umount2(".", MNT_DETACH), "detach old root");
    check(chdir("/"), "chdir");
    setContainerEnv(hostTerm(), opts.env);
    signal(SIGPIPE, SIG_DFL);
    dropCapabilities();
    applySyscallFilter();
    execvp(cmd[0], cmd);
    std::cerr << "exec failed: " << std::strerror(errno) << "\n";
    _exit(127);
}

static int runRootless(int argc, char* argv[]) {
    Options opts;
    int cmdIndex = 0;
    if (!parseArgs(argc, argv, opts, cmdIndex)) return 1;
    if (opts.net) {
        std::cerr << "--net needs root (sudo): a rootless container has a loopback interface only\n";
        return 1;
    }

    reexecWithLimits(opts, argc, argv);   // replaces this process when it works
    if (!std::getenv("MINIC_SCOPE"))
        std::cerr << "note: limits are not enforced in rootless mode on this system "
                     "(--memory, --cpu and --pids are ignored)\n";

    std::string id = newId();
    if (id.empty()) return 1;
    const std::string dir = stateDir(id);
    writeText(dir + "/command", joinArgs(argc, argv, cmdIndex));
    writeText(dir + "/started", std::to_string(std::time(nullptr)));

    std::string profilePath = resolveProfile(opts.seccomp);
    if (profilePath == "!") {
        deleteState(id);
        return 1;
    }
    if (!profilePath.empty()) {
        std::string problem;
        if (!loadAllowList(profilePath, g_allowList, problem)) {
            std::cerr << problem << "\n";
            deleteState(id);
            return 1;
        }
        g_useAllowList = true;
    }
    writeText(dir + "/seccomp", profilePath.empty() ? "default" : profilePath);
    writeText(dir + "/image", opts.image);
    saveEnv(id, opts.env);

    const std::string base = baseImage(opts.image);
    if (base.empty() || !makeLayers(id)) {
        deleteState(id);
        return 1;
    }
    const std::string overlayOpts = overlayOptions(id, base);

    if (opts.detach) {
        pid_t supervisor = fork();
        if (supervisor == -1) {
            std::cerr << "fork failed: " << std::strerror(errno) << "\n";
            deleteState(id);
            return 1;
        }
        if (supervisor > 0) {
            writeText(dir + "/supervisor", std::to_string(supervisor));
            std::cout << id << "\n";
            return 0;
        }
        setsid();
        int out = open((dir + "/output.log").c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        int in = open("/dev/null", O_RDONLY);
        if (out == -1 || in == -1) _exit(1);
        dup2(in, 0);
        dup2(out, 1);
        dup2(out, 2);
        close(in);
        close(out);
    } else {
        writeText(dir + "/supervisor", std::to_string(getpid()));
    }

    // "stats" and "ps" need to know which cgroup systemd put us in
    if (std::getenv("MINIC_SCOPE")) writeText(dir + "/cgroup", ownCgroup());

    const uid_t uid = getuid();
    const gid_t gid = getgid();
    pid_t pid = syscall(SYS_clone,
                        SIGCHLD | CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNS | CLONE_NEWUTS | CLONE_NEWNET,
                        nullptr, nullptr, nullptr, nullptr);
    check(pid, "clone");
    if (pid == 0) runRootlessChild(opts, id, argv + cmdIndex, overlayOpts, uid, gid);
    writeText(dir + "/child", std::to_string(pid));

    int status = 0;
    check(waitpid(pid, &status, 0), "waitpid");
    std::string result = "exited ?";
    if (WIFEXITED(status)) {
        std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
        result = "exited " + std::to_string(WEXITSTATUS(status));
    }
    if (WIFSIGNALED(status)) {
        std::cout << "Killed by signal " << WTERMSIG(status) << "\n";
        result = "signal " + std::to_string(WTERMSIG(status));
    }
    writeText(dir + "/exit", result);
    logRun(argc - (cmdIndex - 1), argv + (cmdIndex - 1), status);
    // overlayfs makes a work folder with no permissions, which a normal user cannot delete
    runCommand({"chmod", "-R", "u+rwX", workDir(id), upperDir(id)}, true);
    removeLayers(id);
    if (!opts.detach) deleteState(id);
    return 0;
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);   // writing to a closed pipe should give an error, not kill us
    if (argc < 2) {
        printUsage(std::cerr);
        return 1;
    }
    std::string action = argv[1];
    if (geteuid() != 0 && (action == "exec" || action == "commit")) {
        std::cerr << action << " needs root (sudo); rootless containers support run, ps, logs, stop and rm\n";
        return 1;
    }
    if (geteuid() != 0 && (action == "run" || action == "ps" || action == "stop" ||
                           action == "stats" ||
                           action == "logs" || action == "rm")) {
        if (!enterRootlessMode()) return 1;
    }
    if (action == "run") return g_rootless ? runRootless(argc, argv) : runContainer(argc, argv);
    if (action == "ps") return showContainers(argc > 2 && std::string(argv[2]) == "-a");
    if (action == "stats") return showStats(argc > 2 && std::string(argv[2]) == "-w");
    if (action == "stop") {
        int seconds = 10;
        if (argc == 5 && std::string(argv[2]) == "-t" && parseInt(argv[3], 0, 600, seconds))
            return stopContainer(argv[4], seconds);
        if (argc == 3) return stopContainer(argv[2], seconds);
        std::cerr << "Usage: ./minic stop [-t seconds] <id>\n";
        return 1;
    }
    if (action == "image") return imageCommand(argc, argv);
    if (action == "commit") {
        if (argc != 4) {
            std::cerr << "Usage: ./minic commit <id> <image-name>\n";
            return 1;
        }
        return commitContainer(argv[2], argv[3]);
    }
    if (action == "exec") {
        if (argc < 3) {
            std::cerr << "Usage: ./minic exec <id> [command]\n";
            return 1;
        }
        static char defaultShell[] = "sh";
        char* shell[] = {defaultShell, nullptr};
        return execInContainer(argv[2], argc > 3 ? argv + 3 : shell);
    }
    if (action == "logs" || action == "rm") {
        if (argc != 3) {
            std::cerr << "Usage: ./minic " << action << " <id>\n";
            return 1;
        }
        std::string id = argv[2];
        if (action == "logs") return showLogs(id);
        return removeContainer(id);
    }
    if (action == "--version" || action == "version") {
        std::cout << "minic " << MINIC_VERSION << "\n";
        return 0;
    }
    if (action == "--help" || action == "help") {
        printUsage(std::cout);
        return 0;
    }
    std::cerr << "unknown command: " << action << "\n";
    printUsage(std::cerr);
    return 1;
}
