#!/usr/bin/env python3
# Builds docs/demo.gif (10 seconds) from the real output of minic on this machine.
# Usage: sudo python3 scripts/make_demo.py
import os
import subprocess
import sys
import time

from PIL import Image, ImageDraw, ImageFont

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
if os.geteuid() != 0:
    sys.exit("run with sudo")


def run(args):
    done = subprocess.run(["./minic"] + args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)
    lines = done.stdout.splitlines()
    return [line for line in lines if line != "Exit code: 0"]


def font(name, size):
    try:
        return ImageFont.truetype("/usr/share/fonts/truetype/dejavu/" + name, size)
    except OSError:
        sys.exit("font missing: sudo apt install fonts-dejavu-core")


normal = font("DejaVuSansMono.ttf", 15)
bold = font("DejaVuSansMono-Bold.ttf", 15)
frames, times = [], []


def frame(title, command, output, ms):
    image = Image.new("RGB", (800, 250), "#0d1117")
    draw = ImageDraw.Draw(image)
    draw.rectangle([0, 0, 800, 34], fill="#21262d")
    for x, color in ((18, "#ff5f56"), (38, "#ffbd2e"), (58, "#27c93f")):
        draw.ellipse([x - 6, 11, x + 6, 23], fill=color)
    draw.text((80, 8), title, font=bold, fill="#8b949e")
    draw.text((18, 52), "$ ", font=bold, fill="#3fb950")
    draw.text((36, 52), command, font=normal, fill="#f0f6fc")
    for i, line in enumerate(output[:7]):
        color = "#ff7b72" if ("Killed" in line or "No such" in line) else "#c9d1d9"
        draw.text((18, 88 + i * 21), line[:84], font=normal, fill=color)
    frames.append(image)
    times.append(ms)


def scene(title, command, output):
    for step in range(1, 7):   # typing takes 0.6 s, the result stays for 1.9 s
        frame(title, command[: len(command) * step // 6], [], 100)
    frame(title, command, output, 1900)


scene("its own little world", "sudo ./minic run sh -c 'hostname; echo I am PID $$'",
      run(["run", "sh", "-c", "hostname; echo I am PID $$"]))

scene("the host is invisible", "sudo ./minic run cat /etc/shadow",
      run(["run", "cat", "/etc/shadow"]))

scene("memory bomb vs cgroups", "sudo ./minic run --memory 20M sh -c 'x=a; while true; do x=$x$x; done'",
      run(["run", "--memory", "20M", "sh", "-c", "x=a; while true; do x=$x$x; done"]))

ids = []
for name in ("web", "db"):
    ids.append(run(["run", "-d", "--hostname", name, "/bin/busybox", "sleep", "60"])[0])
try:
    time.sleep(1)
    scene("live stats", "sudo ./minic stats", run(["stats"]))
finally:
    for cid in ids:
        run(["stop", cid])
        run(["rm", cid])

os.makedirs("docs", exist_ok=True)
frames[0].save("docs/demo.gif", save_all=True, append_images=frames[1:], duration=times, loop=0)
print("wrote docs/demo.gif,", sum(times) / 1000, "seconds")
