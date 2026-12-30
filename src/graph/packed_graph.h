#ifndef BUBBLEGUN_CPP_GRAPH_PACKED_GRAPH_H
#define BUBBLEGUN_CPP_GRAPH_PACKED_GRAPH_H

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "graph/node_names.h"
#include "graph/text_table.h"

namespace bubblegun::graph {

// Throws if the node sides or link ends would not fit in 32-bit indices.
void check_graph_size(std::uint64_t nodes, std::uint64_t links);

class PackedGraph {
public:
    using node_index_t = std::uint32_t;
    using side_t = std::uint32_t;
    using handle_t = std::uint32_t;

    struct LoadOptions {
        bool store_sequences = false;
        bool store_optional_fields = false;
        std::size_t reader_buffer_size = 256 * 1024;
        std::uint64_t progress_every = 0;
        // Without this, overlaps read as 0. Graphs with only 0M and * links
        // need no memory for them either way.
        bool store_overlaps = true;
        // Needed by find_node.
        bool index_node_ids = true;
        // More than one helps with .gz files, most with those from bgzip.
        unsigned threads = 1;
    };

    struct SearchEpochs {
        std::uint32_t node_visit = 0;
        std::uint32_t side_seen = 0;
        std::uint32_t side_stack = 0;
        std::uint32_t side_processed = 0;
    };

    // One edge as in a GFA L line; "reverse" is the node's '-' orientation.
    struct Edge {
        node_index_t from = 0;
        bool from_reverse = false;
        node_index_t to = 0;
        bool to_reverse = false;
        std::uint32_t overlap = 0;
    };

#ifdef BUBBLEGUN_WITH_GFA_READER
    static PackedGraph load_from_gfa(const std::string& gfa_path, const LoadOptions& options);

    // The index of a node of a graph from load_from_gfa, which needs
    // LoadOptions::index_node_ids; throws if missing.
    [[nodiscard]] node_index_t find_node(std::string_view node_id) const;
#endif

    // Builds the graph from memory instead of a GFA file, with nodes indexed
    // by their position in node_ids.
    static PackedGraph from_edges(std::vector<std::string> node_ids,
                                  std::vector<std::uint32_t> node_lengths,
                                  const std::vector<Edge>& edges);

    [[nodiscard]] std::size_t node_count() const {
        return names_.size();
    }

    [[nodiscard]] bool empty() const {
        return names_.size() == 0;
    }

    [[nodiscard]] bool has_sequences() const {
        return sequences_.size() == node_count();
    }

    [[nodiscard]] bool has_optional_fields() const {
        return optional_fields_.size() == node_count();
    }

    [[nodiscard]] handle_t get_handle(node_index_t node_index, bool is_reverse) const {
        return (node_index << 1U) | static_cast<handle_t>(is_reverse);
    }

    [[nodiscard]] handle_t flip(handle_t handle) const {
        return handle ^ 1U;
    }

    [[nodiscard]] node_index_t get_node_index(handle_t handle) const {
        return handle >> 1U;
    }

    [[nodiscard]] bool get_is_reverse(handle_t handle) const {
        return (handle & 1U) != 0;
    }

    [[nodiscard]] side_t make_side(node_index_t node_index, bool is_end) const {
        return (node_index << 1U) | static_cast<side_t>(is_end);
    }

    [[nodiscard]] node_index_t side_to_node(side_t side) const {
        return side >> 1U;
    }

    [[nodiscard]] bool side_is_end(side_t side) const {
        return (side & 1U) != 0;
    }

    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> side_range(side_t side) const {
        return {side_offsets_[side], side_offsets_[side + 1]};
    }

    // By value, as numeric ids are not stored as text.
    [[nodiscard]] std::string node_id(node_index_t node_index) const {
        return names_[node_index];
    }

    [[nodiscard]] std::uint32_t node_length(node_index_t node_index) const {
        return node_lengths_[node_index];
    }

    [[nodiscard]] std::string_view node_sequence(node_index_t node_index) const {
        if (!has_sequences()) {
            return {};
        }
        return sequences_[node_index];
    }

    [[nodiscard]] std::string_view node_optional_fields(node_index_t node_index) const {
        if (!has_optional_fields()) {
            return {};
        }
        return optional_fields_[node_index];
    }

    [[nodiscard]] std::uint64_t total_sequence_length() const {
        return total_sequence_length_;
    }

    [[nodiscard]] std::uint64_t edge_count() const {
        return edge_count_;
    }

    [[nodiscard]] std::uint32_t side_degree(node_index_t node_index, bool is_end) const {
        const side_t side = make_side(node_index, is_end);
        return side_offsets_[side + 1] - side_offsets_[side];
    }

