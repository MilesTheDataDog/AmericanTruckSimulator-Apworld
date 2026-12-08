#!/usr/bin/env python3
"""Measure how machine code moves between builds, using this plugin's own history.

We cannot ship or download amtrucks.exe, so this uses a stand-in that has real
history: ats_archipelago.dll compiled at several past commits.  For a few
landmark store instructions it reports, per pair of consecutive builds:

  * how far the instruction moved (the RVA delta),
  * how much of the 128 bytes around it stayed identical,
  * whether ats_address_finder's signature matcher (the same algorithm and
    thresholds the DLL uses) found it in the newer build, declined, or erred.

Needs the MinGW cross compiler (x86_64-w64-mingw32-g++ / -objdump) and git.

    python tools/signature_experiment.py --out /tmp/sigexp 8733624 d27d5ee ea3d37e 2f109bc 4387266 f8444d7 dfeea3c

Result on those commits (Dec 2026): RVA deltas +0x1f..+0x826a with no pattern;
surrounding code 81-95% identical except where the function itself was
rewritten; 9 of 12 predictions correct, 3 declined, 0 wrong.
"""
import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ats_address_finder as finder  # noqa: E402

REPO = Path(__file__).resolve().parent.parent
SRC = "plugin/src/ats_archipelago.cpp"
# Source lines that compile to a memory store in every version tested.
LANDMARKS = {
    "struct-field store": "ctx->Dr1 = 0;",
    "global store (RIP-relative)": "g_prev_city_count = count;",
}


def build(commit, out):
    d = out / commit
    d.mkdir(parents=True, exist_ok=True)
    cpp = d / "a.cpp"
    cpp.write_text(subprocess.run(["git", "show", f"{commit}:{SRC}"], cwd=REPO,
                                  capture_output=True, text=True, check=True).stdout)
    dll = d / "a.dll"
    if not dll.exists():
        subprocess.run(["x86_64-w64-mingw32-g++", "-std=c++17", "-O2", "-g", "-shared",
                        "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX",
                        f"-I{REPO}/plugin/vendor/scs_sdk/include", f"-I{REPO}/plugin/vendor",
                        f"-I{REPO}/plugin/src", str(cpp), "-o", str(dll),
                        "-static-libgcc", "-static-libstdc++", "-lshell32"], check=True)
    return cpp, dll


def landmark_rva(cpp, dll, needle):
    """RVA of the first memory-store instruction generated for the needle's line."""
    lines = {i + 1 for i, l in enumerate(cpp.read_text().splitlines()) if needle in l}
    d = dll.read_bytes()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    base = struct.unpack_from("<Q", d, pe + 24 + 24)[0]
    dis = subprocess.run(["x86_64-w64-mingw32-objdump", "-d", "-l", str(dll)],
                         capture_output=True, text=True, check=True).stdout
    cur = None
    for l in dis.splitlines():
        m = re.match(r"^(\S+):(\d+)( \(discriminator \d+\))?$", l)
        if m:
            cur = int(m.group(2)) if m.group(1).endswith("a.cpp") else None
            continue
        m = re.match(r"^\s+([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$", l)
        if m and cur in lines and "mov" in m.group(3) and re.search(r",\S*\(", m.group(3)):
            return int(m.group(1), 16) - base
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True, help="scratch directory for the builds")
    ap.add_argument("commits", nargs="+", help="plugin commits, oldest first")
    args = ap.parse_args()
    out = Path(args.out)

    builds = []
    for c in args.commits:
        cpp, dll = build(c, out)
        _fp, secs = finder.read_pe(dll)
        va, text = secs[0]
        builds.append((c, va, text, {k: landmark_rva(cpp, dll, n) for k, n in LANDMARKS.items()}))

    tally = {"correct": 0, "declined": 0, "wrong": 0}
    for name in LANDMARKS:
        print(f"\n== {name}")
        for (c1, va1, t1, L1), (c2, va2, t2, L2) in zip(builds, builds[1:]):
            r1, r2 = L1[name], L2[name]
            if r1 is None or r2 is None:
                print(f"  {c1}->{c2}: landmark not found")
                continue
            o1, o2 = r1 - va1, r2 - va2
            ctx_old, ctx_new = t1[o1 - 64:o1 + 64], t2[o2 - 64:o2 + 64]
            pos, best, runner = finder.find_signature(t2, ctx_old, 64)
            if not finder.accepted(pos, best, runner):
                verdict = "declined"
            else:
                verdict = "correct" if pos == o2 else "wrong"
            tally[verdict] += 1
            print(f"  {c1}->{c2}: moved {r2 - r1:+#x}  context {finder.similarity(ctx_old, ctx_new):.0%} identical  "
                  f"match {best:.0%} vs {runner:.0%}  -> {verdict}")
    print(f"\n{tally}")


if __name__ == "__main__":
    main()
