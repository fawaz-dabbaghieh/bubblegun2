#!/usr/bin/env python3
"""Compare `bubblegun_cpp extract` with cutting the same bubbles directly out of
the original GFA.

    check_extract.py <bubblegun_cpp> <graph.gfa> <graph.indexed.gfa.gz> [--count N] [--largest N] [--seed N]

Random bubbles, the largest ones and one union of random bubbles are extracted.
The cut here uses only the end nodes from the bubble table: the inside is
everything reached from the sides facing the bubble, and P and W lines are read
from the start to get the coordinates of their pieces.
"""

import argparse
import collections
import gzip
import itertools
import pathlib
import random
import re
import subprocess
import sys
import tempfile

STEP = re.compile(r"([<>])([^<>]+)")
INTERVAL = re.compile(r"^(.+):(\d+)-(\d+)$")


def read_graph(path):
    segments, links, paths = {}, [], []
    with (gzip.open if path.endswith(".gz") else open)(path, "rt") as lines:
        for line in lines:
            line = line.rstrip("\n")
            if line[:2] == "S\t":
                segments[line.split("\t", 2)[1]] = line
            elif line[:2] == "L\t":
                links.append(line)
            elif line[:2] in ("P\t", "W\t"):
                paths.append(line)
    return segments, links, paths


def segment_length(line):
    fields = line.split("\t")
    if fields[2] != "*":
        return len(fields[2])
    return next((int(f[5:]) for f in fields[3:] if f.startswith("LN:i:")), 0)


def link_sides(line):
    """The two node sides a link joins; True is the end side of a node."""
    f = line.split("\t", 5)
    return (f[1], f[2] == "+"), (f[3], f[4] == "-")


def path_steps(line):
    """Names and orientations (True for reverse) of a P or W line."""
    f = line.split("\t")
    if f[0] == "W":
        return list(zip(*((name, sign == "<") for sign, name in STEP.findall(f[6]))))
    return list(zip(*((step[:-1], step[-1] == "-") for step in f[2].split(","))))


def read_table(path):
    bubbles = {}
    with open(path) as lines:
        header = next(lines).lstrip("#").rstrip("\n").split("\t")
        for line in lines:
            row = dict(zip(header, line.rstrip("\n").split("\t")))
            # A walk enters by end1 and leaves by end2.
            ends = [(row["end1"][1:], row["end1"][0] == ">")]
            if row["end2"] != "*":
                ends.append((row["end2"][1:], row["end2"][0] == "<"))
            bubbles[int(row["id"])] = (ends, int(row["nodes_inside"]), int(row["bp_inside"]))
    return bubbles


class Cut:
    """The sides that belong to one or more bubbles, and what is cut out."""

    def __init__(self, bubbles, adjacent):
        self.side = {}  # (node, side) -> number of the bubble, for ends and inside
        self.inside = set()
        self.sizes = []
        for number, ends in enumerate(bubbles):
            for end in ends:
                self.side[end] = number
            seen = set()
            stack = list(ends)
            while stack:
                for node, side in adjacent[stack.pop()]:
                    if (node, side) in ends or node in seen:
                        continue
                    seen.add(node)
                    stack += [(node, False), (node, True)]
            for node in seen:
                self.side[(node, False)] = self.side[(node, True)] = number
            self.sizes.append(len(seen))
            self.inside |= seen
        self.nodes = {node for node, _ in self.side}
        self.pieces = collections.Counter()

    def joined(self, a, b):
        return a in self.side and b in self.side and self.side[a] == self.side[b]

    def lines(self, segments, links_of):
        found = collections.Counter(segments[node] for node in self.nodes)
        links = {i: line for node in self.nodes for i, line in links_of[node]}
        found.update(line for line in links.values() if self.joined(*link_sides(line)))
        return found


def cut_paths(cuts, paths, lengths):
    cuts_of = collections.defaultdict(list)
    for cut in cuts:
        for node in cut.nodes:
            cuts_of[node].append(cut)
    for line in paths:
        names, reverse = path_steps(line)
        hits = [i for i, name in enumerate(names) if name in cuts_of]
        if not hits:
            continue
        f = line.split("\t")
        offsets = [0, *itertools.accumulate(map(lengths.__getitem__, names))]
        start = 0
        if f[0] == "W" and f[4] == "*":
            name = tuple(f[1:4])
            start = None  # no coordinates: gfaidx names pieces by their steps
        elif f[0] == "W":
            name, start = tuple(f[1:4]), int(f[4])
        else:
            name = f[1]
            interval = INTERVAL.match(name)
            if interval:
                name, start = interval[1], int(interval[2])

        def add(cut, first, last):
            if first == last and names[first] not in cut.inside:
                return  # only touches an end
            steps = tuple(zip(names[first:last + 1], reverse[first:last + 1]))
            if start is None:
                cut.pieces[("W", (*name[:2], f"{name[2]}#subpath_{first}_{last}"), "*", "*", steps)] += 1
                return
            cut.pieces[(f[0], name, start + offsets[first], start + offsets[last + 1], steps)] += 1

        open_runs = {}  # cut -> first step of its current run
        previous = -2
        for i in hits + [len(names) + 1]:
            now = cuts_of.get(names[i], ()) if i < len(names) else ()
            for cut in list(open_runs):
                if i != previous + 1 or not (
                    i < len(names)
                    and cut.joined((names[previous], not reverse[previous]), (names[i], reverse[i]))
                ):
                    add(cut, open_runs.pop(cut), previous)
            for cut in now:
                open_runs.setdefault(cut, i)
            previous = i


