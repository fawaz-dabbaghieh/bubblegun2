# bubblegun_cpp

`bubblegun_cpp` is a focused C++ rewrite of BubbleGun's `bchains` workflow. The current implementation follows the packed-graph path in the Python codebase and keeps the runtime traversal data in dense arrays rather than a dictionary-based graph.

## Current scope

- Supported subcommands: `bchains`, `index`, and `extract` when built with gfaidx
- Supported options of `bchains`: `--bubble_json`, `--only_simple`, `--only_super`, `--cyclic`, `--save_memory`, `--chains_gfa`, `--ordered_gfa`, `--threads`, and `--region` when built with gfaidx
- Not implemented yet: `--fasta`, `--out_haplos`, and the other BubbleGun subcommands

## Design summary

- The graph loader reads the file once and builds a two-sided packed adjacency structure from GFA `L` lines. Numeric node ids are stored as numbers, and `P` and `W` lines are skipped.
- `--threads` speeds up reading the graph, the bubble search and writing the JSON. The output does not depend on it, and it needs next to no extra memory.
- Bubbles are kept small (32 bytes each, plus 4 for every node inside), and the links of the graph are freed once all bubbles are found. The human pangenome of HPRC v1 (PGGB, 111 million nodes) takes about 4 GB.
- Graphs need fewer than 2^31 nodes and 2^31 links.
- The public graph API is handle-style and exposes oriented node handles through `get_handle`, `flip`, and `follow_edges`.
- Bubble detection uses the same superbubble search as the Python implementation, then chains bubbles by shared endpoints and annotates nested superbubbles for JSON compatibility. [docs/algorithm.md](docs/algorithm.md) explains all steps, with examples and references.

## Library

Bubble detection is also a static library, `bubblegun`, usable without the CLI. `find_bubbles` finds every bubble independently (no chaining) and gives each one its `parent`: the index of the smallest superbubble containing it, or `no_parent` at the top level. Following parents gives the full nesting stack, innermost first. The nodes inside the bubbles belong to the returned list and are only valid as long as it is there.

```cpp
#include "bubblegun.h"

using bubblegun::graph::PackedGraph;

// From a GFA file, or from memory with nodes indexed by position:
PackedGraph graph = PackedGraph::from_edges(
    {"1", "2", "3", "4"}, {10, 1, 1, 10},
    {{0, false, 1, false}, {0, false, 2, false}, {1, false, 3, false}, {2, false, 3, false}});

for (const auto& bubble : bubblegun::bubbles::find_bubbles(graph)) {
    // bubble.type, bubble.source, bubble.sink, bubble.inside, bubble.parent
}
```

`bubblegun::bchains::run` groups the same bubbles into chains, as the `bchains` subcommand does.

CMake options:

- `BUBBLEGUN_BUILD_CLI` (default `ON`): build `bubblegun_cpp`.
- `BUBBLEGUN_WITH_GFAIDX` (default `OFF`): `extract` and `bchains --region`, which need an installed gfaidx (`-DCMAKE_PREFIX_PATH=/path/to/gfaidx-install`).
- `BUBBLEGUN_WITH_GFA_READER` (default `ON`): `PackedGraph::load_from_gfa`, which needs zlib. With it off the library has no dependencies and only `from_edges` loads graphs, e.g. for WebAssembly.
- `BUBBLEGUN_WITH_LIBDEFLATE` (default `OFF`): use libdeflate for files compressed with `bgzip`, which is faster than zlib.

## Build

The project vendors `argparse` as a git submodule under `external/argparse`.

```bash
git submodule update --init --recursive
cd /workspace/fawaz/bubblegun_cpp/bubblegun2
cmake -S . -B build
cmake --build build -j
```

### Tests

```bash
cmake -S . -B build -DBUBBLEGUN_BUILD_TESTS=ON
cmake --build build -j
ctest --test-dir build -j 4
```

