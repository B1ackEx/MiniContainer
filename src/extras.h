#pragma once
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>
#include "state.h"

// --env NAME=value and --volume host:container[:rw]

struct Volume {
    std::string source;       // folder on the host
    std::string target;       // where it appears inside the container
    bool writable = false;
};

inline bool validEnv(const std::string& pair) {
    size_t eq = pair.find('=');
    if (eq == std::string::npos || eq == 0) return false;
    if (std::isdigit(static_cast<unsigned char>(pair[0]))) return false;
    for (size_t i = 0; i < eq; ++i)
        if (!std::isalnum(static_cast<unsigned char>(pair[i])) && pair[i] != '_') return false;
    return pair.find('\n') == std::string::npos;
}

inline bool parseVolume(const std::string& text, Volume& out, std::string& problem) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t colon = text.find(':', start);
        parts.push_back(text.substr(start, colon - start));
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    if (parts.size() < 2 || parts.size() > 3 ||
        (parts.size() == 3 && parts[2] != "ro" && parts[2] != "rw")) {
        problem = "a volume looks like /host/folder:/inside/folder or /host/folder:/inside/folder:rw";
        return false;
    }
    char real[PATH_MAX];
    struct stat info;
    if (!realpath(parts[0].c_str(), real) || stat(real, &info) == -1 || !S_ISDIR(info.st_mode)) {
        problem = "volume folder not found: " + parts[0];
        return false;
    }
    if (std::string(real) == "/") {
        problem = "sharing the whole host filesystem is not allowed";
        return false;
    }
    const std::string target = parts[1];
    const std::string padded = target + "/";
    if (target.size() < 2 || target[0] != '/' || padded.find("/../") != std::string::npos ||
        padded.find("/./") != std::string::npos || padded.find("//") != std::string::npos ||
        padded.rfind("/proc/", 0) == 0) {
        problem = "bad folder inside the container: " + target;
        return false;
    }
    out = {real, target, parts.size() == 3 && parts[2] == "rw"};
    return true;
}

// Creates the folder inside the container's root, one step at a time. A symlink is refused,
// because an image could use one to make the mount land somewhere on the host.
inline bool makeMountPoint(const std::string& root, const std::string& target) {
    std::string path = root;
    size_t start = 1;
    while (start < target.size()) {
        size_t end = target.find('/', start);
        if (end == std::string::npos) end = target.size();
        path += "/" + target.substr(start, end - start);
        if (mkdir(path.c_str(), 0755) == -1 && errno != EEXIST) return false;
        struct stat info;
        if (lstat(path.c_str(), &info) == -1) return false;
        if (!S_ISDIR(info.st_mode)) { errno = ENOTDIR; return false; }
        start = end + 1;
    }
    return true;
}

// Called in the container's mount namespace, before pivot_root
inline bool mountVolumes(const std::string& root, const std::vector<Volume>& volumes) {
    for (const Volume& v : volumes) {
        const std::string where = root + v.target;
        bool ok = makeMountPoint(root, v.target) &&
                  mount(v.source.c_str(), where.c_str(), nullptr, MS_BIND, nullptr) == 0;
        if (ok) {
            // A bind mount only becomes read-only with a second "remount" call. The flags the
            // folder already had must be kept, or the kernel refuses it in rootless mode.
            struct statvfs fs;
            unsigned long flags = MS_BIND | MS_REMOUNT | MS_NOSUID | MS_NODEV;
            ok = statvfs(where.c_str(), &fs) == 0;
            if (ok) {
                if (!v.writable || (fs.f_flag & ST_RDONLY)) flags |= MS_RDONLY;
                if (fs.f_flag & ST_NOEXEC) flags |= MS_NOEXEC;
                if (fs.f_flag & ST_NOATIME) flags |= MS_NOATIME;
                if (fs.f_flag & ST_NODIRATIME) flags |= MS_NODIRATIME;
                if (fs.f_flag & ST_RELATIME) flags |= MS_RELATIME;
                ok = mount(nullptr, where.c_str(), nullptr, flags, nullptr) == 0;
            }
        }
        if (!ok) {
            std::cerr << "could not mount volume " << v.target << ": " << std::strerror(errno) << "\n";
            return false;
        }
    }
    return true;
}

// Saved so that "exec" gets the same variables. Only the owner may read them.
inline void saveEnv(const std::string& id, const std::vector<std::string>& env) {
    if (env.empty()) return;
    int fd = open((stateDir(id) + "/env").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd == -1) return;
    for (const std::string& pair : env) {
        const std::string line = pair + "\n";
        if (write(fd, line.data(), line.size()) == -1) break;
    }
    close(fd);
}

inline std::vector<std::string> loadEnv(const std::string& id) {
    std::vector<std::string> env;
    std::ifstream file(stateDir(id) + "/env");
    std::string line;
    while (std::getline(file, line))
        if (validEnv(line)) env.push_back(line);
    return env;
}

// The container starts with a small clean environment, not a copy of the host's
inline void setContainerEnv(const std::string& term, const std::vector<std::string>& extra) {
    clearenv();
    setenv("PATH", "/bin", 1);
    setenv("HOME", "/tmp", 1);
    setenv("TERM", term.c_str(), 1);
    for (const std::string& pair : extra) {
        size_t eq = pair.find('=');
        setenv(pair.substr(0, eq).c_str(), pair.substr(eq + 1).c_str(), 1);
    }
}

inline std::string hostTerm() {
    const char* term = std::getenv("TERM");
    return term ? term : "xterm";
}