def compare(name, cut, extracted, segments, links_of, problems):
    found_segments, found_links, found_paths = read_graph(str(extracted))
    found = collections.Counter(found_segments.values()) + collections.Counter(found_links)
    expected = cut.lines(segments, links_of)
    if found != expected:
        problems.append(f"{name}: {sum((found - expected).values())} extra and "
                        f"{sum((expected - found).values())} missing S and L lines")
    pieces = collections.Counter()
    for line in found_paths:
        f = line.split("\t")
        steps = tuple(zip(*path_steps(line)))
        if f[0] == "W":
            interval = [int(x) if x != "*" else x for x in f[4:6]]
            pieces[("W", tuple(f[1:4]), *interval, steps)] += 1
        else:
            interval = INTERVAL.match(f[1])
            pieces[("P", interval[1], int(interval[2]), int(interval[3]), steps)] += 1
    if pieces != cut.pieces:
        problems.append(f"{name}: {sum((pieces - cut.pieces).values())} extra and "
                        f"{sum((cut.pieces - pieces).values())} missing path pieces, "
                        f"such as {str(next(iter((pieces - cut.pieces) + (cut.pieces - pieces))))[:300]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bubblegun")
    parser.add_argument("graph")
    parser.add_argument("indexed")
    parser.add_argument("--count", type=int, default=100)
    parser.add_argument("--largest", type=int, default=3)
    parser.add_argument("--seed", type=int, default=1)
    options = parser.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)

        def extract(*arguments):
            subprocess.run([options.bubblegun, "--log_file", tmp / "log", "-g", options.indexed, "extract",
                            *map(str, arguments)], check=True, stdout=subprocess.DEVNULL)

        extract("--table", tmp / "all.tsv")
        bubbles = read_table(tmp / "all.tsv")
        chosen = set(sorted(bubbles, key=lambda i: -bubbles[i][1])[:options.largest])
        generator = random.Random(options.seed)
        chosen |= set(generator.sample(sorted(bubbles), min(options.count, len(bubbles))))
        chosen = sorted(chosen)
        union = generator.sample(chosen, min(10, len(chosen)))
        extract("--out_dir", tmp / "bubbles", "--id", *chosen)
        extract("-o", tmp / "union.gfa", "--id", *union)

        segments, links, paths = read_graph(options.graph)
        lengths = {name: segment_length(line) for name, line in segments.items()}
        adjacent = collections.defaultdict(list)
        links_of = collections.defaultdict(list)
        for i, line in enumerate(links):
            a, b = link_sides(line)
            adjacent[a].append(b)
            adjacent[b].append(a)
            links_of[a[0]].append((i, line))
            links_of[b[0]].append((i, line))

        problems = []
        cuts = {i: Cut([bubbles[i][0]], adjacent) for i in chosen}
        for i, cut in cuts.items():
            size = (cut.sizes[0], sum(lengths[node] for node in cut.inside))
            if size != bubbles[i][1:]:
                problems.append(f"bubble {i}: the table has {bubbles[i][1:]} nodes and bp inside, the graph {size}")
        # The outermost of the bubbles that are extracted together.
        outer = [i for i in union if not any(cuts[i].inside < cuts[j].inside for j in union)]
        together = Cut([bubbles[i][0] for i in outer], adjacent)
        cut_paths([*cuts.values(), together], paths, lengths)

        for i, cut in cuts.items():
            compare(f"bubble {i}", cut, tmp / "bubbles" / f"bubble_{i}.gfa", segments, links_of, problems)
        compare("union", together, tmp / "union.gfa", segments, links_of, problems)

        for problem in problems:
            print("FAILED:", problem, file=sys.stderr)
        pieces = sum(sum(cut.pieces.values()) for cut in cuts.values())
        print(f"{len(cuts)} bubbles with {sum(c.sizes[0] for c in cuts.values())} nodes inside and {pieces} path "
              f"pieces, and a union of {len(outer)}: {len(problems)} differences")
        return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
