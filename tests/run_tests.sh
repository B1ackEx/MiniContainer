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

# Safety net: stop any container a test leaves running
kill_all() {
    for f in /sys/fs/cgroup/minic-*/cgroup.kill; do
        [ -e "$f" ] && echo 1 > "$f"
    done
    return 0
}
trap kill_all EXIT
kill_all
sleep 1

out=$(./minic run hostname 2>&1)
contains "$out" "minicontainer"
report "own hostname" $?

out=$(./minic run sh -c 'echo PID $$' 2>&1)
contains "$out" "PID 1$"
report "own PID namespace (PID 1)" $?

out=$(./minic run ps aux 2>&1)
[ "$(grep -c . <<< "$out")" -le 4 ]
report "own process list" $?

out=$(./minic run ls / 2>&1)
contains "$out" "proc" && ! contains "$out" "home"
report "own filesystem (host files hidden)" $?

out=$(./minic run sh -c 'x=a; while true; do x=$x$x; done' 2>&1)
contains "$out" "Killed by signal 9"
report "memory limit kills a greedy program" $?

out=$(./minic run sh -c 'i=0; while [ $i -lt 30 ]; do /bin/busybox sleep 3 & i=$((i+1)); done; wait' 2>&1)
contains "$out" "can't fork"
report "process limit blocks extra processes" $?

./minic run sh -c 'while :; do :; done' > /dev/null 2>&1 &
runner=$!
sleep 3
cid=$(./minic ps | awk 'NR==2 {print $1}')
throttled=$(awk '/nr_throttled/ {print $2}' "/sys/fs/cgroup/minic-$cid/cpu.stat" 2>/dev/null)
./minic stop "$cid" > /dev/null 2>&1
kill_all
wait $runner
[ "${throttled:-0}" -gt 0 ]
report "CPU limit throttles a busy loop" $?

out=$(./minic run hostname hacked 2>&1)
contains "$out" "Operation not permitted"
report "root powers removed" $?

out=$(./minic run cat /proc/self/status 2>&1)
contains "$out" "CapEff:.0000000000000000"
report "capabilities empty" $?

contains "$out" "Seccomp:.2"
report "seccomp filter active" $?

out=$(./minic run abcxyz 2>&1)
contains "$out" "Exit code: 127"
report "missing command gives exit code 127" $?

[ -s minic.log ]
report "run log written" $?

out=$(./minic run --hostname web hostname 2>&1)
contains "$out" "web"
report "--hostname option" $?

out=$(./minic run --memory 20M sh -c 'x=a; while true; do x=$x$x; done' 2>&1)
contains "$out" "Killed by signal 9"
report "--memory option" $?

out=$(./minic run --pids 5 sh -c 'i=0; while [ $i -lt 10 ]; do /bin/busybox sleep 3 & i=$((i+1)); done; wait' 2>&1)
contains "$out" "can't fork"
report "--pids option" $?

./minic run --cpu 25 sh -c 'while :; do :; done' > /dev/null 2>&1 &
runner=$!
sleep 2
cid=$(./minic ps | awk 'NR==2 {print $1}')
cpumax=$(cat "/sys/fs/cgroup/minic-$cid/cpu.max" 2>/dev/null)
./minic stop "$cid" > /dev/null 2>&1
kill_all
wait $runner
contains "$cpumax" "^25000 100000"
report "--cpu option sets cpu.max" $?

out=$(./minic run --cpu 500 ls 2>&1)
contains "$out" "cpu must be"
report "bad option is rejected" $?

id1=$(./minic run -d /bin/busybox sleep 30 2>&1)
id2=$(./minic run -d /bin/busybox sleep 30 2>&1)
grep -qE '^[0-9a-f]{6}$' <<< "$id1"
report "background run prints a container ID" $?

sleep 1
out=$(./minic ps 2>&1)
contains "$out" "$id1" && contains "$out" "$id2" && contains "$out" "running"
report "ps lists two running containers" $?

./minic stop "$id1" > /dev/null 2>&1
out=$(./minic ps 2>&1)
! contains "$out" "$id1" && contains "$out" "$id2"
report "stop ends one container, the other keeps running" $?

./minic stop "$id2" > /dev/null 2>&1
sleep 1
out=$(./minic ps -a 2>&1)
contains "$out" "signal 9"
report "ps -a shows stopped containers" $?

./minic rm "$id1" > /dev/null 2>&1
./minic rm "$id2" > /dev/null 2>&1
out=$(./minic ps -a 2>&1)
! contains "$out" "$id1"
report "rm removes a container record" $?

id3=$(./minic run -d sh -c 'echo hello from the box' 2>&1)
sleep 2
out=$(./minic logs "$id3" 2>&1)
contains "$out" "hello from the box"
report "logs shows a container's output" $?
./minic rm "$id3" > /dev/null 2>&1

