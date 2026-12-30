// Checks find_bubbles against a brute-force search that applies the definition
// of a non-trivial ultrabubble directly, on many small random graphs.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "bubblegun.h"

using bubblegun::graph::PackedGraph;
using Edge = PackedGraph::Edge;
using Side = std::uint32_t;                 // node * 2 + 1 for the end side
using Ends = std::pair<Side, Side>;         // the two sides facing the bubble

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

std::vector<std::vector<Side>> adjacency(std::uint32_t nodes, const std::vector<Edge>& edges) {
    std::vector<std::vector<Side>> adjacent(nodes * 2);
    for (const Edge& edge : edges) {
        const Side from = edge.from * 2 + (edge.from_reverse ? 0 : 1);
        const Side to = edge.to * 2 + (edge.to_reverse ? 1 : 0);
        adjacent[from].push_back(to);
        adjacent[to].push_back(from);
    }
    return adjacent;
}

// The nodes strictly between two sides. False when the region is not closed
// (it reaches the outer side of an end), or has a tip.
bool closed_region(const std::vector<std::vector<Side>>& adjacent, Side s, Side t, std::set<std::uint32_t>& inside) {
    inside.clear();
    std::vector<Side> stack = {s, t};
    while (!stack.empty()) {
        const Side side = stack.back();
        stack.pop_back();
        for (const Side next : adjacent[side]) {
            if (next == s || next == t) {
                continue;
            }
            const std::uint32_t node = next / 2;
            if (node == s / 2 || node == t / 2) {
                return false;
            }
            if (inside.insert(node).second) {
                if (adjacent[node * 2].empty() || adjacent[node * 2 + 1].empty()) {
                    return false;
                }
                stack.push_back(node * 2);
                stack.push_back(node * 2 + 1);
            }
        }
    }
    return true;
}

// Depth-first from one end: every node is passed in one direction only, there
// is no cycle, and no walk comes back to that end.
bool acyclic_from(const std::vector<std::vector<Side>>& adjacent, Side exit, Side s, Side t,
                  std::vector<int>& state, std::set<std::uint32_t>& reached) {
    state[exit] = 1;
    for (const Side next : adjacent[exit]) {
        if (next == t) {
            continue;
        }
        if (next == s) {
            return false;
        }
        const Side next_exit = next ^ 1U;
        if (state[next_exit] == 1 || state[next] != 0) {
            return false;
        }
        reached.insert(next / 2);
        if (state[next_exit] == 0 && !acyclic_from(adjacent, next_exit, s, t, state, reached)) {
            return false;
        }
    }
    state[exit] = 2;
    return true;
}

bool is_region(const std::vector<std::vector<Side>>& adjacent, Side s, Side t, std::set<std::uint32_t>& inside) {
    if (s / 2 == t / 2 || adjacent[s].empty() || adjacent[t].empty()) {
        return false;
    }
    if (!closed_region(adjacent, s, t, inside)) {
        return false;
    }
    // From both ends: a link that turns walks around may only show from one.
    for (const auto& [from, to] : {Ends{s, t}, Ends{t, s}}) {
        std::vector<int> state(adjacent.size(), 0);
        std::set<std::uint32_t> reached;
        if (!acyclic_from(adjacent, from, from, to, state, reached) || reached != inside) {
            return false;
        }
    }
    return true;
}

std::set<Ends> brute_force(std::uint32_t nodes, const std::vector<Edge>& edges) {
    const auto adjacent = adjacency(nodes, edges);
    std::set<Ends> found;
    std::set<std::uint32_t> inside;
    std::set<std::uint32_t> part;
    for (Side s = 0; s < nodes * 2; ++s) {
        for (Side t = s + 1; t < nodes * 2; ++t) {
            if (!is_region(adjacent, s, t, inside) || inside.empty()) {
                continue;
            }
            // Minimal: no node inside splits it into two regions.
            const bool minimal = std::none_of(inside.begin(), inside.end(), [&](std::uint32_t node) {
                for (const Side in : {node * 2, node * 2 + 1}) {
                    if (is_region(adjacent, s, in, part) && is_region(adjacent, in ^ 1U, t, part)) {
                        return true;
                    }
                }
                return false;
            });
            if (minimal) {
                found.insert({s, t});
            }
        }
    }
    return found;
}

