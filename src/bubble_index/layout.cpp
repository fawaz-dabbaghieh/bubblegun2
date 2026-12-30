#include "bubble_index/layout.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "graph/packed_graph.h"

namespace bubblegun::bubble_index {

namespace {

using bubbles::Bubble;
using graph::PackedGraph;

// Depth-first walk over the graph that finishes a bubble before going on, one
// frame per open bubble. "Units" of a level are its chains and the nodes that
// belong to no bubble of that level.
class LayoutBuilder {
public:
    LayoutBuilder(const PackedGraph& graph, const std::vector<Bubble>& bubbles)
        : graph_(graph),
          bubbles_(bubbles),
          owner_(graph.node_count(), none),
          facing_(graph.node_count() * 2, none),
          started_(bubbles.size(), false) {
        layout_.position.assign(graph.node_count(), none);
        layout_.order.reserve(graph.node_count());
    }

    Layout run() {
        find_owners();
        walk();
        // Only nodes of overlapping bubbles can be left.
        for (std::uint32_t node = 0; node < graph_.node_count(); ++node) {
            if (!placed(node)) {
                place(node);
            }
        }
        add_rows();
        return std::move(layout_);
    }

private:
    struct Frame {
        std::uint32_t bubble = none;     // none for the top level
        std::uint32_t exit_side = none;  // the end to write after the bubble
        std::uint32_t next_side = none;  // on a chain, the side to leave its last node by
        std::size_t pending_begin = 0;
        std::uint32_t cursor = 0;
    };

    void find_owners() {
        std::vector<std::uint32_t> by_size(bubbles_.size());
        std::iota(by_size.begin(), by_size.end(), 0U);
        std::stable_sort(by_size.begin(), by_size.end(), [&](std::uint32_t a, std::uint32_t b) {
            return bubbles_[a].inside.size() < bubbles_[b].inside.size();
        });
        for (const std::uint32_t index : by_size) {
            for (const std::uint32_t node : bubbles_[index].inside) {
                if (owner_[node] == none) {
                    owner_[node] = index;
                }
            }
            const EndSides ends = end_sides(bubbles_[index]);
            for (const std::uint32_t side : {ends.first, ends.second}) {
                if (side != none && facing_[side] == none) {
                    facing_[side] = index;
                }
            }
        }
    }

    [[nodiscard]] bool placed(std::uint32_t node) const { return layout_.position[node] != none; }

    void place(std::uint32_t node) {
        layout_.position[node] = static_cast<std::uint32_t>(layout_.order.size());
        layout_.order.push_back(node);
    }

    // The bubble to enter from a side, if it was not written yet.
    [[nodiscard]] std::uint32_t open_bubble(std::uint32_t side) const {
        const std::uint32_t bubble = facing_[side];
        return bubble != none && !started_[bubble] ? bubble : none;
    }

    [[nodiscard]] std::uint32_t other_side(std::uint32_t bubble, std::uint32_t side) const {
        const EndSides ends = end_sides(bubbles_[bubble]);
        return ends.first == side ? ends.second : ends.first;
    }

    void add_neighbors(std::uint32_t side, std::uint32_t level) {
        const std::size_t begin = pending_.size();
        graph_.for_each_edge_on_side(side >> 1U, (side & 1U) != 0, [&](std::uint32_t target, std::uint32_t) {
            const std::uint32_t node = target >> 1U;
            if (!placed(node) && owner_[node] == level) {
                pending_.push_back(node);
            }
        });
        std::reverse(pending_.begin() + static_cast<std::ptrdiff_t>(begin), pending_.end());
    }

    void enter(std::uint32_t bubble, std::uint32_t side, std::uint32_t exit_side) {
        started_[bubble] = true;
        Frame frame;
        frame.bubble = bubble;
        frame.exit_side = exit_side;
        frame.pending_begin = pending_.size();
        frames_.push_back(frame);
        add_neighbors(side, bubble);
    }

