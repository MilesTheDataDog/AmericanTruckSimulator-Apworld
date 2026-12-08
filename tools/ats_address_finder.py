#!/usr/bin/env python3
"""Find the plugin's memory addresses in a new ATS build, and study how they move.

The DLL records every address it knows, per game build, in
    Documents/American Truck Simulator/archipelago/learned_addresses.json
together with the 128 bytes of machine code around it.  This tool works on that
file and on amtrucks.exe directly — no game running, no Cheat Engine.

    python tools/ats_address_finder.py fingerprint "<ATS>/bin/win_x64/amtrucks.exe"
        Prints the build fingerprint the DLL uses (PE timestamp, image size,
        CRC of sampled code pages).

    python tools/ats_address_finder.py find "<ATS>/bin/win_x64/amtrucks.exe" learned_addresses.json
        Predicts the money / xp / city instruction RVAs in that exe from the
        signatures of earlier builds (same seed-and-vote matcher as the DLL,
        same acceptance thresholds).  --write addresses.json writes the accepted
        ones in the DLL's manual-override format.

    python tools/ats_address_finder.py history learned_addresses.json
        The "pattern" report: for each instruction, its RVA in every recorded
        build, how far it moved, and how much of the surrounding code changed.

Why signatures and not arithmetic: between builds each instruction moves by an
unrelated amount (the linker re-lays out every function), so there is no delta
to extrapolate.  What survives is the code around the instruction; typically
80-95% of those bytes are identical, and the bytes that differ are call/jump
targets and RIP-relative displacements.
"""
import argparse
import json
import struct
import sys
import zlib
from collections import Counter
from pathlib import Path

TARGETS = ("money", "xp", "city")

# Must match addr_learn.hpp (find_signature / sig_accepted).
K, STEP, MAX_SEED_HITS, TOP = 6, 2, 64, 20
SIG_MIN_SCORE, SIG_MIN_MARGIN = 0.60, 0.20


# ── PE parsing ────────────────────────────────────────────────────────────────

def read_pe(path):
    """Return (fingerprint, [(rva, bytes) for each executable section])."""
    d = Path(path).read_bytes()
    if d[:2] != b"MZ":
        raise SystemExit(f"{path}: not a PE file")
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    if d[pe:pe + 4] != b"PE\0\0":
        raise SystemExit(f"{path}: bad PE signature")
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    timestamp = struct.unpack_from("<I", d, pe + 8)[0]
    optsz = struct.unpack_from("<H", d, pe + 20)[0]
    image_size = struct.unpack_from("<I", d, pe + 24 + 56)[0]
    sections = []
    so = pe + 24 + optsz
    for i in range(nsec):
        off = so + 40 * i
        vsize, va, rsize, rptr = struct.unpack_from("<IIII", d, off + 8)
        chars = struct.unpack_from("<I", d, off + 36)[0]
        if chars & 0x20000000:  # IMAGE_SCN_MEM_EXECUTE
            # In memory the section is vsize bytes, zero-filled past the raw data.
            raw = d[rptr:rptr + min(vsize, rsize)]
            sections.append((va, raw + b"\0" * (vsize - len(raw))))
    # Same code sample as the DLL (addr_learn.hpp FP_SAMPLE_*): 4 KB from every
    # 64 KB of each executable section, CRC-32 chained across sections.
    crc = 0
    for _va, data in sections:
        for off in range(0, len(data), 0x10000):
            crc = zlib.crc32(data[off:off + 0x1000], crc)
    return f"{timestamp:08X}-{image_size:08X}-{crc:08X}", sections


# ── Matcher (port of addrlearn::find_signature) ───────────────────────────────

def similarity(a, b):
    n = min(len(a), len(b))
    return sum(x == y for x, y in zip(a[:n], b[:n])) / n if n else 0.0


def find_signature(text, ctx, insn_off):
    votes = Counter()
    for si in range(0, len(ctx) - K + 1, STEP):
        seed = ctx[si:si + K]
        hits, start = [], 0
        while len(hits) <= MAX_SEED_HITS:
            p = text.find(seed, start)
            if p < 0:
                break
            hits.append(p)
            start = p + 1
        if len(hits) > MAX_SEED_HITS:
            continue  # too common to be informative
        for h in hits:
            votes[h - si + insn_off] += 1
    ranked = sorted(votes.items(), key=lambda kv: (-kv[1], kv[0]))[:TOP]
    best = second = 0.0
    pos = None
    for cand, _ in ranked:
        start = cand - insn_off
        lo, hi = max(0, -start), min(len(ctx), len(text) - start)
        if hi - lo < len(ctx) // 2:
            continue
        sc = similarity(ctx[lo:hi], text[start + lo:start + hi]) * (hi - lo) / len(ctx)
        if sc > best:
            second, best, pos = best, sc, cand
        elif sc > second:
            second = sc
    return pos, best, second


def accepted(pos, best, second):
    return pos is not None and best >= SIG_MIN_SCORE and best - second >= SIG_MIN_MARGIN


# ── learned_addresses.json ────────────────────────────────────────────────────

