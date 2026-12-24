#!/usr/bin/env python3
# Live view of MiniContainer containers.
# Reads /run/minic and the cgroup files that minic writes.
import os
import re
import sys
import time

STATE = "/run/minic"
CGROUP = "/sys/fs/cgroup"


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return ""


def to_int(text):
    try:
        return int(text)
    except ValueError:
        return None


def alive(pid):
    try:
        os.kill(int(pid), 0)
        return True
    except PermissionError:
        return True
    except (ProcessLookupError, ValueError):
        return False


def status(d):
    result = read(d + "/exit")
    if result:
        return result
    return "running" if alive(read(d + "/supervisor")) else "dead"


def collect(last):
    rows = []
    seen = {}
    now = time.time()
    try:
        ids = os.listdir(STATE)
    except OSError:
        ids = []

    for cid in ids:
        if not re.fullmatch(r"[0-9a-f]{6}", cid):
            continue
        d = f"{STATE}/{cid}"
        cg = f"{CGROUP}/minic-{cid}"

        row = {
            "id": cid,
            "command": read(d + "/command"),
            "started": to_int(read(d + "/started")) or 0,
            "status": status(d),
            "mem": to_int(read(cg + "/memory.current")),
            "mem_limit": to_int(read(cg + "/memory.max")),
            "pids": to_int(read(cg + "/pids.current")),
            "pids_limit": to_int(read(cg + "/pids.max")),
            "cpu": None,
            "cpu_limit": None,
        }

        # cpu.stat gives total cpu time used; compare with the last sample
        lines = read(cg + "/cpu.stat").splitlines()
        if lines and lines[0].startswith("usage_usec"):
            usage = int(lines[0].split()[1])
            seen[cid] = (now, usage)
            if cid in last:
                t0, u0 = last[cid]
                row["cpu"] = (usage - u0) / ((now - t0) * 1e6) * 100

        parts = read(cg + "/cpu.max").split()
        if len(parts) == 2 and parts[0] != "max":
            row["cpu_limit"] = int(parts[0]) / int(parts[1]) * 100

        rows.append(row)

    rows.sort(key=lambda r: r["started"])
    return rows, seen


def mem_cell(r):
    if r["mem"] is None:
        return "-"
    used = r["mem"] / 1048576
    if r["mem_limit"] is None:
        return f"{used:.1f} MiB"
    limit = r["mem_limit"] / 1048576
    filled = min(20, int(20 * used / limit))
    return "[" + "#" * filled + "." * (20 - filled) + f"] {used:.0f}/{limit:.0f} MiB"


def cpu_cell(r):
    if r["cpu"] is None:
        return "-"
    if r["cpu_limit"] is None:
        return f"{r['cpu']:.0f}%"
    return f"{r['cpu']:.0f}% of {r['cpu_limit']:.0f}%"


def pids_cell(r):
    if r["pids"] is None:
        return "-"
    if r["pids_limit"] is None:
        return str(r["pids"])
    return f"{r['pids']}/{r['pids_limit']}"


def draw(rows):
    out = ["MiniContainer   " + time.strftime("%H:%M:%S") + "   Ctrl+C to quit", ""]
    out.append(f"{'ID':8}{'STATUS':12}{'MEMORY':40}{'CPU':14}{'PIDS':8}COMMAND")
    for r in rows:
        out.append(f"{r['id']:8}{r['status']:12}{mem_cell(r):40}"
                   f"{cpu_cell(r):14}{pids_cell(r):8}{r['command'][:30]}")
    running = sum(1 for r in rows if r["status"] == "running")
    out.append("")
    out.append(f"{running} running, {len(rows) - running} finished")
    return "\n".join(out)


def main():
    once = "--once" in sys.argv
    rows, last = collect({})
    try:
        if once:
            time.sleep(1)           # need two samples to work out CPU %
            rows, last = collect(last)
            print(draw(rows))
            return
        while True:
            time.sleep(2)
            rows, last = collect(last)
            sys.stdout.write("\033[H\033[J" + draw(rows) + "\n")
            sys.stdout.flush()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
