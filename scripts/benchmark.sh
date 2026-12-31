#!/bin/bash
# Compares MiniContainer with Docker (if installed) and writes docs/benchmarks.md.
# Usage: sudo bash scripts/benchmark.sh [runs]     (default: 20 runs for the timing tests)
cd "$(dirname "$0")/.." || exit 1
if [ "$EUID" -ne 0 ]; then echo "Run with sudo"; exit 1; fi
if [ ! -x ./minic ]; then echo "Build ./minic first (make)"; exit 1; fi
RUNS=${1:-20}

have_docker=0
if command -v docker > /dev/null && docker info > /dev/null 2>&1 && docker pull -q busybox > /dev/null 2>&1; then
    have_docker=1
fi

now_ms() { echo $(( $(date +%s%N) / 1000000 )); }
median_of() {
    sort -n | awk '{a[NR]=$1} END {if (NR==0) print "-"; else if (NR%2) print a[(NR+1)/2]; else print int((a[NR/2]+a[NR/2+1])/2)}'
}
# timed <runs> <command...>: median run time in milliseconds (after one warm-up run)
timed() {
    local runs=$1 i s e
    shift
    "$@" > /dev/null 2>&1
    for ((i = 0; i < runs; i++)); do
        s=$(now_ms); "$@" > /dev/null 2>&1; e=$(now_ms)
        echo $((e - s))
    done | median_of
}
rss_mib() {   # total resident memory of the given PIDs, in MiB
    local total=0 pid kb
    for pid in "$@"; do
        kb=$(ps -o rss= -p "$pid" 2>/dev/null | tr -d ' ')
        total=$((total + ${kb:-0}))
    done
    awk -v kb="$total" 'BEGIN {printf "%.1f", kb / 1024}'
}

echo "Benchmarking (this takes a few minutes)..."

# ---- startup time ----
echo "  startup time"
mc_start=$(timed "$RUNS" ./minic run /bin/busybox true)
mcnet_start=$(timed "$RUNS" ./minic run --net /bin/busybox true)
dk_start="n/a"; dknone_start="n/a"
if [ $have_docker -eq 1 ]; then
    dk_start=$(timed "$RUNS" docker run --rm busybox true)
    dknone_start=$(timed "$RUNS" docker run --rm --network none busybox true)
fi

# ---- CPU-bound work ----
echo "  CPU-bound loop"
cat > /tmp/minic_cpuburn.cpp << 'CPP'
int main() {
    volatile unsigned long x = 0;
    for (unsigned long i = 0; i < 400000000UL; ++i) x = x + i;
    return 0;
}
CPP
g++ -O1 -static /tmp/minic_cpuburn.cpp -o /tmp/minic_cpuburn
cp /tmp/minic_cpuburn rootfs/bin/cpuburn
mc_cpu=$(timed 5 ./minic run --cpu 100 cpuburn)
dk_cpu="n/a"
[ $have_docker -eq 1 ] && dk_cpu=$(timed 5 docker run --rm -v /tmp/minic_cpuburn:/cpuburn:ro busybox /cpuburn)
rm -f rootfs/bin/cpuburn /tmp/minic_cpuburn /tmp/minic_cpuburn.cpp

# ---- runtime memory overhead and disk ----
echo "  memory overhead"
mcid=$(./minic run -d /bin/busybox sleep 60)
sleep 2
mc_mem=$(rss_mib "$(cat /run/minic/$mcid/supervisor)")
./minic stop "$mcid" > /dev/null 2>&1; sleep 1; ./minic rm "$mcid" > /dev/null 2>&1
mc_disk=$(du -sm rootfs | cut -f1)

dk_shim="n/a"; dk_daemons="n/a"; dk_disk="n/a"
if [ $have_docker -eq 1 ]; then
    cid=$(docker run -d --rm busybox sleep 60)
    sleep 3
    dk_shim=$(rss_mib $(pgrep -f "containerd-shim.*${cid:0:12}"))
    dk_daemons=$(rss_mib $(pgrep -x dockerd) $(pgrep -x containerd))
    docker kill "$cid" > /dev/null 2>&1
    dk_disk=$(( $(docker image inspect busybox --format '{{.Size}}') / 1048576 ))
fi

