#ifndef BUBBLEGUN_CPP_ORDERED_ORDERED_GFA_H
#define BUBBLEGUN_CPP_ORDERED_ORDERED_GFA_H

#include <cstddef>
#include <string>

#include "bchains/bchains.h"

namespace bubblegun::graph {
class PackedGraph;
}

namespace bubblegun::ordered {

struct Summary {
    std::size_t bubbles = 0;
    // Bubbles without one continuous range: the bubble closing a circular
    // chain, whose sink was already written as the chain's first node.
    std::size_t broken = 0;
    std::size_t links_outside_bubbles = 0;
};

// Rewrites input_gfa with its S and L lines ordered so that every bubble is one
// continuous stretch of lines: from its first end's S line to its other end's S
// line, with exactly the nodes and links of the bubble between them. Nested
// bubbles are continuous stretches inside their parent's. Neighbouring bubbles
// of a chain share an end, so their stretches overlap by that one S line.
//
// Lines are copied verbatim. H lines go first, links outside every bubble after
// all segments, and other lines (P, W, ...) last. The links into a bubble's
// last node come before that node's S line.
//
// index_path gets a TSV with the lines and bytes of each bubble's stretch.
// graph and result must come from input_gfa.
Summary write_ordered_gfa(const graph::PackedGraph& graph,
                          const bchains::Result& result,
                          const std::string& input_gfa,
                          const std::string& output_gfa,
                          const std::string& index_path);

}  // namespace bubblegun::ordered

#endif  // BUBBLEGUN_CPP_ORDERED_ORDERED_GFA_H
