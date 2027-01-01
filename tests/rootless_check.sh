#!/bin/bash
# Checks which parts of rootless containers this machine supports. Run WITHOUT sudo.
if [ "$EUID" -eq 0 ]; then echo "Run this as a normal user, not root"; exit 1; fi
cd "$(dirname "$0")/.." || exit 1

say() { printf '%-52s %s\n' "$1" "$2"; }
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT

echo "Kernel: $(uname -r)"
for key in kernel.unprivileged_userns_clone user.max_user_namespaces kernel.apparmor_restrict_unprivileged_userns; do
    value=$(sysctl -n $key 2>/dev/null) && say "setting $key" "$value"
done
echo

out=$(unshare --user --map-root-user id -u 2>&1)
say "user namespace (root inside)" "$([ "$out" = 0 ] && echo OK || echo "NO: $out")"

out=$(unshare --user --map-root-user --mount --pid --fork --mount-proc ps aux 2>&1 | grep -c .)
say "mount + PID namespace + private /proc" "$([ "$out" -ge 1 ] && [ "$out" -le 3 ] && echo OK || echo "NO ($out lines)")"

mkdir -p "$t/upper" "$t/work" "$t/merged"
out=$(unshare --user --map-root-user --mount sh -c \
  "mount -t overlay overlay -o lowerdir=rootfs,upperdir=$t/upper,workdir=$t/work,userxattr $t/merged && ls $t/merged | head -3" 2>&1)
say "overlayfs without root (userxattr)" "$(grep -q bin <<< "$out" && echo OK || echo "NO: $(head -c 120 <<< "$out")")"

out=$(unshare --user --map-root-user --mount sh -c "mount -t tmpfs none $t/merged && echo ok" 2>&1)
say "mounting inside the namespace" "$([ "$out" = ok ] && echo OK || echo "NO: $out")"

cg="/sys/fs/cgroup$(cut -d: -f3 /proc/self/cgroup)"
say "your cgroup folder" "$cg"
say "  writable by you" "$([ -w "$cg/cgroup.subtree_control" ] && echo yes || echo no)"
say "  controllers available" "$(cat "$cg/cgroup.controllers" 2>/dev/null || echo none)"

say "newuidmap (for more than one user ID)" "$(command -v newuidmap > /dev/null && echo found || echo missing)"
say "subordinate IDs for you in /etc/subuid" "$(grep -c "^$USER:" /etc/subuid 2>/dev/null || echo 0)"
say "slirp4netns (network without root)" "$(command -v slirp4netns > /dev/null && echo found || echo missing)"
say "pasta (network without root)" "$(command -v pasta > /dev/null && echo found || echo missing)"
