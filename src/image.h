#pragma once
#include <archive.h>
#include <archive_entry.h>
#include <cctype>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include "network.h"   // runCommand
#include "state.h"

namespace fs = std::filesystem;

// "base" is the rootfs folder. Every other image is a folder under images/
const std::string IMAGE_DIR = "images";

inline bool validImageName(const std::string& name) {
    if (name.empty() || name.size() > 40) return false;
    if (!std::isalnum(static_cast<unsigned char>(name[0]))) return false;
    for (char c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_' && c != '.') return false;
    return true;
}

inline std::string imagePath(const std::string& name) {
    return name == "base" ? "rootfs" : IMAGE_DIR + "/" + name;
}

inline unsigned long long treeSize(const std::string& path) {
    unsigned long long total = 0;
    std::error_code ec;
    fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e;
        if (it->is_symlink(e) || e) continue;
        if (it->is_regular_file(e) && !e) total += it->file_size(e);
    }
    return total;
}

inline bool imageInUse(const std::string& name) {
    for (const std::string& id : listIds())
        if (statusOf(id) == "running" && readText(stateDir(id) + "/image") == name) return true;
    return false;
}

inline int listImages() {
    std::printf("%-24s %s\n", "IMAGE", "SIZE (MiB)");
    std::printf("%-24s %.1f\n", "base (rootfs folder)", treeSize("rootfs") / 1048576.0);
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(IMAGE_DIR, ec)) {
        std::string name = entry.path().filename().string();
        if (name[0] != '.' && entry.is_directory()) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names)
        std::printf("%-24s %.1f\n", name.c_str(), treeSize(imagePath(name)) / 1048576.0);
    return 0;
}

inline int saveImage(const std::string& name, const std::string& file) {
    if (name != "base" && !validImageName(name)) { std::cerr << "invalid image name\n"; return 1; }
    if (!fs::is_directory(imagePath(name))) { std::cerr << "no such image: " << name << "\n"; return 1; }
    if (fs::exists(file)) { std::cerr << file << " already exists\n"; return 1; }
    std::string target = fs::absolute(file).string();
    if (!runCommand({"tar", "--numeric-owner", "-C", imagePath(name), "-cf", target, "."})) {
        std::cerr << "could not write " << file << "\n";
        return 1;
    }
    std::cout << "Saved image " << name << " to " << file << "\n";
    return 0;
}

inline std::string archiveMessage(archive* a, archive* b = nullptr) {
    const char* text = archive_error_string(a);
    if (!text && b) text = archive_error_string(b);
    return text ? text : "unknown error";
}

inline bool unsafePath(const std::string& p) {
    if (p.empty() || p[0] == '/') return true;
    size_t start = 0;
    while (start <= p.size()) {
        size_t end = p.find('/', start);
        if (end == std::string::npos) end = p.size();
        if (p.compare(start, end - start, "..") == 0) return true;
        start = end + 1;
    }
    return false;
}

// Unpacks a tar file into dest. Untrusted input: refuses anything that could reach outside dest.
// We move into dest and extract with relative names, which is what libarchive's checks expect.
inline bool extractArchive(const std::string& file, const std::string& dest, std::string& problem) {
    const unsigned long long MAX_BYTES = 2ULL << 30;   // 2 GiB
    const unsigned long long MAX_ENTRIES = 200000;

    int cwd = open(".", O_RDONLY | O_DIRECTORY);
    if (cwd == -1 || chdir(dest.c_str()) == -1) {
        problem = "cannot enter " + dest;
        if (cwd != -1) close(cwd);
        return false;
    }

    archive* in = archive_read_new();
    archive_read_support_format_tar(in);
    archive_read_support_filter_all(in);
    archive* out = archive_write_disk_new();
    archive_write_disk_set_options(out,
        ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_SECURE_SYMLINKS |
        ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS);

    bool ok = true;
    if (archive_read_open_filename(in, file.c_str(), 10240) != ARCHIVE_OK) {
        problem = "cannot read " + file + ": " + archiveMessage(in);
        ok = false;
    }
    unsigned long long total = 0, count = 0;
    while (ok) {
        archive_entry* entry = nullptr;
        int r = archive_read_next_header(in, &entry);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) { problem = "bad archive: " + archiveMessage(in); ok = false; break; }

        std::string name = archive_entry_pathname(entry) ? archive_entry_pathname(entry) : "";
        if (unsafePath(name)) { problem = "unsafe path in archive: " + name; ok = false; break; }
        if (archive_entry_hardlink(entry)) { problem = "hard links are not supported: " + name; ok = false; break; }
        unsigned type = archive_entry_filetype(entry);
        if (type != AE_IFREG && type != AE_IFDIR && type != AE_IFLNK) {
            problem = "only files, folders and symlinks are allowed: " + name;
            ok = false;
            break;
        }
        total += archive_entry_size(entry);
        if (++count > MAX_ENTRIES || total > MAX_BYTES) { problem = "archive is too large"; ok = false; break; }

        archive_entry_set_perm(entry, archive_entry_perm(entry) & 01777);   // no setuid / setgid
        r = archive_read_extract2(in, entry, out);
        // A refusal to write through a symlink means the archive is hostile: stop completely.
        // Other warnings (for example a timestamp that could not be set) are only reported.
        if (r == ARCHIVE_WARN && archiveMessage(out, in).find("symlink") == std::string::npos) {
            std::cerr << "warning: " << name << ": " << archiveMessage(out, in) << "\n";
        } else if (r != ARCHIVE_OK) {
            problem = "could not extract " + name + ": " + archiveMessage(out, in);
            ok = false;
        }
    }
    archive_write_close(out);
    archive_write_free(out);
    archive_read_close(in);
    archive_read_free(in);
    if (fchdir(cwd) == -1) ok = false;
    close(cwd);

    if (ok) {   // make sure nothing was silently skipped
        unsigned long long found = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(dest, ec), stop; !ec && it != stop; it.increment(ec)) ++found;
        if (found + 1 < count) {
            problem = "only " + std::to_string(found) + " of " + std::to_string(count) + " entries were extracted";
            ok = false;
        }
    }
    return ok;
}

