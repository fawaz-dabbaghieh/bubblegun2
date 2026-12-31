// Checks find_bubbles against brute-force searches that apply the definitions
// directly, on many small random graphs: non-trivial ultrabubbles, and with
// DetectOptions::cyclic all regions of docs/definitions.md.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <tuple>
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

PackedGraph build(std::uint32_t nodes, const std::vector<Edge>& edges, std::vector<std::uint32_t> lengths = {}) {
    std::vector<std::string> ids;
    for (std::uint32_t i = 0; i < nodes; ++i) {
        ids.push_back(std::to_string(i));
    }
    lengths.resize(nodes, 1);
    return PackedGraph::from_edges(ids, lengths, edges);
}

// Every node inside comes after all nodes that lead to it from the source.
bool in_walk_order(const std::vector<std::vector<Side>>& adjacent, Side source,
                   const bubblegun::bubbles::NodeRange& inside) {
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

std::string describe(const std::vector<Edge>& edges) {
    std::string text;
    for (const Edge& e : edges) {
        text += std::to_string(e.from) + (e.from_reverse ? "-" : "+") + ">" + std::to_string(e.to) +
                (e.to_reverse ? "- " : "+ ");
    }
    return text;
}

std::string describe(const std::vector<Edge>& edges, const std::set<Ends>& expected, const std::set<Ends>& found) {
    std::string text = describe(edges);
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

// One bubble of any type; the two sides are the same for a hairpin.
struct Site {
    Ends ends;
    bool cycle = false;
    bool inversion = false;
    std::set<std::uint32_t> inside;

    bool operator<(const Site& other) const {
        return std::tie(ends, cycle, inversion, inside) < std::tie(other.ends, other.cycle, other.inversion, other.inside);
    }
    bool operator==(const Site& other) const { return !(*this < other) && !(other < *this); }
};

// Applies docs/definitions.md word by word.
class Definitions {
public:
    Definitions(std::uint32_t nodes, const std::vector<Edge>& edges, const std::vector<std::uint32_t>& lengths)
        : nodes_(nodes), adjacent_(adjacency(nodes, edges)), outside_(nodes, false) {
        find_outside(edges, lengths);
    }

    std::set<Site> all_sites() {
        // Nodes that cut off a part alone, with the part.
        std::map<Side, std::set<std::uint32_t>> cut_off;
        for (Side side = 0; side < nodes_ * 2; ++side) {
            std::set<std::uint32_t> part;
            if (cuts_off(side, side, part)) {
                cut_off[side] = part;
            }
        }
        // Two of them in a row, with nothing of the kind beside the second.
        std::set<Ends> in_a_row;
        std::set<Site> sites;
        for (const auto& [side, part] : cut_off) {
            Side next = side;
            for (const auto& [other, other_part] : cut_off) {
                const bool holds_all = part.count(other / 2) != 0 &&
                    std::all_of(cut_off.begin(), cut_off.end(), [&, o = other, &p = other_part](const auto& third) {
                        const std::uint32_t node = third.first / 2;
                        return part.count(node) == 0 || node == o / 2 || p.count(node) != 0;
                    });
                if (holds_all) {
                    next = other;
                }
            }
            if (next == side) {
                add_site(side, side, part, sites);
            } else {
                in_a_row.insert({side, next});
                std::set<std::uint32_t> between;
                check(cuts_off(side, next ^ 1U, between), "definitions: a row of cut nodes");
                add_site(side, next ^ 1U, between, sites);
            }
        }
        // Pairs that only cut together.
        for (Side s = 0; s < nodes_ * 2; ++s) {
            for (Side t = s + 1; t < nodes_ * 2; ++t) {
                std::set<std::uint32_t> inside;
                std::set<std::uint32_t> part;
                if (s / 2 == t / 2 || cut_off.count(s) != 0 || cut_off.count(t) != 0 || !cuts_off(s, t, inside)) {
                    continue;
                }
                const bool divided = std::any_of(inside.begin(), inside.end(), [&](std::uint32_t node) {
                    return (cuts_off(s, node * 2, part) && cuts_off(node * 2 + 1, t, part)) ||
                           (cuts_off(s, node * 2 + 1, part) && cuts_off(node * 2, t, part));
                });
                const bool breaks_row = std::any_of(in_a_row.begin(), in_a_row.end(), [&](const Ends& row) {
                    return inside.count(row.second / 2) != 0 && inside.count(row.first / 2) == 0;
                });
                if (!divided && !breaks_row) {
                    add_site(s, t, inside, sites);
                }
            }
        }
        return sites;
    }

private:
    // Tips, and in every component without tips its longest node that is not
    // inside an ultrabubble.
    void find_outside(const std::vector<Edge>& edges, const std::vector<std::uint32_t>& lengths) {
        std::vector<bool> in_bubble(nodes_, false);
        std::set<std::uint32_t> inside;
        for (const auto& [s, t] : brute_force(nodes_, edges)) {
            closed_region(adjacent_, s, t, inside);
            for (const std::uint32_t node : inside) {
                in_bubble[node] = true;
            }
        }
        std::vector<bool> seen(nodes_, false);
        for (std::uint32_t first = 0; first < nodes_; ++first) {
            if (seen[first]) {
                continue;
            }
            std::vector<std::uint32_t> component = {first};
            seen[first] = true;
            bool tips = false;
            for (std::size_t i = 0; i < component.size(); ++i) {
                for (const Side side : {component[i] * 2, component[i] * 2 + 1}) {
                    tips = tips || adjacent_[side].empty();
                    for (const Side next : adjacent_[side]) {
                        if (!seen[next / 2]) {
                            seen[next / 2] = true;
                            component.push_back(next / 2);
                        }
                    }
                }
            }
            std::sort(component.begin(), component.end());
            std::uint32_t opened = nodes_;
            for (const std::uint32_t node : component) {
                if (adjacent_[node * 2].empty() || adjacent_[node * 2 + 1].empty()) {
                    outside_[node] = true;
                }
                if (!in_bubble[node] && (opened == nodes_ || lengths[node] > lengths[opened])) {
                    opened = node;
                }
            }
            if (!tips) {
                outside_[opened] = true;
            }
        }
    }

    // Whether cutting the nodes of s and t (or of s alone if they are the same)
    // sets free one part that holds these two halves, and nothing of the outside.
    bool cuts_off(Side s, Side t, std::set<std::uint32_t>& part) const {
        part.clear();
        std::set<Side> reached = {s};
        std::vector<Side> stack = {s};
        while (!stack.empty()) {
            const Side side = stack.back();
            stack.pop_back();
            for (const Side next : adjacent_[side]) {
                if (next == s || next == t) {
                    if (reached.insert(next).second) {
                        stack.push_back(next);
                    }
                    continue;
                }
                if (next / 2 == s / 2 || next / 2 == t / 2 || outside_[next / 2]) {
                    return false;
                }
                if (part.insert(next / 2).second) {
                    stack.push_back(next);
                    stack.push_back(next ^ 1U);
                }
            }
        }
        return reached.count(t) != 0 && !adjacent_[s].empty();
    }

    // Adds the part if every node lies on a walk in and out of it.
    void add_site(Side s, Side t, const std::set<std::uint32_t>& inside, std::set<Site>& sites) const {
        // Where a walk can be about to leave a node, from each end.
        const auto follow = [&](Side end, bool& comes_back) {
            std::set<Side> left;
            std::vector<Side> stack = {end};
            while (!stack.empty()) {
                const Side side = stack.back();
                stack.pop_back();
                for (const Side next : adjacent_[side]) {
                    comes_back = comes_back || next == end;
                    if (next != s && next != t && left.insert(next ^ 1U).second) {
                        stack.push_back(next ^ 1U);
                    }
                }
            }
            return left;
        };
        Site site;
        site.ends = {std::min(s, t), std::max(s, t)};
        site.inside = inside;
        std::set<Side> passed = follow(s, site.inversion);
        const std::set<Side> from_t = follow(t, site.inversion);
        passed.insert(from_t.begin(), from_t.end());
        if (passed.size() != 2 * inside.size() || (inside.empty() && !site.inversion)) {
            return;
        }
        // A cycle remains when everything that leads nowhere else is taken away.
        for (bool changed = true; changed;) {
            changed = false;
            for (auto it = passed.begin(); it != passed.end();) {
                const bool leads_on = std::any_of(adjacent_[*it].begin(), adjacent_[*it].end(),
                                                  [&](Side next) { return passed.count(next ^ 1U) != 0; });
                it = leads_on ? std::next(it) : passed.erase(it);
                changed = changed || !leads_on;
            }
        }
        site.cycle = !passed.empty();
        sites.insert(site);
    }

    std::uint32_t nodes_;
    std::vector<std::vector<Side>> adjacent_;
    std::vector<bool> outside_;
};

struct Totals {
    std::size_t plain = 0;
    std::size_t cycle = 0;
    std::size_t inversion = 0;
    std::size_t both = 0;
    std::size_t hairpins = 0;
};

void compare_sites(std::uint32_t nodes, const std::vector<Edge>& edges, const std::vector<std::uint32_t>& lengths,
                   const std::string& name, Totals& totals) {
    const std::set<Site> expected = Definitions(nodes, edges, lengths).all_sites();
    PackedGraph graph = build(nodes, edges, lengths);
    bubblegun::bubbles::DetectOptions options;
    options.cyclic = true;
    auto bubbles = bubblegun::bubbles::find_bubbles(graph, options);

    std::set<Site> found;
    std::set<Ends> plain;
    using bubblegun::bubbles::BubbleType;
    for (const auto& bubble : bubbles) {
        const Side source = bubble.source * 2 + (bubble.source_is_end ? 1 : 0);
        const Side sink = bubble.sink * 2 + (bubble.sink_is_end ? 1 : 0);
        Site site{{std::min(source, sink), std::max(source, sink)}, bubble.has_cycle, bubble.has_inversion,
                  {bubble.inside.begin(), bubble.inside.end()}};
        const bool complex = bubble.type == BubbleType::Complex;
        const bool hairpin = bubble.type == BubbleType::Hairpin;
        check(site.inside.size() == bubble.inside.size(), name + ": node listed twice");
        check((source == sink) == hairpin, name + ": hairpin type");
        check((site.cycle || site.inversion) == (complex || hairpin), name + ": complex type");
        if (!complex && !hairpin) {
            plain.insert(site.ends);
        }
        ++(hairpin ? totals.hairpins : site.cycle && site.inversion ? totals.both : site.cycle ? totals.cycle
               : site.inversion ? totals.inversion : totals.plain);
        check(found.insert(site).second, name + ": reported twice");
    }
    check(plain == brute_force(nodes, edges), name + ": --cyclic changes the other bubbles");
    if (expected != found) {
        std::string text;
        for (const auto& [label, set] : {std::pair{" expected", &expected}, std::pair{" found", &std::as_const(found)}}) {
            text += label;
            for (const Site& site : *set) {
                text += " (" + std::to_string(site.ends.first / 2) + (site.ends.first % 2 ? "end," : "start,") +
                        std::to_string(site.ends.second / 2) + (site.ends.second % 2 ? "end" : "start") +
                        (site.cycle ? " cycle" : "") + (site.inversion ? " inversion" : "") + ")";
            }
        }
        check(false, name + ": " + describe(edges) + text);
    }

    // Nesting: two bubbles are apart or one is inside the other, ends included.
    for (std::size_t i = 0; i < bubbles.size(); ++i) {
        std::uint32_t parent = bubblegun::bubbles::no_parent;
        const std::set<std::uint32_t> inside(bubbles[i].inside.begin(), bubbles[i].inside.end());
        for (std::uint32_t j = 0; j < bubbles.size(); ++j) {
            const std::set<std::uint32_t> other(bubbles[j].inside.begin(), bubbles[j].inside.end());
            const bool shares = std::any_of(inside.begin(), inside.end(), [&](std::uint32_t n) { return other.count(n) != 0; });
            const bool holds = other.count(bubbles[i].source) != 0 && other.count(bubbles[i].sink) != 0 &&
                               std::includes(other.begin(), other.end(), inside.begin(), inside.end());
            const bool held = inside.count(bubbles[j].source) != 0 && inside.count(bubbles[j].sink) != 0;
            check(i == j || !shares || holds || held, name + ": overlap without nesting");
            if (holds && (parent == bubblegun::bubbles::no_parent || other.size() < bubbles[parent].inside.size())) {
                parent = j;
            }
        }
        check(bubbles[i].parent == parent, name + ": wrong parent");
    }

    // Every bubble is in one chain.
    std::size_t in_chains = 0;
    const auto chained = bubblegun::bchains::chain_bubbles(graph, std::move(bubbles));
    for (const auto& chain : chained.chains) {
        check(chain.first_id == in_chains + 1, name + ": bubble ids");
        in_chains += chain.bubble_count;
        check(chain.end_count <= 2, name + ": chain ends");
    }
    check(in_chains == chained.bubbles.size(), name + ": bubble in no chain or in two");
    const std::set<std::uint32_t> all(chained.by_id.begin(), chained.by_id.end());
    check(all.size() == in_chains && chained.by_id.size() == in_chains, name + ": bubble without an id or with two");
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
        if (chain.bubble_count == 2) {
            check(chain.end_count == 0 && chain.parent_sb == 0, "circle: the outer chain has no ends");
        } else {
            check(chain.end_count == 2 && chain.parent_sb != 0 && chain.parent_chain != 0, "circle: the inner chain is nested");
        }
    }
}

class RandomGraph {
public:
    explicit RandomGraph(std::uint32_t seed) : random_(seed), nodes(4 + pick(9)) {
        // Mostly linear with bubbles, deletions, and now and then an inversion,
        // a backward link or a self-loop, so that all cases come up.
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
            add_anywhere();
        }
        if (pick(4) == 0) {
            add({nodes - 1, false, 0, false});
        }
    }

    std::uint32_t pick(std::uint32_t n) { return static_cast<std::uint32_t>(random_() % n); }

    void add_anywhere() { add({pick(nodes), pick(2) == 0, pick(nodes), pick(2) == 0}); }

private:
    std::mt19937 random_;
    std::set<std::pair<Side, Side>> seen_;

    void add(Edge edge) {
        Side a = edge.from * 2 + (edge.from_reverse ? 0 : 1);
        Side b = edge.to * 2 + (edge.to_reverse ? 1 : 0);
        if (seen_.insert({std::min(a, b), std::max(a, b)}).second) {
            edges.push_back(edge);
        }
    }

public:
    std::uint32_t nodes;
    std::vector<Edge> edges;
};

