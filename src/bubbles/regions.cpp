#include "bubbles/regions.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "graph/packed_graph.h"

// How the regions of docs/definitions.md are found, in time linear in the graph
// plus the size of the output:
//
// 1. Skeleton. The bubbles already found and unbranched stretches are regions
//    that need no further look, so each chain of them becomes a single step
//    between its two end nodes. Real graphs shrink a lot here.
// 2. Undirected graph. All sides that are linked to each other, directly or
//    through other sides, become one vertex (a "junction"), and each node is an
//    edge between the junctions of its two sides. All tips share the root
//    junction: they are the outside. A component without tips is opened at one
//    node, whose two halves then hang from the root.
// 3. Cuts. Nodes that cut a part off alone are the bridges of this graph. Two
//    nodes that do it together are cycle equivalent (they lie on the same
//    cycles), which the bracket lists of Johnson, Pearson and Pingali (The
//    program structure tree, PLDI 1994) find in one depth-first search.
//    Hairpins in a row get an extra edge back to where the row starts, which
//    puts them into one class as well. The members of a class are ordered along
//    the search tree, and two in a row are the ends of a candidate region.
//    Regions found this way are nested.
// 4. Check. From the inside out, walks from the ends must pass every node in
//    both directions. A checked region is a single step for the one around it,
//    so each link is followed a constant number of times.
//
// Pangene (Li et al. 2024) and Billi (Bhat et al. 2025) also find bubbles by
// cycle equivalence; docs/algorithm.md says what is different here.

namespace bubblegun::bubbles {

using bubblegun::graph::PackedGraph;

namespace {

constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();

// A side is node * 2 + 1 for the end and node * 2 for the start, for nodes of
// the graph ("global") and of the skeleton ("local"). side ^ 1 is the other one.
using Side = std::uint32_t;

struct Region {
    Side source = none;  // local sides that face the region
    Side sink = none;    // none for a hairpin
    std::uint32_t parent = none;
    std::uint32_t nodes = 0;  // skeleton nodes inside, but not in a region inside
    bool open = false;        // some walk that comes in cannot come out
    bool cycle = false;
};

class RegionFinder {
public:
    RegionFinder(const PackedGraph& graph, BubbleList& bubbles) : graph_(graph), bubbles_(bubbles) {}

    void run() {
        build_skeleton();
        build_junctions();
        search_from_root();
        join_hairpin_rows();
        find_classes();
        build_regions();
        check_regions();
    }

private:
    // An edge from a vertex of the search tree to one of its ancestors, or one
    // of the "brackets" of the cycle equivalence algorithm made from it.
    struct BackEdge {
        std::uint32_t from = 0;
        std::uint32_t to = 0;
        Side side = none;  // at `from`; none if added for a row of hairpins
    };

    // ---- 1. Skeleton ----

    [[nodiscard]] Side only_link(Side side) const {
        const auto [start, finish] = graph_.side_range(side);
        if (start == finish) {
            return none;
        }
        const Side target = graph_.adjacent_sides()[start];
        for (std::uint32_t offset = start + 1; offset < finish; ++offset) {
            if (graph_.adjacent_sides()[offset] != target) {
                return none;
            }
        }
        return target;
    }

    void build_skeleton() {
        const auto node_count = static_cast<std::uint32_t>(graph_.node_count());
        std::vector<bool> hidden(node_count, false);
        for (const Bubble& bubble : bubbles_) {
            for (const std::uint32_t node : bubble.inside) {
                hidden[node] = true;
            }
        }

        // The other end of the bubble or of the lone link at each side.
        std::vector<Side> across(static_cast<std::size_t>(node_count) * 2, none);
        for (Side side = 0; side < across.size(); ++side) {
            if (!hidden[side / 2]) {
                const Side target = only_link(side);
                if (target != none && target != side && only_link(target) == side) {
                    across[side] = target;
                }
            }
        }
        for (const Bubble& bubble : bubbles_) {
            if (!hidden[bubble.source]) {
                const Side source = graph_.make_side(bubble.source, bubble.source_is_end);
                const Side sink = graph_.make_side(bubble.sink, bubble.sink_is_end);
                across[source] = sink;
                across[sink] = source;
            }
        }

        // Keep only the first and last node of each chain. A chain closed to a
        // circle has none, and no other regions either.
        local_of_.assign(node_count, none);
        for (std::uint32_t node = 0; node < node_count; ++node) {
            if (!hidden[node] && (across[node * 2] == none || across[node * 2 + 1] == none)) {
                local_of_[node] = static_cast<std::uint32_t>(global_of_.size());
                global_of_.push_back(node);
            }
        }
        across_.assign(global_of_.size() * 2, none);
        longest_ = global_of_;
        for (std::uint32_t local = 0; local < global_of_.size(); ++local) {
            for (const Side out : {0U, 1U}) {
                Side side = global_of_[local] * 2 + out;
                if (across[side] == none) {
                    continue;
                }
                do {
                    side = across[side] ^ 1U;
                    if (longer(side / 2, longest_[local])) {
                        longest_[local] = side / 2;
                    }
                } while (across[side] != none);
                across_[local * 2 + out] = local_of_[side / 2] * 2 + ((side ^ 1U) & 1U);
            }
        }
    }

