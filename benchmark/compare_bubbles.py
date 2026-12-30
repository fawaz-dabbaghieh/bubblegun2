#!/usr/bin/env python3
"""Compare the bubbles of different tools by their two end nodes, and by the sides of these nodes where known.

usage: compare_bubbles.py NAME=FORMAT:FILE [NAME=FORMAT:FILE ...]
formats: bubblegun (JSON of BubbleGun and BubbleGun2), bubblefinder, billi, vg (protobuf), gfatools

The first tool is the reference. billi gives the sets NAME (panbubbles) and NAME-hairpin, vg gives NAME
(ultrabubbles) and NAME-other, and names that end in "cyclic" (BubbleGun2 --cyclic) give a set for the hairpins too.
Memory stays small for any number of bubbles: the bubbles are sorted on disk and
merged line by line.

A bubble is one line: end, end, two signs, set. The sign is '+' when the bubble is on the right side of the node
(a walk along the forward strand enters the bubble when it leaves this node), '-' on the left side, '.' if the
tool does not tell. The ends are in byte order.
"""
import itertools
import json
import os
import re
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

# Sets of bubbles with two ends, which are listed if one of them lacks a bubble, and hairpins, which are always listed.
CORE = ("bubblegun2", "bubblegun2-cyclic", "bubblegun", "bf-ultra", "vg-ultra", "bf-dbub", "billi")
HAIRPINS = ("bubblegun2-hairpin", "billi-hairpin")
# Compared in addition to the reference, with the sides of the ends.
ALSO = (("bubblegun2-cyclic", "billi"), ("bubblegun2-hairpin", "billi-hairpin"))
VERSION = 3  # of the result; older ones are made again
KEEP = 1000  # differing bubbles listed for each combination of tools; the counts are always complete


def bubble(a, b, sign_a=b".", sign_b=b"."):
    if (b, sign_b) < (a, sign_a):
        a, b, sign_a, sign_b = b, a, sign_b, sign_a
    return a + b"\t" + b + b"\t" + sign_a + sign_b


# As in a walk through the bubble: '>' is the right side of the first end and the left side of the second one.
OUT_OF, INTO = {b">": b"+", b"<": b"-"}, {b">": b"-", b"<": b"+"}


def read_bubblegun(path, _):
    # Only bubbles with a cycle or inversion have walk_ends.
    pattern = re.compile(rb'(?:"walk_ends":\s*\[\s*"([<>])[^"]*"\s*,\s*"([<>])[^"]*"\s*\]\s*,\s*)?"ends":\s*\[\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\]\s*,\s*"inside"')
    rest = b""
    with open(path, "rb") as handle:
        while block := handle.read(1 << 23):
            text = rest + block
            last = 0
            for match in pattern.finditer(text):
                last = match.end()
                left, right, a, b = match.groups()
                yield int(a == b), bubble(a, b, OUT_OF.get(left, b"."), INTO.get(right, b"."))
            rest = text[max(last, len(text) - 10000):]  # a match cut by the end of the block


def read_bubblefinder(path, _):
    with open(path, "rb") as handle:
        expected = int(next(handle))
        count = 0
        for line in handle:
            ends = [(x[:-1], x[-1:]) for x in line.split()]
            count += 1
            for (a, sign_a), (b, sign_b) in itertools.combinations(ends, 2):
                yield 0, bubble(a, b, sign_a, sign_b)
    if count != expected:
        raise ValueError(f"{path} has {count} bubbles instead of {expected}")


def read_billi(path, _):
    with open(path, "rb") as handle:
        for line in handle:
            f = line.rstrip(b"\n").split(b"\t")
            if f[0] == b"BB":
                yield 0, bubble(f[4][1:], f[5][1:], OUT_OF[f[4][:1]], INTO[f[5][:1]])
            elif f[0] == b"HP":
                yield 1, bubble(f[2][1:], f[3][1:], OUT_OF[f[2][:1]], INTO[f[3][:1]])


def read_vg(path, vg):
    view = subprocess.Popen([vg or "vg", "view", "-R", str(path)], stdout=subprocess.PIPE)
    for line in view.stdout:
        snarl = json.loads(line)
        start, end = snarl["start"], snarl["end"]
        a, b = (str(x.get("name") or x["node_id"]).encode() for x in (start, end))
        yield (0 if snarl.get("type") in (1, "ULTRABUBBLE") else 1), bubble(
            a, b, b"-" if start.get("backward") else b"+", b"+" if end.get("backward") else b"-")
    if view.wait() != 0:
        raise ValueError(f"vg cannot read {path}")


def read_gfatools(path, _):
    with open(path, "rb") as handle:
        for line in handle:
            nodes = line.split(b"\t")[11].split(b",")
            yield 0, bubble(nodes[0].lstrip(b"><"), nodes[-1].lstrip(b"><"))


READERS = {"bubblegun": read_bubblegun, "bubblefinder": read_bubblefinder, "billi": read_billi, "vg": read_vg,
           "gfatools": read_gfatools}


def extract(fmt, path, outputs, vg=None):
    """Write the distinct bubbles of one tool as sorted lines, one file for each of its sets."""
    sorts = []
    for output in map(Path, outputs):
        name = re.sub(r"\.t\d+\.tsv$|\.tsv$", "", output.name).encode()
        command = ["sort", "-u", "-S", "1G", "--parallel=2", "-T", str(output.parent), "-o", f"{output}.part"]
        sorts.append((output, name, subprocess.Popen(command, stdin=subprocess.PIPE, env=dict(os.environ, LC_ALL="C"))))
    waiting = [[] for _ in sorts]
    for which, line in READERS[fmt](path, vg):
        lines = waiting[which]
        lines.append(line + b"\t" + sorts[which][1] + b"\n")
        if len(lines) == 100000:
            sorts[which][2].stdin.write(b"".join(lines))
            lines.clear()
    for (output, _, process), lines in zip(sorts, waiting):
        process.stdin.write(b"".join(lines))
        process.stdin.close()
        if process.wait() != 0:
            raise OSError(f"sorting {output} failed")
    for output, _, _ in sorts:
        Path(f"{output}.part").rename(output)


