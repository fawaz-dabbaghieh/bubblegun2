#ifndef BUBBLEGUN_CPP_BCHAINS_BCHAINS_H
#define BUBBLEGUN_CPP_BCHAINS_BCHAINS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bubbles/bubbles.h"

namespace bubblegun::graph {
class PackedGraph;
}

namespace bubblegun::util {
class Logger;
}

namespace bubblegun::bchains {

using bubbles::BubbleType;
using bubbles::bubble_type_name;

// A found bubble plus the chain-numbered ids used in the JSON output.
struct Bubble : bubbles::Bubble {
    std::size_t id = 0;
    std::size_t parent_chain = 0;
    std::size_t parent_sb = 0;
    std::size_t chain_id = 0;
};

struct BubbleChain {
    std::vector<std::size_t> bubble_indices;
    std::vector<std::size_t> sorted_bubble_indices;
    // Two nodes; one if the chain closes in a hairpin; none if it is circular
    // or has a hairpin on both sides.
    std::vector<std::uint32_t> ends;
    std::size_t id = 0;
    std::size_t parent_chain = 0;
    std::size_t parent_sb = 0;
};

struct BChainStats {
    std::size_t simple_bubbles = 0;
    std::size_t superbubbles = 0;
    std::size_t insertions = 0;
    // Only with Options::cyclic. A complex bubble can have both a cycle and an
    // inversion; every hairpin is an inversion.
    std::size_t complex_bubbles = 0;
    std::size_t complex_with_cycle = 0;
    std::size_t complex_with_inversion = 0;
    std::size_t hairpins = 0;
    std::size_t hairpins_with_cycle = 0;
    double sequence_coverage_pct = 0.0;
    double node_coverage_pct = 0.0;
    std::uint64_t longest_chain_sequence_bp = 0;
    std::size_t longest_chain_bubbles = 0;
};

struct Options {
    bool only_simple = false;
    bool only_super = false;
    bool cyclic = false;  // also find complex bubbles and hairpins
};

struct Result {
    std::vector<Bubble> bubbles;
    std::vector<BubbleChain> chains;
    BChainStats stats;
};

Result run(graph::PackedGraph& graph, const Options& options, util::Logger* logger = nullptr);
// Chains, numbers and nests bubbles that were already found (with find_bubbles
// or on part of an indexed graph), as run does with those of the whole graph.
Result chain_bubbles(const graph::PackedGraph& graph,
                     std::vector<bubbles::Bubble> found,
                     util::Logger* logger = nullptr);
void write_json(const graph::PackedGraph& graph, const Result& result, const std::string& output_path);
void write_chain_gfa(const graph::PackedGraph& graph, const Result& result, const std::string& output_path);

}  // namespace bubblegun::bchains

#endif  // BUBBLEGUN_CPP_BCHAINS_BCHAINS_H