PackedGraph build(std::uint32_t nodes, const std::vector<Edge>& edges) {
    std::vector<std::string> ids;
    for (std::uint32_t i = 0; i < nodes; ++i) {
        ids.push_back(std::to_string(i));
    }
    return PackedGraph::from_edges(ids, std::vector<std::uint32_t>(nodes, 1), edges);
}

// Every node inside comes after all nodes that lead to it from the source.
bool in_walk_order(const std::vector<std::vector<Side>>& adjacent, Side source, const std::vector<std::uint32_t>& inside) {
    std::set<Side> passed = {source};
    for (const std::uint32_t node : inside) {
        const auto all_passed = [&](Side side) {
            return std::all_of(adjacent[side].begin(), adjacent[side].end(), [&](Side from) { return passed.count(from) != 0; });
        };
        if (!all_passed(node * 2) && !all_passed(node * 2 + 1)) {
            return false;
        }
        passed.insert(all_passed(node * 2) ? node * 2 + 1 : node * 2);
    }
    return true;
}

std::set<Ends> detected(std::uint32_t nodes, const std::vector<Edge>& edges, const std::string& name) {
    PackedGraph graph = build(nodes, edges);
    std::set<Ends> found;
    for (const auto& bubble : bubblegun::bubbles::find_bubbles(graph)) {
        const Side source = bubble.source * 2 + (bubble.source_is_end ? 1 : 0);
        const Side sink = bubble.sink * 2 + (bubble.sink_is_end ? 1 : 0);
        check(found.insert({std::min(source, sink), std::max(source, sink)}).second, name + ": bubble reported twice");
        check(in_walk_order(adjacency(nodes, edges), source, bubble.inside), name + ": inside is not in topological order");
    }
    return found;
}

std::string describe(const std::vector<Edge>& edges, const std::set<Ends>& expected, const std::set<Ends>& found) {
    std::string text;
    for (const Edge& e : edges) {
        text += std::to_string(e.from) + (e.from_reverse ? "-" : "+") + ">" + std::to_string(e.to) +
                (e.to_reverse ? "- " : "+ ");
    }
    for (const auto& [label, set] : {std::pair{" expected", expected}, std::pair{" found", found}}) {
        text += label;
        for (const auto& [s, t] : set) {
            text += " (" + std::to_string(s / 2) + (s % 2 ? "end," : "start,") + std::to_string(t / 2) +
                    (t % 2 ? "end)" : "start)");
        }
    }
    return text;
}

void compare(std::uint32_t nodes, const std::vector<Edge>& edges, const std::string& name) {
    const auto expected = brute_force(nodes, edges);
    const auto found = detected(nodes, edges, name);
    check(expected == found, name + ": " + describe(edges, expected, found));
}

void known_graphs() {
    const std::vector<Edge> simple = {{0, false, 1, false}, {0, false, 2, false}, {1, false, 3, false}, {2, false, 3, false}};
    check(detected(4, simple, "simple").size() == 1, "one simple bubble");

    // From the Pangene human graph (BTNL9, BTNL3, BTNL8): node 1 also links to
    // the outer side of node 0, so the region between 0 and 2 is not closed.
    compare(5, {{0, true, 2, true}, {0, true, 1, true}, {1, true, 2, true}, {1, false, 0, false}, {0, false, 3, true}, {2, true, 4, false}},
            "link to the outer side of the source");

    // A circular genome with two bubbles: both have the same two end nodes.
    const std::vector<Edge> circle = {{0, false, 1, false}, {0, false, 2, false}, {1, false, 3, false}, {2, false, 3, false},
                                      {3, false, 4, false}, {3, false, 5, false}, {4, false, 0, false}, {5, false, 0, false}};
    check(brute_force(6, circle).size() == 2, "the circle has two bubbles");
    compare(6, circle, "two bubbles between the same two nodes");
}