out=$(./minic stop "../../etc" 2>&1)
contains "$out" "invalid container id"
report "bad container ID is rejected" $?

out=$(./minic stop 000000 2>&1)
contains "$out" "no such container"
report "unknown container ID is reported" $?

./minic run /bin/busybox sleep 30 > /tmp/minic_fg.out 2>&1 &
runner=$!
sleep 2
cid=$(./minic ps | awk 'NR==2 {print $1}')
./minic stop "$cid" > /dev/null 2>&1
kill_all
wait $runner
contains "$(cat /tmp/minic_fg.out)" "Killed by signal 9"
report "stop works on a foreground container" $?
rm -f /tmp/minic_fg.out

sleep 1
if ls /sys/fs/cgroup | grep -q '^minic-'; then left=1; else left=0; fi
report "no cgroups left behind" $left

out=$(./minic run id 2>&1)
contains "$out" "uid=1000"
report "program runs as an unprivileged user" $?

out=$(./minic run sh -c 'echo x > /bin/blocked' 2>&1)
contains "$out" "Permission denied"
report "cannot modify system folders" $?

out=$(./minic run sh -c 'echo ok > /tmp/f; cat /tmp/f' 2>&1)
contains "$out" "^ok$"
report "can still write to /tmp" $?

out=$(./minic run cat /proc/net/dev 2>&1)
contains "$out" "lo:" && ! contains "$out" "eth0"
report "default container has only loopback" $?

out=$(./minic run --net cat /proc/net/dev 2>&1)
contains "$out" "eth0:"
report "--net adds a virtual network interface" $?

python3 -m http.server 8099 --directory tests --bind 0.0.0.0 > /dev/null 2>&1 &
server=$!
for i in 1 2 3 4 5 6 7 8 9 10; do curl -s -o /dev/null http://127.0.0.1:8099/ && break; sleep 1; done

out=$(./minic run --net sh -c '/bin/busybox wget -T 3 -qO- http://$MINIC_GATEWAY:8099/run_tests.sh' 2>&1)
contains "$out" "Runs the MiniContainer checks"
report "--net container reaches the host over the virtual cable" $?

out=$(./minic run sh -c '/bin/busybox wget -T 3 -qO- http://127.0.0.1:8099/run_tests.sh' 2>&1)
! contains "$out" "Runs the MiniContainer checks"
report "default container cannot reach the host's network" $?

kill $server
wait $server 2>/dev/null

nid=$(./minic run -d --net /bin/busybox sleep 30 2>&1)
sleep 2
ip -br link | grep -q "vh$nid"
report "--net creates a virtual cable on the host" $?

./minic stop "$nid" > /dev/null 2>&1
sleep 1
! ip -br link | grep -q "vh$nid"
report "virtual cable removed after stop" $?
./minic rm "$nid" > /dev/null 2>&1

! iptables -w -t nat -S POSTROUTING | grep -q "10.200."
report "NAT rules removed" $?

./minic run sh -c 'echo changed > /tmp/layer-test' > /dev/null 2>&1
[ ! -e rootfs/tmp/layer-test ]
report "container writes never change the base image" $?

./minic run sh -c 'echo secret > /tmp/leftover' > /dev/null 2>&1
out=$(./minic run ls /tmp 2>&1)
! contains "$out" "leftover"
report "each container starts from a clean base" $?

lid=$(./minic run -d sh -c 'echo data > /tmp/inupper; /bin/busybox sleep 30' 2>&1)
sleep 2
[ -f "/run/minic/$lid/upper/tmp/inupper" ]
report "changes are stored in the container's own layer" $?

./minic stop "$lid" > /dev/null 2>&1
sleep 1
[ ! -d "/run/minic/$lid/upper" ]
report "layer removed when the container ends" $?
./minic rm "$lid" > /dev/null 2>&1

xid=$(./minic run -d --hostname web sh -c 'echo shared > /tmp/x; /bin/busybox sleep 60' 2>&1)
sleep 2

out=$(./minic exec "$xid" hostname 2>&1)
contains "$out" "web"
report "exec joins the container's hostname" $?

out=$(./minic exec "$xid" cat /tmp/x 2>&1)
contains "$out" "shared"
report "exec sees the container's files" $?

out=$(./minic exec "$xid" ps 2>&1)
contains "$out" "sleep"
report "exec sees the container's processes" $?

out=$(./minic exec "$xid" id 2>&1)
contains "$out" "uid=1000"
report "exec runs as the unprivileged user" $?

out=$(./minic exec "$xid" cat /proc/self/status 2>&1)
contains "$out" "Seccomp:.2" && contains "$out" "CapEff:.0000000000000000"
report "exec applies seccomp and drops capabilities" $?

out=$(./minic exec "$xid" ls /home 2>&1)
contains "$out" "No such file"
report "exec cannot see host files" $?

