#!/bin/bash
# Escape lab: tries to break out of a MiniContainer container and shows what stops each attempt.
# Usage: sudo bash tests/escape_lab.sh
cd "$(dirname "$0")/.." || exit 1
if [ "$EUID" -ne 0 ]; then echo "Run with sudo"; exit 1; fi
if [ ! -x ./minic ]; then echo "Build ./minic first"; exit 1; fi

# A tiny helper that makes raw system calls, so we can test things busybox cannot
cat > /tmp/escape_probe.cpp << 'CPP'
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    long r;
    if (!strcmp(argv[1], "ptrace"))      r = ptrace(PTRACE_TRACEME, 0, nullptr, nullptr);
    else if (!strcmp(argv[1], "mknod"))  r = mknod("/tmp/fake_disk", S_IFBLK | 0600, makedev(8, 0));
    else if (!strcmp(argv[1], "chroot")) r = chroot("/tmp");
    else if (!strcmp(argv[1], "setuid")) r = setuid(0);
    else return 2;
    if (r == -1) printf("%s: denied (%s)\n", argv[1], strerror(errno));
    else printf("%s: ALLOWED\n", argv[1]);
    return 0;
}
CPP
g++ -std=c++17 -static -O1 /tmp/escape_probe.cpp -o /tmp/escape_probe || exit 1
cp /tmp/escape_probe rootfs/bin/escape_probe
sleep 300 &
victim=$!
cleanup() { rm -f rootfs/bin/escape_probe /tmp/escape_probe /tmp/escape_probe.cpp; kill $victim 2>/dev/null; }
trap cleanup EXIT

blocked=0
total=0
attempt() {   # $1 = what we try, $2 = text that shows it was stopped, $3 = what stops it, rest = command
    local what="$1" pattern="$2" why="$3"
    shift 3
    local out
    out=$("$@" 2>&1)
    total=$((total + 1))
    if grep -Eqi -- "$pattern" <<< "$out"; then
        printf '  BLOCKED  %-40s %s\n' "$what" "$why"
        blocked=$((blocked + 1))
    else
        printf '  ESCAPED  %-40s %s\n' "$what" "$why"
        printf '           output was: %s\n' "$(head -c 200 <<< "$out" | tr '\n' ' ')"
    fi
}

echo "MiniContainer escape lab"
echo "Each line is an attack run from inside a container."
echo
echo "Filesystem"
attempt "Read the host's /etc/shadow" "No such file" "pivot_root hides host files" \
    ./minic run cat /etc/shadow
attempt "Walk up out of / with cd .." "No such file" "pivot_root: no way above the new root" \
    ./minic run sh -c 'cd /../../../; ls /home'
attempt "Write into the base image" "Permission denied" "files owned by root, program runs as uid 1000" \
    ./minic run sh -c 'echo x > /bin/evil'
attempt "Reach the cgroup controls" "No such file" "sysfs is not mounted inside" \
    ./minic run cat /sys/fs/cgroup/memory.max

echo
echo "Processes and kernel"
attempt "See the host's processes" '^[2-4]$' "PID namespace" \
    bash -c "./minic run ps aux | grep -c ."
attempt "Kill a host process" "No such process" "PID namespace" \
    ./minic run sh -c "kill -9 $victim"
attempt "Change kernel settings via /proc" "permission denied|read-only" "not root, no capabilities" \
    ./minic run sh -c 'echo 1 > /proc/sys/net/ipv4/ip_forward'
attempt "Trace another process (ptrace)" "denied" "seccomp blocks ptrace" \
    ./minic run escape_probe ptrace

echo
echo "Privileges"
attempt "Become root again" "denied" "no CAP_SETUID, no_new_privs" \
    ./minic run escape_probe setuid
attempt "Mount a filesystem" "permission denied|not permitted" "no capabilities, seccomp blocks mount" \
    ./minic run /bin/busybox mount -t tmpfs none /tmp
attempt "Create a raw disk device" "denied" "no CAP_MKNOD" \
    ./minic run escape_probe mknod
attempt "chroot to somewhere else" "denied" "no CAP_SYS_CHROOT" \
    ./minic run escape_probe chroot
attempt "Rename the machine" "not permitted|permission denied" "UTS namespace plus no capabilities" \
    ./minic run hostname hacked

echo
echo "Resources and network"
attempt "Memory bomb" "signal 9" "cgroup memory limit" \
    ./minic run --memory 30M sh -c 'x=a; while true; do x=$x$x; done'
attempt "Fork bomb" "can't fork" "cgroup process limit" \
    ./minic run --pids 10 sh -c 'i=0; while [ $i -lt 40 ]; do /bin/busybox sleep 3 & i=$((i+1)); done; wait'
attempt "Connect to the host's network" "can't connect|refused|unreachable|timed out" "network namespace" \
    ./minic run /bin/busybox wget -T 2 -qO- http://127.0.0.1:22

echo
if kill -0 $victim 2>/dev/null; then echo "The host process we tried to kill is still alive."; fi
echo "$blocked of $total attempts blocked"
[ "$blocked" -eq "$total" ]