The tests compare the detected bubbles, with and without `--cyclic`, with a brute-force search on 80,000 small random graphs, and the GFA loader with a simple one on 4,000 random files. They also check the bubble index. Built with gfaidx, they index small graphs and compare the extracted bubbles with a direct cut; this needs Python 3.

## Usage

```bash
./build/bubblegun_cpp -g /path/to/graph.gfa --log_file run.log bchains
```

Examples:

```bash
./build/bubblegun_cpp -g ../benchmark_graphs/GCA.cleaned.gfa --log_file GCA.cleaned.log bchains
./build/bubblegun_cpp -g ../benchmark_graphs/GCA.cleaned.gfa bchains --bubble_json GCA.cleaned.json
./build/bubblegun_cpp -g ../benchmark_graphs/GCA.cleaned.gfa bchains --only_simple
./build/bubblegun_cpp -g ../benchmark_graphs/GCA.cleaned.gfa bchains --chains_gfa GCA.cleaned.chains.gfa
```

## Cycles, inversions and hairpins

By default BubbleGun2 finds simple bubbles, insertions and superbubbles, which contain no cycles or inversions. With `--cyclic` it also reports

- `complex` bubbles: closed regions between two nodes with a cycle, an inversion or both inside, such as tandem repeats and inverted segments;
- `hairpin`s: closed regions with a single end node, where every walk comes back out in the other direction.

```bash
./build/bubblegun_cpp -g graph.gfa bchains --cyclic --bubble_json bubbles.json
```

In the JSON these have three more fields, `cycle`, `inversion` and `walk_ends` (the ends with the directions of a walk through the bubble):

```json
{"type":"complex","id":7,"cycle":false,"inversion":true,"walk_ends":[">12","<40"],"ends":["12","40"],"inside":["13","14"]}
```

The other bubbles stay the same, and all are nested or apart. The exact definitions are in [docs/definitions.md](docs/definitions.md).

The `ends` of a chain are two nodes, one if the chain runs into a hairpin, and none if it is circular or has hairpins on both sides.

`--cyclic` needs the whole graph, so it does not work with `bchains --region`, and not yet with `--ordered_gfa`. To look up complex bubbles and hairpins by region, use `index --cyclic` and `extract --region` (see below).

## Bubble-ordered GFA

`--ordered_gfa out.gfa` writes the whole graph with its `S` and `L` lines reordered so that every bubble is one continuous stretch of lines: the `S` line of one end, the nodes and links of the bubble, and the `S` line of the other end. Nested bubbles are continuous stretches inside their parent's.

- Neighbouring bubbles of a chain share an end node, so their stretches overlap by that one `S` line. No link is shared.
- The links into a bubble's last node come before that node's `S` line, which GFA allows but a one-pass parser may not expect.
- Links outside every bubble follow the segments, and `P`/`W` lines come last. All lines are copied unchanged.
- The bubble closing a circular chain cannot be continuous and has `continuous` 0.

`out.gfa.bubbles.tsv` lists the bubbles in file order with their parent, 1-based lines, and 0-based byte offset and size. The offsets also work after compression with bgzip:

```bash
bgzip -i out.gfa
bgzip -b START_BYTE -s N_BYTES out.gfa.gz
```

## Indexed graphs: extract a bubble with its paths