# ---- isolation checks: the same attack in both runtimes ----
echo "  isolation checks"
touch /tmp/minic_bench_marker
rows=""
verdict() { grep -Eq -- "$2" <<< "$1" && echo yes || echo no; }
row() {   # name, MiniContainer output + pattern, Docker output + pattern
    local d="n/a"
    [ $have_docker -eq 1 ] && d=$(verdict "$4" "$5")
    rows="$rows| $1 | $(verdict "$2" "$3") | $d |"$'\n'
}
docker_out() { [ $have_docker -eq 1 ] && docker run --rm "$@" 2>&1; }

membomb='x=a; while true; do x=$x$x; done'
forkbomb='i=0; while [ $i -lt 30 ]; do /bin/busybox sleep 3 & i=$((i+1)); done; wait'

row "Program is PID 1 in its own PID namespace" \
    "$(./minic run sh -c 'echo $$' 2>&1)" '^1$' \
    "$(docker_out busybox sh -c 'echo $$')" '^1$'
row "Host files are not visible" \
    "$(./minic run ls /tmp/minic_bench_marker 2>&1)" 'No such file' \
    "$(docker_out busybox ls /tmp/minic_bench_marker)" 'No such file'
row "Host processes are not visible" \
    "$(./minic run ps 2>&1 | grep -c .)" '^[1-4]$' \
    "$(docker_out busybox ps | grep -c .)" '^[1-4]$'
row "Memory limit kills a memory bomb" \
    "$(./minic run --memory 20M sh -c "$membomb" 2>&1)" 'signal 9' \
    "$([ $have_docker -eq 1 ] && { docker run --rm --memory 20m --memory-swap 20m busybox sh -c "$membomb" 2>&1; echo "exit $?"; })" 'exit 137'
row "Process limit stops a fork bomb" \
    "$(./minic run --pids 10 sh -c "$forkbomb" 2>&1)" "can't fork" \
    "$(docker_out --pids-limit 10 busybox sh -c "$forkbomb")" "can't fork"
row "Runs as a non-root user by default" \
    "$(./minic run id -u 2>&1)" '^[1-9][0-9]*$' \
    "$(docker_out busybox id -u)" '^[1-9][0-9]*$'
row "Starts with no capabilities" \
    "$(./minic run cat /proc/self/status 2>&1)" 'CapEff:[[:space:]]+0000000000000000' \
    "$(docker_out busybox cat /proc/self/status)" 'CapEff:[[:space:]]+0000000000000000'
row "no_new_privs is set" \
    "$(./minic run cat /proc/self/status 2>&1)" 'NoNewPrivs:[[:space:]]+1' \
    "$(docker_out busybox cat /proc/self/status)" 'NoNewPrivs:[[:space:]]+1'
row "A seccomp filter is active" \
    "$(./minic run cat /proc/self/status 2>&1)" 'Seccomp:[[:space:]]+2' \
    "$(docker_out busybox cat /proc/self/status)" 'Seccomp:[[:space:]]+2'
rm -f /tmp/minic_bench_marker

# ---- write the report ----
{
echo "# Benchmarks"
echo
echo "Generated by \`scripts/benchmark.sh\` on $(date +%F). Kernel $(uname -r)."
if [ $have_docker -eq 1 ]; then echo "Compared with $(docker --version)."; else echo "Docker was not available, so only MiniContainer was measured."; fi
echo "Timing results are medians of $RUNS runs (5 for the CPU test), in a virtual machine, so absolute numbers"
echo "depend on the host. Compare the columns with each other, not with other computers."
echo
echo "## Speed and size"
echo
echo "| Measurement | MiniContainer | Docker |"
echo "|---|---|---|"
echo "| Start a container and run \`true\` | $mc_start ms (loopback only), $mcnet_start ms (\`--net\`) | $dknone_start ms (\`--network none\`), $dk_start ms (default network) |"
echo "| CPU-bound loop (the same static program in both) | $mc_cpu ms | $dk_cpu ms |"
echo "| Runtime memory with one idle container | $mc_mem MiB (supervisor process, no daemon) | $dk_shim MiB (shim) plus $dk_daemons MiB (dockerd and containerd, shared by all containers) |"
echo "| Base image on disk | $mc_disk MiB | $dk_disk MiB |"
echo
echo "## Isolation checks (same attack run in both)"
echo
echo "| Check | MiniContainer | Docker |"
echo "|---|---|---|"
printf '%s' "$rows"
echo
echo "Several differences come from Docker's defaults (it runs as root with a default set of capabilities)"
echo "rather than limits of Docker itself: Docker can be configured to match. These are default behaviours"
echo "only. Docker is a mature, widely reviewed system; MiniContainer is a learning project."
} > docs/benchmarks.md

echo
cat docs/benchmarks.md
