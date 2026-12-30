#include "bubbles/bubbles.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bubbles/regions.h"
#include "graph/packed_graph.h"

namespace bubblegun::bubbles {

using bubblegun::graph::PackedGraph;

namespace {

// The same from both ends. Uses the sides facing the bubble, not only the
// nodes: on a circle, two bubbles can lie between the same two nodes.
std::uint64_t bubble_key(const Bubble& bubble) {
    const std::uint32_t source = (bubble.source << 1U) | static_cast<std::uint32_t>(bubble.source_is_end);
    const std::uint32_t sink = (bubble.sink << 1U) | static_cast<std::uint32_t>(bubble.sink_is_end);
    return (static_cast<std::uint64_t>(std::max(source, sink)) << 32U) | std::min(source, sink);
}

// The search of Onodera et al. (2013) for the bubble that starts at one side of
// a node: a side is passed once every link into its node was followed, and the
// bubble closes when a single side is left. Reused for all sides of a graph.
class BubbleSearch {
public:
    explicit BubbleSearch(const PackedGraph& graph) : graph_(graph), marks_(graph.node_count() * 2, 0) {}

    // True if a bubble starts at `source`. With `unloaded`, a search that
    // reaches one of the flagged nodes stops and sets unloaded_node.
    bool run(std::uint32_t source, const std::vector<std::uint8_t>* unloaded = nullptr) {
        next_epoch();
        const auto& adjacent_sides = graph_.adjacent_sides();
        inside.clear();
        frontier_.assign(1, source);
        marks_[source] = epoch_ + stacked;
        std::size_t open = 1;  // sides reached but not passed yet, in the frontier or not

        while (!frontier_.empty()) {
            const std::uint32_t side = frontier_.back();
            frontier_.pop_back();
            marks_[side] = epoch_ + passed;
            --open;
            if (side != source) {
                inside.push_back(graph_.side_to_node(side));
            }

            const auto [start, finish] = graph_.side_range(side);
            if (start == finish) {
                return false;
            }
            for (std::uint32_t offset = start; offset < finish; ++offset) {
                const std::uint32_t target_side = adjacent_sides[offset];
                const std::uint32_t child = graph_.side_to_node(target_side);
                if (child == graph_.side_to_node(source)) {
                    return false;
                }
                if (unloaded != nullptr && (*unloaded)[child] != 0) {
                    unloaded_node = child;
                    return false;
                }

                std::uint32_t& mark = marks_[target_side ^ 1U];
                if (mark >= epoch_ + stacked) {
                    continue;
                }
                if (mark < epoch_) {
                    mark = epoch_ + waiting;
                    ++open;
                }
                if (all_parents_passed(target_side)) {
                    mark = epoch_ + stacked;
                    frontier_.push_back(target_side ^ 1U);
                }
            }

            if (open == 1 && frontier_.size() == 1) {
                // A walk leaves the sink by the side in the frontier; the other one faces the bubble.
                sink = frontier_.back() ^ 1U;
                return !inside.empty();
            }
        }
        return false;
    }

    // The last bubble found; inside is in topological order from the source.
    std::uint32_t sink = 0;
    std::vector<std::uint32_t> inside;
    std::uint32_t unloaded_node = no_node;

    static constexpr std::uint32_t no_node = std::numeric_limits<std::uint32_t>::max();

private:
    enum State : std::uint32_t { waiting, stacked, passed, state_count };

    void next_epoch() {
        if (epoch_ > std::numeric_limits<std::uint32_t>::max() - 2 * state_count) {
            std::fill(marks_.begin(), marks_.end(), 0);
            epoch_ = 0;
        }
        epoch_ += state_count;
    }

    // Checks the sides, not just the nodes: a link from the outer side of the
    // source or of a node inside means the region is not closed.
    [[nodiscard]] bool all_parents_passed(std::uint32_t side) const {
        const auto [start, finish] = graph_.side_range(side);
        for (std::uint32_t offset = start; offset < finish; ++offset) {
            if (marks_[graph_.adjacent_sides()[offset]] != epoch_ + passed) {
                return false;
            }
        }
        return true;
    }

