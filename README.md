# MiniContainer

A small educational Linux container runtime written in C++.
It runs a command in an isolated environment without using Docker.

## Features
- Own hostname and process IDs (UTS and PID namespaces)
- Own filesystem (mount namespace and pivot_root)
- Memory, CPU and process limits (cgroups v2)
- Dropped capabilities and a seccomp filter for selected system calls
- Runs the command as an unprivileged user (uid 1000) inside the container
- Private network (loopback only by default); `--net` adds a virtual cable to the host with NAT to the internet
- Layered filesystem (overlayfs): `rootfs` is a shared read-only base and each container writes to its own layer
- Run log in `minic.log`

## How it works
```mermaid
flowchart TD
    A[minic] --> B[Set cgroup limits]
    B --> C[Create PID namespace and fork]
    C --> D[Child joins cgroup]
    D --> E[New hostname and mounts]
    E --> F[pivot_root into rootfs]
    F --> G[Drop capabilities, apply seccomp]
    G --> H[Run the command]
    H --> I[Parent waits and logs result]
```

## Setup (Kali, x86_64)
Needs g++ and busybox.
```bash
mkdir -p rootfs/bin rootfs/proc rootfs/dev && touch rootfs/dev/null
cp "$(command -v busybox)" rootfs/bin/busybox
for t in sh ls ps cat echo hostname; do ln -sf busybox rootfs/bin/$t; done
for f in $(ldd rootfs/bin/busybox | grep -o '/[^ ]*'); do mkdir -p rootfs$(dirname $f); cp $f rootfs$f; done
g++ -std=c++20 -Wall -Wextra src/main.cpp -o minic
```

## Usage
Run from the project folder:
```bash
sudo ./minic run sh
```

## Limitations
- Not a secure sandbox; do not run untrusted programs

## Tests
```bash
sudo bash tests/run_tests.sh
```

## Options
```bash
sudo ./minic run --memory 200M --cpu 25 --pids 50 --hostname web sh
```
Run `./minic --help` for the list.

## Commands
```bash
sudo ./minic run [options] <command>      # run in the foreground
sudo ./minic run -d [options] <command>   # run in the background, prints an ID
sudo ./minic ps [-a]                      # list containers (-a includes finished ones)
sudo ./minic logs <id>                    # output of a background container
sudo ./minic stop <id>                    # stop a container (immediate kill)
sudo ./minic rm <id>                      # delete a finished container's record
```

## Dashboard
A small Python script (standard library only) that shows memory, CPU and process counts for each container.
```bash
python3 dashboard/dashboard.py          # refreshes every 2 seconds
python3 dashboard/dashboard.py --once   # print once and exit
```

## Running as a normal user inside
The container's program runs as uid 1000, not root. `rootfs` needs `etc/passwd`, `etc/group` and a world-writable `tmp`, and its files are owned by root so the program cannot change them. Edit `rootfs` with `sudo`.

## Networking
By default a container has its own network namespace with only a loopback interface.
With `--net` it gets a virtual cable (veth pair) to the host, its own address in
10.200.N.0/24, and internet access through NAT. Inside, `$MINIC_IP` and `$MINIC_GATEWAY`
hold its address and the host's address.
```bash
sudo ./minic run --net sh -c 'echo $MINIC_IP; /bin/busybox wget -T 5 -qO- http://example.com'
```
Notes: IPv4 only. `--net` turns on IP forwarding on the host and does not turn it off again.
A `--net` container can also reach services listening on the host at the gateway address.
The rootfs needs `etc/resolv.conf` and the `wget` applet for the example above.

## Filesystem layers
`rootfs` is the read-only base image. Each container gets an overlayfs on top of it: changes go to
`/run/minic/<id>/upper` (copy-on-write) and the base is never modified. The layer is deleted when
the container ends, so every container starts clean. Nothing is committed back to the base.
The layer lives in RAM (`/run` is tmpfs), so it counts against the container's memory limit.