./minic exec "$xid" sh -c 'exit 7' > /dev/null 2>&1
[ $? -eq 7 ]
report "exec returns the command's exit code" $?

before=$(wc -l < "/sys/fs/cgroup/minic-$xid/cgroup.procs")
./minic exec "$xid" /bin/busybox sleep 4 > /dev/null 2>&1 &
helper=$!
sleep 1
during=$(wc -l < "/sys/fs/cgroup/minic-$xid/cgroup.procs")
wait $helper
[ "$during" -gt "$before" ]
report "exec process joins the container's cgroup" $?

./minic stop "$xid" > /dev/null 2>&1
sleep 1
out=$(./minic exec "$xid" hostname 2>&1)
contains "$out" "not running"
report "exec refuses a stopped container" $?
./minic rm "$xid" > /dev/null 2>&1

out=$(./minic exec "../x" hostname 2>&1)
contains "$out" "invalid container id"
report "exec rejects a bad container ID" $?

g++ -std=c++17 -static -O1 tests/probe.cpp -o /tmp/minic_probe && cp /tmp/minic_probe rootfs/bin/probe

out=$(./minic run probe memfd 2>&1)
contains "$out" "ALLOWED"
report "default filter allows memfd_create (control)" $?

out=$(./minic run --seccomp strict probe memfd 2>&1)
contains "$out" "denied"
report "strict allow-list denies memfd_create" $?

out=$(./minic run --seccomp strict sh -c 'echo works; ls /; id' 2>&1)
contains "$out" "works" && contains "$out" "uid=1000" && contains "$out" "Exit code: 0"
report "ordinary commands run under the strict profile" $?

out=$(./minic run --seccomp strict ps aux 2>&1)
contains "$out" "PID" && contains "$out" "Exit code: 0"
report "ps works under the strict profile" $?

out=$(./minic run --seccomp strict cat /proc/self/status 2>&1)
contains "$out" "Seccomp:.2"
report "strict profile installs a seccomp filter" $?

sid=$(./minic run -d --seccomp strict /bin/busybox sleep 60 2>&1)
sleep 2
out=$(./minic exec "$sid" probe memfd 2>&1)
contains "$out" "denied"
report "exec inherits the container's strict profile" $?
./minic stop "$sid" > /dev/null 2>&1
sleep 1
./minic rm "$sid" > /dev/null 2>&1

out=$(./minic run --seccomp /nonexistent.txt hostname 2>&1)
contains "$out" "not found"
report "missing profile is reported" $?

printf 'read\nwrite\n' > /tmp/minic_bad_profile.txt
out=$(./minic run --seccomp /tmp/minic_bad_profile.txt hostname 2>&1)
contains "$out" "must allow"
report "profile without execve is rejected" $?
rm -f /tmp/minic_bad_profile.txt rootfs/bin/probe /tmp/minic_probe

rm -rf images
cid=$(./minic run -d sh -c 'echo built > /tmp/marker; /bin/busybox sleep 60' 2>&1)
sleep 2
out=$(./minic commit "$cid" testimg 2>&1)
contains "$out" "Committed"
report "commit saves a running container as an image" $?
./minic stop "$cid" > /dev/null 2>&1
sleep 1
./minic rm "$cid" > /dev/null 2>&1

out=$(./minic run --image testimg cat /tmp/marker 2>&1)
contains "$out" "built"
report "a new container starts from the committed image" $?

[ ! -e rootfs/tmp/marker ]
report "committing does not change the base image" $?

./minic image save testimg /tmp/minic_test.tar > /dev/null 2>&1
[ -s /tmp/minic_test.tar ]
report "image save writes a tar file" $?

./minic image rm testimg > /dev/null 2>&1
! ./minic image ls | grep -q testimg
report "image rm removes an image" $?

./minic image load /tmp/minic_test.tar testimg2 > /dev/null 2>&1
out=$(./minic run --image testimg2 cat /tmp/marker 2>&1)
contains "$out" "built"
report "image load restores an image from a tar file" $?

python3 - << 'PY'
import tarfile, io
t = tarfile.open('/tmp/minic_evil1.tar', 'w')
i = tarfile.TarInfo('../minic_escape'); i.size = 1; t.addfile(i, io.BytesIO(b'x'))
t.close()
t = tarfile.open('/tmp/minic_evil2.tar', 'w')
l = tarfile.TarInfo('x'); l.type = tarfile.SYMTYPE; l.linkname = '/tmp/minic_escape_dir'; t.addfile(l)
f = tarfile.TarInfo('x/evil'); f.size = 1; t.addfile(f, io.BytesIO(b'x'))
t.close()
PY
out=$(./minic image load /tmp/minic_evil1.tar evil1 2>&1)
contains "$out" "unsafe" && [ ! -e images/minic_escape ] && [ ! -d images/evil1 ]
report "load rejects an archive with ../ paths" $?

