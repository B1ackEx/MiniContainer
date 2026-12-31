#pragma once
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <string>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include "syscall_table.h"

// When g_useAllowList is true, only the system calls in g_allowList are permitted
inline std::vector<int> g_allowList;
inline bool g_useAllowList = false;

inline void installFilter(std::vector<sock_filter>& rules) {
    sock_fprog program{static_cast<unsigned short>(rules.size()), rules.data()};
    if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == -1) {
        std::perror("seccomp");
        _exit(1);
    }
}

// Default mode: refuse a few dangerous system calls, allow everything else
inline void applyBlockList() {
    const sock_filter deny = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM);
    std::vector<sock_filter> rules = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),  // other ABI
        deny
    };
    for (unsigned int call : {SYS_mount, SYS_umount2, SYS_reboot, SYS_ptrace,
                              SYS_unshare, SYS_setns, SYS_init_module, SYS_kexec_load}) {
        rules.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 1));
        rules.push_back(deny);
    }
    rules.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    installFilter(rules);
}

// Strict mode: allow only the listed system calls, refuse everything else
inline void applyAllowList(const std::vector<int>& allowed) {
    const sock_filter deny  = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM);
    const sock_filter allow = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    std::vector<sock_filter> rules = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
    };
    // A conditional jump can skip at most 255 instructions, so the list is split into
    // chunks of 100. In each chunk a match jumps to that chunk's ALLOW; no match skips it.
    const size_t CHUNK = 100;
    for (size_t start = 0; start < allowed.size(); start += CHUNK) {
        size_t count = std::min(CHUNK, allowed.size() - start);
        for (size_t i = 0; i < count; ++i) {
            rules.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
                                     static_cast<unsigned int>(allowed[start + i]),
                                     static_cast<unsigned char>(count - i), 0));
        }
        rules.push_back(BPF_STMT(BPF_JMP | BPF_JA, 1));
        rules.push_back(allow);
    }
    rules.push_back(deny);   // the call was not on the list
    installFilter(rules);
}

inline void applySyscallFilter() {
    if (g_useAllowList) applyAllowList(g_allowList);
    else applyBlockList();
}

// Reads a profile: one system call name per line, # starts a comment
inline bool loadAllowList(const std::string& path, std::vector<int>& out, std::string& problem) {
    std::ifstream file(path);
    if (!file) {
        problem = "cannot read seccomp profile " + path;
        return false;
    }
    std::unordered_map<std::string, int> numbers;
    for (const SyscallEntry& entry : SYSCALL_TABLE) numbers[entry.name] = entry.number;

    out.clear();
    std::string line;
    while (std::getline(file, line)) {
        line = line.substr(0, line.find('#'));
        std::string name;
        for (char c : line)
            if (!std::isspace(static_cast<unsigned char>(c))) name += c;
        if (name.empty()) continue;
        auto found = numbers.find(name);
        if (found == numbers.end()) {
            std::cerr << "warning: unknown system call '" << name << "' in profile (ignored)\n";
            continue;
        }
        out.push_back(found->second);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (!std::binary_search(out.begin(), out.end(), numbers["execve"]) ||
        !std::binary_search(out.begin(), out.end(), numbers["exit_group"])) {
        problem = "a seccomp profile must allow execve and exit_group";
        return false;
    }
    return true;
}

// "" means the built-in block-list, "!" means a problem that was already reported.
// Otherwise the result is the absolute path of the profile file.
inline std::string resolveProfile(const std::string& mode) {
    if (mode == "default" || mode == "blocklist") return "";
    std::string path = (mode == "strict") ? "profiles/strict.txt" : mode;
    char buffer[PATH_MAX];
    if (!realpath(path.c_str(), buffer)) {
        std::cerr << "seccomp profile not found: " << path << "\n";
        return "!";
    }
    return buffer;
}
