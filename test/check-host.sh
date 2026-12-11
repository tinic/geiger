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
# python3 on Linux and macOS; a Windows install is usually just "python".
PY=${PYTHON:-$(command -v python3 || command -v python || echo python3)}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
cd "$HERE/data/a3000"
# --allow-unresolved: the maps name the toolchain's own start-up code and libnix
# members by absolute paths on the machine they were linked on.
G="$PY $R --nm $NM --allow-stale --allow-unresolved"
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
check "the page carries the profile and the code view" "$PY" - "$OUT/p.html" <<'PY'
import json, re, sys
page = open(sys.argv[1], encoding="utf-8").read()
data = json.loads(re.search(r"const D=(\{.*?\});\s*//", page, re.S).group(1))
names = {f[0] for f in data["frames"]}
assert {"chain_leaf", "chain_mid", "chain_outer_a", "chain_outer_b", "main"} <= names, names
assert data["stacked"] and len(data["samp"]) == len(data["time"]) > 1000
assert "chain_leaf" in data["code"] and any(r[2] for r in data["code"]["chain_leaf"]["ins"])
PY
# The page in a real browser: clicks, keys, search, the timeline, the address.
CHROME=${CHROME:-$(command -v chromium || command -v chromium-browser || command -v google-chrome || command -v google-chrome-stable || true)}
for c in "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" \
         "/c/Program Files/Google/Chrome/Application/chrome.exe" \
         "/c/Program Files (x86)/Google/Chrome/Application/chrome.exe"; do
    [ -z "$CHROME" ] && [ -f "$c" ] && CHROME=$c
done
winpath() {   # Node and Chrome on Windows take C:\ paths, not MSYS ones
    if command -v cygpath > /dev/null; then cygpath -w "$1"; else echo "$1"; fi
}
if [ -n "$CHROME" ] && command -v node > /dev/null; then
    check "the page works in a browser (headless Chrome)" \
        node "$(winpath "$HERE/viewer-test.mjs")" "$(winpath "$CHROME")" "$(winpath "$OUT/p.html")" chain_leaf
    # The same profile marked as taken on Emu68 (header: grain 0, Emu68 1).
    "$PY" -c "import struct,sys; b=bytearray(open('chain.prof','rb').read()); struct.pack_into('>2L', b, 120, 0, 1); open(sys.argv[1],'wb').write(b)" "$OUT/emu.prof"
    $G "$OUT/emu.prof" --exe build/geigerchain --map build/geigerchain.map --objdir . --html "$OUT/emu.html" > /dev/null 2>&1
    check "an Emu68 page shows the block view (headless Chrome)" \
        node "$(winpath "$HERE/viewer-test.mjs")" "$(winpath "$CHROME")" "$(winpath "$OUT/emu.html")" chain_leaf
else
    echo "skip the page works in a browser (no node, or no Chrome; CHROME=path)"
fi
check "the SVG, folded stacks and trace are well formed" "$PY" - "$OUT" <<'PY'
import json, sys
d = sys.argv[1]
assert open(d + "/p.svg", encoding="utf-8").read().startswith("<svg")
lines = open(d + "/p.folded", encoding="utf-8").read().splitlines()
assert any(l.rsplit(" ", 1)[0].endswith("_chain_outer_a;_chain_mid;_chain_leaf") for l in lines), lines[:3]
json.load(open(d + "/p.json", encoding="utf-8"))
PY
check "library names from the built-in table" "$PY" - "$HERE/../host/lvo-names.txt" <<'PY'
import sys
t = {(l.split()[0], int(l.split()[1])): l.split()[2] for l in open(sys.argv[1]) if not l.startswith("#")}
for k, v in {("exec.library", 516): "RawPutChar", ("exec.library", 426): "SumLibrary",
             ("dos.library", 78): "Rename", ("timer.device", 42): "AddTime",
             ("bsdsocket.library", 30): "socket"}.items():
    assert t.get(k) == v, (k, t.get(k), v)
