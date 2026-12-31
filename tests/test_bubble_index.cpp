// Checks the node order, the blocks and the .bbx file behind the index
// subcommand, on hand-made graphs with every kind of bubble end and on many
// small random graphs.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "bubble_index/bubble_file.h"
#include "bubble_index/layout.h"
#include "bubblegun.h"

using bubblegun::bubbles::Bubble;
using bubblegun::bubbles::BubbleList;
using bubblegun::graph::PackedGraph;
using namespace bubblegun::bubble_index;
using Edge = PackedGraph::Edge;

namespace {

int failures = 0;
std::size_t bubbles_checked = 0;
std::size_t nested_bubbles = 0;
std::string file_path;

void check(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

PackedGraph build(std::uint32_t nodes, const std::vector<Edge>& edges) {
    std::vector<std::string> ids;
    std::vector<std::uint32_t> lengths;
    for (std::uint32_t i = 0; i < nodes; ++i) {
        ids.push_back("n" + std::to_string(i));
        lengths.push_back(i % 5 + 1);
    }
    return PackedGraph::from_edges(ids, lengths, edges);
}

struct MadeBubble {
    std::uint32_t source;
    bool source_is_end;
    std::uint32_t sink;
    bool sink_is_end;
    std::vector<std::uint32_t> inside;
};

BubbleList list_of(const std::vector<MadeBubble>& made) {
    BubbleList bubbles;
    for (const MadeBubble& from : made) {
        Bubble bubble;
        bubble.source = from.source;
        bubble.source_is_end = from.source_is_end;
        bubble.sink = from.sink;
        bubble.sink_is_end = from.sink_is_end;
        bubbles.add(bubble, from.inside);
    }
    return bubbles;
}

std::set<std::uint32_t> positions_of(const Layout& layout, const bubblegun::bubbles::NodeRange& nodes) {
    std::set<std::uint32_t> positions;
    for (const std::uint32_t node : nodes) {
        positions.insert(layout.position[node]);
    }
    return positions;
}

void check_blocks(const PackedGraph& graph, const BubbleList& bubbles, const Layout& layout,
                  const std::vector<std::uint32_t>& starts, const BlockLimits& limits, const std::string& name) {
    check(starts.front() == 0 && starts.back() == layout.order.size(), name + ": blocks do not cover the graph");
    std::vector<std::uint32_t> block_of(layout.order.size());
    for (std::size_t block = 0; block + 1 < starts.size(); ++block) {
        check(starts[block] < starts[block + 1], name + ": empty block");
        std::uint64_t bp = 0;
        for (std::uint32_t p = starts[block]; p < starts[block + 1]; ++p) {
            block_of[p] = static_cast<std::uint32_t>(block);
            bp += graph.node_length(layout.order[p]);
        }
        const std::uint32_t size = starts[block + 1] - starts[block];
        check(size <= limits.max_nodes && (bp <= limits.max_bp || size == 1), name + ": block above the limits");
    }
    for (const PlacedBubble& row : layout.bubbles) {
        std::uint64_t bp = 0;
        for (const std::uint32_t node : bubbles[row.bubble].inside) {
            bp += graph.node_length(node);
        }
        // A larger bubble around it may force a cut elsewhere.
        if (row.continuous && row.count > 0 && row.parent == none && row.count + 2 <= limits.max_nodes / 2 &&
            bp + 10 <= limits.max_bp / 2) {
            check(block_of[row.first] == block_of[row.first + row.count - 1], name + ": small bubble cut in two");
        }
    }
}

// Writes the .bbx file, reads it again and compares it with the bubbles.
void check_file(const PackedGraph& graph, const BubbleList& bubbles, const Layout& layout,
                const std::string& name) {
    write_bubble_file(file_path, graph, bubbles, layout);
    const BubbleFile file(file_path);
    check(file.bubble_count() == bubbles.size() && file.node_count() == graph.node_count(), name + ": counts in the file");

    for (std::uint32_t position = 0; position < graph.node_count();) {
        const PageNames names = file.names(position / BubbleFile::page_nodes);
        check(names.size() == std::min(BubbleFile::page_nodes, file.node_count() - position), name + ": number of names");
        for (std::uint32_t i = 0; i < names.size(); ++i, ++position) {
            check(names[i] == std::string(graph.node_id(layout.order[position])), name + ": node name");
            const auto candidates = file.candidates(names[i]);
            check(std::count(candidates.begin(), candidates.end(), position) == 1, name + ": position of a name");
        }
    }

    std::vector<std::set<std::uint32_t>> ending(graph.node_count());
    std::vector<std::uint32_t> innermost(graph.node_count(), none);
    for (std::uint32_t row = 0; row < bubbles.size(); ++row) {
        const Bubble& bubble = bubbles[layout.bubbles[row].bubble];
        const IndexedBubble read = file.bubble(row);
        std::set<std::pair<std::uint32_t, bool>> ends;
        for (const BubbleEnd& end : read.ends) {
            ends.insert({end.position, end.is_end_side});
        }
        const std::set<std::pair<std::uint32_t, bool>> expected_ends = {
            {layout.position[bubble.source], bubble.source_is_end}, {layout.position[bubble.sink], bubble.sink_is_end}};
        check(ends == expected_ends && read.ends.size() == ends.size(), name + ": ends in the file");
        std::set<std::uint32_t> inside;
        std::uint32_t bp = 0;
        for (const Stretch& stretch : read.inside) {
            for (std::uint32_t p = stretch.begin; p < stretch.end; ++p) {
                inside.insert(p);
                bp += graph.node_length(layout.order[p]);
            }
        }
        check(inside == positions_of(layout, bubble.inside) && read.count == inside.size() && read.bp == bp,
              name + ": inside in the file");
        check(read.has_cycle == bubble.has_cycle && read.has_inversion == bubble.has_inversion,
              name + ": cycle or inversion in the file");
        check(file.type_name(read.type) == bubblegun::bubbles::bubble_type_name(bubble.type), name + ": type in the file");
        for (const auto& [position, side] : expected_ends) {
            ending[position].insert(row);
        }
        for (const std::uint32_t p : inside) {
            // Rows of outer bubbles come first.
            innermost[p] = layout.bubbles[row].continuous ? row : innermost[p];
        }
    }
    for (std::uint32_t p = 0; p < graph.node_count(); ++p) {
        const auto rows = file.bubbles_ending_at(p);
        check(std::set<std::uint32_t>(rows.begin(), rows.end()) == ending[p], name + ": bubbles by their end");
        check(file.innermost(p) == innermost[p], name + ": innermost bubble");
    }
}

void check_index(const PackedGraph& graph, const BubbleList& bubbles, const std::string& name,
                 bool nested_or_disjoint = true) {
    const Layout layout = make_layout(graph, bubbles);
    std::vector<std::uint32_t> sorted = layout.order;
    std::sort(sorted.begin(), sorted.end());
    bool complete = sorted.size() == graph.node_count();
    for (std::uint32_t i = 0; complete && i < sorted.size(); ++i) {
        complete = sorted[i] == i && layout.order[layout.position[i]] == i;
    }
    check(complete, name + ": the order is not a permutation");
    if (!complete) {
        return;
    }

    std::vector<std::uint32_t> row_of(bubbles.size());
    for (std::uint32_t row = 0; row < layout.bubbles.size(); ++row) {
        row_of[layout.bubbles[row].bubble] = row;
    }
    for (const PlacedBubble& row : layout.bubbles) {
        ++bubbles_checked;
        nested_bubbles += row.parent == none ? 0 : 1;
        const Bubble& bubble = bubbles[row.bubble];
        const auto inside = positions_of(layout, bubble.inside);
        if (!nested_or_disjoint) {
            continue;
        }
        check(row.continuous && row.count == inside.size() &&
                  (inside.empty() || (*inside.begin() == row.first && *inside.rbegin() + 1 == row.first + row.count)),
              name + ": the inside is not one stretch");
        const std::uint32_t source = layout.position[bubble.source];
        const std::uint32_t sink = layout.position[bubble.sink];
        check(source + 1 == row.first || sink + 1 == row.first || source == row.first + row.count,
              name + ": no end next to the inside");
    }
    for (std::size_t i = 0; nested_or_disjoint && i < bubbles.size(); ++i) {
        const std::uint32_t parent = bubbles[i].parent;
        check(layout.bubbles[row_of[i]].parent == (parent == bubblegun::bubbles::no_parent ? none : row_of[parent]),
              name + ": parent");
    }

    check_file(graph, bubbles, layout, name);
    for (const std::uint32_t max_nodes : {1U, 4U, 9U, 1000U}) {
        for (const std::uint64_t max_bp : {std::uint64_t{12}, std::uint64_t{1000000}}) {
            const BlockLimits limits{max_nodes, max_bp};
            const auto starts = plan_blocks(graph, layout, limits);
            check_blocks(graph, bubbles, layout, starts, limits, name);
        }
    }
}

void check_found(PackedGraph graph, const std::string& name) {
    check_index(graph, bubblegun::bubbles::find_bubbles(graph), name);
    bubblegun::bubbles::DetectOptions options;
    options.cyclic = true;
    check_index(graph, bubblegun::bubbles::find_bubbles(graph, options), name + " with --cyclic");
}

void hand_made() {
    // A chain of two bubbles, the second with a nested one, and a node beside it.
    check_found(build(12, {{0, false, 1, false}, {0, false, 2, false}, {1, false, 3, false}, {2, false, 3, false},
                           {3, false, 4, false}, {3, false, 9, false}, {4, false, 5, false}, {4, false, 6, false},
                           {5, false, 7, false}, {6, false, 7, false}, {7, false, 8, false}, {9, false, 8, false},
                           {8, false, 10, false}}),
                "nested");
    // Two bubbles that share both ends.
    check_found(build(6, {{0, false, 1, false}, {0, false, 2, false}, {1, false, 3, false}, {2, false, 3, false},
                          {3, false, 4, false}, {3, false, 5, false}, {4, false, 0, false}, {5, false, 0, false}}),
                "circle");

    // The same node at both ends.
    const PackedGraph ring = build(3, {{0, false, 1, false}, {0, false, 2, false}, {1, false, 0, false}, {2, false, 0, false}});
    check_index(ring, list_of({{0, true, 0, false, {1, 2}}}), "one node at both ends");

    // hairpin - 1 - bubble - 4 - hairpin: bubbles with one end at both ends of a chain.
    const PackedGraph hairpins =
        build(7, {{0, false, 1, false}, {0, true, 1, false}, {1, false, 2, false}, {1, false, 3, false},
                  {2, false, 4, false}, {3, false, 4, false}, {4, false, 5, false}, {5, false, 6, false}, {5, false, 6, true}});
    check_index(hairpins, list_of({{1, false, 1, false, {0}}, {1, true, 4, false, {2, 3}}, {4, true, 4, true, {5, 6}}}),
                "hairpins");
    // A hairpin with nothing inside.
    check_index(build(2, {{0, false, 1, false}, {1, false, 1, true}}), list_of({{1, true, 1, true, {}}}), "empty hairpin");
    // The same inside a bubble, as its last node, and next to another bubble.
    check_found(build(6, {{0, false, 1, false}, {1, false, 1, true}, {1, true, 2, false}, {0, false, 2, false},
                          {2, false, 3, false}, {2, false, 4, false}, {3, false, 5, false}, {4, false, 5, false}}),
                "nested empty hairpin");
    // A hairpin inside a bubble, met before anything else in it.
    BubbleList nested = list_of({{0, true, 3, false, {1, 2}}, {1, true, 1, true, {2}}});
    nested[1].parent = 0;
    check_index(build(4, {{0, false, 1, false}, {1, false, 2, false}, {2, false, 2, true}, {1, true, 3, false}, {0, false, 3, false}}),
                nested, "nested hairpin");

    // Overlapping bubbles do not occur, but must not break the index.
    const PackedGraph line = build(6, {{0, false, 1, false}, {1, false, 2, false}, {2, false, 3, false},
                                       {3, false, 4, false}, {4, false, 5, false}});
    check_index(line, list_of({{0, true, 4, false, {1, 2, 3}}, {1, true, 5, false, {2, 4}}}), "overlapping",
                false);
}

// Mostly linear graphs with bubbles, inversions, backward links and several
// components, with the nodes numbered at random.
void random_graphs(std::uint32_t count) {
    for (std::uint32_t seed = 0; seed < count; ++seed) {
        std::mt19937 random(seed);
        const auto pick = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
        const std::uint32_t nodes = 5 + pick(40);
        std::vector<std::uint32_t> label(nodes);
        for (std::uint32_t i = 0; i < nodes; ++i) {
            label[i] = i;
        }
        std::shuffle(label.begin(), label.end(), random);
        std::vector<Edge> edges;
        const auto add = [&](std::uint32_t from, bool from_reverse, std::uint32_t to, bool to_reverse) {
            edges.push_back({label[from], from_reverse, label[to], to_reverse});
        };
        for (std::uint32_t node = 0; node + 1 < nodes; ++node) {
            if (pick(25) == 0) {
                continue;  // a new component, unless another link joins them
            }
            add(node, false, node + 1, false);
            if (pick(2) == 0) {
                add(node, false, std::min(nodes - 1, node + 2 + pick(4)), false);
            }
        }
        if (pick(3) == 0) {
            add(pick(nodes), pick(2) == 0, pick(nodes), pick(2) == 0);
        }
        if (pick(4) == 0) {
            add(nodes - 1, false, 0, false);
        }
        check_found(build(nodes, edges), "random graph " + std::to_string(seed));
    }
}

// More nodes than fit into one page of names.
void long_chain() {
    std::vector<Edge> edges;
    const std::uint32_t bubbles = 1500;
    for (std::uint32_t node = 0; node < bubbles * 3; node += 3) {
        for (const std::uint32_t inside : {node + 1, node + 2}) {
            edges.push_back({node, false, inside, false});
            edges.push_back({inside, false, node + 3, false});
        }
    }
    check_found(build(bubbles * 3 + 1, edges), "long chain");
}

}  // namespace

int main(int argc, char** argv) {
    file_path = argc > 1 ? argv[1] : "test_bubble_index.bbx";
    hand_made();
    long_chain();
    random_graphs(3000);
    std::remove(file_path.c_str());
    std::cout << bubbles_checked << " bubbles, " << nested_bubbles << " of them nested, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
