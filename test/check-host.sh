#!/bin/sh
# check-host.sh: geiger-report against profiles recorded on a real A3000 (68060 at
# 50 MHz) with the exact binaries, maps and objects they were taken from.  Needs
# Python 3 and the toolchain's nm and objdump: NM=/path/to/m68k-amigaos-nm.
# Prints one line per check and "check-host: PASS"; exits non-zero on a failure.
#
# SPDX-License-Identifier: MIT
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
R="$HERE/../host/geiger-report"
NM=${NM:-m68k-amigaos-nm}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
cd "$HERE/data/a3000"
# --allow-unresolved: the maps name the toolchain's own start-up code and libnix
# members by absolute paths on the machine they were linked on.
G="python3 $R --nm $NM --allow-stale --allow-unresolved"
fail=0
check() {   # check <label> <command...>: the command must succeed
    label=$1; shift
    if "$@" > "$OUT/log" 2>&1; then echo "ok   $label"; else echo "FAIL $label"; tail -5 "$OUT/log"; fail=1; fi
}
refuse() {  # refuse <label> <command...>: the command must FAIL (a check that cannot fail proves nothing)
    label=$1; shift
    if "$@" > "$OUT/log" 2>&1; then echo "FAIL $label (accepted)"; fail=1; else echo "ok   $label"; fi
}
CHAINS="--expect-stack chain_leaf<chain_mid<chain_outer_a<main --expect-stack chain_leaf<chain_outer_b<main"

check "samples land in the right kernels, in proportion" \
    $G spin.prof --exe build/geigerspin --map build/geigerspin.map --objdir . --contain spin.ranges
check "frame-pointer stacks (CALLS=8)" \
    $G chain.prof --exe build/geigerchain --map build/geigerchain.map --objdir . $CHAINS
check "scanned stacks without frame pointers (CALLSCAN=24)" \
    $G scan.prof --exe build/geigerchain-nofp --map build/geigerchain-nofp.map --objdir . $CHAINS
check "every output is written" \
    $G chain.prof --exe build/geigerchain --map build/geigerchain.map --objdir . \
        --html "$OUT/p.html" --svg "$OUT/p.svg" --folded "$OUT/p.folded" --trace "$OUT/p.json"
check "the page carries the profile and the code view" python3 - "$OUT/p.html" <<'PY'
import json, re, sys
page = open(sys.argv[1]).read()
data = json.loads(re.search(r"const D=(\{.*?\});\s*//", page, re.S).group(1))
names = {f[0] for f in data["frames"]}
assert {"chain_leaf", "chain_mid", "chain_outer_a", "chain_outer_b", "main"} <= names, names
assert data["stacked"] and len(data["samp"]) == len(data["time"]) > 1000
assert "chain_leaf" in data["code"] and any(r[2] for r in data["code"]["chain_leaf"]["ins"])
PY
check "the SVG, folded stacks and trace are well formed" python3 - "$OUT" <<'PY'
import json, sys
d = sys.argv[1]
assert open(d + "/p.svg").read().startswith("<svg")
lines = open(d + "/p.folded").read().splitlines()
assert any(l.rsplit(" ", 1)[0].endswith("_chain_outer_a;_chain_mid;_chain_leaf") for l in lines), lines[:3]
json.load(open(d + "/p.json"))
PY
check "library names from the built-in table" python3 - "$HERE/../host/lvo-names.txt" <<'PY'
import sys
t = {(l.split()[0], int(l.split()[1])): l.split()[2] for l in open(sys.argv[1]) if not l.startswith("#")}
for k, v in {("exec.library", 516): "RawPutChar", ("exec.library", 426): "SumLibrary",
             ("dos.library", 78): "Rename", ("timer.device", 42): "AddTime",
             ("bsdsocket.library", 30): "socket"}.items():
    assert t.get(k) == v, (k, t.get(k), v)
PY

# The same checks must reject what is wrong.
python3 -c "
for l in open('spin.ranges'):
    f = l.split()
    print('range %s 0x%08x 0x%08x' % (f[1], int(f[2], 16) + 64, int(f[3], 16) + 64) if f[0] == 'range' else l.rstrip())
" > "$OUT/shifted.ranges"
refuse "kernels moved by 64 bytes are rejected" \
    $G spin.prof --exe build/geigerspin --map build/geigerspin.map --objdir . --contain "$OUT/shifted.ranges"
refuse "a wrong expected chain is rejected" \
    $G chain.prof --exe build/geigerchain --map build/geigerchain.map --objdir . \
        --expect-stack "chain_leaf<chain_outer_a<main"
refuse "a profile and the wrong executable are refused" \
    $G chain.prof --exe build/geigerspin --map build/geigerspin.map --objdir .

[ $fail -eq 0 ] && echo "check-host: PASS" || { echo "check-host: FAIL"; exit 1; }