PY

# For agents: the guide, JSON, one function, a diff.
check "--guide explains the JSON fields" sh -c "$PY $R --guide | grep -q 'geiger-report/1'"
$G chain.prof --exe build/geigerchain --map build/geigerchain.map --objdir . \
    --json - --function chain_mid --diff chain.prof > "$OUT/r.json" 2>"$OUT/r.txt" || true
check "--json carries the ranking, call graph, function, diff and next steps" "$PY" - "$OUT/r.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema"] == "geiger-report/1" and d["status"] == "ok" and d["exit_code"] == 0, d.get("status")
assert d["functions"][0]["name"] == "chain_leaf" and d["functions"][0]["total"] >= d["functions"][0]["self"]
assert d["run"]["stacks"] == "frame-pointer" and d["run"]["samples"] > 1000
assert d["function"]["name"] == "chain_mid"
assert [c["name"] for c in d["function"]["callers"]] == ["chain_outer_a"], d["function"]["callers"]
assert [c["name"] for c in d["function"]["callees"]] == ["chain_leaf"], d["function"]["callees"]
assert all(r["delta_ms"] == 0 for r in d["diff"]["functions"])      # a profile against itself
assert any("--html" in argv for argv in d["next"])
PY
check "the text report ends with the next steps" grep -q "^next: the same command" "$OUT/r.txt"
refuse "--function with no such function fails" \
    $G chain.prof --exe build/geigerchain --map build/geigerchain.map --objdir . --function no_such_fn
"$PY" $R --nm $NM chain.prof --exe build/geigerspin --map build/geigerspin.map --objdir . \
    --allow-stale --json - > "$OUT/refused.json" 2>/dev/null || true
check "a refusal is still valid JSON, with its reason" "$PY" - "$OUT/refused.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["status"] == "refused" and d["exit_code"] == 2, d
assert d["quality"]["warnings"][-1]["code"].startswith("refused-"), d["quality"]["warnings"]
PY
$G chain.prof --exe build/geigerchain --map build/geigerchain.map --objdir . \
    --timeline 4 --json "$OUT/t.json" > /dev/null 2>&1 || true
check "--timeline slices cover every sample" "$PY" - "$OUT/t.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert len(d["timeline"]) == 4 and sum(s["samples"] for s in d["timeline"]) == d["run"]["samples"]
assert d["timeline"][1]["top"][0]["name"] == "chain_leaf", d["timeline"][1]
PY
# rate100.prof: geigerchain at RATE=100 on the A3000, whose display runs NTSC
# long frames (lines 0-262).  The Geiger that took it called that a 312-line
# frame, so the run read 19% long and the surplus as "15% unsampled".  The
# report corrects the frame from the samples: 313 samples at 100 Hz is 3.1 s.
$G rate100.prof --json "$OUT/r100.json" > /dev/null 2>&1 || true
check "an NTSC frame mislabelled as PAL is corrected from the samples" "$PY" - "$OUT/r100.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["quality"]["unsampled_pct"] < 3.0, d["quality"]
assert 3.0 < d["run"]["duration_s"] < 3.3, d["run"]
assert any(w["code"] == "frame-corrected" for w in d["quality"]["warnings"])
PY

# Broken input ends in exit code 2 and a reason, never a traceback, and with
# --json still in a JSON document.
check "truncated, corrupt and foreign profiles are refused cleanly" "$PY" - "$R" <<'PY'
import json, os, struct, subprocess, sys, tempfile
R = sys.argv[1]
src = open("chain.prof", "rb").read()
def hdr(i, v):
    b = bytearray(src); b[i * 4:i * 4 + 4] = struct.pack(">L", v); return bytes(b)
cases = {"empty": b"", "header only": src[:128], "cut at 200": src[:200],
         "one byte short": src[:-1], "one byte long": src + b"\0",
         "version 99": hdr(1, 99), "rate 0": hdr(3, 0), "rate huge": hdr(3, 0xffffffff),
         "colour clock 0": hdr(19, 0), "more stored than taken": hdr(5, 0xffffffff),
         "random": os.urandom(4096), "text": b"not a profile\n" * 50,
         "channel 4": hdr(21, 4)}
