#pragma once
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include "state.h"

// Each networked container gets its own subnet: 10.200.<n>.0/24
// The host end of the virtual cable is .1 and the container end is .2
inline std::string vethHost(const std::string& id) { return "vh" + id; }
inline std::string vethPeer(const std::string& id) { return "vc" + id; }
inline std::string subnetOf(int n)      { return "10.200." + std::to_string(n) + ".0/24"; }
inline std::string hostIpOf(int n)      { return "10.200." + std::to_string(n) + ".1"; }
inline std::string containerIpOf(int n) { return "10.200." + std::to_string(n) + ".2"; }

inline void sendText(int fd, const std::string& text) {
    ssize_t written = write(fd, text.data(), text.size());
    (void)written;
}

// Run a program without a shell. True if it exited with 0.
inline bool runCommand(const std::vector<std::string>& args, bool quiet = false) {
    pid_t pid = fork();
    if (pid == -1) return false;
    if (pid == 0) {
        signal(SIGPIPE, SIG_DFL);
        if (quiet) {
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull != -1) {
                dup2(devnull, 1);
                dup2(devnull, 2);
            }
        }
        std::vector<char*> argv;
        for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Pick an unused subnet number and remember it in the container's state folder
inline int allocateSubnet(const std::string& id) {
    bool used[256] = {false};
    for (const std::string& other : listIds()) {
        int n = std::atoi(readText(stateDir(other) + "/net").c_str());
        if (n > 0 && n < 256) used[n] = true;
    }
    for (int n = 1; n < 255; ++n) {
        if (!used[n]) {
            writeText(stateDir(id) + "/net", std::to_string(n));
            return n;
        }
    }
    return 0;
}

// NAT: rewrite the container's address on the way out. FORWARD: let its traffic through.
inline std::vector<std::vector<std::string>> firewallRules(const std::string& id, int n, bool add) {
    const std::string host = vethHost(id);
    const std::string op = add ? "-A" : "-D";
    return {
        {"iptables", "-w", "-t", "nat", op, "POSTROUTING", "-s", subnetOf(n),
         "!", "-o", host, "-j", "MASQUERADE"},
        {"iptables", "-w", op, "FORWARD", "-i", host, "-j", "ACCEPT"},
        {"iptables", "-w", op, "FORWARD", "-o", host, "-m", "conntrack",
         "--ctstate", "RELATED,ESTABLISHED", "-j", "ACCEPT"},
    };
}

inline void teardownNetwork(const std::string& id, int n) {
    if (n == 0) return;
    for (const auto& rule : firewallRules(id, n, false)) runCommand(rule, true);
    runCommand({"ip", "link", "del", vethHost(id)}, true);   // removes both ends
    unlink((stateDir(id) + "/net").c_str());
}

// n == 0: only bring up loopback. n > 0: also build the virtual cable and NAT.
inline bool setupNetwork(const std::string& id, pid_t pid, int n) {
    const std::string target = std::to_string(pid);

    // Run a command inside the container's network namespace
    auto inside = [&](std::vector<std::string> cmd) {
        std::vector<std::string> full = {"nsenter", "--target", target, "--net"};
        full.insert(full.end(), cmd.begin(), cmd.end());
        return runCommand(full);
    };

    if (!inside({"ip", "link", "set", "lo", "up"}))
        std::cerr << "warning: could not bring up loopback\n";
    if (n == 0) return true;

    const std::string host = vethHost(id);
    const std::string peer = vethPeer(id);

    bool ok =
        runCommand({"ip", "link", "add", host, "type", "veth", "peer", "name", peer}) &&
        runCommand({"ip", "link", "set", peer, "netns", target}) &&
        runCommand({"ip", "addr", "add", hostIpOf(n) + "/24", "dev", host}) &&
        runCommand({"ip", "link", "set", host, "up"}) &&
        inside({"ip", "link", "set", peer, "name", "eth0"}) &&
        inside({"ip", "addr", "add", containerIpOf(n) + "/24", "dev", "eth0"}) &&
        inside({"ip", "link", "set", "eth0", "up"}) &&
        inside({"ip", "route", "add", "default", "via", hostIpOf(n)});
    if (!ok) {
        teardownNetwork(id, n);
        return false;
    }

    // Lets ping work for the unprivileged user. Not essential, so a failure is ignored.
    inside({"sysctl", "-q", "-w", "net.ipv4.ping_group_range=0 2147483647"});
    writeText("/proc/sys/net/ipv4/ip_forward", "1");   // the host must forward packets

    for (const auto& rule : firewallRules(id, n, true)) {
        if (!runCommand(rule)) {
            teardownNetwork(id, n);
            return false;
        }
    }
    return true;
}