    // Follows a chain outwards from a side of one of its nodes. Returns the
    // outer side of its last node, or the side facing a last bubble with one end.
    [[nodiscard]] std::uint32_t chain_end(std::uint32_t side) const {
        const std::uint32_t start = side >> 1U;
        while (true) {
            const std::uint32_t bubble = open_bubble(side);
            if (bubble == none) {
                return side;
            }
            const std::uint32_t other = other_side(bubble, side);
            if (other == none) {
                return side;
            }
            side = other ^ 1U;
            if ((side >> 1U) == start) {
                return side;  // circular
            }
        }
    }

    void start_unit(std::uint32_t node) {
        const std::uint32_t level = frames_.back().bubble;
        const std::uint32_t left = node << 1U;
        const std::uint32_t right = left | 1U;
        std::uint32_t outer = left;
        if (open_bubble(left) != none) {
            outer = right;
            if (open_bubble(right) != none) {
                // In the middle of a chain: start from its end closer to the
                // start of the file.
                outer = std::min(chain_end(left), chain_end(right));
            }
        }
        const std::uint32_t one_ended = open_bubble(outer);
        if (one_ended != none && other_side(one_ended, outer) == none) {
            enter(one_ended, outer, outer);
            return;
        }
        place(outer >> 1U);
        add_neighbors(outer, level);
        frames_.back().next_side = outer ^ 1U;
    }

    // Among the nodes reached last, takes the one that opens the fewest links to
    // nodes not written yet. This keeps neighbors close, also outside bubbles.
    std::uint32_t take_pending(const Frame& frame) {
        constexpr std::size_t choices = 16;
        const auto new_links = [&](std::uint32_t node) {
            std::int64_t change = 0;
            for (const std::uint32_t side : {node << 1U, (node << 1U) | 1U}) {
                if (open_bubble(side) != none) {
                    ++change;  // a chain, with links at its other end
                    continue;
                }
                graph_.for_each_edge_on_side(node, (side & 1U) != 0, [&](std::uint32_t target, std::uint32_t) {
                    change += placed(target >> 1U) ? -1 : 1;
                });
            }
            return change;
        };
        std::size_t best = pending_.size();
        std::int64_t best_change = std::numeric_limits<std::int64_t>::max();
        std::size_t seen = 0;
        for (std::size_t i = pending_.size(); i > frame.pending_begin && seen < choices;) {
            --i;
            if (placed(pending_[i])) {
                pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
                --best;  // also when nothing was chosen yet
                continue;
            }
            ++seen;
            const std::int64_t change = new_links(pending_[i]);
            if (change < best_change) {
                best_change = change;
                best = i;
            }
        }
        if (seen == 0) {
            return none;
        }
        const std::uint32_t node = pending_[best];
        pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(best));
        return node;
    }

    // The next node of the level that no link has led to.
    [[nodiscard]] std::uint32_t next_unreached(Frame& frame) const {
        const bool top = frame.bubble == none;
        const auto size = static_cast<std::uint32_t>(top ? graph_.node_count() : bubbles_[frame.bubble].inside.size());
        for (; frame.cursor < size; ++frame.cursor) {
            const std::uint32_t node = top ? frame.cursor : bubbles_[frame.bubble].inside[frame.cursor];
            if (!placed(node) && owner_[node] == frame.bubble) {
                return node;
            }
        }
        return none;
    }