with tempfile.TemporaryDirectory() as d:
    for name, data in cases.items():
        f = os.path.join(d, "x.prof")
        open(f, "wb").write(data)
        p = subprocess.run([sys.executable, R, f, "--allow-stale", "--json", "-"],
                           capture_output=True, text=True)
        assert p.returncode == 2, (name, p.returncode, p.stderr[-200:])
        assert "Traceback" not in p.stderr, (name, p.stderr[-300:])
        doc = json.loads(p.stdout)
        assert doc["status"] == "error" and doc["quality"]["warnings"], (name, doc)
PY
head -c 700 build/geigerchain > "$OUT/cut.exe"
refuse "a truncated executable is refused" \
    $G chain.prof --exe "$OUT/cut.exe"

# A stripped program: functions are found from its own calls.  The boundaries
# must be the real ones, so strip geigerchain and compare with its symbols.
STRIP=${NM%nm}strip
if "$STRIP" -o "$OUT/chain-stripped" build/geigerchain 2>/dev/null; then
    $G chain.prof --exe "$OUT/chain-stripped" --json "$OUT/stripped.json" > /dev/null 2>&1 || true
    check "a stripped program is named by its call targets, at the real entries" "$PY" - "$OUT/stripped.json" "$NM" <<'PY'
import json, subprocess, sys
d = json.load(open(sys.argv[1]))
assert d["status"] == "ok", d["status"]
assert any(w["code"] == "call-targets" for w in d["quality"]["warnings"])
syms = {}
for line in subprocess.run([sys.argv[2], "build/geigerchain"], capture_output=True, text=True).stdout.splitlines():
    f = line.split()
    if len(f) == 3 and f[1] in "tT":
        syms[f[2].lstrip("_")] = int(f[0], 16)
top = d["functions"][0]["name"]
assert top == "sub_%x" % syms["chain_leaf"], (top, hex(syms["chain_leaf"]))
callers = {c["name"] for c in d["callgraph"]["sub_%x" % syms["chain_leaf"]]["callers"]}
assert callers == {"sub_%x" % syms["chain_mid"], "sub_%x" % syms["chain_outer_b"]}, callers
PY
else
    echo "skip a stripped program (no $STRIP)"
