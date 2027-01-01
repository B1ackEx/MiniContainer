#!/bin/bash
# Tests for rootless mode. Run WITHOUT sudo:  bash tests/rootless_tests.sh
cd "$(dirname "$0")/.." || exit 1
if [ "$EUID" -eq 0 ]; then echo "Run this as a normal user, not root"; exit 1; fi
if [ ! -x ./minic ]; then echo "Build ./minic first (make)"; exit 1; fi

passed=0; failed=0; skipped=0
report() { if [ "$2" -eq 0 ]; then echo "PASS  $1"; passed=$((passed + 1)); else echo "FAIL  $1"; failed=$((failed + 1)); fi; }
skip() { echo "SKIP  $1 ($2)"; skipped=$((skipped + 1)); }
contains() { grep -q -- "$2" <<< "$1"; }

state_dir="${XDG_RUNTIME_DIR:-/tmp/minic-$UID}/minic"
stop_all() { for id in $(./minic ps 2> /dev/null | awk 'NR>1 {print $1}'); do ./minic stop "$id" > /dev/null 2>&1; done; }
trap stop_all EXIT
stop_all

out=$(./minic run hostname 2>&1)
contains "$out" "minicontainer"
report "own hostname" $?

out=$(./minic run sh -c 'echo PID $$' 2>&1)
contains "$out" "PID 1$"
report "own PID namespace (PID 1)" $?

out=$(./minic run sh -c 'X=inside; echo ${X}' 2>&1)
contains "$out" "^inside$"
report "dollar signs reach the container unchanged" $?

out=$(./minic run ps aux 2>/dev/null | grep -c .)
[ "$out" -le 4 ]
report "own process list" $?

out=$(./minic run cat /etc/shadow 2>&1)
contains "$out" "No such file"
report "host files are hidden" $?

out=$(./minic run ls / 2>&1)
contains "$out" "proc" && ! contains "$out" "home"
report "own filesystem" $?

out=$(./minic run sh -c 'echo x > /bin/evil' 2>&1)
contains "$out" "Permission denied"
report "cannot modify the base image" $?

./minic run sh -c 'echo changed > /tmp/rootless-test' > /dev/null 2>&1
[ ! -e rootfs/tmp/rootless-test ]
report "writes go to the container's own layer" $?

out=$(./minic run cat /proc/self/status 2>&1)
contains "$out" "CapEff:.0000000000000000"
report "no capabilities" $?

contains "$out" "Seccomp:.2"
report "seccomp filter active" $?

out=$(./minic run /bin/busybox mount -t tmpfs none /tmp 2>&1)
contains "$out" "permission denied\|not permitted\|Operation not"
report "cannot mount filesystems" $?

out=$(./minic run cat /proc/net/dev 2>&1)
contains "$out" "lo:" && ! contains "$out" "eth0"
report "loopback-only network" $?

out=$(./minic run --net hostname 2>&1)
contains "$out" "needs root"
report "--net is refused without root" $?

out=$(./minic exec aaaaaa hostname 2>&1)
contains "$out" "needs root"
report "exec is refused without root" $?

[ "$(stat -c %a "$state_dir")" = "700" ]
report "state folder is private (mode 700)" $?

rid=$(./minic run -d /bin/busybox sleep 30 2>/dev/null)
grep -qE '^[0-9a-f]{6}$' <<< "$rid"
report "background run prints an ID" $?
sleep 1

cpid=$(cat "$state_dir/$rid/child" 2>/dev/null)
[ "$(ps -o user= -p "$cpid" 2>/dev/null | tr -d ' ')" = "$(id -un)" ]
report "on the host the container runs as your user, not root" $?

out=$(./minic ps 2>&1)
contains "$out" "$rid" && contains "$out" "running"
report "ps lists the rootless container" $?

./minic stop "$rid" > /dev/null 2>&1
out=$(./minic ps -a 2>&1)
contains "$out" "signal 9"
report "stop ends the rootless container" $?

./minic rm "$rid" > /dev/null 2>&1
out=$(./minic ps -a 2>&1)
! contains "$out" "$rid"
report "rm removes the record" $?

out=$(./minic run --memory 30M sh -c 'x=a; while true; do x=$x$x; done' 2>&1)
if contains "$out" "not enforced"; then skip "memory limit" "limits are not available here"
else contains "$out" "signal 9"; report "memory limit kills a memory bomb" $?; fi

out=$(./minic run --pids 10 sh -c 'i=0; while [ $i -lt 40 ]; do /bin/busybox sleep 3 & i=$((i+1)); done; wait' 2>&1)
if contains "$out" "not enforced"; then skip "process limit" "limits are not available here"
else contains "$out" "can't fork"; report "process limit stops a fork bomb" $?; fi

out=$(./minic run --env COLOR=blue sh -c 'echo color=$COLOR home=$HOME' 2>&1)
contains "$out" "^color=blue home=/tmp$"
report "--env works and the host environment stays out" $?

vol=$(mktemp -d /tmp/minic_vol.XXXXXX)
echo from-host > "$vol/file"

out=$(./minic run --volume "$vol:/data" sh -c 'cat /data/file; echo x > /data/new' 2>&1)
contains "$out" "from-host" && contains "$out" "Read-only" && [ ! -e "$vol/new" ]
report "--volume is read-only by default" $?

./minic run --volume "$vol:/data:rw" sh -c 'echo written > /data/new' > /dev/null 2>&1
contains "$(cat "$vol/new" 2>/dev/null)" "written"
report "rw volume can be written" $?
rm -rf "$vol"

gid=$(./minic run -d sh -c 'trap "echo goodbye; exit 0" TERM; while :; do /bin/busybox sleep 1; done' 2>/dev/null)
sleep 2
out=$(./minic stats 2>&1)
contains "$out" "$gid"
report "stats lists the container" $?
./minic stop "$gid" > /dev/null 2>&1
sleep 1
contains "$(./minic logs "$gid" 2>&1)" "goodbye"
report "stop lets a program shut down cleanly" $?
./minic rm "$gid" > /dev/null 2>&1

echo
echo "$passed passed, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