    [[nodiscard]] bool longer(std::uint32_t a, std::uint32_t b) const {
        const auto length_a = graph_.node_length(a);
        const auto length_b = graph_.node_length(b);
        return length_a != length_b ? length_a > length_b : a < b;
    }

    // ---- 2. Undirected graph ----

    template <typename Callback>
    void for_each_link(Side local, Callback&& callback) const {
        const Side global = global_of_[local / 2] * 2 + (local & 1U);
        const auto [start, finish] = graph_.side_range(global);
        for (std::uint32_t offset = start; offset < finish; ++offset) {
            const Side target = graph_.adjacent_sides()[offset];
            Side target_local = local_of_[target / 2] * 2 + (target & 1U);
            if (junction_of_[target_local] == 0) {  // no link leads to a tip, so this side has moved
                target_local = moved_.at(target_local);
            }
            callback(target_local);
        }
    }

    void build_junctions() {
        junction_of_.assign(global_of_.size() * 2, none);
        std::vector<Side> stack;
        junction_starts_ = {0, 0};  // the sides of the root are in root_sides_
        for (Side first = 0; first < junction_of_.size(); ++first) {
            if (junction_of_[first] != none) {
                continue;
            }
            const Side global = global_of_[first / 2] * 2 + (first & 1U);
            const auto [start, finish] = graph_.side_range(global);
            if (start == finish) {
                junction_of_[first] = 0;
                root_sides_.push_back(first);
                continue;
            }
            const auto junction = static_cast<std::uint32_t>(junction_starts_.size() - 1);
            const auto add = [&](Side side) {
                if (junction_of_[side] == none) {
                    junction_of_[side] = junction;
                    junction_sides_.push_back(side);
                    stack.push_back(side);
                }
            };
            add(first);
            while (!stack.empty()) {
                const Side side = stack.back();
                stack.pop_back();
                if (across_[side] != none) {
                    add(across_[side]);
                } else {
                    for_each_link(side, add);
                }
            }
            junction_starts_.push_back(static_cast<std::uint32_t>(junction_sides_.size()));
        }
    }

    // Cuts the longest node of a component without tips in two halves, each
    // with a tip. The end side moves to a new local node.
    void open_component(std::uint32_t junction) {
        std::vector<std::uint32_t> stack = {junction};
        std::unordered_set<std::uint32_t> seen = {junction};
        std::uint32_t best = none;
        while (!stack.empty()) {
            const std::uint32_t current = stack.back();
            stack.pop_back();
            for (std::uint32_t i = junction_starts_[current]; i < junction_starts_[current + 1]; ++i) {
                const Side side = junction_sides_[i];
                if (best == none || longer(longest_[side / 2], longest_[best])) {
                    best = side / 2;
                }
                const std::uint32_t next = junction_of_[side ^ 1U];
                if (seen.insert(next).second) {
                    stack.push_back(next);
                }
            }
        }

        const Side old_end = best * 2 + 1;
        const Side new_end = static_cast<Side>(global_of_.size() * 2 + 1);
        global_of_.push_back(global_of_[best]);
        const std::uint32_t end_junction = junction_of_[old_end];
        *std::find(junction_sides_.begin() + junction_starts_[end_junction],
                   junction_sides_.begin() + junction_starts_[end_junction + 1], old_end) = new_end;
        junction_of_.push_back(0);
        junction_of_.push_back(end_junction);
        junction_of_[old_end] = 0;
        across_.push_back(none);
        across_.push_back(across_[old_end]);
        if (across_[new_end] != none) {
            across_[across_[new_end]] = new_end;
            across_[old_end] = none;
        }
        moved_[old_end] = new_end;
        root_sides_.push_back(new_end ^ 1U);
        root_sides_.push_back(old_end);
    }

