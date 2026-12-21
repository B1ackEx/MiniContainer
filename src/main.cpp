#include <cerrno>
#include <cstring>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
#include <sched.h>

int main(int argc, char* argv[]) {
    if (argc < 2) {                      // no command given
        std::cerr << "Usage: ./minic <command>\n";
        return 1;
    }

    pid_t pid = fork();
       if (unshare(CLONE_NEWPID) == -1) {   // applies to the next child
        std::cerr << "PID unshare failed: " << std::strerror(errno) << "\n";
        return 1;
    } 
    if (pid == -1) {
        std::cerr << "fork failed\n";
        return 1;
    }

    if (pid == 0) {                      // child
                if (unshare(CLONE_NEWUTS) == -1) {
            std::cerr << "unshare failed: " << std::strerror(errno) << "\n";
            _exit(1);    // stop, or we might rename the real system
        }
        if (sethostname("minicontainer", 13) == -1) {
            std::cerr << "sethostname failed: " << std::strerror(errno) << "\n";
            _exit(1);
        }
        execvp(argv[1], &argv[1]);       // run what the user typed
        std::cerr << "exec failed: " << std::strerror(errno) << "\n";
        _exit(127);                      // runs only if exec failed
    }

    int status = 0;                      // parent
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) {             // did it end normally?
        std::cout << "Exit code: " << WEXITSTATUS(status) << "\n";
    }
    return 0;
}
