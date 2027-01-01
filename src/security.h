#pragma once
#include <cerrno>
#include <cstdio>
#include <grp.h>
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

// The user and group the container's program runs as
const unsigned int CONTAINER_UID = 1000;
const unsigned int CONTAINER_GID = 1000;

// Give up root: capabilities first, then the root user itself
inline void dropPrivileges() {
    bool ok = true;

    // 1. Remove every capability from the bounding set (needs root, so it comes first)
    for (int cap = 0; cap <= CAP_LAST_CAP; ++cap)
        if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) == -1 && errno != EINVAL) ok = false;

    // 2. Stop being root. Order matters: groups, then group ID, then user ID.
    if (setgroups(0, nullptr) == -1) ok = false;
    if (setgid(CONTAINER_GID) == -1) ok = false;
    if (setuid(CONTAINER_UID) == -1) ok = false;

    // 3. No way to gain privileges later, and clear anything left over
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == -1) ok = false;
    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct none[2]{};   // all zero = no powers
    if (syscall(SYS_capset, &header, none) == -1) ok = false;

    // 4. Check that going back to root really is impossible
    if (setuid(0) != -1) ok = false;

    if (!ok) {
        std::perror("dropping privileges");
        _exit(1);
    }
}

// Rootless mode: we are "root" only inside our own user namespace and cannot switch to another
// user, so we remove every capability instead and forbid gaining new ones.
inline void dropCapabilities() {
    bool ok = true;
    for (int cap = 0; cap <= CAP_LAST_CAP; ++cap)
        if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) == -1 && errno != EINVAL) ok = false;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == -1) ok = false;
    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct none[2]{};   // all zero = no powers
    if (syscall(SYS_capset, &header, none) == -1) ok = false;
    if (!ok) {
        std::perror("dropping capabilities");
        _exit(1);
    }
}
