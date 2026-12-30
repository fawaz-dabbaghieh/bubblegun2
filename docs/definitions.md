# What BubbleGun2 reports

A *walk* passes nodes from one side to the other and follows links between them, as `P` and `W` lines do. A *tip* is a node with no link on one side. A bubble has two *end* nodes and holds the nodes *inside*; the ends themselves are not inside.

## Default: simple bubbles, insertions and superbubbles

Two end nodes and the nodes between them such that

1. **closed**: the inside is connected to the rest of the graph only through the two ends, and only through the sides of the ends that face it;
2. **no dead ends**: there are no tips inside;
3. **one direction**: no walk inside repeats a node, and none passes a node in one direction that another walk from the same end passes in the other;
4. **smallest**: no node inside divides it into two bubbles;
5. there is at least one node inside.

These are the non-trivial *ultrabubbles* of Paten et al. (2018). A `simple` bubble has two alleles of one node each, an `insertion` has one node that can be skipped, and all others are `super`.

## With `--cyclic`: complex bubbles and hairpins

Repeats and inversions break rule 3. The option replaces rules 2 and 3 by a weaker one:

- **what goes in can come out**: every node inside lies on a walk that comes in through an end and goes out through an end, the same or the other one.

This gives two more types.

**`complex`**: a closed region between two ends, like a superbubble, with a cycle, an inversion or both inside. Cutting both end nodes separates it from the rest of the graph.

**`hairpin`**: a closed region with a single end. Cutting this one node separates it from the rest of the graph. The only way out is the way in, so every walk through it comes back out of the end node in the other direction. Both `ends` in the output are the same node. The inside can be empty, if the end node is linked to itself.

Each of them says what sets it apart:

- `cycle`: a walk inside can pass the same node twice in the same direction, as in a tandem repeat with a variable number of copies.
- `inversion`: a walk can come in through an end and go out through the same end. The sequence on the way can then be read in both directions.

A bubble around another one also contains its cycles and inversions, so it has the same labels. The innermost bubble with a label shows where the cycle or inversion is.

## Nesting

Two bubbles never overlap in part: one is inside the other, or they share at most end nodes. Four rules make sure of this.

- **Outside.** A region lies on the side of its ends that has no tips. If a component has no tips, as in a circular genome, it is opened at its longest node that is not inside a default bubble (the first one in the file if several are equally long). This node is then not inside any region, but can be an end.
- **Smallest.** As for default bubbles, a node inside does not divide the region into two regions.
- **Hairpins in a row.** If a one-ended region contains another one, and this holds all further ones in it, the first is cut there: a complex or default bubble from the first to the second node, then the inner hairpin. So a line of nodes that ends in a loop has one hairpin, at its last node. If two or more hairpins lie side by side in a one-ended region, the region is itself a hairpin around them.
- **Rows come first.** A region with two ends must not contain the second node of such a row without the first.

Every default bubble is also found with these rules, so `--cyclic` only adds to the default output.

## Compared with other tools

- **Billi** (panbubbles and hairpins) asks for every node inside to lie on a walk from one end *to the other*, and allows no hairpins inside. BubbleGun2 also reports regions around a hairpin, and regions with a node that only walks turning back can pass. If a region passes Billi's test only together with its neighbour, Billi's exact mode reports the two as one, and BubbleGun2 reports both.
- **BubbleFinder** (d-bubbles) does not ask for regions to be closed, so its d-bubbles can have links to the rest of the graph. They always have two ends, so there are no hairpins.
