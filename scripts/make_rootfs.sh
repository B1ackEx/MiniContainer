#!/bin/bash
# Builds ./rootfs (the base image) from the busybox installed on this machine.
# Usage: bash scripts/make_rootfs.sh   (needs sudo for the ownership step)
set -e
cd "$(dirname "$0")/.."

BUSYBOX=$(command -v busybox) || { echo "busybox not found: sudo apt install busybox"; exit 1; }

sudo rm -rf rootfs
mkdir -p rootfs/bin rootfs/proc rootfs/dev rootfs/tmp rootfs/etc
cp "$BUSYBOX" rootfs/bin/busybox
for tool in sh ls ps cat echo hostname id whoami mkdir touch wget; do
    ln -sf busybox rootfs/bin/$tool
done

# busybox may need shared libraries; copy whatever ldd lists (nothing for a static build)
for lib in $(ldd rootfs/bin/busybox 2>/dev/null | grep -o '/[^ ]*' || true); do
    mkdir -p "rootfs$(dirname "$lib")"
    cp "$lib" "rootfs$lib"
done

touch rootfs/dev/null
printf 'root:x:0:0:root:/:/bin/sh\nminic:x:1000:1000:minic:/tmp:/bin/sh\n' > rootfs/etc/passwd
printf 'root:x:0:\nminic:x:1000:\n' > rootfs/etc/group
printf 'nameserver 1.1.1.1\nnameserver 8.8.8.8\n' > rootfs/etc/resolv.conf

# system files belong to root so the container's user (uid 1000) cannot change them
sudo chown -R root:root rootfs
sudo chmod 1777 rootfs/tmp
sudo chmod 666 rootfs/dev/null
echo "rootfs ready"
