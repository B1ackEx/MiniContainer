#include <iostream>
#include <sys/wait.h>   // waitpid
#include <unistd.h>     // fork, getpid

int main() {
    pid_t pid = fork();

    if (pid == -1) {
        std::cerr << "fork failed\n";
        return 1;
    }

    if (pid == 0) {
        std::cout << "Child: running ls" << std::endl;
        execlp("ls", "ls", "-l", nullptr);
        std::cerr << "exec failed\n";
        return 1;
    } else {
        waitpid(pid, nullptr, 0);   // wait for the child to finish
        std::cout << "Parent: my child was " << pid << "\n";
    }
    return 0;
}
