#!/bin/bash
# Shows the system calls a command makes and which of them the strict profile would refuse.
# Needs strace (sudo apt install strace). It traces the command on the host, so it is a close
# approximation of what happens inside the container, not an exact copy.
# Usage: bash scripts/trace_syscalls.sh <command> [args...]
profile="$(dirname "$0")/../profiles/strict.txt"
trace=$(mktemp); used=$(mktemp); allowed=$(mktemp)
strace -f -qq -o "$trace" "$@" > /dev/null 2>&1
sed -E 's/^[0-9]+ +//; s/^([a-z_0-9]+)\(.*/\1/' "$trace" | grep -E '^[a-z_0-9]+$' | sort -u > "$used"
sed 's/#.*//' "$profile" | tr -d ' \t' | grep . | sort -u > "$allowed"
echo "System calls used: $(wc -l < "$used")"
echo "Not allowed by the strict profile:"
comm -23 "$used" "$allowed" | sed 's/^/  /'
rm -f "$trace" "$used" "$allowed"
