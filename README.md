# MiniContainer

[![CI](https://github.com/b1ackex/MiniContainer/actions/workflows/ci.yml/badge.svg)](https://github.com/b1ackex/MiniContainer/actions/workflows/ci.yml)

A small container runtime for Linux, written in C++ from scratch. It runs a command in an isolated
environment using kernel features directly, without Docker or any other container tool.

I built it for my Operating Systems course to understand how containers actually work.

## Why I built this
I'm a 5th-semester CS and cybersecurity student. In class I kept hearing that a container is just a
process with limits, and I wanted to see that for myself instead of treating Docker as a black box.
So I built a small runtime from the kernel features up.

## What it does
| Feature | How |
|---|---|
| Runs a command and reports how it ended | `clone`, `execvp`, `waitpid` |
| Own hostname, process IDs and mounts | UTS, PID and mount namespaces |
| Own root filesystem | `pivot_root` |
| Layered filesystem, base image never modified | overlayfs (copy-on-write) |
| Memory, CPU and process limits | cgroups v2 |
| Own network, optional internet through the host | network namespace, veth pair, NAT |
| Runs as an unprivileged user inside | capabilities dropped, uid 1000, `no_new_privs` |
| Blocks risky system calls | seccomp filter |
| Several containers at once, in the background | container IDs, `ps`, `logs`, `stop`, `rm` |
| Live view of containers | Python dashboard |

## How it works
```mermaid
flowchart TD
    A["minic run"] --> B["Create ID and state folder"]
    B --> C["Make overlay layers"]
    C --> D["Create cgroup with limits"]
    D --> E["clone with a new PID namespace"]
    E --> F["Child: new UTS, mount and network namespaces"]
    E --> G["Parent: set up veth and NAT if --net"]
    F --> H["Mount overlay and pivot_root"]
    H --> I["Drop capabilities, switch to uid 1000, apply seccomp"]
    I --> J["exec the command"]
    J --> K["Parent waits, cleans up and writes the log"]
```

## Requirements
- Linux on x86_64 with cgroups v2 and overlayfs (developed on Kali Linux in a VM)
- Root access (`sudo`)
- `g++` with C++20, `busybox`, `iptables`, `iproute2`, `util-linux` (for `nsenter`), `python3`

## Quick start
```bash
sudo apt install build-essential libarchive-dev busybox iptables python3
git clone https://github.com/b1ackex/MiniContainer.git
cd MiniContainer
bash scripts/make_rootfs.sh
make
sudo ./minic run sh
```
Always run `minic` from the project folder, because it looks for `./rootfs`.

## Usage
```bash
sudo ./minic run [options] <command>      # run in the foreground
sudo ./minic run -d [options] <command>   # run in the background, prints an ID
sudo ./minic ps [-a]                      # list containers (-a includes finished ones)
sudo ./minic logs <id>                    # output of a background container
sudo ./minic exec <id> [command]          # run a command (default: sh) inside a running container
sudo ./minic stop <id>                    # stop a container (immediate kill)
sudo ./minic rm <id>                      # delete a finished container's record
```

| Option | Meaning | Default |
|---|---|---|
| `-d`, `--detach` | run in the background | off |
| `--net` | private network with internet access through the host | loopback only |
| `--memory SIZE` | memory limit, e.g. `100M`, `1G` | `100M` |
| `--cpu PERCENT` | CPU limit, 1 to 100 | `50` |
| `--pids COUNT` | maximum number of processes | `20` |
| `--hostname NAME` | hostname inside the container | `minicontainer` |

## Examples
```bash
# Isolation
sudo ./minic run hostname                  # minicontainer
sudo ./minic run sh -c 'echo $$'           # 1
sudo ./minic run ps aux                    # only the container's own processes
sudo ./minic run ls /                      # only the base image's files

# Limits
sudo ./minic run --memory 20M sh -c 'x=a; while true; do x=$x$x; done'   # killed by signal 9

# Network
sudo ./minic run cat /proc/net/dev         # only lo
sudo ./minic run --net sh -c 'echo $MINIC_IP; /bin/busybox wget -T 5 -qO- http://example.com'

# Several containers
sudo ./minic run -d --hostname web /bin/busybox sleep 300
sudo ./minic ps
```

## Tests
```bash
sudo bash tests/run_tests.sh
```
41 checks covering isolation, limits, security, networking, layers and the lifecycle commands.
It takes a few minutes. If a run is interrupted and leaves network rules behind, clear them with
`sudo bash tests/cleanup_network.sh`.

## Dashboard
A small script (Python standard library only) showing memory, CPU and process counts per container.
```bash
python3 dashboard/dashboard.py          # refreshes every 2 seconds
python3 dashboard/dashboard.py --once   # print once and exit
```

## Project layout
```
src/main.cpp            command line, container lifecycle
src/state.h             container IDs, state files, ps / stop / rm / logs
src/network.h           network namespace, veth pair, NAT
src/overlay.h           overlayfs layers
src/security.h          dropping capabilities, switching user
src/syscall_filter.h    seccomp filter
src/logger.h            run log (minic.log)
tests/                  test script and network cleanup script
dashboard/dashboard.py  live view
scripts/make_rootfs.sh  builds the base image
```

## Operating Systems concepts
| Concept | Where it shows up |
|---|---|
| Processes, parent and child, process states | `clone`, `execvp`, `waitpid`, exit codes and signals |
| System calls, user mode and kernel mode | `unshare`, `mount`, `pivot_root`, `prctl`, `setuid` |
| Process isolation | PID, UTS, mount and network namespaces |
| File systems and permissions | `pivot_root`, overlayfs, root-owned base image, uid 1000 |
| Memory management | cgroup memory limit, the OOM killer (signal 9) |
| CPU scheduling and resource allocation | cgroup CPU quota and throttling, process limit |
| Operating system security | capabilities, `no_new_privs`, seccomp, dropping root |
| Virtualization (OS-level) | everything above combined |

## Problems I ran into
- `busybox-static` would not install on my VM, so I copied the shared libraries that busybox needs into the base image by hand.
- Network cleanup worked while a container was running but failed after it ended. After
  `unshare(CLONE_NEWPID)` the calling process can no longer start new programs once the new
  namespace's first process is gone. I fixed it by creating the container with `clone()`, so only the
  child enters the new namespace. The test suite caught it.

## Limitations
- This is a learning project, not a secure sandbox. Do not run untrusted programs in it.
- x86_64 only (the seccomp filter checks the architecture), and cgroups v2 is required.
- The seccomp filter blocks a short list of calls and allows the rest. The tests check that the
  filter is active, not every blocked call.
- Networking is IPv4 only. `--net` turns on IP forwarding on the host and does not turn it off again.
  A `--net` container can also reach services listening on the host through the gateway address.
- There is one base image. Changes inside a container are discarded when it ends, and there is no way
  to build or save images.
- Each container's changes live in RAM (`/run` is tmpfs), so they count against its memory limit.
- `stop` is an immediate kill with no graceful shutdown.
- Container records live in `/run/minic` and disappear on reboot. If `minic` itself is killed with
  `kill -9`, remove leftovers with `sudo ./minic rm <id>` and `tests/cleanup_network.sh`.

## Escape lab
```bash
sudo bash tests/escape_lab.sh
```
Runs 16 attacks from inside a container (reading host files, walking out of the root, killing host
processes, mounting, ptrace, becoming root, memory and fork bombs, reaching the host network) and
shows which mechanism stopped each one.

## Building and releases
```bash
make            # build ./minic
make test       # run the test suite (needs sudo)
./minic --version
```
Pre-built packages (the program, scripts, tests and dashboard) are attached to each
[release](https://github.com/b1ackex/MiniContainer/releases) together with a SHA-256 checksum.
Pushing a tag such as `v1.1.0` builds and publishes a release automatically.

## Running commands in a container
```bash
sudo ./minic run -d --hostname web /bin/busybox sleep 300
sudo ./minic exec <id> sh        # interactive shell inside it
sudo ./minic exec <id> ps
```
`exec` joins the container's namespaces (with `setns`) and its cgroup, so its limits apply, and the
new process gets the same restrictions as the container's own program: unprivileged user, no
capabilities and the seccomp filter. It returns the command's exit code.

## Seccomp profiles
By default a short block-list of dangerous system calls is refused (mount, ptrace, reboot and a few more).
`--seccomp strict` switches to an allow-list: only the calls in `profiles/strict.txt` are permitted and
everything else returns `Operation not permitted`.
```bash
sudo ./minic run --seccomp strict sh -c 'ls /; id'
sudo ./minic run --seccomp my_profile.txt <command>     # your own profile, one syscall name per line
bash scripts/trace_syscalls.sh ls /                     # which calls does a command use? (needs strace)
```
`exec` applies the same profile as the container it joins. The system call table in
`src/syscall_table.h` is generated by `scripts/gen_syscall_table.py` (x86_64 only).

## Benchmarks
```bash
sudo bash scripts/benchmark.sh      # writes docs/benchmarks.md (compares with Docker if it is installed)
```
See [docs/benchmarks.md](docs/benchmarks.md) for startup time, memory overhead, image size, CPU cost and a
side-by-side isolation check against Docker's defaults.

## Web dashboard
A browser view of the same data with live charts, a log viewer and a Stop button (FastAPI).
```bash
sudo apt install python3-fastapi python3-uvicorn
sudo python3 dashboard/web.py          # open http://127.0.0.1:8765  (without sudo it is read-only)
```
It listens on localhost only. Every request's `Host` header is checked (against DNS rebinding),
stopping a container needs a random per-run token (against cross-site requests), and container IDs
are validated before they are used in a path.

## Images
`base` is the `rootfs` folder. Other images live in `images/` (not committed to git).
```bash
sudo ./minic run -d sh -c 'echo built > /tmp/marker; /bin/busybox sleep 300'
sudo ./minic commit <id> myimage                 # save the running container's state as an image
sudo ./minic run --image myimage cat /tmp/marker # start a new container from it
sudo ./minic image ls
sudo ./minic image save myimage myimage.tar      # export; share the tar file
sudo ./minic image load myimage.tar copy         # import
sudo ./minic image rm copy
```
`commit` copies the container's root as it sees it (`/proc/<pid>/root`), so it only works on a running
container: its changes live in a temporary layer that is deleted when it ends. An image is a full copy,
not a stack of layers. `image load` treats the tar file as untrusted: libarchive's secure-extraction
options, no absolute or `..` paths, no devices or hard links, setuid bits removed, and size limits.
Loaded files are owned by root.

## Rootless mode
Run `minic` without `sudo` and the container gets its own user namespace: "root" inside is your own
user on the host, with all capabilities dropped and the seccomp filter applied.
```bash
./minic run sh -c 'id; hostname; ls /'
bash tests/rootless_check.sh      # what this machine supports
bash tests/rootless_tests.sh      # tests (run without sudo)
```
Supported: `run` (also `-d`), `ps`, `logs`, `stop`, `rm`, images, `--seccomp`. Needs root: `--net`, `exec`, `commit`.
Limits (`--memory`, `--cpu`, `--pids`) are applied through a systemd user scope when the system allows it; otherwise
`minic` says they are not enforced. State lives in `$XDG_RUNTIME_DIR/minic`. Without `newuidmap` only one user ID
can be mapped, so files owned by other users appear as `nobody` inside.
