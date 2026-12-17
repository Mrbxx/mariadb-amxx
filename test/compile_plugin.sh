#!/bin/sh
set -u
amxxpc_dir="$1" sma="$2" inc="$3" out="$4"
rm -f "$out"
log="$(cd "$amxxpc_dir" && ./amxxpc "$sma" -i"$inc" -i"$amxxpc_dir/include" -d0 -o"$out" 2>&1)"
rc=$?
printf '%s\n' "$log"
[ "$rc" -eq 0 ] && [ -s "$out" ] && ! printf '%s\n' "$log" | grep -qiE 'warning|error'
