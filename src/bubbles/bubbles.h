#ifndef BUBBLEGUN_CPP_BUBBLES_BUBBLES_H
#define BUBBLEGUN_CPP_BUBBLES_BUBBLES_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace bubblegun::graph {
class PackedGraph;
}

namespace bubblegun::bubbles {

inline constexpr std::size_t no_parent = std::numeric_limits<std::size_t>::max();

// Complex and Hairpin only come up with DetectOptions::cyclic; see
// docs/definitions.md for all of them.
enum class BubbleType {
    Simple,
    Super,
    Insertion,
    Complex,  // like a superbubble, but with cycles or inversions inside
    Hairpin,  // has a single end: walks come back out of it reversed
};

struct Bubble {
    // Node indices in the PackedGraph; graph.node_id() gives their names.
    // Both ends of a hairpin are the same.
    std::uint32_t source = 0;
    std::uint32_t sink = 0;
    // Whether each end faces the bubble with its end side ('>source' in a walk
    // through the bubble if source_is_end) or its start side.
    bool source_is_end = false;
    bool sink_is_end = false;
    // In topological order from the source. Complex bubbles and hairpins have
    // no such order, only one close to it.
    std::vector<std::uint32_t> inside;
    BubbleType type = BubbleType::Super;
    // What sets complex bubbles and hairpins apart; false for the others.
    bool has_cycle = false;
    bool has_inversion = false;
    // Index (in the returned vector) of the smallest superbubble, complex
    // bubble or hairpin whose inside
    // holds this bubble's ends and inside, or no_parent at the top level.
    // Following parents gives the full nesting stack, innermost first.
    std::size_t parent = no_parent;
};

struct DetectOptions {
    bool only_simple = false;
    bool only_super = false;
    // Also find complex bubbles and hairpins. Not with the options above.
    bool cyclic = false;
};

// Finds every bubble independently (no chaining) and fills in the nesting.
std::vector<Bubble> find_bubbles(graph::PackedGraph& graph, const DetectOptions& options = {});

// For graphs that are only partly in memory, such as a few communities of a
// gfaidx index. One search starts from one side of a node.
struct SearchSide {
    std::uint32_t node = 0;
    bool is_end = false;
};

struct StoppedSearch {
    SearchSide start;
    std::uint32_t unloaded_node = 0;
};

// Runs the given searches and appends the bubbles they find to `found`.
// `unloaded` flags the nodes whose links are not all in the graph. A search
// that reaches one is stopped and returned, to be repeated once the node is
// loaded; the others give the same answer as on the whole graph.
std::vector<StoppedSearch> search_partial(graph::PackedGraph& graph,
                                          const std::vector<std::uint8_t>& unloaded,
                                          const std::vector<SearchSide>& searches,
                                          std::vector<Bubble>& found);

// Drops the second copy of bubbles found from both ends and assigns parents.
void merge_and_nest(std::vector<Bubble>& bubbles);

std::string bubble_type_name(BubbleType type);

}  // namespace bubblegun::bubbles

#endif  // BUBBLEGUN_CPP_BUBBLES_BUBBLES_H