    // ---- 3. Cuts ----

    // Vertices are numbered in the order of the search, the root is 0.
    void search_from_root() {
        number_.assign(junction_starts_.size() - 1, none);
        number_[0] = 0;
        entered_by_ = {none};
        tree_parent_ = {0};
        std::size_t next_root_side = 0;
        const auto search = [&] {
            for (; next_root_side < root_sides_.size(); ++next_root_side) {
                search_below(root_sides_[next_root_side]);
            }
        };
        search();
        for (std::uint32_t junction = 1; junction < number_.size(); ++junction) {
            if (number_[junction] == none) {
                open_component(junction);
                search();
            }
        }
    }

    void search_below(Side root_side) {
        struct Frame {
            std::uint32_t vertex;
            std::uint32_t next;
            std::uint32_t last;
        };
        std::vector<Frame> stack;
        const auto enter = [&](Side side, std::uint32_t parent) {
            const std::uint32_t junction = junction_of_[side];
            number_[junction] = static_cast<std::uint32_t>(entered_by_.size());
            entered_by_.push_back(side);
            tree_parent_.push_back(parent);
            stack.push_back({number_[junction], junction_starts_[junction], junction_starts_[junction + 1]});
        };
        if (number_[junction_of_[root_side ^ 1U]] == none) {
            enter(root_side ^ 1U, 0);
        }
        while (!stack.empty()) {
            Frame& frame = stack.back();
            if (frame.next == frame.last) {
                stack.pop_back();
                continue;
            }
            const Side side = junction_sides_[frame.next++];
            const std::uint32_t vertex = frame.vertex;
            const std::uint32_t target = number_[junction_of_[side ^ 1U]];
            if (target == none) {
                enter(side ^ 1U, vertex);
            } else if (target < vertex && side != entered_by_[vertex]) {
                back_edges_.push_back({vertex, target, side});
            }
        }
    }

    // A node that cuts off a part without tips alone is a bridge. If exactly
    // one more bridge follows behind it, both are in a row.
    void join_hairpin_rows() {
        const auto vertex_count = static_cast<std::uint32_t>(entered_by_.size());
        std::vector<std::uint32_t> cycles(vertex_count, 0);  // back edges over the edge to the parent
        for (const BackEdge& edge : back_edges_) {
            ++cycles[edge.from];
            --cycles[edge.to];
        }
        for (std::uint32_t vertex = vertex_count - 1; vertex > 0; --vertex) {
            cycles[tree_parent_[vertex]] += cycles[vertex];
        }

        std::vector<std::uint32_t> last_bridge(vertex_count, 0);  // on the way from the root
        std::vector<std::uint32_t> next_bridges(vertex_count, 0);
        std::vector<std::uint32_t> next_bridge(vertex_count, none);
        for (std::uint32_t vertex = 1; vertex < vertex_count; ++vertex) {
            const std::uint32_t before = last_bridge[tree_parent_[vertex]];
            last_bridge[vertex] = before;
            if (cycles[vertex] == 0) {
                last_bridge[vertex] = vertex;
                ++next_bridges[before];
                next_bridge[before] = vertex;
            }
        }
        for (std::uint32_t vertex = 1; vertex < vertex_count; ++vertex) {
            const std::uint32_t before = last_bridge[tree_parent_[vertex]];
            if (cycles[vertex] != 0 || (before != 0 && next_bridges[before] == 1)) {
                continue;
            }
            std::uint32_t last = vertex;
            while (next_bridges[last] == 1) {
                last = next_bridge[last];
            }
            back_edges_.push_back({last, tree_parent_[vertex], none});
        }
    }