    void walk() {
        frames_.push_back(Frame{});
        while (!frames_.empty()) {
            Frame& frame = frames_.back();
            if (frame.next_side != none) {
                const std::uint32_t side = frame.next_side;
                frame.next_side = none;
                const std::uint32_t bubble = open_bubble(side);
                if (bubble != none) {
                    enter(bubble, side, other_side(bubble, side));
                } else {
                    add_neighbors(side, frame.bubble);
                }
                continue;
            }
            std::uint32_t node = take_pending(frame);
            if (node == none) {
                node = next_unreached(frame);
            }
            if (node != none) {
                start_unit(node);
                continue;
            }

            const std::uint32_t exit = frame.exit_side;
            frames_.pop_back();
            if (exit != none && !placed(exit >> 1U) && owner_[exit >> 1U] == frames_.back().bubble) {
                place(exit >> 1U);
                frames_.back().next_side = exit ^ 1U;
            }
        }
    }

    void add_rows() {
        auto& rows = layout_.bubbles;
        rows.reserve(bubbles_.size());
        for (std::uint32_t index = 0; index < bubbles_.size(); ++index) {
            PlacedBubble row;
            row.bubble = index;
            row.count = static_cast<std::uint32_t>(bubbles_[index].inside.size());
            std::uint32_t last = 0;
            row.first = none;
            for (const std::uint32_t node : bubbles_[index].inside) {
                row.first = std::min(row.first, layout_.position[node]);
                last = std::max(last, layout_.position[node]);
            }
            if (row.count == 0) {
                // Links between the ends only. Right before the last end, so
                // that a bubble around the ends is also around this place.
                row.first = std::max(layout_.position[bubbles_[index].source], layout_.position[bubbles_[index].sink]);
            } else {
                row.continuous = last - row.first + 1 == row.count;
            }
            rows.push_back(row);
        }
        std::sort(rows.begin(), rows.end(), [](const PlacedBubble& a, const PlacedBubble& b) {
            if (a.first != b.first) {
                return a.first < b.first;
            }
            return a.count != b.count ? a.count > b.count : a.bubble < b.bubble;
        });

        std::vector<std::uint32_t> row_of(rows.size());
        std::vector<std::uint32_t> open;
        for (std::uint32_t row = 0; row < rows.size(); ++row) {
            row_of[rows[row].bubble] = row;
            if (!rows[row].continuous) {
                continue;
            }
            while (!open.empty() && rows[open.back()].first + rows[open.back()].count <= rows[row].first) {
                open.pop_back();
            }
            if (!open.empty()) {
                rows[row].parent = open.back();
            }
            if (rows[row].count != 0) {
                open.push_back(row);
            }
        }
        for (PlacedBubble& row : rows) {
            const std::size_t parent = bubbles_[row.bubble].parent;
            if (!row.continuous && parent != bubbles::no_parent) {
                row.parent = row_of[parent];
            }
        }
    }

    const PackedGraph& graph_;
    const std::vector<Bubble>& bubbles_;
    std::vector<std::uint32_t> owner_;   // smallest bubble with the node inside
    std::vector<std::uint32_t> facing_;  // bubble that a node side faces as an end
    std::vector<bool> started_;
    std::vector<Frame> frames_;
    std::vector<std::uint32_t> pending_;  // nodes to visit, shared by all frames
    Layout layout_;
};

// cost[p] rates a cut before position p: two for every bubble it cuts through,
// and one for separating a bubble from an end next to it.
std::vector<std::uint32_t> cut_costs(const Layout& layout) {
    const std::size_t nodes = layout.order.size();
    std::vector<std::int32_t> change(nodes + 2, 0);
    for (const PlacedBubble& row : layout.bubbles) {
        if (!row.continuous || row.count == 0) {
            continue;
        }
        const std::uint32_t end = row.first + row.count;
        change[row.first] += 1;
        change[row.first + 1] += 1;
        change[end] -= 1;
        change[end + 1] -= 1;
    }
    std::vector<std::uint32_t> cost(nodes + 1, 0);
    std::int32_t current = 0;
    for (std::size_t p = 0; p <= nodes; ++p) {
        current += change[p];
        cost[p] = static_cast<std::uint32_t>(current);
    }
    return cost;
}

// Number of links that a cut before each position separates.
std::vector<std::uint32_t> cut_links(const PackedGraph& graph, const Layout& layout) {
    const std::size_t nodes = layout.order.size();
    std::vector<std::int64_t> change(nodes + 1, 0);
    for (std::uint32_t p = 0; p < nodes; ++p) {
        for (const bool is_end : {false, true}) {
            graph.for_each_edge_on_side(layout.order[p], is_end, [&](std::uint32_t target, std::uint32_t) {
                const std::uint32_t q = layout.position[target >> 1U];
                if (q > p) {
                    ++change[p + 1];
                    --change[q + 1];
                }
            });
        }
    }
    std::vector<std::uint32_t> links(nodes + 1, 0);
    std::int64_t current = 0;
    for (std::size_t p = 0; p <= nodes; ++p) {
        current += change[p];
        links[p] = static_cast<std::uint32_t>(current);
    }
    return links;
}

}  // namespace

