# MiniContainer

A small educational Linux container runtime written in C++.
It runs a command in an isolated environment without using Docker.

## Features
- Own hostname and process IDs (UTS and PID namespaces)
- Own filesystem (mount namespace and pivot_root)
- Memory, CPU and process limits (cgroups v2)
- Dropped capabilities and a seccomp filter for selected system calls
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
sudo ./minic sh
```

## Limitations
- Not a secure sandbox; do not run untrusted programs
- Shares the host network
- One container at a time
- No `ps` or `stop` commands yet

## Tests
```bash
sudo bash tests/run_tests.sh
```

## Options
```bash
sudo ./minic --memory 200M --cpu 25 --pids 50 --hostname web sh
```
Run `./minic --help` for the list.