    // Johnson et al. 1994, without recursion: vertices are handled in
    // reverse search order, and each hands its bracket list to its parent.
    void find_classes() {
        struct Bracket {
            std::uint32_t above = none;
            std::uint32_t below = none;
            std::uint32_t next_from = none;  // next one with the same origin
            std::uint32_t next_to = none;    // next one with the same destination
            std::uint32_t recent_size = 0;
            std::uint32_t recent_class = none;
        };
        struct List {
            std::uint32_t top = none;
            std::uint32_t bottom = none;
            std::uint32_t size = 0;
        };
        const auto vertex_count = static_cast<std::uint32_t>(entered_by_.size());
        std::vector<Bracket> brackets(back_edges_.size());
        std::vector<List> lists(vertex_count);
        std::vector<std::uint32_t> first_from(vertex_count, none);
        std::vector<std::uint32_t> first_to(vertex_count, none);
        // The highest vertices reached from below, through different children.
        std::vector<std::uint32_t> highest(vertex_count, none);
        std::vector<std::uint32_t> second_highest(vertex_count, none);
        for (std::uint32_t i = 0; i < back_edges_.size(); ++i) {
            brackets[i].next_from = std::exchange(first_from[back_edges_[i].from], i);
            brackets[i].next_to = std::exchange(first_to[back_edges_[i].to], i);
        }

        const auto push = [&](List& list, std::uint32_t bracket) {
            brackets[bracket].below = list.top;
            (list.top == none ? list.bottom : brackets[list.top].above) = bracket;
            list.top = bracket;
            ++list.size;
        };

        class_of_.assign(vertex_count, none);
        for (std::uint32_t vertex = vertex_count - 1; vertex > 0; --vertex) {
            List& list = lists[vertex];
            for (std::uint32_t i = first_to[vertex]; i != none; i = brackets[i].next_to) {
                const Bracket& bracket = brackets[i];
                (bracket.above == none ? list.top : brackets[bracket.above].below) = bracket.below;
                (bracket.below == none ? list.bottom : brackets[bracket.below].above) = bracket.above;
                --list.size;
            }
            std::uint32_t highest_here = none;
            for (std::uint32_t i = first_from[vertex]; i != none; i = brackets[i].next_from) {
                highest_here = std::min(highest_here, back_edges_[i].to);
                push(list, i);
            }
            if (second_highest[vertex] < std::min(highest_here, vertex)) {
                const auto capping = static_cast<std::uint32_t>(brackets.size());
                brackets.emplace_back();
                brackets[capping].next_to = std::exchange(first_to[second_highest[vertex]], capping);
                push(list, capping);
            }

            Bracket& top = brackets[list.top];
            if (top.recent_size != list.size) {
                top.recent_size = list.size;
                top.recent_class = static_cast<std::uint32_t>(classes_.size());
                classes_.emplace_back();
            }
            class_of_[vertex] = top.recent_class;
            ++classes_[top.recent_class].tree_edges;
            if (list.size == 1) {
                classes_[top.recent_class].back_edge = list.top;
            }

            const std::uint32_t parent = tree_parent_[vertex];
            const std::uint32_t reach = std::min(highest_here, highest[vertex]);
            if (reach < highest[parent]) {
                second_highest[parent] = std::exchange(highest[parent], reach);
            } else {
                second_highest[parent] = std::min(second_highest[parent], reach);
            }
            List& parent_list = lists[parent];
            if (parent_list.top == none) {
                parent_list = list;
            } else {
                brackets[parent_list.top].above = list.bottom;
                brackets[list.bottom].below = parent_list.top;
                parent_list.top = list.top;
                parent_list.size += list.size;
            }
        }
    }

