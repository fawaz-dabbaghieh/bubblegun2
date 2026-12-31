# How BubbleGun2 works

This page explains the algorithms and where they come from. What counts as a bubble is defined in [definitions.md](definitions.md).

| Step | Code |
|---|---|
| 1. Read the GFA file | `src/fs`, `src/graph` |
| 2. Find simple bubbles, insertions and superbubbles | `src/bubbles/bubbles.cpp` |
| 3. With `--cyclic`: find complex bubbles and hairpins | `src/bubbles/regions.cpp` |
| 4. Nest the bubbles and connect them into chains | `src/bubbles/bubbles.cpp`, `src/bchains` |
| 5. Write JSON or GFA, or index the graph | `src/bchains`, `src/ordered`, `src/bubble_index` |

## The graph

Every node has two *sides*, its start and its end, and a link joins two sides. Node `n` has the sides `2n` (start) and `2n + 1` (end), so the other side of a node is one bit away. The links of all sides are in one array, sorted by side, and a second array says where each side begins.

A walk that comes in at one side of a node leaves at the other. This handles both DNA strands without storing the graph twice.

## Default bubbles

The search is the one of Onodera et al. (2013), as in the first BubbleGun. It starts at one side of a node, the *source*, and moves away from it:

1. Take a node from the stack and mark it as passed.
2. Look at all nodes it leads to. A node goes on the stack once **every** link into the side we arrive at comes from a node already passed. Until then it waits.
3. If one node is on the stack and no other is waiting, all walks have come together. This node is the other end, the *sink*, and the nodes passed on the way are inside.
4. Stop without a bubble at a dead end, or on coming back to the source.

Example, with the links `2 → 3`, `2 → 4`, `3 → 5`, `4 → 5`, starting at the end of node 2:

| Passed | On the stack | Waiting | |
|---|---|---|---|
| 2 | 3, 4 | | both are only reached from 2 |
| 2, 4 | 3 | 5 | 5 also has a link from 3, which is not passed yet |
| 2, 4, 3 | 5 | | only 5 is left: a bubble from 2 to 5, with 3 and 4 inside |

A cycle never closes, because its first node waits for a link from its last one. That is why this search finds only bubbles without cycles.

Step 2 checks sides, not only nodes. Otherwise a link to the outer side of an end would be missed, and a region that is not closed would be reported. The first BubbleGun checks nodes, and reports a few such false bubbles.

**Each bubble once.** A bubble can be found from both of its ends. The searches go from the last side of the graph to the first. When one finds a bubble, the side at its other end is marked and needs no search.

**Threads.** The sides are divided into ranges of 65,536, and each thread takes the next free range. A bubble with ends in two ranges is found twice, and only the search from its higher side counts. The result is therefore the same for any number of threads.

**Time.** Nearly all searches stop after a few nodes. In the worst case, the time grows with the square of the graph size. Linear algorithms exist (Brankovic et al. 2016; Gärtner and Stadler 2019).

**Types.** One node inside, with one link to each end, is an `insertion`. Two nodes inside, each linked to both ends and only to them, are a `simple` bubble if no link joins the ends directly. All others are `super`.

## Complex bubbles and hairpins

The search above cannot find these, because they contain cycles or turn walks around. `--cyclic` uses the shape of the graph instead: **the ends of a bubble are the places where it can be cut out of the graph.**

- If cutting **two** nodes separates a part from the rest, they can be the ends of a complex bubble.
- If cutting **one** node separates a part from the rest, and that part has no dead ends, the node can be the end of a hairpin.

### 1. Make the graph smaller

The bubbles found before, and stretches without branches, need no second look. Each chain of them becomes a single step between its two end nodes.

### 2. Forget the directions

All sides that are linked with each other, directly or through other sides, become one point (a *junction*). Each node becomes a line between the junctions of its two sides. All dead ends share one point, the *root*, which stands for the outside. A part without dead ends, such as a circular genome, is cut open at its longest node.

### 3. Find the cuts

A depth-first search from the root gives a tree. Links back to earlier points close the cycles.

- **Two nodes** cut out a part together exactly if every cycle through one also goes through the other (*cycle equivalence*). The method of Johnson et al. (1994) finds all such groups in one pass. Sorted along the tree, each two neighbors in a group are the ends of a candidate.
- **One node** cuts off a part alone if no cycle goes through it, which makes it a *bridge*. Everything behind it is a candidate for a hairpin.

Several bridges can follow each other on the way to the same loop. Only the last one is the end of the hairpin, and what lies between two of them is a bubble with two ends. To find both with the same method, we add a line from the last bridge back to where the row begins. All bridges of the row are then on one cycle and form a group. If the way splits into two or more loops, the region around them is a hairpin as well.

### 4. Check each candidate

The steps before ignored the directions, so candidates have to be checked with real walks. From the inside out, we follow all walks that enter through each end:

- Every node inside must be passed in both directions, counting the walks from all ends. If not, some walk goes in and cannot come out, and the candidate is dropped, together with all candidates around it.
- If a walk can come back to a node in the same direction, the region has a **cycle**.
- If a walk comes back out of the end where it entered, the region has an **inversion**. This is always so for a hairpin.

A region that passed becomes a single step for the regions around it, so nothing is walked through again and again. The time grows linearly with the size of the graph plus the output.