    const PackedGraph& graph_;
    std::vector<std::uint32_t> marks_;  // by side: epoch_ + State if reached in this search
    std::vector<std::uint32_t> frontier_;
    std::uint32_t epoch_ = 0;
};

BubbleType classify_bubble(const PackedGraph& graph,
                           std::uint32_t source,
                           std::uint32_t sink,
                           const std::vector<std::uint32_t>& inside) {
    if (inside.size() == 2) {
        const auto first = inside[0];
        const auto second = inside[1];
        if (graph.unique_side_neighbor_count(first, false) == 1 &&
            graph.unique_side_neighbor_count(first, true) == 1 &&
            graph.unique_side_neighbor_count(second, false) == 1 &&
            graph.unique_side_neighbor_count(second, true) == 1 &&
            graph.neighbor_pair(first) == graph.neighbor_pair(second) &&
            !graph.has_neighbor(source, sink)) {
            return BubbleType::Simple;
        }
    }

    if (inside.size() == 1) {
        const auto middle = inside[0];
        std::vector<std::uint32_t> expected = {source, sink};
        std::sort(expected.begin(), expected.end());
        if (graph.unique_side_neighbor_count(middle, false) == 1 &&
            graph.unique_side_neighbor_count(middle, true) == 1 &&
            graph.neighbor_pair(middle) == expected) {
            return BubbleType::Insertion;
        }
    }

    return BubbleType::Super;
}

bool keep_bubble(BubbleType type, const DetectOptions& options) {
    if (options.only_simple) {
        return type == BubbleType::Simple;
    }
    if (options.only_super) {
        return type == BubbleType::Super;
    }
    return true;
}

Bubble make_bubble(const PackedGraph& graph, std::uint32_t source, const BubbleSearch& search) {
    Bubble bubble;
    bubble.source = graph.side_to_node(source);
    bubble.sink = graph.side_to_node(search.sink);
    bubble.source_is_end = graph.side_is_end(source);
    bubble.sink_is_end = graph.side_is_end(search.sink);
    bubble.inside = search.inside;
    bubble.type = classify_bubble(graph, bubble.source, bubble.sink, bubble.inside);
    return bubble;
}

std::vector<Bubble> detect_bubbles(const PackedGraph& graph, const DetectOptions& options) {
    std::vector<Bubble> bubbles;
    BubbleSearch search(graph);
    // Every bubble is found from both ends. The first find waits here under its
    // other end, and is replaced by the second.
    std::unordered_map<std::uint32_t, std::size_t> found_once;

    const auto side_count = static_cast<std::uint32_t>(graph.node_count() * 2);
    for (std::uint32_t side = 0; side < side_count; ++side) {
        if (!search.run(side)) {
            continue;
        }
        Bubble bubble = make_bubble(graph, side, search);
        if (!keep_bubble(bubble.type, options)) {
            continue;
        }
        const auto first = found_once.find(side);
        if (first == found_once.end()) {
            found_once.emplace(search.sink, bubbles.size());
            bubbles.push_back(std::move(bubble));
        } else {
            bubbles[first->second] = std::move(bubble);
            found_once.erase(first);
        }
    }
    return bubbles;
}

// Bubbles never overlap without one being inside the other, so the smallest
// superbubble around one end of a bubble holds the whole bubble.
void assign_parents(std::vector<Bubble>& bubbles) {
    std::vector<std::size_t> by_size;
    for (std::size_t index = 0; index < bubbles.size(); ++index) {
        if (bubbles[index].type != BubbleType::Simple && bubbles[index].type != BubbleType::Insertion) {
            by_size.push_back(index);
        }
    }
    std::stable_sort(by_size.begin(), by_size.end(), [&](std::size_t a, std::size_t b) {
        return bubbles[a].inside.size() < bubbles[b].inside.size();
    });

    std::uint32_t last_node = 0;
    for (const Bubble& bubble : bubbles) {
        last_node = std::max({last_node, bubble.source, bubble.sink});
    }
    for (const std::size_t index : by_size) {
        for (const std::uint32_t node : bubbles[index].inside) {
            last_node = std::max(last_node, node);
        }
    }

    std::vector<std::size_t> smallest_around(static_cast<std::size_t>(last_node) + 1, no_parent);
    for (const std::size_t index : by_size) {
        for (const std::uint32_t node : bubbles[index].inside) {
            if (smallest_around[node] == no_parent) {
                smallest_around[node] = index;
            }
        }
    }
    for (Bubble& bubble : bubbles) {
        bubble.parent = smallest_around[bubble.source];
    }
}

}  // namespace

std::vector<StoppedSearch> search_partial(PackedGraph& graph,
                                          const std::vector<std::uint8_t>& unloaded,
                                          const std::vector<SearchSide>& searches,
                                          std::vector<Bubble>& found) {
    BubbleSearch search(graph);
    std::vector<StoppedSearch> stopped;
    for (const SearchSide& start : searches) {
        const std::uint32_t source = graph.make_side(start.node, start.is_end);
        search.unloaded_node = BubbleSearch::no_node;
        if (search.run(source, &unloaded)) {
            found.push_back(make_bubble(graph, source, search));
        } else if (search.unloaded_node != BubbleSearch::no_node) {
            stopped.push_back({start, search.unloaded_node});
        }
    }
    return stopped;
}

void merge_and_nest(std::vector<Bubble>& bubbles) {
    std::unordered_set<std::uint64_t> seen;
    bubbles.erase(std::remove_if(bubbles.begin(), bubbles.end(),
                                 [&](const Bubble& bubble) {
                                     return !seen.insert(bubble_key(bubble)).second;
                                 }),
                  bubbles.end());
    assign_parents(bubbles);
}

std::string bubble_type_name(BubbleType type) {
    switch (type) {
        case BubbleType::Simple:
            return "simple";
        case BubbleType::Super:
            return "super";
        case BubbleType::Insertion:
            return "insertion";
        case BubbleType::Complex:
            return "complex";
        case BubbleType::Hairpin:
            return "hairpin";
    }
    return "super";
}

std::vector<Bubble> find_bubbles(PackedGraph& graph, const DetectOptions& options) {
    if (options.cyclic && (options.only_simple || options.only_super)) {
        throw std::invalid_argument("cyclic cannot be combined with only_simple or only_super");
    }
    std::vector<Bubble> bubbles = detect_bubbles(graph, options);
    if (options.cyclic) {
        add_regions(graph, bubbles);
    }
    assign_parents(bubbles);
    return bubbles;
}

}  // namespace bubblegun::bubbles
