#!/usr/bin/env python3
"""Index small graphs and extract their bubbles: test_extract.py <bubblegun_cpp> <gfaidx>"""

import pathlib
import random
import subprocess
import sys
import tempfile

import check_extract

BUBBLEGUN, GFAIDX = sys.argv[1:3]
failures = 0


def block_options(*limits):
    """Choices of blocks to test. Without index_gfa --communities, gfaidx can only use its own."""
    usage = subprocess.run([GFAIDX, "index_gfa", "--help"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return [[], *(["--bubble_blocks", *limit] for limit in limits if "--communities" in usage.stdout)]


def check(ok, what):
    global failures
    if not ok:
        failures += 1
        print("FAILED:", what, file=sys.stderr)


def run(folder, graph, *arguments):
    return subprocess.run([BUBBLEGUN, "--log_file", folder / "log", "-g", graph, *map(str, arguments)],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def index(folder, lines, *arguments):
    """Writes and indexes a graph; every graph gets a new name."""
    index.count = getattr(index, "count", 0) + 1
    graph = folder / f"graph{index.count}.gfa"
    graph.write_text("\n".join(lines) + "\n")
    indexed = folder / f"graph{index.count}.gz"
    result = run(folder, graph, "index", indexed, "--gfaidx", GFAIDX, *arguments)
    check(result.returncode == 0, f"index of {graph.name}: {result.stderr}")
    return graph, indexed


def extract(folder, indexed, *arguments):
    out = folder / "out.gfa"
    out.unlink(missing_ok=True)
    result = run(folder, indexed, "extract", "-o", out, *arguments)
    return sorted(out.read_text().splitlines()) if result.returncode == 0 else result.stderr


# 1 -{2,3}- 4 - 8 -{5,6(9,10)}- 7. The link from 4 back to 1 repeats the first
# bubble. 7 also has a link to itself on its outer side.
LENGTHS = {"1": 4, "2": 1, "3": 2, "4": 3, "5": 1, "6": 2, "7": 5, "8": 2, "9": 1, "10": 3, "11": 1}
LINKS = ["1+2+", "1+3+", "2+4+", "3+4+", "4+1+", "4+8+", "8+5+", "8+6+", "6+9+", "6+10+", "9+11+", "10+11+", "11+7+",
         "5+7+", "7+7-"]


def segment(name):
    return f"S\t{name}\t{'ACGT'[int(name) % 4] * LENGTHS[name]}"


def link(text):
    sign = min(text.find(s) for s in "+-" if s in text[:-1])
    return f"L\t{text[:sign]}\t{text[sign]}\t{text[sign + 1:-1]}\t{text[-1]}\t0M"


GRAPH = ["H\tVN:Z:1.1\tRS:Z:ref", *map(segment, LENGTHS), *map(link, LINKS),
         "W\tref\t0\tchr\t100\t116\t>1>2>4>8>5>7",
         # Twice through the first bubble, then through the nested one.
         "W\ttwice\t1\tctg\t10\t38\t>1>2>4>1>3>4>8>6>9>11>7",
         # Backwards, turning around at 7.
         "W\tback\t2\tctg\t0\t25\t>8>5>7<7<5<8<4<3<1",
         # Only touches an end; lies in one node inside.
         "W\tend\t0\tctg\t0\t4\t>1",
         "W\tone\t0\tctg\t5\t7\t<3",
         "P\tpath#0#chr:50-63\t7-,11-,10-,6-,8-\t*",
         "P\tplain\t1+,3+,4+,1+,2+,4+\t*\tTP:Z:x"]


def expected(nodes, links, paths):
    return sorted(["H\tVN:Z:1.1\tRS:Z:ref", *map(segment, nodes), *map(link, links), *paths])


FIRST = expected(["1", "2", "3", "4"], ["1+2+", "1+3+", "2+4+", "3+4+"],
                 ["W\tref\t0\tchr\t100\t108\t>1>2>4",
                  "W\ttwice\t1\tctg\t10\t18\t>1>2>4", "W\ttwice\t1\tctg\t18\t27\t>1>3>4",
                  "W\tback\t2\tctg\t16\t25\t<4<3<1",
                  "W\tone\t0\tctg\t5\t7\t<3",
                  "P\tplain:0-9\t1+,3+,4+\t*\tTP:Z:x", "P\tplain:9-17\t1+,2+,4+\t*\tTP:Z:x"])
SECOND = expected(["8", "5", "6", "9", "10", "11", "7"],
                  ["8+5+", "8+6+", "6+9+", "6+10+", "9+11+", "10+11+", "11+7+", "5+7+"],
                  ["W\tref\t0\tchr\t108\t116\t>8>5>7",
                   "W\ttwice\t1\tctg\t27\t38\t>8>6>9>11>7",
                   "W\tback\t2\tctg\t0\t8\t>8>5>7", "W\tback\t2\tctg\t8\t16\t<7<5<8",
                   "P\tpath#0#chr:50-63\t7-,11-,10-,6-,8-\t*"])
NESTED = expected(["6", "9", "10", "11"], ["6+9+", "6+10+", "9+11+", "10+11+"],
                  ["W\ttwice\t1\tctg\t29\t33\t>6>9>11", "P\tpath#0#chr:55-61\t11-,10-,6-\t*"])


def hand_made(folder):
    for options in block_options([], ["--max_block_nodes", 1], ["--max_block_nodes", 3], ["--max_block_bp", 6]):
        graph, indexed = index(folder, GRAPH, *options)
        for ends, bubble in ((("1", "4"), FIRST), (("7", "8"), SECOND), (("11", "6"), NESTED)):
            check(extract(folder, indexed, "--ends", *ends) == bubble, f"bubble {ends} with {options}")
            check(extract(folder, indexed, "--ends", *ends, "--threads", 3) == bubble, f"bubble {ends} with threads")
            graph_only = [line for line in bubble if line[0] not in "PW"]
            check(extract(folder, indexed, "--ends", *ends, "--no_paths") == graph_only, f"bubble {ends} without paths")
        steps = extract(folder, indexed, "--ends", 4, 1, "--no_coords")
        check("W\ttwice\t1\tctg#subpath_3_5\t*\t*\t>1>3>4" in steps and "P\tplain#subpath_0_2\t1+,3+,4+\t*\tTP:Z:x" in steps,
              "pieces named by their steps")

        def region(*arguments):
            return extract(folder, indexed, "--reference", "ref", "--region", *arguments)

        check(region("chr:104-105") == FIRST, "region on a node inside")
        check(region("chr:110-111") == SECOND, "region inside the second bubble")
        both = region("chr:100-116")
        check(set(both) == set(FIRST + SECOND), "region over both bubbles")
        check(region("chr:102-111", "--contained") == FIRST, "bubbles contained in a region")
        check("No bubble" in region("chr:112-113", "--contained"), "region without a contained bubble")
        check("No bubble" in extract(folder, indexed, "--ends", 1, 8), "ends of no bubble")
        check("no node" in extract(folder, indexed, "--ends", 1, 99), "unknown node")
        check("no bubble 4" in extract(folder, indexed, "--id", 4), "unknown id")

        # All bubbles of the second one, each in its own file.
        table = folder / "table.tsv"
        result = run(folder, indexed, "extract", "--ends", 8, 7, "--nested", "--table", table, "--out_dir", folder / "each")
        check(result.returncode == 0, f"nested bubbles: {result.stderr}")
        rows = [line.split("\t") for line in table.read_text().splitlines()[1:]]
        check(sorted((row[2], row[3], row[4], row[5], row[6]) for row in rows) ==
              [(">6", ">11", "2", "4", "1"), (">8", ">7", "5", "8", "0")], f"table of nested bubbles: {rows}")
        for row, bubble in zip(rows, (SECOND, NESTED)):
            check(sorted((folder / "each" / f"bubble_{row[0]}.gfa").read_text().splitlines()) == bubble, "file of a bubble")

    # Adding the bubble index to a graph indexed by gfaidx.
    graph = folder / "graph1.gfa"
    plain = folder / "plain.gz"
    subprocess.run([GFAIDX, "index_gfa", graph, plain], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    check("build it with" in extract(folder, plain, "--ends", 1, 4), "missing bubble index")
    check(run(folder, graph, "index", plain, "--only_bubbles").returncode == 0, "index --only_bubbles")
    check(extract(folder, plain, "--ends", 1, 4) == FIRST, "bubble from an index of gfaidx")

    # Errors leave nothing behind.
    before = set(folder.iterdir())
    result = run(folder, graph, "index", folder / "new.gz", "--gfaidx", "no_such_program")
    check(result.returncode == 1 and "--gfaidx" in result.stderr, "missing gfaidx")
    check(set(folder.iterdir()) == before, "files left after an error")
    check("--bubble_blocks" in run(folder, graph, "index", folder / "new.gz", "--max_block_nodes", 5).stderr, "limits alone")
    check("already exists" in run(folder, graph, "index", plain).stderr, "existing output")


# An inverted segment 2-3 between 1 and 4 (complex), and a hairpin at 5.
CYCLIC = [*map(segment, ["1", "2", "3", "4", "5", "6"]),
          *map(link, ["1+2+", "2+3+", "3+4+", "1+3-", "2-4+", "4+5+", "5+6+", "6+5-"]),
          "W\ta\t0\tctg\t0\t14\t>1>2>3>4>5>6<5",
          "W\tb\t0\tctg\t0\t24\t>1<3<2>4>5<6<5<4<2>3<1",
          "P\tc\t4+,5+,6+,5-\t*"]
COMPLEX = sorted([*map(segment, ["1", "2", "3", "4"]), *map(link, ["1+2+", "2+3+", "3+4+", "1+3-", "2-4+"]),
                  "W\ta\t0\tctg\t0\t10\t>1>2>3>4",
                  "W\tb\t0\tctg\t0\t10\t>1<3<2>4", "W\tb\t0\tctg\t14\t24\t<4<2>3<1"])
HAIRPIN = sorted([*map(segment, ["5", "6"]), *map(link, ["5+6+", "6+5-"]), "W\ta\t0\tctg\t10\t14\t>5>6<5",
                  "W\tb\t0\tctg\t10\t14\t>5<6<5", "P\tc:3-7\t5+,6+,5-\t*"])


def cyclic(folder):
    for options in block_options(["--max_block_nodes", 1]):
        _, indexed = index(folder, CYCLIC, "--cyclic", *options)
        table = folder / "table.tsv"
        run(folder, indexed, "extract", "--table", table)
        rows = {tuple(line.split("\t")[i] for i in (1, 2, 3, 4, 8, 9)) for line in table.read_text().splitlines()[1:]}
        check(rows == {("complex", ">1", ">4", "2", "0", "1"), ("hairpin", ">5", "<5", "1", "0", "1")},
              f"table of cyclic bubbles: {rows}")
        check(extract(folder, indexed, "--ends", 1, 4) == COMPLEX, f"complex bubble with {options}")
        check(extract(folder, indexed, "--ends", 5) == HAIRPIN, f"hairpin with {options}")
        check(extract(folder, indexed, "--ends", 5, 5) == HAIRPIN, "hairpin given by its end twice")
        check("No bubble" in extract(folder, indexed, "--reference", "a", "--region", "ctg:10-11"), "region at a hairpin")
        check(extract(folder, indexed, "--reference", "a", "--region", "ctg:11-12") == HAIRPIN, "region in a hairpin")
        check(extract(folder, indexed, "--reference", "a", "--region", "ctg:10-14", "--contained") == HAIRPIN,
              "hairpin contained in a region")


def random_graph(generator):
    """Haplotypes over random sites, with nested bubbles, repeats and inversions."""
    lengths = {}

    def node():
        lengths[f"s{len(lengths) + 1}"] = generator.choice([1, 1, 2, 7])
        return f"s{len(lengths)}"

    def site(depth):
        """A function that gives a random walk through a new site."""
        kind = generator.random()
        if kind < 0.35 or depth > 2:
            only = node()
            return lambda: [(only, False)]
        if kind < 0.8:
            alleles = [site(depth + 1) for _ in range(generator.randint(2, 3))]
            if generator.random() < 0.3:
                alleles.append(lambda: [])
            return lambda: generator.choice(alleles)()
        parts = [site(depth + 1) for _ in range(generator.randint(2, 4))]
        return lambda: [step for part in parts for step in part()]

    anchors = [node() for _ in range(generator.randint(3, 40))]
    sites = [site(0) for _ in anchors]
    paths = []
    for haplotype in range(6):
        steps = []
        position = 0
        while position < len(anchors):
            steps += [(anchors[position], False), *sites[position]()]
            chance = generator.random()
            if chance < 0.04:
                position = max(0, position - generator.randint(0, 2))  # again
                continue
            if chance < 0.06:
                steps += [(name, not reverse) for name, reverse in reversed(steps[-4:])]
            position += 1
        if generator.random() < 0.3:
            steps = [(name, not reverse) for name, reverse in reversed(steps)]
        cut = generator.randint(1, len(steps))  # two contigs, sometimes of one step
        start = 0
        for part in filter(None, (steps[:cut], steps[cut:])):
            end = start + sum(lengths[name] for name, _ in part)
            if haplotype % 2:
                paths.append(f"W\th{haplotype}\t0\tctg\t{start}\t{end}\t" + "".join("><"[r] + n for n, r in part))
            else:
                name = f"h{haplotype}#0#ctg:{start}-{end}" if haplotype else f"h0_{start}"
                paths.append(f"P\t{name}\t" + ",".join(n + "+-"[r] for n, r in part) + "\t*")
            start = end
    links = set()
    for line in paths:
        steps = list(zip(*check_extract.path_steps(line)))
        for (a, ra), (b, rb) in zip(steps, steps[1:]):
            forward, backward = (a, "+-"[ra], b, "+-"[rb]), (b, "-+"[rb], a, "-+"[ra])
            links.add(min(forward, backward))
    return [*(f"S\t{name}\t{'A' * length}" for name, length in lengths.items()),
            *("L\t" + "\t".join(ends) + "\t0M" for ends in sorted(links)), *paths]


def random_graphs(folder):
    generator = random.Random(1)
    choices = block_options(*(["--max_block_nodes", n] for n in (1, 3, 10)))
    for number in range(200):
        lines = random_graph(generator)
        if not any(line[0] == "L" for line in lines):
            continue
        graph, indexed = index(folder, lines, *generator.choice(choices),
                               *(["--cyclic"] if number % 2 else []))
        result = run(folder, indexed, "extract", "--table", folder / "all.tsv")
        if len((folder / "all.tsv").read_text().splitlines()) < 2:
            continue
        result = subprocess.run([sys.executable, check_extract.__file__, BUBBLEGUN, graph, indexed, "--count", "1000"],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        check(result.returncode == 0, f"random graph {number}: {result.stderr[-2000:]}")
        random_graphs.bubbles = getattr(random_graphs, "bubbles", 0) + int((result.stdout or "0").split()[0])


with tempfile.TemporaryDirectory() as tmp:
    hand_made(pathlib.Path(tmp))
    cyclic(pathlib.Path(tmp))
    random_graphs(pathlib.Path(tmp))
if len(block_options([])) == 1:
    print("--bubble_blocks was not tested: this gfaidx has no index_gfa --communities")
print(f"{random_graphs.bubbles} bubbles in random graphs, {failures} failures")
sys.exit(1 if failures else 0)