    template <typename Callback>
    void for_each_edge_on_side(node_index_t node_index, bool is_end, Callback&& callback) const {
        const side_t side = make_side(node_index, is_end);
        const auto [start, finish] = side_range(side);
        for (std::uint32_t offset = start; offset < finish; ++offset) {
            callback(adjacent_sides_[offset], overlaps_.empty() ? 0U : overlaps_[offset]);
        }
    }

    template <typename Callback>
    void follow_edges(handle_t handle, bool go_left, Callback&& callback) const {
        const node_index_t node_index = get_node_index(handle);
        const bool is_reverse = get_is_reverse(handle);
        const bool exit_is_end = go_left ? is_reverse : !is_reverse;

        for_each_edge_on_side(node_index, exit_is_end, [&](side_t target_side, std::uint32_t) {
            const node_index_t target_node = side_to_node(target_side);
            const bool target_reverse = go_left ? !side_is_end(target_side) : side_is_end(target_side);
            callback(get_handle(target_node, target_reverse));
        });
    }

    [[nodiscard]] std::uint32_t unique_side_neighbor_count(node_index_t node_index, bool is_end) const;
    [[nodiscard]] std::vector<node_index_t> neighbor_pair(node_index_t node_index) const;
    [[nodiscard]] bool has_neighbor(node_index_t node_index, node_index_t other_index) const;

    SearchEpochs next_search_epochs();

    std::vector<std::uint32_t>& mutable_node_visit_marks() {
        return node_visit_marks_;
    }

    std::vector<std::uint32_t>& mutable_side_seen_marks() {
        return side_seen_marks_;
    }

    std::vector<std::uint32_t>& mutable_side_stack_marks() {
        return side_stack_marks_;
    }

    std::vector<std::uint32_t>& mutable_side_processed_marks() {
        return side_processed_marks_;
    }

    [[nodiscard]] const std::vector<std::uint32_t>& adjacent_sides() const {
        return adjacent_sides_;
    }

private:
    friend class GfaLoader;

    // Fills in the links. Calls for_each_link twice, with a callback that takes
    // the two sides and the overlap of a link; both ends keep the link order.
    template <typename ForEachLink>
    void set_links(std::uint64_t link_count, bool with_overlaps, ForEachLink&& for_each_link) {
        check_graph_size(node_count(), link_count);
        edge_count_ = link_count;

        // Counting two places ahead leaves the start of side i in i + 1, which
        // the second round moves on to its end, the start of side i + 1.
        side_offsets_.assign(node_count() * 2 + 2, 0);
        for_each_link([&](side_t source, side_t target, std::uint32_t) {
            ++side_offsets_[std::size_t{source} + 2];
            ++side_offsets_[std::size_t{target} + 2];
        });
        for (std::size_t i = 2; i < side_offsets_.size(); ++i) {
            side_offsets_[i] += side_offsets_[i - 1];
        }

        const auto link_ends = static_cast<std::size_t>(link_count * 2);
        adjacent_sides_.assign(link_ends, 0);
        overlaps_.assign(with_overlaps ? link_ends : 0, 0);
        for_each_link([&](side_t source, side_t target, std::uint32_t overlap) {
            for (const auto& [side, other] : {std::pair{source, target}, std::pair{target, source}}) {
                const std::uint32_t offset = side_offsets_[std::size_t{side} + 1]++;
                adjacent_sides_[offset] = other;
                if (with_overlaps) {
                    overlaps_[offset] = overlap;
                }
            }
        });
        side_offsets_.pop_back();
    }

    void allocate_search_marks();

    NodeNames names_;
    std::vector<std::uint32_t> node_lengths_;
    TextTable sequences_;
    TextTable optional_fields_;

    std::vector<std::uint32_t> side_offsets_;
    std::vector<std::uint32_t> adjacent_sides_;
    std::vector<std::uint32_t> overlaps_;  // empty if they are all 0

    std::uint64_t total_sequence_length_ = 0;
    std::uint64_t edge_count_ = 0;

    std::vector<std::uint32_t> node_visit_marks_;
    std::vector<std::uint32_t> side_seen_marks_;
    std::vector<std::uint32_t> side_stack_marks_;
    std::vector<std::uint32_t> side_processed_marks_;

    std::uint32_t node_visit_epoch_ = 0;
    std::uint32_t side_seen_epoch_ = 0;
    std::uint32_t side_stack_epoch_ = 0;
    std::uint32_t side_processed_epoch_ = 0;
};

}  // namespace bubblegun::graph

#endif  // BUBBLEGUN_CPP_GRAPH_PACKED_GRAPH_H