def load_learned(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    builds = data.get("builds", {})
    if not isinstance(builds, dict):
        raise SystemExit(f"{path}: no 'builds' table")
    return builds


def ordered_builds(builds):
    return sorted(builds.items(), key=lambda kv: kv[1].get("first_seen", 0))


def entry(build, target):
    e = build.get("targets", {}).get(target)
    return e if isinstance(e, dict) else None


# ── Commands ──────────────────────────────────────────────────────────────────

def cmd_fingerprint(args):
    fp, secs = read_pe(args.exe)
    print(fp)
    for va, data in secs:
        print(f"  executable section at RVA {va:#x}, {len(data):,} bytes")


def cmd_find(args):
    fp, secs = read_pe(args.exe)
    builds = load_learned(args.learned)
    print(f"{args.exe}: build {fp}")
    out = {}
    for target in TARGETS:
        known = entry(builds.get(fp, {}), target)
        if known and known.get("usable"):
            print(f"  {target:5}: already known for this build: RVA {known['rva']} "
                  f"(via {known.get('source', '?')})")
            out[f"{target}_rva"] = known["rva"]
            continue
        best = None
        for bfp, b in reversed(ordered_builds(builds)):
            e = entry(b, target)
            if bfp == fp or not e or not e.get("usable") or not e.get("context"):
                continue
            ctx = bytes.fromhex(e["context"])
            off = int(e.get("context_offset", 0))
            for va, text in secs:
                pos, sc, runner_up = find_signature(text, ctx, off)
                ok = accepted(pos, sc, runner_up)
                if pos is None:
                    continue
                rva = va + pos
                line = (f"  {target:5}: from {bfp} (RVA {e['rva']}) -> RVA {rva:#X}  "
                        f"score {sc:.0%} vs runner-up {runner_up:.0%}  "
                        f"{'ACCEPTED' if ok else 'rejected'}  "
                        f"bytes {text[pos:pos + 8].hex(' ').upper()}")
                print(line)
                if ok and (best is None or sc > best[1]):
                    best = (rva, sc)
        if best:
            out[f"{target}_rva"] = f"0x{best[0]:X}"
        elif not known:
            print(f"  {target:5}: no confident prediction")
    if args.write and out:
        Path(args.write).write_text(json.dumps(out, indent=2) + "\n", encoding="utf-8")
        print(f"wrote {args.write}: {out}")


def cmd_history(args):
    builds = ordered_builds(load_learned(args.learned))
    if not builds:
        print("no builds recorded yet")
        return
    for target in TARGETS:
        print(f"\n== {target}")
        prev = None
        for fp, b in builds:
            e = entry(b, target)
            if not e:
                print(f"  {fp}  (sdk {b.get('sdk_game_version', '?')}): not recorded")
                continue
            rva = int(e["rva"], 16)
            line = (f"  {fp}  rva {rva:#010x}  via {e.get('source', '?'):13} "
                    f"{'usable' if e.get('usable') else 'NOT usable'}  bytes {e.get('bytes', '')}")
            if prev:
                prva, pctx, poff = prev
                ctx = bytes.fromhex(e.get("context", ""))
                off = int(e.get("context_offset", 0))
                # Align both contexts on the instruction before comparing.
                lo = min(poff, off)
                hi = min(len(pctx) - poff, len(ctx) - off)
                a, c = pctx[poff - lo:poff + hi], ctx[off - lo:off + hi]
                diff = [i - lo for i, (x, y) in enumerate(zip(a, c)) if x != y]
                line += (f"\n      moved {rva - prva:+#x}; surrounding code {similarity(a, c):.0%} identical"
                         f"; changed bytes at {summarise_runs(diff)}")
            print(line)
            if e.get("context"):
                prev = (rva, bytes.fromhex(e["context"]), int(e.get("context_offset", 0)))


def summarise_runs(offsets):
    """[-12,-11,-10,-9,4,5] -> '-12..-9, +4..+5' (offsets relative to the instruction)."""
    if not offsets:
        return "none"
    runs, start, last = [], offsets[0], offsets[0]
    for o in offsets[1:]:
        if o == last + 1:
            last = o
            continue
        runs.append((start, last))
        start = last = o
    runs.append((start, last))
    return ", ".join(f"{a:+d}" if a == b else f"{a:+d}..{b:+d}" for a, b in runs)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("fingerprint", help="print the build fingerprint of an amtrucks.exe")
    p.add_argument("exe")
    p.set_defaults(func=cmd_fingerprint)
    p = sub.add_parser("find", help="predict addresses in an exe from learned signatures")
    p.add_argument("exe")
    p.add_argument("learned")
    p.add_argument("--write", metavar="addresses.json", help="write accepted RVAs as a DLL override file")
    p.set_defaults(func=cmd_find)
    p = sub.add_parser("history", help="show how each address moved across recorded builds")
    p.add_argument("learned")
    p.set_defaults(func=cmd_history)
    args = ap.parse_args(argv)
    args.func(args)


if __name__ == "__main__":
    main()
