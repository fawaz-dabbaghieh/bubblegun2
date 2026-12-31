#include "bubbles/bubbles.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bubbles/regions.h"
#include "graph/packed_graph.h"
#include "util/parallel.h"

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

enum class State : std::uint32_t { New, Waiting, Stacked, Passed };

// The state of every side that a search has reached. Nearly all searches reach
// only a few, so this is a hash table that starts small for each of them,
// and not an array over all sides for each thread.
class SideStates {
public:
    SideStates() : slots_(first_size) {}

    void clear() {
        size_ = first_size;
        count_ = 0;
        if (++round_ == rounds) {
            std::fill(slots_.begin(), slots_.end(), Slot{});
            round_ = 1;
        }
    }

    [[nodiscard]] State get(std::uint32_t side) const {
        const Slot& slot = slots_[find(side)];
        return slot.round == round_ ? slot.state() : State::New;
    }

    void set(std::uint32_t side, State state) {
        Slot& slot = slots_[find(side)];
        if (slot.round != round_) {
            slot.side = side;
            slot.round = round_;
            slot.value = static_cast<std::uint32_t>(state);
            if (++count_ * 2 > size_) {
                grow();
            }
            return;
        }
        slot.value = static_cast<std::uint32_t>(state);
    }

private:
    struct Slot {
        std::uint32_t side = 0;
        std::uint32_t round : 30;  // the search it belongs to
        std::uint32_t value : 2;

        Slot() : round(0), value(0) {}
        [[nodiscard]] State state() const { return static_cast<State>(value); }
    };

    // The slot of this side, or the free one where it belongs. Neighbouring
    // sides share a cache line.
    [[nodiscard]] std::size_t find(std::uint32_t side) const {
        const std::size_t mask = size_ - 1;
        const std::uint64_t line = (std::uint64_t{side >> 3U} * 0x9E3779B97F4A7C15U) >> 32U;
        std::size_t i = (static_cast<std::size_t>(line << 3U) | (side & 7U)) & mask;
        while (slots_[i].round == round_ && slots_[i].side != side) {
            i = (i + 1) & mask;
        }
        return i;
    }

    void grow() {
        std::vector<Slot> old;
        old.reserve(count_);
        for (std::size_t i = 0; i < size_; ++i) {
            if (slots_[i].round == round_) {
                old.push_back(slots_[i]);
                slots_[i].round = 0;
            }
        }
        size_ *= 2;
        if (slots_.size() < size_) {
            slots_.resize(size_);
        }
        for (const Slot& slot : old) {
            slots_[find(slot.side)] = slot;
        }
    }

    static constexpr std::size_t first_size = 1024;
    static constexpr std::uint32_t rounds = std::uint32_t{1} << 30U;

    std::vector<Slot> slots_;
    std::size_t size_ = first_size;  // in use now, a power of two
    std::size_t count_ = 0;
    std::uint32_t round_ = 0;
};

// The search of Onodera et al. (2013) for the bubble that starts at one side of
// a node: a side is passed once every link into its node was followed, and the
// bubble closes when a single side is left. Reused for many sides of a graph.
class BubbleSearch {
public:
    explicit BubbleSearch(const PackedGraph& graph) : graph_(graph) {}

