// Tiny helper for the tests: makes one raw system call and reports whether it was allowed.
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    long result;
    if (!strcmp(argv[1], "memfd")) result = syscall(SYS_memfd_create, "probe", 0);
    else return 2;
    if (result == -1) printf("%s: denied (%s)\n", argv[1], strerror(errno));
    else printf("%s: ALLOWED\n", argv[1]);
    return 0;
}
