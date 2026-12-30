#!/usr/bin/env bash
# A separate xvfb-run with -noreset keeps the test mode across X client exits.
set -euo pipefail
export LC_ALL=C.UTF-8

skip() { echo "SKIP positive refresh: $*"; exit 0; }
fail() { echo "Positive refresh check failed: $*" >&2; exit 1; }

[[ $# == 2 ]] || fail "expected an archive and a fresh output directory"
archive=$1
out=$2
[[ -f "$archive" ]] || fail "missing archive $archive"
[[ ${MERIDIAN_PRIVATE_DISPLAY:-} == 1 && ${DISPLAY:-} =~ ^:[0-9]+([.][0-9]+)?$ ]] ||
    fail "requires a private local Xvfb display"

# Keep the 1600 by 1000 framebuffer. A 120.96 MHz clock divided by the
# horizontal and vertical totals (1920 * 1050) advertises exactly 60 Hz.
command -v xrandr >/dev/null || skip "xrandr is unavailable"
xrandr --newmode Meridian60 120.96 1600 1632 1696 1920 1000 1003 1009 1050 ||
    skip "Xvfb rejected a new timing mode"
xrandr --addmode screen Meridian60 || skip "Xvfb could not attach the mode to screen"
xrandr --output screen --mode Meridian60 || skip "Xvfb could not activate the mode"
modes=$(xrandr --current) || skip "unable to inspect the active mode"
printf '%s\n' "$modes"
awk '$1 == "Meridian60" && $2 ~ /^[0-9.]+\*/ && $2 + 0 > 0 { active = 1 }
     END { exit !active }' <<< "$modes" || skip "no active positive refresh on Meridian60"

# The full desktop checks are mandatory once the mode is active. In particular,
# a crashed presenter must never be mistaken for an unsupported display.
/usr/bin/python3 -B tests/linux-acceptance.py "$archive" --output "$out"
fallback=
for host in editor player; do
    log="$out/$host.log"
    [[ -s "$log" ]] || fail "missing $host log"
    if grep -Fq 'Meridian: SDL surface presentation' "$log"; then
        fallback="$fallback $host"
    elif ! grep -Fq 'Meridian: DXVK swap chain' "$log"; then
        fail "missing $host presentation marker"
    fi
done
[[ -z "$fallback" ]] || skip "desktop checks passed with SDL surface presentation for$fallback"
echo "PASS positive refresh with DXVK swap chains in both editor and player"