    // True if a bubble starts at `source`. With `unloaded`, a search that
    // reaches one of the flagged nodes stops and sets unloaded_node.
    bool run(std::uint32_t source, const std::vector<std::uint8_t>* unloaded = nullptr) {
        const auto& adjacent_sides = graph_.adjacent_sides();
        const auto [first_link, last_link] = graph_.side_range(source);
        if (last_link - first_link < 2 && unloaded == nullptr) {
            return false;  // one link leads to one node, which closes the search with nothing inside
        }
        states_.clear();
        inside.clear();
        frontier_.assign(1, source);
        states_.set(source, State::Stacked);
        std::size_t open = 1;  // sides reached but not passed yet, in the frontier or not

        while (!frontier_.empty()) {
            const std::uint32_t side = frontier_.back();
            frontier_.pop_back();
            states_.set(side, State::Passed);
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

                const State state = states_.get(target_side ^ 1U);
                if (state >= State::Stacked) {
                    continue;
                }
                if (all_parents_passed(target_side)) {
                    states_.set(target_side ^ 1U, State::Stacked);
                    frontier_.push_back(target_side ^ 1U);
                } else if (state == State::New) {
                    states_.set(target_side ^ 1U, State::Waiting);
                }
                open += state == State::New ? 1 : 0;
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
    // Checks the sides, not just the nodes: a link from the outer side of the
    // source or of a node inside means the region is not closed.
    [[nodiscard]] bool all_parents_passed(std::uint32_t side) const {
        const auto [start, finish] = graph_.side_range(side);
        for (std::uint32_t offset = start; offset < finish; ++offset) {
            if (states_.get(graph_.adjacent_sides()[offset]) != State::Passed) {
                return false;
            }
        }
        return true;
    }

    const PackedGraph& graph_;
    SideStates states_;
    std::vector<std::uint32_t> frontier_;
};

// The node that all links at this side lead to, or no_node.
std::uint32_t only_neighbor(const PackedGraph& graph, std::uint32_t side) {
    const auto [start, finish] = graph.side_range(side);
    if (start == finish) {
        return BubbleSearch::no_node;
    }
    const std::uint32_t node = graph.side_to_node(graph.adjacent_sides()[start]);
    for (std::uint32_t offset = start + 1; offset < finish; ++offset) {
        if (graph.side_to_node(graph.adjacent_sides()[offset]) != node) {
            return BubbleSearch::no_node;
        }
    }
    return node;
}

// If one side of the node leads only to the source and the other only to the
// sink, the number of links to each, otherwise {0, 0}.
std::pair<std::uint32_t, std::uint32_t> links_to_ends(const PackedGraph& graph, std::uint32_t node,
                                                      std::uint32_t source, std::uint32_t sink) {
    for (const bool is_end : {false, true}) {
        const std::uint32_t side = graph.make_side(node, is_end);
        if (only_neighbor(graph, side) == source && only_neighbor(graph, side ^ 1U) == sink) {
            return {graph.side_degree(node, is_end), graph.side_degree(node, !is_end)};
        }
    }
    return {0, 0};
}

BubbleType classify_bubble(const PackedGraph& graph,
                           std::uint32_t source,
                           std::uint32_t sink,
                           const std::vector<std::uint32_t>& inside) {
    if (inside.size() <= 2) {
        const auto links = links_to_ends(graph, inside[0], source, sink);
        if (inside.size() == 1 && links == std::pair{1U, 1U}) {
            return BubbleType::Insertion;
        }
        if (inside.size() == 2 && links.first != 0 && links == links_to_ends(graph, inside[1], source, sink) &&
            !graph.has_neighbor(source, sink)) {
            return BubbleType::Simple;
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
    bubble.type = classify_bubble(graph, bubble.source, bubble.sink, search.inside);
    return bubble;
}

// Searches from all sides in [first, last). Every bubble would be found from
// both ends; the one with the higher side is taken as its source. Going down,
// the search from the other end can mostly be left out.
void search_range(const PackedGraph& graph, const DetectOptions& options, std::uint64_t first, std::uint64_t last,
                  BubbleSearch& search, std::vector<bool>& is_sink, BubbleList& found) {
    is_sink.assign(static_cast<std::size_t>(last - first), false);
    for (std::uint64_t next = last; next > first; --next) {
        const auto side = static_cast<std::uint32_t>(next - 1);
        if (is_sink[side - first] || !search.run(side) || search.sink > side) {
            continue;
        }
        if (search.sink >= first) {
            is_sink[search.sink - first] = true;
        }
        const Bubble bubble = make_bubble(graph, side, search);
        if (keep_bubble(bubble.type, options)) {
            found.add(bubble, search.inside);
        }
    }
    std::reverse(found.begin(), found.end());
}

// All bubbles by source, in several lists.
std::vector<BubbleList> detect_bubbles(const PackedGraph& graph, const DetectOptions& options) {
    constexpr std::uint64_t range_size = std::uint64_t{1} << 16U;
    const std::uint64_t side_count = std::uint64_t{graph.node_count()} * 2;
    std::vector<BubbleList> found(static_cast<std::size_t>((side_count + range_size - 1) / range_size));
    std::atomic<std::size_t> next{0};
    const std::size_t threads = std::min<std::size_t>(std::max(options.threads, 1U), std::max<std::size_t>(found.size(), 1));
    util::run_on_threads(static_cast<unsigned>(threads), [&] {
        BubbleSearch search(graph);
        std::vector<bool> is_sink;
        for (std::size_t i = next++; i < found.size(); i = next++) {
            search_range(graph, options, i * range_size, std::min(side_count, (i + 1) * range_size), search, is_sink,
                         found[i]);
        }
    });
    return found;
}

// Bubbles never overlap without one being inside the other, so the smallest
// superbubble around one end of a bubble holds the whole bubble.
void assign_parents(BubbleList& bubbles) {
    std::vector<std::uint32_t> by_size;
    std::uint32_t last_node = 0;
    for (std::uint32_t index = 0; index < bubbles.size(); ++index) {
        const Bubble& bubble = bubbles[index];
        last_node = std::max({last_node, bubble.source, bubble.sink});
        if (bubble.type != BubbleType::Simple && bubble.type != BubbleType::Insertion) {
            by_size.push_back(index);
            for (const std::uint32_t node : bubble.inside) {
                last_node = std::max(last_node, node);
            }
        }
    }
    std::stable_sort(by_size.begin(), by_size.end(), [&](std::uint32_t a, std::uint32_t b) {
        return bubbles[a].inside.size() < bubbles[b].inside.size();
    });

    std::vector<std::uint32_t> smallest_around(static_cast<std::size_t>(last_node) + 1, no_parent);
    for (const std::uint32_t index : by_size) {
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

void BubbleList::add(Bubble bubble, const std::vector<std::uint32_t>& inside) {
    if (free_size_ < inside.size()) {
        // Small lists are common, so blocks start small.
        free_size_ = std::max(next_block_, inside.size());
        next_block_ = std::min<std::size_t>(next_block_ * 2, std::size_t{1} << 18U);
        blocks_.emplace_back(new std::uint32_t[free_size_]);
        free_ = blocks_.back().get();
    }
    std::copy(inside.begin(), inside.end(), free_);
    bubble.inside = NodeRange(free_, static_cast<std::uint32_t>(inside.size()));
    free_ += inside.size();
    free_size_ -= inside.size();
    bubbles_.push_back(bubble);
}

void BubbleList::append(std::vector<BubbleList>& lists) {
    std::size_t bubble_count = size();
    std::size_t block_count = blocks_.size();
    for (const BubbleList& list : lists) {
        bubble_count += list.size();
        block_count += list.blocks_.size();
    }
    if (bubble_count >= no_parent) {
        throw std::runtime_error("The graph has too many bubbles");
    }
    bubbles_.reserve(bubble_count);
    blocks_.reserve(block_count);
    for (BubbleList& list : lists) {
        bubbles_.insert(bubbles_.end(), list.begin(), list.end());
        std::move(list.blocks_.begin(), list.blocks_.end(), std::back_inserter(blocks_));
        list = BubbleList();
    }
    lists.clear();
}

std::vector<StoppedSearch> search_partial(PackedGraph& graph,
                                          const std::vector<std::uint8_t>& unloaded,
                                          const std::vector<SearchSide>& searches,
                                          BubbleList& found) {
    BubbleSearch search(graph);
    std::vector<StoppedSearch> stopped;
    for (const SearchSide& start : searches) {
        const std::uint32_t source = graph.make_side(start.node, start.is_end);
        search.unloaded_node = BubbleSearch::no_node;
        if (search.run(source, &unloaded)) {
            found.add(make_bubble(graph, source, search), search.inside);
        } else if (search.unloaded_node != BubbleSearch::no_node) {
            stopped.push_back({start, search.unloaded_node});
        }
    }
    return stopped;
}

void merge_and_nest(BubbleList& bubbles) {
    std::unordered_set<std::uint64_t> seen;
    bubbles.remove_if([&](const Bubble& bubble) { return !seen.insert(bubble_key(bubble)).second; });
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

BubbleList find_bubbles(PackedGraph& graph, const DetectOptions& options) {
    if (options.cyclic && (options.only_simple || options.only_super)) {
        throw std::invalid_argument("cyclic cannot be combined with only_simple or only_super");
    }
    std::vector<BubbleList> found = detect_bubbles(graph, options);
    BubbleList bubbles;
    if (options.cyclic) {
        bubbles.append(found);
        add_regions(graph, bubbles);
    }
    // Putting the lists together needs room for the bubbles twice.
    if (options.drop_links) {
        graph.drop_links();
    }
    bubbles.append(found);
    assign_parents(bubbles);
    return bubbles;
}

}  // namespace bubblegun::bubbles
