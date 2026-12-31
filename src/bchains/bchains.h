#ifndef BUBBLEGUN_CPP_BCHAINS_BCHAINS_H
#define BUBBLEGUN_CPP_BCHAINS_BCHAINS_H

#include <array>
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

using bubbles::Bubble;
using bubbles::BubbleType;
using bubbles::bubble_type_name;

struct BubbleChain {
    // Its bubbles have the ids first_id to first_id + bubble_count - 1.
    std::uint32_t first_id = 0;
    std::uint32_t bubble_count = 0;
    // Two nodes; one if the chain closes in a hairpin; none if it is circular
    // or has a hairpin on both sides.
    std::array<std::uint32_t, 2> ends{};
    std::uint32_t end_count = 0;
    // Ids of the smallest bubble around it and that one's chain, 0 without one.
    std::uint32_t parent_sb = 0;
    std::uint32_t parent_chain = 0;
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
    unsigned threads = 1;
    // Free the links of the graph once all bubbles are found. write_chain_gfa
    // needs them.
    bool drop_links = false;
};

struct Result {
    bubbles::BubbleList bubbles;
    // Chains and bubbles are numbered from 1, the bubbles along each chain and
    // one chain after the other: chain i + 1 is chains[i], and bubble i + 1 is
    // bubbles[by_id[i]].
    std::vector<BubbleChain> chains;
    std::vector<std::uint32_t> by_id;
    BChainStats stats;

    [[nodiscard]] const Bubble& bubble_with_id(std::uint32_t id) const { return bubbles[by_id[id - 1]]; }
};

Result run(graph::PackedGraph& graph, const Options& options, util::Logger* logger = nullptr);
// Chains, numbers and nests bubbles that were already found (with find_bubbles
// or on part of an indexed graph), as run does with those of the whole graph.
Result chain_bubbles(const graph::PackedGraph& graph,
                     bubbles::BubbleList found,
                     util::Logger* logger = nullptr);
void write_json(const graph::PackedGraph& graph,
                const Result& result,
                const std::string& output_path,
                unsigned threads = 1);
void write_chain_gfa(const graph::PackedGraph& graph, const Result& result, const std::string& output_path);

}  // namespace bubblegun::bchains

#endif  // BUBBLEGUN_CPP_BCHAINS_BCHAINS_H
