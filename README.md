<div align="center">

# MiniContainer

### I wanted to know what Docker actually does, so I wrote a small one in C++.

[![CI](https://github.com/B1ackEx/MiniContainer/actions/workflows/ci.yml/badge.svg)](https://github.com/B1ackEx/MiniContainer/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/B1ackEx/MiniContainer?style=flat)](https://github.com/B1ackEx/MiniContainer/releases)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Linux](https://img.shields.io/badge/Linux-x86__64-FCC624?logo=linux&logoColor=black)
[![MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)

<img src="docs/demo.gif" alt="MiniContainer running in a terminal" width="800">

</div>

## The idea in one picture

A container is not a small virtual machine. It is a normal Linux process with a few walls around it.
This project puts up each wall by hand.

<div align="center"><img src="docs/layers.svg" alt="The layers around a container" width="760"></div>

## Why I built this

I'm a 5th-semester CS and cybersecurity student. In class I kept hearing that a container is just a
process with limits, and I wanted to see that for myself instead of treating Docker as a black box.
So I built a small runtime from the kernel features up.

## Try it

```bash
sudo apt install build-essential libarchive-dev busybox iptables python3 curl
git clone https://github.com/B1ackEx/MiniContainer.git && cd MiniContainer
bash scripts/make_rootfs.sh
make
sudo ./minic run sh
```

Needs x86_64 Linux with cgroups v2 and overlayfs. I use Kali in a VM. Run it from the project folder.

```bash
sudo ./minic run --net sh                                   # with internet
sudo ./minic run --volume "$PWD/docs:/data" sh              # share a folder, read-only
sudo ./minic run --env NAME=world sh -c 'echo hello $NAME'  # pass a variable
./minic run sh                                              # no sudo at all
```

## Speed

<div align="center"><img src="docs/speed.svg" alt="minic compared with Docker" width="760"></div>

Docker does far more than this, and that costs time and memory. The full method is in
[docs/benchmarks.md](docs/benchmarks.md).

## Break out of it (please try)

The escape lab runs 16 attacks from inside a container, such as reading the host's passwords,
killing a host process, a fork bomb and a memory bomb, then shows what stopped each one.

```bash
sudo bash tests/escape_lab.sh
```

Still, this is a learning project and **not a secure sandbox**. Don't run untrusted code in it.

## What happens on `run`

```mermaid
sequenceDiagram
    participant You
    participant minic
    participant Kernel
    participant Box as Container
    You->>minic: minic run sh
    minic->>Kernel: make overlay layers and a cgroup
    minic->>Kernel: clone() with a new PID namespace
    Kernel-->>Box: PID 1 is born
    Box->>Kernel: new hostname, mounts and network
    Box->>Kernel: mount, pivot_root, drop privileges, seccomp
    Box->>Box: exec sh
    Box-->>minic: exit code
    minic->>Kernel: clean everything up
```

## All the commands

<details>
<summary><b>Commands</b></summary>

| Command | What it does |
|---|---|
| `run [options] <command>` | start a container |
| `ps [-a]` | list containers |
| `stats [-w]` | CPU, memory and processes, `-w` keeps refreshing |
| `logs <id>` | output of a background container |
| `exec <id> [command]` | run something inside a running container |
| `stop [-t seconds] <id>` | ask it to exit, kill it if it does not |
| `rm <id>` | delete a finished container |
| `commit <id> <image>` | save a running container as an image |
| `image ls \| save \| load \| rm` | manage images |

</details>

<details>
<summary><b>Options for run</b></summary>

| Option | Meaning | Default |
|---|---|---|
| `-d` | run in the background | off |
| `--net` | internet through the host | loopback only |
| `--memory 100M` | memory limit | `100M` |
| `--cpu 50` | CPU percent | `50` |
| `--pids 20` | maximum processes | `20` |
| `--hostname NAME` | name inside | `minicontainer` |
| `--env NAME=VALUE` | set a variable | none |
| `--volume HOST:INSIDE[:rw]` | share a folder | read-only |
| `--image NAME` | start from a saved image | `base` |
| `--seccomp strict` | allow only the calls in `profiles/strict.txt` | block-list |

</details>

<details>
<summary><b>Dashboards and tests</b></summary>

```bash
python3 dashboard/dashboard.py     # terminal
sudo python3 dashboard/web.py      # http://127.0.0.1:8765, needs python3-fastapi and python3-uvicorn

sudo bash tests/run_tests.sh       # 83 checks
bash tests/rootless_tests.sh       # 27 checks, no sudo
```

</details>

## Things that broke along the way

- Network rules stayed behind after a container ended. With `unshare(CLONE_NEWPID)` the parent could
  no longer start `iptables`, so I moved to `clone()`.
- `stop` would wait for programs that could never hear it. PID 1 ignores signals it has no handler
  for, so `minic` now checks first.
- In rootless mode `$$` turned into `$`. `systemd-run` was rewriting my commands.

## Limits I know about

- x86_64 and IPv4 only.
- Rootless mode has one user ID, loopback networking, no `exec` or `commit`, and needs systemd for limits.
- Images are full copies, not shared layers.
- A container's changes live in RAM and disappear with it.
- A `:rw` volume really can change your files.
- `--net` leaves IP forwarding on, and the container can reach services on the host.
- I wrote the strict seccomp profile by hand.

---

<div align="center">MIT licensed. Built on a Kali VM, one kernel feature at a time.</div>