def compare(sets):
    """sets: {name: file from extract}. Returns the counts and a list of differing bubbles."""
    names = list(sets)
    bit = {name.encode(): 1 << i for i, name in enumerate(names)}
    core = sum(bit[n.encode()] for n in names if n in CORE)
    listed = sum(bit[n.encode()] for n in names if n in CORE + HAIRPINS)
    bubbles, unsigned, signed = Counter(), Counter(), Counter()
    kept, different = Counter(), []
    sides = [0]  # the sets with at least one bubble of known sides

    def finish(key, found):
        everyone = 0
        by_sign = {}
        for signs, name in found:
            bubbles[name] += 1
            everyone |= bit[name]
            by_sign[signs] = by_sign.get(signs, 0) | bit[name]
        unsigned[everyone] += 1
        unknown = by_sign.pop(b"..", 0)  # these fit any sides
        for signs, mask in (by_sign or {b"..": 0}).items():
            sides[0] |= mask
            mask |= unknown
            signed[mask] += 1
            if mask & listed and mask & core != core and kept[mask] < KEEP:
                kept[mask] += 1
                a, b = key.split(b"\t")
                different.append([a.decode(), b.decode(), signs.decode(),
                                  ",".join(n for n in names if mask & bit[n.encode()])])

    merge = subprocess.Popen(["sort", "-m", *map(str, sets.values())], stdout=subprocess.PIPE,
                             env=dict(os.environ, LC_ALL="C"))
    last, found = None, []
    for line in merge.stdout:
        key, signs, name = line[:-1].rsplit(b"\t", 2)
        if key != last:
            if found:
                finish(last, found)
            last, found = key, []
        found.append((signs, name))
    if found:
        finish(last, found)
    if merge.wait() != 0:
        raise OSError("merging the bubbles failed")

    def total(counter, wanted, unwanted=0):
        return sum(n for mask, n in counter.items() if mask & wanted == wanted and not mask & unwanted)

    reference = names[0]
    result = {"version": VERSION, "reference": reference, "sets": {}, "with_sides": {}, "also": {},
              "combinations": {",".join(n for i, n in enumerate(names) if m >> i & 1): c
                               for m, c in unsigned.most_common()}}
    ref = bit[reference.encode()]
    for name in names:
        b = bit[name.encode()]
        result["sets"][name] = {"bubbles": bubbles[name.encode()], "end_pairs": total(unsigned, b),
                                "shared": total(unsigned, b | ref), "only_reference": total(unsigned, ref, b),
                                "only_this": total(unsigned, b, ref)}
    with_signs = [n for n in names if sides[0] & bit[n.encode()]]
    for a, b in itertools.combinations(with_signs, 2):
        x, y = bit[a.encode()], bit[b.encode()]
        result["with_sides"][f"{a} {b}"] = {"shared": total(signed, x | y), f"only {a}": total(signed, x, y),
                                            f"only {b}": total(signed, y, x)}
    for a, b in ALSO:
        if a in sets and b in sets:
            x, y = bit[a.encode()], bit[b.encode()]
            result["also"][f"{a} {b}"] = {"shared": total(signed, x | y), "only_first": total(signed, x, y),
                                          "only_second": total(signed, y, x)}
    result["listed_all"] = all(n < KEEP for n in kept.values())
    return result, different


def count_kinds(result, described):
    """Add what the differing bubbles contain, from the output of `gfa_tool describe`."""
    reference = result["reference"]
    pairs = [(reference, name, row, "only_reference_kinds", "only_this_kinds")
             for name, row in result["sets"].items() if name in CORE and name != reference]
    pairs += [(*key.split(), row, "only_first_kinds", "only_second_kinds") for key, row in result["also"].items()]
    lines = [line.split("\t") for line in described.splitlines()]
    for first, second, row, key_first, key_second in pairs:
        only_first, only_second = Counter(), Counter()
        for *_, found_by, _, _, kind in lines:
            found = found_by.split(",")
            if (first in found) != (second in found):
                (only_first if first in found else only_second)[kind] += 1
        row[key_first], row[key_second] = dict(only_first.most_common()), dict(only_second.most_common())


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help"):
        raise SystemExit(__doc__)
    with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR")) as folder:
        sets = {}
        for spec in sys.argv[1:]:
            name, rest = spec.split("=", 1)
            fmt, path = rest.split(":", 1)
            files = [name] + ({"billi": [f"{name}-hairpin"], "vg": [f"{name}-other"]}.get(fmt, []))
            if name.endswith("cyclic"):
                files.append(name.removesuffix("cyclic") + "hairpin")
            sets |= {n: Path(folder) / f"{n}.tsv" for n in files}
            extract(fmt, path, [sets[n] for n in files])
        result, different = compare(sets)
    print("set\tbubbles\tend_pairs\tshared\tonly_reference\tonly_this")
    for name, row in result["sets"].items():
        print(name, *(row[k] for k in ("bubbles", "end_pairs", "shared", "only_reference", "only_this")), sep="\t")
    for pair, row in result["with_sides"].items():
        print(f"with sides: {pair}:", ", ".join(f"{k} {v}" for k, v in row.items()))
    for row in different[:20]:
        print("differs:", *row, sep="\t")


if __name__ == "__main__":
    main()
