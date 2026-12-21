#pragma once
#include <cerrno>
#include <cstdio>
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

// Give up all of root's special powers before running the user's program
inline void dropPrivileges() {
    bool ok = true;
    for (int cap = 0; cap <= CAP_LAST_CAP; ++cap)
        if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) == -1 && errno != EINVAL) ok = false;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == -1) ok = false;

    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct none[2]{};   // all zero = no powers
    if (syscall(SYS_capset, &header, none) == -1) ok = false;

    if (!ok) {
        std::perror("dropping privileges");
        _exit(1);
    }
}