// A circular chain has no ends, but its bubbles count and hold nested chains.
void circular_chains() {
    // Two bubbles, 0 to 3 and 3 to 0; node 1 of the first is itself a bubble 1 to 8.
    const std::vector<Edge> edges = {{0, false, 1, false}, {0, false, 2, false}, {1, false, 6, false}, {1, false, 7, false},
                                     {6, false, 8, false}, {7, false, 8, false}, {8, false, 3, false}, {2, false, 3, false},
                                     {3, false, 4, false}, {3, false, 5, false}, {4, false, 0, false}, {5, false, 0, false}};
    PackedGraph graph = build(9, edges);
    const auto result = bubblegun::bchains::run(graph, {});
    check(result.bubbles.size() == 3 && result.chains.size() == 2, "circle: two chains with three bubbles");
    check(result.stats.simple_bubbles == 2 && result.stats.superbubbles == 1, "circle: all bubbles are counted");
    check(result.stats.node_coverage_pct == 100.0 && result.stats.longest_chain_bubbles == 2, "circle: coverage");
    for (const auto& chain : result.chains) {
        check(chain.sorted_bubble_indices.size() == chain.bubble_indices.size(), "circle: every bubble is written");
        if (chain.bubble_indices.size() == 2) {
            check(chain.ends.empty() && chain.parent_sb == 0, "circle: the outer chain has no ends");
        } else {
            check(chain.ends.size() == 2 && chain.parent_sb != 0 && chain.parent_chain != 0, "circle: the inner chain is nested");
        }
    }
}

// A mostly linear graph with bubbles, deletions, and now and then an inversion,
// a backward link or a self-loop, so that all cases come up.
void random_graphs(std::uint32_t first_seed, std::uint32_t count, std::size_t& total) {
    for (std::uint32_t seed = first_seed; seed < first_seed + count; ++seed) {
        std::mt19937 random(seed);
        const auto pick = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
        const std::uint32_t nodes = 4 + pick(9);
        std::vector<Edge> edges;
        std::set<std::pair<Side, Side>> seen;
        const auto add = [&](Edge edge) {
            Side a = edge.from * 2 + (edge.from_reverse ? 0 : 1);
            Side b = edge.to * 2 + (edge.to_reverse ? 1 : 0);
            if (seen.insert({std::min(a, b), std::max(a, b)}).second) {
                edges.push_back(edge);
            }
        };
        for (std::uint32_t node = 0; node + 1 < nodes; ++node) {
            const std::uint32_t links = 1 + pick(2);
            for (std::uint32_t i = 0; i < links; ++i) {
                add({node, false, std::min(nodes - 1, node + 1 + pick(3)), false});
            }
        }
        for (std::uint32_t node = 1; node < nodes; ++node) {
            if (pick(2) == 0) {
                add({node - 1 - pick(std::min(node, 3U)), false, node, false});
            }
        }
        if (pick(3) == 0) {
            add({pick(nodes), pick(2) == 0, pick(nodes), pick(2) == 0});
        }
        if (pick(4) == 0) {
            add({nodes - 1, false, 0, false});
        }
        total += brute_force(nodes, edges).size();
        compare(nodes, edges, "random graph " + std::to_string(seed));
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint32_t first_seed = argc > 1 ? static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 0;
    const std::uint32_t count = argc > 2 ? static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 10)) : 20000;
    known_graphs();
    circular_chains();
    std::size_t total = 0;
    random_graphs(first_seed, count, total);
    std::cout << count << " random graphs with " << total << " bubbles, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
