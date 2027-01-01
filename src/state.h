#pragma once
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// Each container keeps a small folder of facts in /run/minic/<id>/
inline std::string STATE_DIR = "/run/minic";
inline bool g_rootless = false;   // true when running as a normal user (user namespace, no sudo)
const std::string CGROUP_ROOT = "/sys/fs/cgroup";

inline std::string stateDir(const std::string& id)  { return STATE_DIR + "/" + id; }
inline std::string cgroupDir(const std::string& id) { return CGROUP_ROOT + "/minic-" + id; }

// IDs are exactly 6 hex digits. Checking this stops "../../etc" being used as a path.
inline bool validId(const std::string& id) {
    if (id.size() != 6) return false;
    for (char c : id)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

inline bool containerExists(const std::string& id) {
    struct stat st;
    return validId(id) && stat(stateDir(id).c_str(), &st) == 0;
}

inline void writeText(const std::string& path, const std::string& text) {
    std::ofstream file(path);
    file << text << '\n';
}

inline std::string readText(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    return line;
}

// Make a fresh ID and its state folder. Returns "" on failure.
inline std::string newId() {
    mkdir(STATE_DIR.c_str(), 0755);
    std::random_device rd;
    for (int tries = 0; tries < 100; ++tries) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%06x", rd() & 0xFFFFFFu);
        if (mkdir(stateDir(buf).c_str(), 0755) == 0) return buf;
        if (errno != EEXIST) break;
    }
    std::cerr << "could not create container state: " << std::strerror(errno) << "\n";
    return "";
}

inline void deleteState(const std::string& id) {
    std::error_code ec;
    std::filesystem::remove_all(stateDir(id), ec);
}

inline bool isAlive(long pid) {
    return pid > 0 && (kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM);
}

// "running", "dead" (vanished without a result), or what happened, e.g. "exited 0"
inline std::string statusOf(const std::string& id) {
    std::string result = readText(stateDir(id) + "/exit");
    if (!result.empty()) return result;
    long supervisor = std::atol(readText(stateDir(id) + "/supervisor").c_str());
    return isAlive(supervisor) ? "running" : "dead";
}

// Old containers first
inline std::vector<std::string> listIds() {
    std::vector<std::string> ids;
    DIR* dir = opendir(STATE_DIR.c_str());
    if (!dir) return ids;
    while (dirent* entry = readdir(dir))
        if (validId(entry->d_name)) ids.push_back(entry->d_name);
    closedir(dir);
    std::sort(ids.begin(), ids.end(), [](const std::string& a, const std::string& b) {
        return std::atol(readText(stateDir(a) + "/started").c_str()) <
               std::atol(readText(stateDir(b) + "/started").c_str());
    });
    return ids;
}

inline bool checkId(const std::string& id) {
    if (!validId(id)) { std::cerr << "invalid container id\n"; return false; }
    if (!containerExists(id)) { std::cerr << "no such container: " << id << "\n"; return false; }
    return true;
}

inline int showContainers(bool all) {
    std::printf("%-8s %-8s %-12s %-9s %-8s %-19s %s\n",
                "ID", "PID", "STATUS", "MEM(MiB)", "CPU(s)", "STARTED", "COMMAND");
    for (const std::string& id : listIds()) {
        std::string status = statusOf(id);
        if (!all && status != "running") continue;

        char buf[32];
        std::string mem = "-", cpu = "-";
        std::string memText = readText(cgroupDir(id) + "/memory.current");
        if (!memText.empty()) {
            std::snprintf(buf, sizeof buf, "%.1f", std::atof(memText.c_str()) / 1048576.0);
            mem = buf;
        }
        std::string cpuText = readText(cgroupDir(id) + "/cpu.stat");  // first line: usage_usec N
        if (cpuText.rfind("usage_usec ", 0) == 0) {
            std::snprintf(buf, sizeof buf, "%.2f", std::atof(cpuText.c_str() + 11) / 1000000.0);
            cpu = buf;
        }
        std::time_t started = std::atol(readText(stateDir(id) + "/started").c_str());
        char when[32] = "-";
        std::strftime(when, sizeof when, "%F %T", std::localtime(&started));

        std::printf("%-8s %-8s %-12s %-9s %-8s %-19s %s\n", id.c_str(),
                    readText(stateDir(id) + "/child").c_str(), status.c_str(),
                    mem.c_str(), cpu.c_str(), when,
                    readText(stateDir(id) + "/command").c_str());
    }
    return 0;
}

// Kills every process in the container's cgroup at once
inline int stopContainer(const std::string& id) {
    if (!checkId(id)) return 1;
    if (statusOf(id) != "running") {
        std::cerr << "container " << id << " is not running\n";
        return 1;
    }
    if (g_rootless) {
        // Killing a PID namespace's first process ends everything inside it
        long child = std::atol(readText(stateDir(id) + "/child").c_str());
        if (child <= 0 || kill(static_cast<pid_t>(child), SIGKILL) == -1) {
            std::cerr << "could not stop " << id << ": " << std::strerror(errno) << "\n";
            return 1;
        }
    } else {
        std::ofstream killFile(cgroupDir(id) + "/cgroup.kill");
        killFile << "1" << std::flush;
        if (!killFile) {
            std::cerr << "could not stop " << id << " (are you using sudo?)\n";
            return 1;
        }
    }
    for (int i = 0; i < 50 && statusOf(id) == "running"; ++i) usleep(100000);
    std::cout << "Stopped " << id << "\n";
    return 0;
}

inline int removeContainer(const std::string& id) {
    if (!checkId(id)) return 1;
    if (statusOf(id) == "running") {
        std::cerr << "container " << id << " is still running; stop it first\n";
        return 1;
    }
    deleteState(id);
    return 0;
}

inline int showLogs(const std::string& id) {
    if (!checkId(id)) return 1;
    std::ifstream file(stateDir(id) + "/output.log");
    if (!file) {
        std::cerr << "no log for " << id << " (only background containers keep one)\n";
        return 1;
    }
    if (file.peek() != EOF) std::cout << file.rdbuf();
    return 0;
}
