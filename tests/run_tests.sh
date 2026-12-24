#!/bin/bash
# Runs the MiniContainer checks. Usage: sudo bash tests/run_tests.sh
cd "$(dirname "$0")/.." || exit 1

if [ "$EUID" -ne 0 ]; then echo "Run with sudo"; exit 1; fi
if [ ! -x ./minic ]; then echo "Build ./minic first"; exit 1; fi

passed=0
failed=0

report() {   # $1 = test name, $2 = 0 means it passed
    if [ "$2" -eq 0 ]; then
        echo "PASS  $1"; passed=$((passed + 1))
    else
        echo "FAIL  $1"; failed=$((failed + 1))
    fi
}

contains() { grep -q -- "$2" <<< "$1"; }

out=$(./minic hostname 2>&1)
contains "$out" "minicontainer"
report "own hostname" $?

out=$(./minic sh -c 'echo PID $$' 2>&1)
contains "$out" "PID 1$"
report "own PID namespace (PID 1)" $?

out=$(./minic ps aux 2>&1)
[ "$(grep -c . <<< "$out")" -le 4 ]
report "own process list" $?

out=$(./minic ls / 2>&1)
contains "$out" "proc" && ! contains "$out" "home"
report "own filesystem (host files hidden)" $?

out=$(./minic sh -c 'x=a; while true; do x=$x$x; done' 2>&1)
contains "$out" "Killed by signal 9"
report "memory limit kills a greedy program" $?

out=$(./minic sh -c 'i=0; while [ $i -lt 30 ]; do /bin/busybox sleep 3 & i=$((i+1)); done; wait' 2>&1)
contains "$out" "can't fork"
report "process limit blocks extra processes" $?

./minic sh -c 'while :; do :; done' > /dev/null 2>&1 &
runner=$!
sleep 3
throttled=$(awk '/nr_throttled/ {print $2}' /sys/fs/cgroup/minic/cpu.stat 2>/dev/null)
echo 1 > /sys/fs/cgroup/minic/cgroup.kill
wait $runner
[ "${throttled:-0}" -gt 0 ]
report "CPU limit throttles a busy loop" $?

out=$(./minic hostname hacked 2>&1)
contains "$out" "Operation not permitted"
report "root powers removed" $?

out=$(./minic cat /proc/self/status 2>&1)
contains "$out" "CapEff:.0000000000000000"
report "capabilities empty" $?

contains "$out" "Seccomp:.2"
report "seccomp filter active" $?

out=$(./minic abcxyz 2>&1)
contains "$out" "Exit code: 127"
report "missing command gives exit code 127" $?

[ -s minic.log ]
report "run log written" $?

echo
echo "$passed passed, $failed failed"
[ "$failed" -eq 0 ]
