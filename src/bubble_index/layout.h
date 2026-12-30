#ifndef BUBBLEGUN_CPP_BUBBLE_INDEX_LAYOUT_H
#define BUBBLEGUN_CPP_BUBBLE_INDEX_LAYOUT_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "bubbles/bubbles.h"

namespace bubblegun::graph {
class PackedGraph;
}

namespace bubblegun::bubble_index {

inline constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();

// A bubble in the node order. Its nodes inside are the positions
// [first, first + count), unless continuous is false.
struct PlacedBubble {
    std::uint32_t bubble = 0;     // index in the bubbles given to make_layout
    std::uint32_t parent = none;  // row of the smallest bubble around it
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    bool continuous = true;
};

// An order of all nodes in which the inside of every bubble is one stretch,
// nested bubbles are stretches within it, and a chain is written as
// end, inside, end, inside, ..., end.
struct Layout {
    std::vector<std::uint32_t> order;     // position -> node
    std::vector<std::uint32_t> position;  // node -> position
    // Rows sorted by position: a bubble comes right before those nested in it.
    std::vector<PlacedBubble> bubbles;
};

// The sides of a bubble's end nodes that face it (node * 2 + 1 for the end
// side). second is none for a bubble with one end, given as source == sink with
// the same side twice.
struct EndSides {
    std::uint32_t first = none;
    std::uint32_t second = none;
};
EndSides end_sides(const bubbles::Bubble& bubble);

// Bubbles are expected to be nested or disjoint. One that is not still gets a
// row, with continuous set to false.
Layout make_layout(const graph::PackedGraph& graph, const std::vector<bubbles::Bubble>& bubbles);

struct BlockLimits {
    std::uint32_t max_nodes = 0;  // 0 for default_block_nodes
    std::uint64_t max_bp = 1000000;
};

// A query reads its own block, and for every block of the graph an index entry
// and the links to other blocks. The sum is smallest for blocks that grow with
// the square root of the graph.
std::uint32_t default_block_nodes(std::size_t node_count);

// Cuts the node order into blocks within the limits (a longer node gets a block
// of its own) and returns the first position of each, followed by the number of
// nodes. A bubble that fits into a block is kept whole; a larger one is cut
// between the bubbles nested in it. Among equal cuts, one with few links across
// it is taken.
std::vector<std::uint32_t> plan_blocks(const graph::PackedGraph& graph,
                                       const Layout& layout,
                                       const BlockLimits& limits);

}  // namespace bubblegun::bubble_index

#endif  // BUBBLEGUN_CPP_BUBBLE_INDEX_LAYOUT_H