EndSides end_sides(const Bubble& bubble) {
    EndSides ends;
    ends.first = (bubble.source << 1U) | static_cast<std::uint32_t>(bubble.source_is_end);
    ends.second = (bubble.sink << 1U) | static_cast<std::uint32_t>(bubble.sink_is_end);
    if (ends.second == ends.first) {
        ends.second = none;
    }
    return ends;
}

Layout make_layout(const PackedGraph& graph, const std::vector<Bubble>& bubbles) {
    return LayoutBuilder(graph, bubbles).run();
}

std::uint32_t default_block_nodes(std::size_t node_count) {
    return std::max(1000U, static_cast<std::uint32_t>(1.5 * std::sqrt(static_cast<double>(node_count))));
}

std::vector<std::uint32_t> plan_blocks(const PackedGraph& graph, const Layout& layout, const BlockLimits& limits) {
    const auto nodes = static_cast<std::uint32_t>(layout.order.size());
    const std::uint32_t max_nodes = limits.max_nodes != 0 ? limits.max_nodes : default_block_nodes(nodes);
    const std::vector<std::uint32_t> cost = cut_costs(layout);
    const std::vector<std::uint32_t> links = cut_links(graph, layout);

    // The largest block that can start at a position.
    const auto furthest = [&](std::uint32_t start) {
        std::uint32_t end = start + 1;
        std::uint64_t bp = graph.node_length(layout.order[start]);
        while (end < nodes && end - start < max_nodes) {
            bp += graph.node_length(layout.order[end]);
            if (bp > limits.max_bp) {
                break;
            }
            ++end;
        }
        return end;
    };
    // The last of the cheapest cuts in [from, to].
    const auto cheapest = [&](std::uint32_t from, std::uint32_t to) {
        std::uint32_t best = to;
        for (std::uint32_t cut = to; cut > from;) {
            --cut;
            if (cost[cut] < cost[best]) {
                best = cut;
            }
        }
        return best;
    };

    std::vector<std::uint32_t> starts;
    std::uint32_t start = 0;
    while (start < nodes) {
        starts.push_back(start);
        const std::uint32_t end = furthest(start);
        if (end == nodes) {
            break;
        }
        const std::uint32_t half = start + (end - start + 1) / 2;
        std::uint32_t cut = cheapest(start + 1, end);
        if (cut < half) {
            // What follows did not fit into this block. If it is too large for
            // any block, start on it here rather than leave this one small.
            const std::uint32_t next_end = furthest(cut);
            if (next_end < nodes && cost[cheapest(cut + 1, next_end)] > cost[cut]) {
                cut = cheapest(half, end);
            }
        }
        if (cut >= half) {
            const std::uint32_t lowest = cost[cut];
            for (std::uint32_t other = cut; other > half;) {
                --other;
                if (cost[other] == lowest && links[other] < links[cut]) {
                    cut = other;
                }
            }
        }
        start = cut;
    }
    starts.push_back(nodes);
    return starts;
}

}  // namespace bubblegun::bubble_index
