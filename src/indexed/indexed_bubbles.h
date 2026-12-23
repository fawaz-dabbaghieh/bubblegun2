#ifndef BUBBLEGUN_CPP_INDEXED_INDEXED_BUBBLES_H
#define BUBBLEGUN_CPP_INDEXED_INDEXED_BUBBLES_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bubbles/bubbles.h"
#include "graph/packed_graph.h"

namespace bubblegun::indexed {

struct RegionOptions {
    std::string reference;  // sample of the W lines, empty for P lines and rGFA
    std::string sequence;
    std::uint64_t begin = 0;  // 0-based, half-open
    std::uint64_t end = 0;
    // Searches that would need more communities than this are given up.
    std::size_t max_communities = 64;
};

struct RegionResult {
    // The loaded part of the graph, without sequences. Bubble indices refer to it.
    graph::PackedGraph graph;
    std::vector<bubbles::Bubble> bubbles;
    std::size_t region_nodes = 0;
    std::size_t communities_loaded = 0;
    std::size_t communities_total = 0;
    // Searches (one per node side) given up at max_communities. Zero means the
    // bubbles are exactly those a search of the whole graph would find.
    std::size_t unresolved_searches = 0;
};

// Finds every bubble with at least one end among the nodes of a region (all
// haplotypes) of a gfaidx-indexed graph, reading only the communities that the
// searches reach. Bubble parents are assigned among the bubbles found.
RegionResult find_region_bubbles(const std::string& indexed_gfa, const RegionOptions& options);

}  // namespace bubblegun::indexed

#endif  // BUBBLEGUN_CPP_INDEXED_INDEXED_BUBBLES_H
