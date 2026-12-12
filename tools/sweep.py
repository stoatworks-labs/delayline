"""Render every parameter at both ends of its range and fail if any made no
difference.

**This is the only thing in the repo that catches a dead control.** A GLSL
uniform whose name does not match the C++ is silently ignored --
`glGetUniformLocation` returns -1 and `glUniform` on -1 is a documented no-op
-- so a slider can be stone dead while everything compiles, links, loads and
renders.

Each control is swept where it can act. Every render is 150 frames (2.5 s at
60 fps) of the harness's moving test clip -- a walking figure, scrolling bars,
a turning square. Angle acts only on Diagonal and Bands, Centre X/Y only on
Radial and Angular, Map Scale and Drift only on Noise and Bands, Map Smooth
only on Luma; Sync is swept at 90 BPM because at 120 BPM a second, two beats
and half a bar are the same slider position (by design); History is swept
with Depth past it, since History only shows where it clamps Depth; Freeze is
pressed late (`--at`) and compared with not pressing it. An option parameter
reads back 0..1 whatever its count (the fleet's trap), so options are set here
by name. A control whose ends differ by less than `--floor` (mean 8-bit
difference per channel) is reported as barely alive: vectrix's lesson.

Every render is 320x180 (CI's raster).

Usage::

    tools/sweep.py [--build BUILD_DIR] [--verbose] [--jobs N] [--bare]

`--bare` drops every per-control context (keeping only the base), the
addendum's honesty check: what goes dead there is the list of controls that
only act with another one set, which AGENTS.md records.
"""

import argparse
import concurrent.futures
import pathlib
import re
import subprocess
import sys
import tempfile
import zlib

REPO = pathlib.Path(__file__).resolve().parent.parent

BASE = []

# name -> (low settings, high settings, context settings). A list inside is
# passed to dytest as raw arguments.
SWEEP = {
    "Map": (["Map=Horizontal"], ["Map=Radial"], []),
    "Depth": (["Depth=0.2"], ["Depth=0.6"], []),
    "Sync": (["Sync=Free"], ["Sync=Beat"], [["--bpm", "90"]]),
    "Blend": (["Blend=0"], ["Blend=1"], []),
    "Invert": (["Invert=0"], ["Invert=1"], []),
    "Quantise": (["Quantise=0"], ["Quantise=0.25"], []),
    "Angle": (["Angle=0"], ["Angle=0.25"], ["Map=Diagonal"]),
    "Centre X": (["Centre X=0.2"], ["Centre X=0.8"], ["Map=Radial"]),
    "Centre Y": (["Centre Y=0.2"], ["Centre Y=0.8"], ["Map=Radial"]),
    "Map Scale": (["Map Scale=0.2"], ["Map Scale=0.6"], ["Map=Noise"]),
    "Map Smooth": (["Map Smooth=0"], ["Map Smooth=1"], ["Map=Luma"]),
    "Drift": (["Drift=0.5"], ["Drift=1"], ["Map=Noise"]),
    "History": (["History=0.1"], ["History=0.5"], ["Depth=1"]),
    "History Res": (["History Res=Full"], ["History Res=Quarter"], []),
    "Freeze": ([], [["--at", "100", "Freeze=1"]], []),
    "Mix": (["Mix=0"], ["Mix=1"], []),
}

# The About block: a text line and browser buttons, with no pixel to sweep.
SKIP = {"About", "User guide", "Project page", "Source on GitHub", "Support the work"}


def read_png(path):
    """Enough of PNG for dytest's own writer: 8-bit RGBA, filter 0 rows."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, width, height, idat = 8, 0, 0, b""
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width = int.from_bytes(body[0:4], "big")
            height = int.from_bytes(body[4:8], "big")
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * 4
    out = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        out += raw[start + 1:start + 1 + stride]
    return bytes(out)


def difference(a, b):
    if len(a) != len(b):
        return 255.0
    return sum(abs(x - y) for x, y in zip(a, b)) / len(a)


def render(dytest, out, settings):
    args = [str(dytest), "--out", str(out), "--size", "320x180", "--frames", "150"]
    for setting in settings:
        args += list(setting) if isinstance(setting, list) else ["--set", setting]
    result = subprocess.run(args, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"dytest failed: {' '.join(args)}\n{result.stderr.strip()}")
    return read_png(out)


def parameters(dytest):
    result = subprocess.run([str(dytest), "--list"], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"dytest --list failed: {result.stderr.strip()}")
    names = []
    for line in result.stdout.splitlines()[1:]:
        parts = re.split(r"\s{2,}", line.strip())
        if len(parts) >= 3 and parts[0].isdigit():
            names.append(parts[1].strip())
    return names


def sweep_one(dytest, scratch, name, bare):
    low, high, context = SWEEP[name]
    context = BASE + ([] if bare else context)
    tag = f"p{abs(hash(name))}"
    before = render(dytest, scratch / f"{tag}-a.png", context + low)
    after = render(dytest, scratch / f"{tag}-b.png", context + high)
    return name, difference(before, after)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=pathlib.Path, default=REPO / "build")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("--bare", action="store_true")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--floor", type=float, default=0.05,
                        help="mean 8-bit difference below which a control is 'barely alive'")
    args = parser.parse_args()

    build = args.build if args.build.is_absolute() else REPO / args.build
    dytest = build / "dytest"
    if not dytest.exists():
        print(f"{dytest} not found", file=sys.stderr)
        return 1

    declared = parameters(dytest)
    unknown = [n for n in declared if n not in SWEEP and n not in SKIP]
    if unknown:
        # A new parameter with no sweep is a hole, not a pass.
        print(f"no sweep defined for: {', '.join(unknown)}", file=sys.stderr)
        return 1
    unused = [n for n in SWEEP if n not in declared]
    if unused:
        print(f"the sweep names parameters the plugin does not have: {', '.join(unused)}", file=sys.stderr)
        return 1

    dead, weak = [], []
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            results = list(pool.map(lambda n: sweep_one(dytest, scratch, n, args.bare), [n for n in declared if n in SWEEP]))
    for name, delta in results:
        if delta == 0.0:
            dead.append(name)
            print(f"  DEAD {name:16s} both ends identical")
        elif delta < args.floor:
            weak.append(name)
            print(f"  WEAK {name:16s} mean delta {delta:.4f}")
        elif args.verbose:
            print(f"  ok   {name:16s} mean delta {delta:.3f}")

    print(f"{len(results)} parameters swept{' (bare: base context only)' if args.bare else ''}, "
          f"{len(dead)} dead, {len(weak)} barely alive")
    if dead or weak:
        if not args.bare:
            print("\nA parameter that changes nothing is usually a uniform name that does not match\n"
                  "the C++, or a setting nothing reads. Both are silent everywhere else.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