### Example: a hairpin

Take the links `1+ → 2+`, `2+ → 3+`, `2+ → 4+` and `3+ → 4-`. A walk can go from 2 to 3, pass 4 backwards, and arrive at node 2 again, from the side where it left:

```
         ┌── 3 ──┐
1 ── 2 ──┤       │
         └── 4 ──┘
```

- Node 1 has a dead end, so the search starts there. Nodes 3 and 4 are on a cycle; 1 and 2 are not, so both are bridges in one row.
- Node 2 is the last bridge, so it is the candidate for a hairpin. Between 1 and 2 there is only a single link, which is not a bubble.
- Check: the walk `2+ 3+ 4-` passes node 3 forwards and 4 backwards, and `2+ 4+ 3-` does the opposite. Both nodes are passed in both directions, and both walks come back out of node 2.

```json
{"type":"hairpin","cycle":false,"inversion":true,"walk_ends":[">2","<2"],"ends":["2","2"],"inside":["4","3"]}
```

## Nesting and chains

Bubbles are either nested or apart. We go through them from small to large and note for each node the first, and so smallest, bubble around it. The parent of a bubble is the smallest bubble around its end nodes.

At most one bubble faces each side of a node. Two bubbles that share an end node lie on its two sides, so a chain is built by crossing a bubble, stepping over its end node, and entering the next one. A hairpin has only one end, so it closes its chain.

## Ordered and indexed graphs

- `bchains --ordered_gfa` writes the lines of the GFA so that every bubble is one continuous piece, and nested bubbles are pieces within it. The only exception is the bubble that closes a circular chain.
- `index` lets gfaidx compress and index the graph, and adds a file with the bubbles (`.bbx`). It numbers the nodes so that the inside of every bubble is one range, which takes only two numbers to store. `extract` looks the range up, asks gfaidx for these nodes, and cuts the `P` and `W` lines where they enter and leave the bubble.
- `bchains --region` runs the default search on the part of an indexed graph that is loaded. A search that reaches a node outside it stops, the missing part is loaded, and the search is repeated.

## Memory

Numeric node names are stored as numbers, sequences are only kept if an output needs them, and path lines are skipped while reading. A bubble takes 32 bytes, plus 4 for each node inside. The links are freed as soon as all bubbles are found, unless an output needs them.

## How we know it is correct

- The tests compare both searches with a slow program that applies the definitions directly, on tens of thousands of small random graphs.
- The benchmark compares the bubbles with those of BubbleFinder, vg, Billi and the first BubbleGun on real graphs (see [benchmark/](../benchmark/README.md)).

## Where the methods and the code come from

**Methods**

| Part | Source |
|---|---|
| Default search | Onodera et al. 2013, as in BubbleGun (Dabbaghie et al. 2022) |
| Definition of the default bubbles | ultrabubbles, Paten et al. 2018 |
| Finding cuts by cycle equivalence | Johnson et al. 1994 |
| Using it for bubbles: undirected graph, one point for all dead ends, checking the candidates | Li et al. 2024 (pangene), also used by Billi |
| Hairpins as a type of their own, with the last bridge as their end | Bhat et al. 2025 (Billi) |

What differs from pangene and Billi: known bubbles are reduced to single steps first; components without dead ends are opened at a node, where Billi stops with an error; hairpins can contain other hairpins; and each region says if it has a cycle or an inversion. The definitions also differ slightly, see [definitions.md](definitions.md#compared-with-other-tools).

**Code**

BubbleGun2 contains no code of other bubble tools. The searches were written for this project from the published methods. Billi's source was read to understand its definitions, but not copied. It uses these libraries:

| Library | Used for | License |
|---|---|---|
| [argparse](https://github.com/p-ranav/argparse) | command line; the only one included, as a submodule | MIT |
| [zlib](https://zlib.net) | gzip files | zlib |
| [libdeflate](https://github.com/ebiggers/libdeflate) (optional) | faster reading of bgzip files | MIT |
| [gfaidx](https://github.com/fawaz-dabbaghieh/gfaidx) (optional) | `index`, `extract` and `--region` | MIT |
| [React](https://react.dev) | web app | MIT |

## References

- Bhat, Mahajan, Jain (2025). Billi: accurate and scalable bubble detection in pangenome graphs. bioRxiv. [doi:10.1101/2025.11.21.689636](https://doi.org/10.1101/2025.11.21.689636)
- Brankovic et al. (2016). Linear-time superbubble identification algorithm for genome assembly. Theoretical Computer Science.
- Dabbaghie, Ebler, Marschall (2022). BubbleGun: enumerating bubbles and superbubbles in genome graphs. Bioinformatics.
- Gärtner, Stadler (2019). Direct superbubble detection. Algorithms.
- Johnson, Pearson, Pingali (1994). The program structure tree: computing control regions in linear time. PLDI.
- Li, Marin, Farhat (2024). Exploring gene content with pangene graphs. Bioinformatics. [doi:10.1093/bioinformatics/btae456](https://doi.org/10.1093/bioinformatics/btae456)
- Onodera, Sadakane, Shibuya (2013). Detecting superbubbles in assembly graphs. WABI.
- Paten et al. (2018). Superbubbles, ultrabubbles, and cacti. Journal of Computational Biology.