inline int loadImage(const std::string& file, const std::string& name) {
    if (!validImageName(name) || name == "base") { std::cerr << "invalid image name\n"; return 1; }
    if (!fs::exists(file)) { std::cerr << "no such file: " << file << "\n"; return 1; }
    if (fs::exists(imagePath(name))) { std::cerr << "image " << name << " already exists\n"; return 1; }
    mkdir(IMAGE_DIR.c_str(), 0755);
    std::error_code ec;
    fs::path root = fs::canonical(IMAGE_DIR, ec);
    if (ec) { std::cerr << "cannot use the images folder\n"; return 1; }
    std::string staging = (root / (".partial-" + name)).string();
    fs::remove_all(staging, ec);
    if (mkdir(staging.c_str(), 0755) == -1) { std::cerr << "cannot create " << staging << "\n"; return 1; }

    std::string problem;
    if (!extractArchive(fs::absolute(file).string(), staging, problem)) {
        fs::remove_all(staging, ec);
        std::cerr << problem << "\n";
        return 1;
    }
    mkdir((staging + "/proc").c_str(), 0755);   // the mount point for /proc
    if (!fs::is_directory(staging + "/bin")) std::cerr << "warning: this image has no /bin folder\n";
    if (rename(staging.c_str(), (root / name).c_str()) == -1) {
        fs::remove_all(staging, ec);
        std::cerr << "could not finish loading: " << std::strerror(errno) << "\n";
        return 1;
    }
    std::cout << "Loaded image " << name << "\n";
    return 0;
}

inline int removeImage(const std::string& name) {
    if (!validImageName(name) || name == "base") { std::cerr << "invalid image name\n"; return 1; }
    if (!fs::is_directory(imagePath(name))) { std::cerr << "no such image: " << name << "\n"; return 1; }
    if (imageInUse(name)) { std::cerr << "image " << name << " is in use by a running container\n"; return 1; }
    std::error_code ec;
    fs::remove_all(imagePath(name), ec);
    std::cout << "Removed image " << name << "\n";
    return 0;
}

// Save a RUNNING container's current root filesystem (overlay changes included) as an image
inline int commitContainer(const std::string& id, const std::string& name) {
    if (!checkId(id)) return 1;
    if (!validImageName(name) || name == "base") { std::cerr << "invalid image name\n"; return 1; }
    if (statusOf(id) != "running") {
        std::cerr << "container " << id << " is not running (its changes are discarded when it ends)\n";
        return 1;
    }
    long pid = std::atol(readText(stateDir(id) + "/child").c_str());
    if (pid <= 0 || !isAlive(pid)) { std::cerr << "container " << id << " has no running process\n"; return 1; }
    if (fs::exists(imagePath(name))) { std::cerr << "image " << name << " already exists\n"; return 1; }

    mkdir(IMAGE_DIR.c_str(), 0755);
    std::string staging = IMAGE_DIR + "/.partial-" + name;
    std::error_code ec;
    fs::remove_all(staging, ec);
    if (mkdir(staging.c_str(), 0755) == -1) { std::cerr << "cannot create " << staging << "\n"; return 1; }

    // The container's root as the container sees it. --one-file-system skips its /proc contents.
    std::string source = "/proc/" + std::to_string(pid) + "/root/.";
    if (!runCommand({"cp", "-a", "--one-file-system", source, staging + "/"})) {
        fs::remove_all(staging, ec);
        std::cerr << "copying the container's files failed (are you using sudo?)\n";
        return 1;
    }
    mkdir((staging + "/proc").c_str(), 0755);   // the mount point for /proc
    if (rename(staging.c_str(), imagePath(name).c_str()) == -1) {
        fs::remove_all(staging, ec);
        std::cerr << "could not finish: " << std::strerror(errno) << "\n";
        return 1;
    }
    std::cout << "Committed " << id << " as image " << name << "\n";
    return 0;
}

inline int imageCommand(int argc, char* argv[]) {
    std::string sub = argc > 2 ? argv[2] : "";
    if (sub == "ls" && argc == 3) return listImages();
    if (sub == "save" && argc == 5) return saveImage(argv[3], argv[4]);
    if (sub == "load" && argc == 5) return loadImage(argv[3], argv[4]);
    if (sub == "rm" && argc == 4) return removeImage(argv[3]);
    std::cerr << "Usage: ./minic image ls | save <image> <file.tar> | load <file.tar> <image> | rm <image>\n";
    return 1;
}
