#pragma once
#include <ctime>
#include <fstream>
#include <sys/wait.h>

// Add one line to minic.log for each run
inline void logRun(int argc, char* argv[], int status) {
    std::ofstream log("minic.log", std::ios::app);
    std::time_t now = std::time(nullptr);
    char when[32];
    std::strftime(when, sizeof when, "%F %T", std::localtime(&now));

    log << when << " | command:";
    for (int i = 1; i < argc; ++i) log << ' ' << argv[i];
    if (WIFEXITED(status)) log << " | exit code " << WEXITSTATUS(status);
    if (WIFSIGNALED(status)) log << " | killed by signal " << WTERMSIG(status);
    log << '\n';
}