    // The members of a class in search order, closed by its back edge if it has
    // one: what lies between two in a row is a region. The first and the last
    // border on the region around them.
    void build_regions() {
        std::vector<std::uint32_t> region_of(entered_by_.size(), none);  // innermost, by vertex
        const auto count_node = [&](std::uint32_t region) {
            if (region != none) {
                ++regions_[region].nodes;
            }
        };
        for (std::uint32_t vertex = 1; vertex < entered_by_.size(); ++vertex) {
            Class& members = classes_[class_of_[vertex]];
            const std::uint32_t outer = region_of[tree_parent_[vertex]];
            if (members.seen == 0) {
                members.around = outer;
            } else {
                regions_[members.region].sink = entered_by_[vertex] ^ 1U;
            }
            count_node(members.around);
            ++members.seen;
            region_of[vertex] = members.around;
            if (members.seen < members.tree_edges || members.back_edge != none) {
                members.region = static_cast<std::uint32_t>(regions_.size());
                region_of[vertex] = members.region;
                regions_.emplace_back();
                regions_.back().source = entered_by_[vertex];
                regions_.back().parent = members.around;
                if (members.seen == members.tree_edges) {
                    regions_.back().sink = back_edges_[members.back_edge].side;
                    back_edges_[members.back_edge].side = none;  // counted here
                    if (regions_.back().sink != none) {
                        count_node(members.around);
                    }
                }
            }
        }

        for (const BackEdge& edge : back_edges_) {
            if (edge.side != none) {
                count_node(region_of[edge.from]);
            }
        }
        for (std::uint32_t local = 0; local < global_of_.size(); ++local) {
            const std::uint32_t junction = junction_of_[local * 2];
            if (junction != 0 && junction == junction_of_[local * 2 + 1]) {
                count_node(region_of[number_[junction]]);
            }
        }
    }

    // ---- 4. Check ----

    enum Mark : std::uint8_t { from_source = 1, from_sink = 2, on_stack = 4 };

    // Regions come after the ones around them, so this goes from the inside out.
    void check_regions() {
        marks_.assign(global_of_.size() * 2, 0);
        turns_.assign(global_of_.size() * 2, false);
        node_marks_.assign(graph_.node_count() * 2, false);
        for (std::size_t i = regions_.size(); i-- > 0;) {
            Region& region = regions_[i];
            if (!region.open && across_[region.source] == none) {
                std::uint32_t passed = pass(region, region.source, from_source);
                if (region.sink != none) {
                    passed += pass(region, region.sink, from_sink);
                }
                region.open = passed != 2 * region.nodes;
                if (!region.open) {
                    close(region);
                }
            }
            if (region.parent != none) {
                regions_[region.parent].open |= region.open;
                regions_[region.parent].cycle |= region.cycle;
            }
        }
    }

    // Follows all walks from one end. Returns how many (node, direction) were
    // new, and notes cycles and whether a walk comes back out of the same end.
    std::uint32_t pass(Region& region, Side end, Mark mark) {
        std::uint32_t passed = 0;
        stack_.clear();
        const auto visit = [&](Side side) {  // side: where the walk leaves the node
            if ((marks_[side] & mark) == 0) {
                passed += (marks_[side] & (from_source | from_sink)) == 0 ? 1 : 0;
                marks_[side] |= mark | on_stack;
                stack_.push_back({side, 0});
            } else if ((marks_[side] & on_stack) != 0) {
                region.cycle = true;
            }
        };
        stack_.push_back({end, 0});
        while (!stack_.empty()) {
            const Side side = stack_.back().first;
            const std::uint32_t step = stack_.back().second++;
            const Side next = next_side(side, step);
            if (next == none) {
                marks_[side] &= static_cast<std::uint8_t>(~on_stack);
                stack_.pop_back();
            } else if (next == end) {
                turns_[end] = true;
            } else if (next != region.source && next != region.sink) {
                visit(next ^ 1U);
            }
        }
        return passed;
    }

    // The side at which a walk that leaves a node at `side` enters the next
    // one, for step 0, 1, ... until there is none. A checked region is crossed,
    // or, if it can turn walks around, left at the same end.
    [[nodiscard]] Side next_side(Side side, std::uint32_t step) const {
        if (across_[side] != none) {
            if (step == 0) {
                return across_[side];
            }
            return step == 1 && turns_[side] && across_[side] != side ? side : none;
        }
        const auto [start, finish] = graph_.side_range(global_of_[side / 2] * 2 + (side & 1U));
        if (start + step >= finish) {
            return none;
        }
        const Side target = graph_.adjacent_sides()[start + step];
        const Side local = local_of_[target / 2] * 2 + (target & 1U);
        return junction_of_[local] == 0 ? moved_.at(local) : local;
    }

