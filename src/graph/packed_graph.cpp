#include "graph/packed_graph.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace bubblegun::graph {

void check_graph_size(std::uint64_t nodes, std::uint64_t links) {
    constexpr std::uint64_t limit = std::uint64_t{1} << 31U;
    if (nodes >= limit || links >= limit) {
        throw std::runtime_error("The graph is too large: " + std::to_string(nodes) + " nodes and " +
                                 std::to_string(links) + " links, but fewer than " + std::to_string(limit) +
                                 " of each are supported");
    }
}

PackedGraph PackedGraph::from_edges(std::vector<std::string> node_ids,
                                    std::vector<std::uint32_t> node_lengths,
                                    const std::vector<Edge>& edges) {
    if (node_ids.size() != node_lengths.size()) {
        throw std::invalid_argument("from_edges needs one length per node id");
    }

    PackedGraph graph;
    for (const std::string& node_id : node_ids) {
        graph.names_.append(node_id);
    }
    std::vector<std::string>().swap(node_ids);
    graph.names_.finish(false);
    graph.node_lengths_ = std::move(node_lengths);
    for (const std::uint32_t length : graph.node_lengths_) {
        graph.total_sequence_length_ += length;
    }

    bool with_overlaps = false;
    for (const Edge& edge : edges) {
        if (edge.from >= graph.node_count() || edge.to >= graph.node_count()) {
            throw std::out_of_range("Edge references a node index past the last node");
        }
        with_overlaps = with_overlaps || edge.overlap != 0;
    }

    // The same sides an L line uses: a '+' source leaves from its end, a '-'
    // target is entered at its end.
    graph.set_links(edges.size(), with_overlaps, [&](auto&& add_link) {
        for (const Edge& edge : edges) {
            add_link(graph.make_side(edge.from, !edge.from_reverse), graph.make_side(edge.to, edge.to_reverse),
                     edge.overlap);
        }
    });

    graph.allocate_search_marks();
    return graph;
}

void PackedGraph::allocate_search_marks() {
    node_visit_marks_.assign(node_count(), 0);
    side_seen_marks_.assign(node_count() * 2, 0);
    side_stack_marks_.assign(node_count() * 2, 0);
    side_processed_marks_.assign(node_count() * 2, 0);
}

std::uint32_t PackedGraph::unique_side_neighbor_count(node_index_t node_index, bool is_end) const {
    const side_t side = make_side(node_index, is_end);
    const auto [start, finish] = side_range(side);
    if (finish <= start) {
        return 0;
    }
    if ((finish - start) == 1) {
        return 1;
    }

    std::vector<node_index_t> neighbors;
    neighbors.reserve(finish - start);
    for (std::uint32_t offset = start; offset < finish; ++offset) {
        neighbors.push_back(side_to_node(adjacent_sides_[offset]));
    }
    std::sort(neighbors.begin(), neighbors.end());
    return static_cast<std::uint32_t>(std::unique(neighbors.begin(), neighbors.end()) - neighbors.begin());
}

std::vector<PackedGraph::node_index_t> PackedGraph::neighbor_pair(node_index_t node_index) const {
    std::vector<node_index_t> neighbors;
    neighbors.reserve(side_degree(node_index, false) + side_degree(node_index, true));

    for_each_edge_on_side(node_index, false, [&](side_t side, std::uint32_t) {
        neighbors.push_back(side_to_node(side));
    });
    for_each_edge_on_side(node_index, true, [&](side_t side, std::uint32_t) {
        neighbors.push_back(side_to_node(side));
    });

    std::sort(neighbors.begin(), neighbors.end());
    return neighbors;
}

bool PackedGraph::has_neighbor(node_index_t node_index, node_index_t other_index) const {
    bool found = false;
    for_each_edge_on_side(node_index, false, [&](side_t side, std::uint32_t) {
        if (side_to_node(side) == other_index) {
            found = true;
        }
    });
    if (found) {
        return true;
    }
    for_each_edge_on_side(node_index, true, [&](side_t side, std::uint32_t) {
        if (side_to_node(side) == other_index) {
            found = true;
        }
    });
    return found;
}

PackedGraph::SearchEpochs PackedGraph::next_search_epochs() {
    auto advance_epoch = [](std::uint32_t& epoch, std::vector<std::uint32_t>& marks) {
        ++epoch;
        if (epoch == 0) {
            std::fill(marks.begin(), marks.end(), 0);
            epoch = 1;
        }
        return epoch;
    };

    return SearchEpochs{
        advance_epoch(node_visit_epoch_, node_visit_marks_),
        advance_epoch(side_seen_epoch_, side_seen_marks_),
        advance_epoch(side_stack_epoch_, side_stack_marks_),
        advance_epoch(side_processed_epoch_, side_processed_marks_),
    };
}

}  // namespace bubblegun::graph
