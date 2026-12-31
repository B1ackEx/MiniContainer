#pragma once
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include "state.h"

// Filesystem layers (overlayfs):
//   lower  = rootfs, shared by all containers and never changed
//   upper  = this container's own changes (copy-on-write)
//   merged = lower and upper stacked together: what the container sees as "/"
inline std::string upperDir(const std::string& id)  { return stateDir(id) + "/upper"; }
inline std::string workDir(const std::string& id)   { return stateDir(id) + "/work"; }
inline std::string mergedDir(const std::string& id) { return stateDir(id) + "/merged"; }

// Absolute path of the base image, or "" if it cannot be used
inline std::string baseImage(const std::string& image = "base") {
    const std::string source = (image == "base") ? "rootfs" : "images/" + image;
    char buf[PATH_MAX];
    if (!realpath(source.c_str(), buf)) {
        std::cerr << "image not found: " << image << " (run from the project folder; see 'minic image ls')\n";
        return "";
    }
    std::string path = buf;
    // these characters have a special meaning in overlayfs mount options
    if (path.find_first_of(",:\\") != std::string::npos) {
        std::cerr << "the project path may not contain , : or a backslash\n";
        return "";
    }
    return path;
}

inline bool makeLayers(const std::string& id) {
    for (const std::string& dir : {upperDir(id), workDir(id), mergedDir(id)}) {
        if (mkdir(dir.c_str(), 0755) == -1) {
            std::cerr << "could not create " << dir << ": " << std::strerror(errno) << "\n";
            return false;
        }
    }
    return true;
}

inline std::string overlayOptions(const std::string& id, const std::string& base) {
    return "lowerdir=" + base + ",upperdir=" + upperDir(id) + ",workdir=" + workDir(id);
}

inline void removeLayers(const std::string& id) {
    std::error_code ec;
    for (const std::string& dir : {upperDir(id), workDir(id), mergedDir(id)})
        std::filesystem::remove_all(dir, ec);
}