mkdir -p /tmp/minic_escape_dir
./minic image load /tmp/minic_evil2.tar evil2 > /dev/null 2>&1
rc=$?
[ $rc -ne 0 ] && [ ! -e /tmp/minic_escape_dir/evil ] && [ ! -d images/evil2 ]
report "load refuses to write through a symlink" $?
rm -rf /tmp/minic_escape_dir /tmp/minic_evil1.tar /tmp/minic_evil2.tar

out=$(./minic image load /tmp/minic_test.tar ../x 2>&1)
contains "$out" "invalid image name"
report "bad image names are rejected" $?

out=$(./minic run --image nosuchimage hostname 2>&1)
contains "$out" "image not found"
report "unknown image is reported" $?

uid=$(./minic run -d --image testimg2 /bin/busybox sleep 30 2>&1)
sleep 2
out=$(./minic image rm testimg2 2>&1)
contains "$out" "in use"
report "an image in use cannot be removed" $?
./minic stop "$uid" > /dev/null 2>&1
sleep 1
./minic rm "$uid" > /dev/null 2>&1
./minic image rm testimg2 > /dev/null 2>&1
rm -f /tmp/minic_test.tar

out=$(./minic run --env COLOR=blue sh -c 'echo color=$COLOR')
contains "$out" "^color=blue$"
report "--env sets a variable" $?

out=$(MINIC_SECRET=hostvalue ./minic run sh -c 'echo secret=$MINIC_SECRET')
contains "$out" "^secret=$"
report "host variables do not leak in" $?

out=$(./minic run --env 1BAD=x hostname 2>&1)
contains "$out" "NAME=value"
report "bad --env is rejected" $?

vol=$(mktemp -d /tmp/minic_vol.XXXXXX)
echo from-host > "$vol/file"
chmod 777 "$vol"

out=$(./minic run --volume "$vol:/data" cat /data/file 2>&1)
contains "$out" "from-host"
report "--volume shows a host folder" $?

out=$(./minic run --volume "$vol:/data" sh -c 'echo x > /data/new' 2>&1)
contains "$out" "Read-only" && [ ! -e "$vol/new" ]
report "volume is read-only by default" $?

./minic run --volume "$vol:/data:rw" sh -c 'echo written > /data/new' > /dev/null 2>&1
contains "$(cat "$vol/new" 2>/dev/null)" "written"
report "rw volume can be written" $?

out=$(./minic run --volume "$vol:/../etc" hostname 2>&1)
contains "$out" "bad folder"
report "volume path with .. is rejected" $?

rm -rf images/voltest rootfs/minic_link
ln -s /tmp rootfs/minic_link
out=$(./minic run --volume "$vol:/minic_link/x" hostname 2>&1)
contains "$out" "could not mount volume" && [ ! -e /tmp/x ]
report "volume through a symlink is refused" $?
rm -f rootfs/minic_link

vid=$(./minic run -d --env COLOR=red --volume "$vol:/data" /bin/busybox sleep 60 2>&1)
sleep 2
out=$(./minic exec "$vid" sh -c 'echo $COLOR; cat /data/file' 2>&1)
contains "$out" "red" && contains "$out" "from-host"
report "exec sees the same variables and volumes" $?

./minic commit "$vid" voltest > /dev/null 2>&1
[ -d images/voltest/data ] && [ ! -e images/voltest/data/file ]
report "commit leaves volume files out of the image" $?
./minic image rm voltest > /dev/null 2>&1

out=$(./minic stats 2>&1)
contains "$out" "MEM / LIMIT" && contains "$out" "$vid .*/ 100.0"
report "stats shows usage and limits" $?
./minic stop "$vid" > /dev/null 2>&1
./minic rm "$vid" > /dev/null 2>&1
rm -rf "$vol"

gid=$(./minic run -d sh -c 'trap "echo goodbye; exit 0" TERM; while :; do /bin/busybox sleep 1; done' 2>&1)
sleep 2
./minic stop "$gid" > /dev/null 2>&1
sleep 1
contains "$(./minic logs "$gid" 2>&1)" "goodbye" && contains "$(./minic ps -a)" "$gid .*exited 0"
report "stop lets a program shut down cleanly" $?
./minic rm "$gid" > /dev/null 2>&1

hid=$(./minic run -d sh -c 'trap "echo ignoring" TERM; while :; do /bin/busybox sleep 1; done' 2>&1)
sleep 2
out=$(./minic stop -t 2 "$hid" 2>&1)
contains "$out" "killed"
report "stop kills a program that does not exit in time" $?
./minic rm "$hid" > /dev/null 2>&1

echo
echo "$passed passed, $failed failed"
[ "$failed" -eq 0 ]
