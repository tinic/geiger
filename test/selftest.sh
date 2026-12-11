#!/usr/bin/env bash
#
# Prove Geiger end to end in an emulator: both self-tests and CLICK, on one model.
#
#   test/selftest.sh -r RUNNER [-m MODEL] [-c CPU] [-t SECONDS]
#
# RUNNER runs an Amiga program under an emulator and leaves its DH0: in
# build/amiberry-testhd-$AMINETXDUO_RUN_TAG beside it; AmiNetXDuo's
# tools/amiberry-run.sh is one (with AMINETXDUO_KICKSTART set to a ROM the
# model boots).  Run it on more than one CPU, since the interrupt frame is
# what is being proved:
#
#   test/selftest.sh -r ../AmiNetXDuo/tools/amiberry-run.sh -m A500     68000
#   test/selftest.sh -r ../AmiNetXDuo/tools/amiberry-run.sh -m A1200    68020
#
# Needs `make` done first, and the toolchain's nm on PATH (or NM=).  Ends with
# the verdicts from geiger-report and the click count, and exits non-zero if
# any fails.
#
# SPDX-License-Identifier: MIT

set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BIN="$HERE/build"
REPORT="$HERE/host/geiger-report"
NM=${NM:-m68k-amigaos-nm}
RUNNER=""
MODEL=A1200
CPU=""
TIMEOUT=600

while getopts "r:m:c:t:" opt; do
    case "$opt" in
        r) RUNNER="$OPTARG" ;;
        m) MODEL="$OPTARG" ;;
        c) CPU="$OPTARG" ;;
        t) TIMEOUT="$OPTARG" ;;
        *) echo "usage: $0 -r runner [-m model] [-c cpu] [-t seconds]" >&2; exit 2 ;;
    esac
done
[ -n "$RUNNER" ] && [ -x "$RUNNER" ] || {
    echo "give the emulator runner with -r (e.g. AmiNetXDuo's tools/amiberry-run.sh)" >&2
    exit 2
}
for f in Geiger geigerspin geigerspin.map geigerchain geigerchain.map; do
    [ -f "$BIN/$f" ] || { echo "missing build/$f: run make first" >&2; exit 2; }
done

RUNROOT=$(cd "$(dirname "$RUNNER")/.." && pwd)
fail=0
# --allow-stale: the binaries were built moments ago and the profile is
# theirs, but an emulated machine without a battery clock dates it 1978,
# which the report's age check would refuse.  Per-model run tags, so runs on
# two models do not overwrite each other's DH0:.
run() {     # run <tag> <geiger args>: the profile lands in the runner's DH0
    tag=$1; shift
    echo "==> Geiger $* under $MODEL${CPU:+ (CPU $CPU)}"
    AMINETXDUO_RUN_TAG=$tag-$MODEL "$RUNNER" -t "$TIMEOUT" -m "$MODEL" ${CPU:+-c "$CPU"} \
        -a "$*" "$BIN/Geiger" "$BIN/geigerspin" "$BIN/geigerchain" > /dev/null
    echo "$RUNROOT/build/amiberry-testhd-$tag-$MODEL"
}

HD=$(run geiger-spin "OUT=DH0:spin.prof DH0:geigerspin RANGES=DH0:spin.ranges" | tail -1)
"${PYTHON:-python3}" "$REPORT" "$HD/spin.prof" --nm "$NM" --exe "$BIN/geigerspin" \
    --map "$BIN/geigerspin.map" --objdir "$HERE" --allow-unresolved --allow-stale \
    --contain "$HD/spin.ranges" | tail -1 || fail=1

HD=$(run geiger-chain "CALLS=8 OUT=DH0:chain.prof DH0:geigerchain N=20000" | tail -1)
"${PYTHON:-python3}" "$REPORT" "$HD/chain.prof" --nm "$NM" --exe "$BIN/geigerchain" \
    --map "$BIN/geigerchain.map" --objdir "$HERE" --allow-unresolved --allow-stale \
    --expect-stack 'chain_leaf<chain_mid<chain_outer_a<main' \
    --expect-stack 'chain_leaf<chain_outer_b<main' | grep '^stacks:' || fail=1

# CLICK: the sampling must not change (the same --contain verdict), and the
# clicks must be the busy samples at the stated odds: N near B/K, within a
# quarter.  Geiger prints "N clicks for B busy samples, one chance in K each".
HD=$(run geiger-click "CLICK OUT=DH0:spin.prof DH0:geigerspin RANGES=DH0:spin.ranges" | tail -1)
"${PYTHON:-python3}" "$REPORT" "$HD/spin.prof" --nm "$NM" --exe "$BIN/geigerspin" \
    --map "$BIN/geigerspin.map" --objdir "$HERE" --allow-unresolved --allow-stale \
    --contain "$HD/spin.ranges" | tail -1 || fail=1
"${PYTHON:-python3}" - "$HD/stdout.txt" <<'EOF' || fail=1
import re, sys
m = re.search(r"(\d+) clicks for (\d+) busy samples, one chance in (\d+)", open(sys.argv[1], errors="replace").read())
if not m:
    sys.exit("click: FAIL, Geiger printed no click count")
n, b, k = map(int, m.groups())
want = b / k
ok = b >= 1000 and abs(n - want) <= want / 4
print("click: %s, %d clicks for %d busy samples, %.0f expected at 1 in %d" % ("PASS" if ok else "FAIL", n, b, want, k))
sys.exit(0 if ok else 1)
EOF

[ $fail -eq 0 ] && echo "selftest: PASS" || { echo "selftest: FAIL"; exit 1; }