void random_graphs(std::uint32_t first_seed, std::uint32_t count, std::size_t& total, Totals& sites) {
    for (std::uint32_t seed = first_seed; seed < first_seed + count; ++seed) {
        RandomGraph graph(seed);
        total += brute_force(graph.nodes, graph.edges).size();
        compare(graph.nodes, graph.edges, "random graph " + std::to_string(seed));
        for (std::uint32_t i = graph.pick(4); i > 0; --i) {
            graph.add_anywhere();
        }
        std::vector<std::uint32_t> lengths;
        for (std::uint32_t node = 0; node < graph.nodes; ++node) {
            lengths.push_back(1 + graph.pick(3));
        }
        compare_sites(graph.nodes, graph.edges, lengths, "random graph " + std::to_string(seed), sites);
    }
}

// Many small graphs in one, with the nodes of each spread over all of it, so
// that the two ends of a bubble are in different parts of a threaded search.
void threads(std::uint32_t first_seed) {
    std::mt19937 random(first_seed);
    std::vector<std::pair<RandomGraph, std::uint32_t>> parts;
    std::uint32_t nodes = 0;
    for (std::uint32_t i = 0; i < 20000; ++i) {
        parts.emplace_back(RandomGraph(first_seed + i), nodes);
        nodes += parts.back().first.nodes;
    }
    std::vector<std::uint32_t> label(nodes);
    std::iota(label.begin(), label.end(), 0U);
    // Leaves some bubbles whole, and moves the rest apart.
    for (std::uint32_t i = 0; i < nodes; ++i) {
        std::swap(label[random() % 2 == 0 ? random() % nodes : i], label[i]);
    }

    std::vector<Edge> edges;
    std::set<Ends> expected;
    for (const auto& [graph, first] : parts) {
        const auto moved = [&, first = first](Side side) { return label[first + side / 2] * 2 + side % 2; };
        for (Edge edge : graph.edges) {
            edge.from = label[first + edge.from];
            edge.to = label[first + edge.to];
            edges.push_back(edge);
        }
        for (const auto& [s, t] : brute_force(graph.nodes, graph.edges)) {
            expected.insert({std::min(moved(s), moved(t)), std::max(moved(s), moved(t))});
        }
    }
    PackedGraph graph = build(nodes, edges);
    bubblegun::bubbles::DetectOptions options;
    const auto alone = bubblegun::bubbles::find_bubbles(graph, options);
    options.threads = 5;
    options.drop_links = true;
    const auto together = bubblegun::bubbles::find_bubbles(graph, options);
    std::set<Ends> found;
    check(alone.size() == together.size(), "threads: number of bubbles");
    for (std::size_t i = 0; i < std::min(alone.size(), together.size()); ++i) {
        const auto& a = alone[i];
        const auto& b = together[i];
        check(a.source == b.source && a.sink == b.sink && a.source_is_end == b.source_is_end &&
                  a.sink_is_end == b.sink_is_end && a.type == b.type && a.parent == b.parent &&
                  std::equal(a.inside.begin(), a.inside.end(), b.inside.begin(), b.inside.end()),
              "threads: the same bubbles as with one");
        const Side source = a.source * 2 + (a.source_is_end ? 1 : 0);
        const Side sink = a.sink * 2 + (a.sink_is_end ? 1 : 0);
        check(found.insert({std::min(source, sink), std::max(source, sink)}).second, "threads: bubble reported twice");
    }
    check(found == expected, "threads: the bubbles of all parts");
}

// One bubble with more nodes than a search first has room for.
void large_bubble() {
    std::vector<Edge> edges;
    const std::uint32_t nodes = 5002;
    for (std::uint32_t node = 1; node + 1 < nodes; ++node) {
        edges.push_back({0, false, node, false});
        edges.push_back({node, false, nodes - 1, false});
    }
    const std::set<Ends> found = detected(nodes, edges, "large bubble");
    check(found == std::set<Ends>{{1, (nodes - 1) * 2}}, "one large bubble");
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint32_t first_seed = argc > 1 ? static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 0;
    const std::uint32_t count = argc > 2 ? static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 10)) : 20000;
    known_graphs();
    circular_chains();
    large_bubble();
    threads(first_seed);
    std::size_t total = 0;
    Totals sites;
    random_graphs(first_seed, count, total, sites);
    std::cout << count << " random graphs with " << total << " bubbles; with more cycles and inversions "
              << sites.plain << " bubbles, " << sites.cycle << " with a cycle, " << sites.inversion << " with an inversion, "
              << sites.both << " with both, " << sites.hairpins << " hairpins; " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
