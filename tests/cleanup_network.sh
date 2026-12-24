#!/bin/bash
# Removes leftover MiniContainer network rules and cables. Usage: sudo bash tests/cleanup_network.sh
iptables -w -t nat -S POSTROUTING | grep -- '-s 10\.200\.' | sed 's/^-A/-D/' |
    while read -r rule; do iptables -w -t nat $rule; done
iptables -w -S FORWARD | grep -E -- '-(i|o) vh[0-9a-f]{6} ' | sed 's/^-A/-D/' |
    while read -r rule; do iptables -w $rule; done
for link in $(ip -br link | awk '/^vh[0-9a-f]{6}/ {print $1}' | cut -d@ -f1); do
    ip link del "$link"
done
echo "network cleanup done"
