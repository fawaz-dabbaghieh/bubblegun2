# bubblegun_cpp

`bubblegun_cpp` is a focused C++ rewrite of BubbleGun's `bchains` workflow. The current implementation follows the packed-graph path in the Python codebase and keeps the runtime traversal data in dense arrays rather than a dictionary-based graph.

## Current scope

- Supported subcommand: `bchains`
- Supported options: `--bubble_json`, `--only_simple`, `--only_super`, `--cyclic`, `--save_memory`, `--chains_gfa`, `--ordered_gfa`, `--threads`, and `--region` when built with gfaidx
- Not implemented yet: `--fasta`, `--out_haplos`, and the other BubbleGun subcommands

## Design summary

- The graph loader reads the file once and builds a two-sided packed adjacency structure from GFA `L` lines. Numeric node ids are stored as numbers, and `P` and `W` lines are skipped.
- Graphs need fewer than 2^31 nodes and 2^31 links.
- The public graph API is handle-style and exposes oriented node handles through `get_handle`, `flip`, and `follow_edges`.
- Bubble detection uses the same packed superbubble search strategy as the Python implementation, then chains bubbles by shared endpoints and annotates nested superbubbles for JSON compatibility.

## Library

Bubble detection is also a static library, `bubblegun`, usable without the CLI. `find_bubbles` finds every bubble independently (no chaining) and gives each one its `parent`: the index of the smallest superbubble containing it, or `no_parent` at the top level. Following parents gives the full nesting stack, innermost first.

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

The tests compare the detected bubbles, with and without `--cyclic`, with a brute-force search on 80,000 small random graphs, and the GFA loader with a simple one on 4,000 random files.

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

`--cyclic` needs the whole graph, so it does not work with `--region`, and not yet with `--ordered_gfa`.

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

## Graphs indexed by gfaidx

The `.gfa.gz` written by `gfaidx index_gfa` can be given to `-g` like any other GFA. Built with gfaidx, `--region` finds the bubbles with at least one end in a region (all haplotypes) and reads only the communities it needs:

```bash
cmake -S . -B build -DBUBBLEGUN_WITH_GFAIDX=ON -DCMAKE_PREFIX_PATH=/path/to/gfaidx-install
./build/bubblegun_cpp -g chr22.indexed.gfa.gz bchains --region chr22:20000000-20100000 --reference CHM13 --bubble_json region.json
```

The bubbles are the same as in a run on the whole graph, unless a warning says that some searches were given up at `--max_communities` (default 64). Chains and parents are built only from the bubbles found, and a bubble that encloses the region without an end in it is not reported.

## Benchmarking

The requested timing binary for local tests is:

```bash
/workspace/fawaz/miniforge/envs/bubblegun_cpp/bin/time -v
```

Example:

```bash
/workspace/fawaz/miniforge/envs/bubblegun_cpp/bin/time -v ./build/bubblegun_cpp -g ../benchmark_graphs/GCA.cleaned.gfa --log_file GCA.cleaned.log bchains
```