    // Reports a region if it holds anything new, and makes it a single step.
    void close(const Region& region) {
        const bool hairpin = region.sink == none;
        const Side sink = hairpin ? region.source : region.sink;
        across_[region.source] = sink;
        across_[sink] = region.source;

        Bubble bubble;
        bubble.source = global_of_[region.source / 2];
        bubble.sink = global_of_[sink / 2];
        bubble.source_is_end = (region.source & 1U) != 0;
        bubble.sink_is_end = (sink & 1U) != 0;
        bubble.has_cycle = region.cycle;
        bubble.has_inversion = turns_[region.source] || turns_[sink];
        const bool single_link = region.nodes == 0 && !bubble.has_inversion;
        if (!hairpin && (single_link || bubble.source == bubble.sink)) {
            return;
        }
        if (bubble.sink < bubble.source) {
            std::swap(bubble.source, bubble.sink);
            const bool source_is_end = bubble.source_is_end;
            bubble.source_is_end = bubble.sink_is_end;
            bubble.sink_is_end = source_is_end;
        }
        bubble.type = hairpin ? BubbleType::Hairpin : BubbleType::Complex;
        bubbles_.add(bubble, list_inside(bubble));
    }

    // All nodes inside, in the order in which walks from the source pass them,
    // as far as cycles allow. Nodes met only from the sink come last.
    std::vector<std::uint32_t> list_inside(const Bubble& bubble) {
        const Side source = graph_.make_side(bubble.source, bubble.source_is_end);
        const Side sink = graph_.make_side(bubble.sink, bubble.sink_is_end);
        std::vector<Side> finished;
        const auto walk = [&](Side end) {
            stack_.assign(1, {end, 0});
            while (!stack_.empty()) {
                const Side side = stack_.back().first;
                const auto [start, finish] = graph_.side_range(side);
                const std::uint32_t offset = start + stack_.back().second++;
                if (offset >= finish) {
                    stack_.pop_back();
                    if (side != end) {
                        finished.push_back(side);
                    }
                    continue;
                }
                const Side next = graph_.adjacent_sides()[offset];
                if (next != source && next != sink && !node_marks_[next ^ 1U]) {
                    node_marks_[next ^ 1U] = true;
                    stack_.push_back({next ^ 1U, 0});
                }
            }
        };
        walk(source);
        std::reverse(finished.begin(), finished.end());
        if (sink != source) {
            walk(sink);
        }

        // Each node is listed once, although walks may pass it in both directions.
        std::vector<std::uint32_t> inside;
        inside.reserve(finished.size() / 2 + 1);
        for (const Side side : finished) {
            if (node_marks_[side]) {
                inside.push_back(side / 2);
            }
            node_marks_[side] = false;
            node_marks_[side ^ 1U] = false;
        }
        return inside;
    }

    struct Class {
        std::uint32_t tree_edges = 0;
        std::uint32_t back_edge = none;
        std::uint32_t seen = 0;
        std::uint32_t region = none;  // the last one opened
        std::uint32_t around = none;
    };

    const PackedGraph& graph_;
    BubbleList& bubbles_;

    // Skeleton, by local node or side.
    std::vector<std::uint32_t> global_of_;
    std::vector<std::uint32_t> longest_;  // node of the chain that starts here
    std::vector<Side> across_;            // the other end of a region that is a single step
    std::vector<std::uint32_t> local_of_;  // by global node

    std::vector<std::uint32_t> junction_of_;
    std::vector<std::uint32_t> junction_starts_;
    std::vector<Side> junction_sides_;
    std::vector<Side> root_sides_;
    std::unordered_map<Side, Side> moved_;  // the end sides of opened nodes

    // Search tree, by vertex.
    std::vector<std::uint32_t> number_;  // vertex of each junction
    std::vector<Side> entered_by_;       // the lower side of the edge to the parent
    std::vector<std::uint32_t> tree_parent_;
    std::vector<BackEdge> back_edges_;
    std::vector<std::uint32_t> class_of_;
    std::vector<Class> classes_;

    std::vector<Region> regions_;
    std::vector<std::uint8_t> marks_;  // by local side where a walk leaves
    std::vector<bool> turns_;          // by local side of a checked region
    std::vector<bool> node_marks_;     // by global side
    std::vector<std::pair<Side, std::uint32_t>> stack_;
};

}  // namespace

void add_regions(const PackedGraph& graph, BubbleList& bubbles) {
    RegionFinder(graph, bubbles).run();
}

}  // namespace bubblegun::bubbles