`index` prepares a graph once; `extract` then pulls out any bubble with its `S` and `L` lines and the piece of every `P` and `W` line through it, in milliseconds and without reading the rest of the graph. Both use [gfaidx](https://github.com/fawaz-dabbaghieh/gfaidx): `index` needs the `gfaidx` program, and `extract` needs a build with its library (see below).

```bash
./build/bubblegun_cpp -g chr22.gfa index chr22.indexed.gfa.gz --threads 4

# all bubbles, one per line, with their ids
./build/bubblegun_cpp -g chr22.indexed.gfa.gz extract --table bubbles.tsv

# by id, by the two end nodes, or by region
./build/bubblegun_cpp -g chr22.indexed.gfa.gz extract --id 182890 -o bubble.gfa
./build/bubblegun_cpp -g chr22.indexed.gfa.gz extract --ends 54623900 54703989 -o bubble.gfa
./build/bubblegun_cpp -g chr22.indexed.gfa.gz extract --region chr22:20000000-20100000 --reference CHM13 -o region.gfa
```

What is written:

- Segments and links are copied unchanged. Links between the outer sides of the ends, such as the link that repeats a whole bubble, are left out.
- A path gives one piece for every time it passes the bubble, in the direction in which it passes. Pieces have coordinates as in `gfaidx get_region --with_coords`: start and end on `W` lines, and `:start-end` at the end of `P` names. A path that only touches an end node is left out.
- `--region` takes the outermost bubbles that the reference passes in the region. With `--contained`, it takes only bubbles whose ends both lie in the region, which is useful inside a very large bubble.
- With `index --cyclic`, complex bubbles and hairpins can be extracted too. A path through a hairpin gives one piece that comes back out of its end.
- Several bubbles go into one GFA with `-o`, or into one file each with `--out_dir`. `--nested` adds all bubbles nested in the chosen ones to `--out_dir` and `--table`; `-o` always contains them.

A graph that gfaidx has already indexed only needs the bubbles:

```bash
./build/bubblegun_cpp -g chr22.gfa index chr22.indexed.gfa.gz --only_bubbles
```

### The bubble index file

`index` runs `gfaidx index_gfa` and writes one more file, `<graph>.bbx`. The rest is an ordinary gfaidx index, so all gfaidx commands work on it.

The `.bbx` holds 20 bytes per bubble (where it is, its type, the sides of its ends, its parent, its length, and if it has a cycle or inversion) and the node names in an order in which every bubble is one stretch. Ids are the places in this order, so the bubbles nested in bubble `i` are `i + 1`, `i + 2`, and so on. They are not the ids of `--bubble_json`; use `--ends` to go from one to the other. The layout is described in `src/bubble_index/bubble_file.h`.

### Blocks made from the bubbles

gfaidx stores a graph in separately compressed blocks, by default the communities that it finds itself. These already keep almost every bubble in one block. With `--bubble_blocks`, bubblegun chooses the blocks:

- consecutive bubbles of a chain share a block, up to `--max_block_nodes` nodes and `--max_block_bp` bases;
- a bubble that fits into a block is not cut, except that an end node shared with the next bubble can be in the neighboring block;
- a larger bubble is cut between the bubbles nested in it;
- nodes outside all bubbles share a block with their neighbors.

This makes `index` faster, but not `extract`: every query also reads the links between blocks, and in tangled graphs there are more of them than with gfaidx's communities. By default the number of nodes in a block grows with the square root of the graph. The option needs a gfaidx whose `index_gfa` has `--communities`.

### Checking an index

`tests/check_extract.py` compares extracted bubbles with cutting them directly out of the original GFA:

```bash
python3 tests/check_extract.py build/bubblegun_cpp chr22.gfa chr22.indexed.gfa.gz --count 300
```

## Bubbles in a region of an indexed graph

The `.gfa.gz` written by `gfaidx index_gfa` can be given to `-g` like any other GFA. Built with gfaidx, `bchains --region` finds the bubbles with at least one end in a region (all haplotypes) and reads only the communities it needs. It does not need the bubble index:

```bash
cmake -S . -B build -DBUBBLEGUN_WITH_GFAIDX=ON -DCMAKE_PREFIX_PATH=/path/to/gfaidx-install
./build/bubblegun_cpp -g chr22.indexed.gfa.gz bchains --region chr22:20000000-20100000 --reference CHM13 --bubble_json region.json
```

The bubbles are the same as in a run on the whole graph, unless a warning says that some searches were given up at `--max_communities` (default 64). Chains and parents are built only from the bubbles found, and a bubble that encloses the region without an end in it is not reported.

## Benchmarking

[benchmark/](benchmark/README.md) compares BubbleGun2 with BubbleGun, BubbleFinder, Billi, vg and gfatools with one command.