fi
check "hunk layouts other than GCC's are named per hunk; call targets need relocations" "$PY" - "$R" <<'PY'
import importlib.machinery, importlib.util, os, struct, sys, tempfile
loader = importlib.machinery.SourceFileLoader("gr", sys.argv[1])
spec = importlib.util.spec_from_loader("gr", loader); gr = importlib.util.module_from_spec(spec); loader.exec_module(gr)
# code0: BSR.W to $10, JSR abs.l $20 (relocated into hunk 0), "ab" text (a BSR.B
# lookalike), JSR abs.l $30 with no relocation; code1: BSR.W to itself +4.
c0 = bytearray(64)
struct.pack_into(">HH", c0, 0, 0x6100, 0x0e)            # at 0: BSR.W -> 2+14 = 16
struct.pack_into(">HL", c0, 4, 0x4EB9, 0x20)            # at 4: JSR $20, relocated
struct.pack_into(">BB", c0, 10, 0x61, 0x62)             # "ab": not a call
struct.pack_into(">HL", c0, 12, 0x4EB9, 0x30)           # JSR $30, NOT relocated
c1 = bytearray(8); struct.pack_into(">HH", c1, 0, 0x6100, 0x02)
def hunk(kind, data): return struct.pack(">LL", kind, len(data) // 4) + bytes(data)
blob = struct.pack(">LLLLL", 0x3F3, 0, 3, 0, 2) + struct.pack(">3L", 16, 2, 1)
blob += hunk(0x3E9, c0) + struct.pack(">LLLL", 0x3EC, 1, 0, 6) + struct.pack(">L", 0) + struct.pack(">L", 0x3F2)
blob += hunk(0x3E9, c1) + struct.pack(">L", 0x3F2)
blob += struct.pack(">LL", 0x3EA, 1) + b"\0" * 4 + struct.pack(">L", 0x3F2)
with tempfile.NamedTemporaryFile(delete=False) as fh:
    fh.write(blob)
try:
    assert gr.hunk_sizes(fh.name) == [64, 8, 4]
    h = gr.parse_hunks(fh.name)
    assert gr.section_names(h) == ["code0", "code1", "data2"], gr.section_names(h)
    # One code hunk: nm's names stay, an extra hunk gets its own (GCC's
    # second BSS in AmiQuake).  Renaming all of them lost the map's symbols.
    k = lambda *kinds: [{"kind": x} for x in kinds]
    assert gr.section_names(k("code", "data", "bss", "bss")) == [".text", ".data", ".bss", "bss3"]
    assert gr.section_names(k("code", "data", "data", "bss")) == [".text", ".data", "data2", ".bss"]
    assert gr.call_targets(h[0]["data"], h[0]["relocs"], 0) == [0x10, 0x20], gr.call_targets(h[0]["data"], h[0]["relocs"], 0)
    assert gr.call_targets(h[1]["data"], h[1]["relocs"], 1) == [4]
finally:
    os.unlink(fh.name)
PY

# vbcc: another compiler, another hunk layout, BSR.S calls, $3F7 relocations.
V=../a1200-emu-vbcc
check "vbcc -g: names from the symbol hunk, scanned stacks on the right chains" \
    $G $V/geigerchain-vbccg.prof --exe $V/geigerchain-vbccg $CHAINS
$G $V/geigerchain-vbcc.prof --exe $V/geigerchain-vbcc --function sub_3d4 --json "$OUT/vbcc.json" > /dev/null 2>&1 || true
check "vbcc stripped: functions found at the real entries, callers included" "$PY" - "$OUT/vbcc.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
# The -g build's symbols: chain_leaf $3d4, chain_mid $410, chain_outer_b $430.
assert d["functions"][0]["name"] == "sub_3d4", d["functions"][0]
callers = {c["name"] for c in d["callgraph"]["sub_3d4"]["callers"]}
assert callers == {"sub_410", "sub_430"}, callers
# The code view of a non-GCC layout, disassembled from the hunk's own bytes.
ins = d["function"]["instructions"]
assert ins and all(0x3d4 <= int(i["offset"], 16) < 0x410 for i in ins), ins[:3]
PY

check "return addresses after BSR.L and indexed JSR; one hunk reader for every layout" "$PY" - "$R" <<'PY'
import importlib.machinery, importlib.util, os, struct, sys, tempfile
loader = importlib.machinery.SourceFileLoader("gr", sys.argv[1])
spec = importlib.util.spec_from_loader("gr", loader); gr = importlib.util.module_from_spec(spec); loader.exec_module(gr)
code = struct.pack(">Hl", 0x61FF, 0x100) + struct.pack(">HH", 0x4EB0, 0x0000) + struct.pack(">HH", 0x4EBB, 0x0800)
assert gr.call_target(code, 0, 6) == (True, 0x102)          # bsr.l, 68020+
assert gr.call_target(code, 6, 10) == (True, None)          # jsr 0(a0,d0.w)
assert gr.call_target(code, 10, 14) == (True, None)         # jsr 0(pc,d0.l)
assert gr.call_target(code, 0, 4) == (False, None)
# HUNK_NAME, a RELOC32SHORT hunk, then a second code hunk: the reader the
# stack check used stopped at the short relocations and lost code1.
c0 = struct.pack(">HL", 0x4EB9, 0) + b"\x4e\x75"          # jsr abs.l 0; rts
c1 = b"\x4e\x71\x4e\x75"
blob = struct.pack(">LLLLLLL", 0x3F3, 0, 2, 0, 1, len(c0) // 4, len(c1) // 4)
blob += struct.pack(">LL", 0x3E8, 1) + b"main"
blob += struct.pack(">LL", 0x3E9, len(c0) // 4) + c0
blob += struct.pack(">L", 0x3FC) + struct.pack(">HHHH", 1, 0, 2, 0) + struct.pack(">L", 0x3F2)
blob += struct.pack(">LL", 0x3E9, len(c1) // 4) + c1 + struct.pack(">L", 0x3F2)
with tempfile.NamedTemporaryFile(delete=False) as fh:
    fh.write(blob)
try:
    assert gr.hunk_sizes(fh.name) == [8, 4]
    assert sorted(gr.hunk_code(fh.name)) == [0, 1], gr.hunk_code(fh.name)
    assert gr.parse_hunks(fh.name)[0]["relocs"] == {2: 0}
finally:
    os.unlink(fh.name)
PY

check "a CIA profile (channel ~0) is read; --phase slices its own times" "$PY" - "$R" <<'PY'
import importlib.machinery, importlib.util, json, os, struct, subprocess, sys, tempfile
R = sys.argv[1]
loader = importlib.machinery.SourceFileLoader("gr", R)
spec = importlib.util.spec_from_loader("gr", loader); gr = importlib.util.module_from_spec(spec); loader.exec_module(gr)
src = bytearray(open("chain.prof", "rb").read())
H = struct.unpack_from(">28L", src, 0)
struct.pack_into(">L", src, 21 * 4, 0xFFFFFFFF)                 # CIA, as v2/v3 wrote
# The "run" mark moves to sample 800, and sample 800 becomes a copy of sample 5.
sizes = [(10, 8), (11, 40), (12, 8)]
marks = 128 + sum(H[i] * n for i, n in sizes)
assert src[marks + 4:marks + 7] == b"run", src[marks:marks + 12]
struct.pack_into(">L", src, marks, 800)
samples = marks + H[13] * 32 + H[15] * 44 + H[16] * 32 + H[17] * 12
src[samples + 800 * 16:samples + 801 * 16] = src[samples + 5 * 16:samples + 6 * 16]
with tempfile.TemporaryDirectory() as d:
    f = os.path.join(d, "x.prof")
    open(f, "wb").write(src)
    p = subprocess.run([sys.executable, R, f, "--allow-stale", "--allow-unresolved",
                        "--phase", "run", "--json", "-"], capture_output=True, text=True)
    doc = json.loads(p.stdout)
    assert doc["status"] == "ok", (doc["status"], p.stderr[-300:])
    g = gr.Geiger(f)
    t = g.unwrap()
    want = g.us(t[-1] - t[800]) / 1e6
    assert abs(doc["run"]["duration_s"] - want) < 0.002, (doc["run"]["duration_s"], want)
PY

# idle-060.prof: SYSTEM on an idle A3000 with 68060.library, whose idle loop is
# its own STOP #$2000 (68060.library+$804), not exec's.  Counting only exec's
# as idle read 91% of an idle machine as 68060.library "work".
"$PY" $R --nm $NM idle-060.prof --allow-stale --json "$OUT/idle.json" > /dev/null 2>&1 || true
check "the CPU support library's STOP counts as idle" "$PY" - "$OUT/idle.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["status"] == "ok", d["status"]          # a SYSTEM profile, no --allow-*
assert d["quality"]["idle_pct"] > 85.0, d["quality"]
PY

check "the code view reads any hunk file it is given (as for --lib libraries)" "$PY" - "$R" "$NM" <<'PY'
import importlib.machinery, importlib.util, subprocess, sys
loader = importlib.machinery.SourceFileLoader("gr", sys.argv[1])
spec = importlib.util.spec_from_loader("gr", loader); gr = importlib.util.module_from_spec(spec); loader.exec_module(gr)
syms = {}
for line in subprocess.run([sys.argv[2], "build/geigerchain"], capture_output=True, text=True).stdout.splitlines():
    f = line.split()
    if len(f) == 3 and f[1] in "tT":
        syms[f[2]] = int(f[0], 16)
lo, hi = syms["_chain_leaf"], syms["_chain_mid"]
per = {("_chain_leaf", lo, hi): {lo + 4: 7}}       # the instruction after link.w
got = gr.image_code(per, "build/geigerchain", sys.argv[2], "build/geigerchain.map", ".",
                    60, 700, False, None)
ins = got["_chain_leaf"]["ins"]
assert ins and all(lo <= int(i[0], 16) < hi for i in ins), ins[:3]
assert sum(i[2] for i in ins) == 7, ins
PY

check "Emu68: samples are grouped into the blocks they mark" "$PY" - "$R" <<'PY'
import importlib.machinery, importlib.util, sys
loader = importlib.machinery.SourceFileLoader("gr", sys.argv[1])
spec = importlib.util.spec_from_loader("gr", loader); gr = importlib.util.module_from_spec(spec); loader.exec_module(gr)
ins = [["10", "movel d0,d1", 5, "a.c:1"], ["12", "addql #1,d0", 0, "a.c:2"],
       ["14", "bnes 0x10", 0, "a.c:2"],                       # a branch ends the block
       ["16", "movel d1,d2", 0, "a.c:3"],                     # unsampled: no entry here
       ["18", "rts", 3, "a.c:4"],
       ["1a", "nop", 0, ""], ["1c", "nop", 0, ""], ["1e", "nop", 2, "a.c:5"],
       ["20", "nop", 0, ""], ["22", "nop", 0, ""]]
b = gr.emu68_blocks(ins)
assert [(x["start"], x["end"], x["samples"]) for x in b] == [("10", "14", 5), ("18", "18", 3), ("1e", "22", 2)], b
assert b[0]["lines"] == ["a.c:1", "a.c:2"]
b2 = gr.emu68_blocks(ins, grain=2)                           # depth 2: the last block stops early
assert ("1e", "20", 2) in [(x["start"], x["end"], x["samples"]) for x in b2], b2
PY

check "a CALLSCAN too shallow to reach the return address is reported" "$PY" - "$R" "$NM" <<'PY'
import json, os, struct, subprocess, sys, tempfile
R, NM = sys.argv[1], sys.argv[2]
def notes(f, exe):
    p = subprocess.run([sys.executable, R, f, "--nm", NM, "--exe", "build/" + exe, "--map", "build/%s.map" % exe,
                        "--objdir", ".", "--allow-stale", "--allow-unresolved", "--json", "-"],
                       capture_output=True, text=True)
    doc = json.loads(p.stdout)
    assert doc["status"] == "ok", (f, doc["quality"]["warnings"])   # an error is not "no warning"
    return [w["code"] for w in doc["quality"]["warnings"]]
assert "callscan-shallow" not in notes("scan.prof", "geigerchain-nofp")
assert "callers-missing" not in notes("chain.prof", "geigerchain")
# The same profile with every stack word replaced by one that is no return
# address: what a scan that stops above the return address records.
src = bytearray(open("scan.prof", "rb").read())
H = struct.unpack_from(">28L", src, 0); depth = struct.unpack_from(">L", src, 112)[0]
n = H[5] * depth * 4
src[len(src) - n:] = struct.pack(">L", 0x40) * (n // 4)
with tempfile.TemporaryDirectory() as d:
    f = os.path.join(d, "shallow.prof"); open(f, "wb").write(src)
    got = notes(f, "geigerchain-nofp")
    assert "callscan-shallow" in got, got
PY

check "time in a CPU support library is charged to the program instruction that trapped" "$PY" - "$R" "$NM" <<'PY'
import importlib.machinery, importlib.util, json, os, struct, subprocess, sys, tempfile
R, NM = sys.argv[1], sys.argv[2]
loader = importlib.machinery.SourceFileLoader("gr", R)
spec = importlib.util.spec_from_loader("gr", loader); gr = importlib.util.module_from_spec(spec); loader.exec_module(gr)
p = gr.Geiger("chain.prof")
res = gr.Resolver(p, None, {}, [], NM)
leaf = None
for line in subprocess.run([NM, "build/geigerchain"], capture_output=True, text=True).stdout.splitlines():
    f = line.split()
    if len(f) == 3 and f[2] == "_chain_leaf":
        leaf = p.segs[0][0] + int(f[0], 16) + 8          # run-time address, inside the leaf
picked = [k for k, s in enumerate(p.samples)
          if s[1] & 0x2000 and s[1] != 0x2000 and res.resolve(s[0])[1] in gr.TRAP_MODULES]
assert picked, "no supervisor sample in a CPU support library"
# A format-0 frame at the top of the supervisor stack: SR $0000, the PC, $0000.
frame = struct.unpack(">2L", struct.pack(">HLH", 0x0000, leaf, 0x0000))
blob = bytearray(open("chain.prof", "rb").read())
depth = p.stack_depth; stk = len(blob) - p.stored * depth * 4
for k in picked:
    struct.pack_into(">4L", blob, stk + k * depth * 4, 0, 0, *frame)
with tempfile.TemporaryDirectory() as d:
    f = os.path.join(d, "trap.prof"); open(f, "wb").write(blob)
    out = subprocess.run([sys.executable, R, f, "--nm", NM, "--exe", "build/geigerchain",
                          "--map", "build/geigerchain.map", "--objdir", ".", "--allow-stale",
                          "--allow-unresolved", "--json", "-"], capture_output=True, text=True).stdout
    doc = json.loads(out)
    assert doc["status"] == "ok", doc["quality"]["warnings"]
    rows = [(k, v) for k, v in doc["callgraph"].items() if k.startswith("68060.library")]
    assert rows and any(c["name"] == "chain_leaf" for c in rows[0][1]["callers"]), rows
    fn = subprocess.run([sys.executable, R, f, "--nm", NM, "--exe", "build/geigerchain",
                         "--map", "build/geigerchain.map", "--objdir", ".", "--allow-stale",
                         "--allow-unresolved", "--function", rows[0][0], "--json", "-"],
                        capture_output=True, text=True).stdout
    trapped = json.loads(fn)["function"]["trapped_at"]
    assert trapped and trapped[0]["function"] == "chain_leaf" and trapped[0]["insn"], trapped
# Without a frame (the profile as recorded) there is no such caller.
assert gr.trap_frame([0, 0, 0, 0]) is None
assert gr.trap_frame([0, 0, 0x20000000, 0x10000000]) is None     # supervisor SR: not user code
# A format-2 frame (12 bytes: SR, PC, format word, address) whose address
# ends in a word with a 0 nibble must not be read as a format-0 frame.
f2 = struct.unpack(">4L", struct.pack(">LHLHL", 0, 0x0004, 0x08001234, 0x202C, 0x08001230))
assert gr.trap_frame(list(f2)) == 0x08001234, hex(gr.trap_frame(list(f2)) or 0)
PY

# The same checks must reject what is wrong.
"$PY" -c "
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

# A map whose program code came from LTO partitions that GCC deleted: the
# warning names them and says how to keep them (-save-temps on the link).
sed 's|build/obj/geigerchain\.o|build/geigerchain.ltrans0.ltrans.o|' build/geigerchain.map > "$OUT/lto.map"
$G chain.prof --exe build/geigerchain --map "$OUT/lto.map" --objdir . > "$OUT/log" 2>&1
if grep -q "geigerchain.ltrans0.ltrans.o" "$OUT/log" && grep -q "LINK command has -save-temps" "$OUT/log"
then echo "ok   deleted LTO partitions are named, with the -save-temps fix"
else echo "FAIL deleted LTO partitions: no -save-temps advice"; fail=1; fi

[ $fail -eq 0 ] && echo "check-host: PASS" || { echo "check-host: FAIL"; exit 1; }
