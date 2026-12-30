// Helper of the benchmark; no bubble finder depends on it.
//   gfa_tool stats graph.gfa                      one line of graph statistics
//   gfa_tool strip < graph.gfa > nopaths.gfa      drop the P and W lines
//   gfa_tool describe graph.gfa < pairs.tsv       what the region between two bubble ends contains
// pairs.tsv: node, node, two signs ('+': the bubble is on the right side of the node, '.': unknown), rest copied.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr std::uint32_t none = UINT32_MAX;
constexpr std::size_t max_states = 20'000'000;

// Calls f(line) for every line; of P and W lines, which can be gigabytes long, only the first character is kept.
template <class F>
void each_line(std::FILE* file, F&& f) {
    std::vector<char> buffer(1 << 24);
    std::string line;
    const auto add = [&](const char* data, std::size_t n) {
        const char type = line.empty() ? data[0] : line[0];
        if (type != 'P' && type != 'W') {
            line.append(data, n);
        } else if (line.empty()) {
            line = type;
        }
    };
    while (const std::size_t got = std::fread(buffer.data(), 1, buffer.size(), file)) {
        const char* p = buffer.data();
        const char* end = p + got;
        while (p != end) {
            const char* newline = static_cast<const char*>(std::memchr(p, '\n', end - p));
            if (newline == nullptr) {
                add(p, end - p);
                break;
            }
            if (newline != p) add(p, newline - p);
            f(line);
            line.clear();
            p = newline + 1;
        }
    }
    if (!line.empty()) f(line);
}

// Node names are kept as 64-bit hashes: 100 million names collide with a chance of 0.03 %.
class Names {
public:
    std::uint32_t find(std::string_view name) const {
        if (slots_.empty()) return none;
        const std::uint64_t key = hash(name);
        for (std::size_t i = key & (slots_.size() - 1);; i = (i + 1) & (slots_.size() - 1)) {
            if (slots_[i].id == none) return none;
            if (slots_[i].key == key) return slots_[i].id;
        }
    }
    std::uint32_t add(std::string_view name) {
        if (2 * (size_ + 1) > slots_.size()) grow();
        return insert(hash(name), size_);
    }
    std::uint32_t size() const { return size_; }

private:
    struct Slot {
        std::uint32_t id = none;
        std::uint64_t key = 0;
    } __attribute__((packed));

    static std::uint64_t hash(std::string_view s) {
        std::uint64_t h = 0xcbf29ce484222325ULL;
        for (const char c : s) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
        h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
        return h ^ (h >> 31);
    }
    std::uint32_t insert(std::uint64_t key, std::uint32_t id) {
        std::size_t i = key & (slots_.size() - 1);
        while (slots_[i].id != none) {
            if (slots_[i].key == key) return slots_[i].id;
            i = (i + 1) & (slots_.size() - 1);
        }
        slots_[i].id = id;
        slots_[i].key = key;
        size_ = std::max(size_, id + 1);
        return id;
    }
    void grow() {
        std::vector<Slot> old(slots_.empty() ? 1024 : 2 * slots_.size());
        old.swap(slots_);
        for (const Slot& slot : old) {
            if (slot.id != none) insert(slot.key, slot.id);
        }
    }

    std::vector<Slot> slots_;
    std::uint32_t size_ = 0;
};

// A side is 2 * node + 1 for the right side of the node and 2 * node for the left one.
struct Graph {
    Names names;
    std::vector<std::uint32_t> length;
    std::vector<std::uint64_t> first;  // CSR over sides
    std::vector<std::uint32_t> links;
    std::uint64_t link_count = 0;
    std::uint64_t bases = 0, paths = 0;

    void load(const char* path) {
        std::FILE* file = std::fopen(path, "rb");
        if (file == nullptr) throw std::runtime_error(std::string("cannot open ") + path);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
        const auto node = [&](std::string_view name) {
            const std::uint32_t id = names.add(name);
            if (id >= length.size()) length.resize(id + 1);
            return id;
        };
        each_line(file, [&](const std::string& line) {
            const std::string_view view(line);
            std::string_view field[6];
            if (view.empty()) return;
            if (view[0] == 'P' || view[0] == 'W') ++paths;
            if (view[0] != 'S' && view[0] != 'L') return;
            std::size_t start = 0;
            for (auto& f : field) {
                const std::size_t tab = std::min(view.find('\t', start), view.size());
                f = view.substr(start, tab - start);
                start = std::min(tab + 1, view.size());
            }
            if (view[0] == 'S') {
                std::uint32_t n = static_cast<std::uint32_t>(field[2].size());
                if (field[2] == "*") {
                    const std::size_t tag = view.find("\tLN:i:");
                    n = tag == view.npos ? 0 : static_cast<std::uint32_t>(std::stoul(line.substr(tag + 6)));
                }
                length[node(field[1])] = n;
                bases += n;
            } else {
                const std::uint32_t a = 2 * node(field[1]) + (field[2] == "+");
                const std::uint32_t b = 2 * node(field[3]) + (field[4] == "-");
                edges.emplace_back(std::min(a, b), std::max(a, b));
            }
        });
        std::fclose(file);
        // Some graphs list every link twice, once per direction.
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        link_count = edges.size();
        first.assign(2 * std::size_t{names.size()} + 1, 0);
        for (const auto& [a, b] : edges) {
            ++first[a + 1];
            if (a != b) ++first[b + 1];
        }
        for (std::size_t i = 1; i < first.size(); ++i) first[i] += first[i - 1];
        links.resize(first.back());
        std::vector<std::uint64_t> at(first.begin(), first.end() - 1);
        for (const auto& [a, b] : edges) {
            links[at[a]++] = b;
            if (a != b) links[at[b]++] = a;
        }
    }
    const std::uint32_t* begin(std::uint32_t side) const { return links.data() + first[side]; }
    const std::uint32_t* end(std::uint32_t side) const { return links.data() + first[side + 1]; }
    bool empty(std::uint32_t side) const { return first[side] == first[side + 1]; }
};

void stats(const char* path) {
    Graph graph;
    graph.load(path);
    const std::uint32_t n = graph.names.size();
    std::vector<std::uint32_t> parent(n);
    for (std::uint32_t i = 0; i < n; ++i) parent[i] = i;
    const auto root = [&](std::uint32_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    std::uint64_t components = n, tips = 0;
    for (std::uint32_t side = 0; side < 2 * n; ++side) {
        tips += graph.empty(side);
        for (const auto* p = graph.begin(side); p != graph.end(side); ++p) {
            const std::uint32_t a = root(side / 2), b = root(*p / 2);
            if (a != b) {
                parent[a] = b;
                --components;
            }
        }
    }
    std::cout << "nodes\tlinks\tbases\tpaths\tcomponents\ttips\n"
              << n << '\t' << graph.link_count << '\t' << graph.bases << '\t' << graph.paths << '\t' << components
              << '\t' << tips << '\n';
}

struct Region {
    std::uint64_t nodes = 0, bases = 0, tips = 0, inversions = 0, cyclic = 0, outside = 0;
    bool returns = false, reached = false, large = false;

    std::string kind(bool one_end) const {
        if (large) return "too large";
        std::string text;
        const auto add = [&](bool yes, const char* name) {
            if (yes) text += (text.empty() ? "" : "+") + std::string(name);
        };
        add(one_end, "one end");
        add(cyclic != 0, "cycle");
        add(inversions != 0, "inversion");
        add(tips != 0, "dead end");
        add(outside != 0, "link to outside");
        add(returns && !one_end, "loop at an end");
        add(!reached, "ends not connected");
        return !text.empty() ? text : nodes == 0 ? "single link" : "acyclic";
    }
};

// Everything that walks reach when they enter the bubble from `start` and stop at `stop` (both inner sides).
Region explore(const Graph& graph, std::uint32_t start, std::uint32_t stop) {
    Region region;
    // A state is the side a walk leaves a node from.
    std::unordered_map<std::uint32_t, std::uint32_t> indegree;
    std::vector<std::uint32_t> stack{start};
    while (!stack.empty()) {
        const std::uint32_t side = stack.back();
        stack.pop_back();
        for (const auto* p = graph.begin(side); p != graph.end(side); ++p) {
            if (*p == stop) {
                region.reached = true;
            } else if (*p / 2 == start / 2 || *p / 2 == stop / 2) {  // back to an end from the wrong side
                region.returns = true;
            } else if (indegree[*p ^ 1]++ == 0) {
                stack.push_back(*p ^ 1);
            }
        }
        if (indegree.size() > max_states) {
            region.large = true;
            return region;
        }
    }
    const auto inside = [&](std::uint32_t node) { return indegree.count(2 * node) || indegree.count(2 * node + 1); };
    std::vector<std::uint32_t> queue;
    std::size_t in_order = 0;
    // Links that start at `start` do not count for the topological order.
    std::unordered_map<std::uint32_t, std::uint32_t> waiting = indegree;
    for (const auto* p = graph.begin(start); p != graph.end(start); ++p) {
        const auto found = waiting.find(*p ^ 1);
        if (found != waiting.end() && --found->second == 0) queue.push_back(found->first);
    }
    while (!queue.empty()) {
        const std::uint32_t side = queue.back();
        queue.pop_back();
        ++in_order;
        for (const auto* p = graph.begin(side); p != graph.end(side); ++p) {
            const auto found = waiting.find(*p ^ 1);
            if (*p != stop && found != waiting.end() && --found->second == 0) queue.push_back(found->first);
        }
    }
    region.cyclic = waiting.size() - in_order;
    for (const auto& [side, count] : indegree) {
        const bool both = indegree.count(side ^ 1) != 0;
        if (both && (side & 1)) continue;  // count the node once
        ++region.nodes;
        region.bases += graph.length[side / 2];
        region.inversions += both;
        for (const std::uint32_t s : {side, side ^ 1}) {
            region.tips += graph.empty(s);
            for (const auto* p = graph.begin(s); p != graph.end(s); ++p) {
                region.outside += *p != start && *p != stop && !inside(*p / 2);
            }
        }
    }
    for (const auto* p = graph.begin(stop); p != graph.end(stop); ++p) {
        if (*p == start || inside(*p / 2)) continue;
        if (*p / 2 == start / 2 || *p / 2 == stop / 2) {
            region.returns = true;
        } else {
            ++region.outside;
        }
    }
    return region;
}

void describe(const char* path) {
    Graph graph;
    graph.load(path);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string a, b, signs, rest;
        std::getline(in, a, '\t');
        std::getline(in, b, '\t');
        std::getline(in, signs, '\t');
        std::getline(in, rest);
        const std::uint32_t x = graph.names.find(a), y = graph.names.find(b);
        if (x == none || y == none) {
            std::cout << line << "\t0\t0\tunknown node\n";
            continue;
        }
        Region best;
        bool have = false;
        for (const std::uint32_t i : {1U, 0U}) {
            for (const std::uint32_t j : {0U, 1U}) {
                if ((signs[0] != '.' && i != (signs[0] == '+')) || (signs[1] != '.' && j != (signs[1] == '+'))) continue;
                const Region region = explore(graph, 2 * x + i, 2 * y + j);
                // With unknown signs the bubble is the side pair with the smallest region that joins the ends.
                const auto rank = [](const Region& r) {
                    return std::make_tuple(r.large, !r.reached, r.outside != 0 || r.returns, r.nodes);
                };
                if (!have || rank(region) < rank(best)) best = region;
                have = true;
            }
        }
        std::cout << line << '\t' << best.nodes << '\t' << best.bases << '\t' << best.kind(x == y) << '\n';
    }
}

void strip() {
    std::vector<char> buffer(1 << 24);
    bool line_start = true, keep = true;
    while (const std::size_t got = std::fread(buffer.data(), 1, buffer.size(), stdin)) {
        const char* p = buffer.data();
        const char* end = p + got;
        while (p != end) {
            if (line_start) keep = *p != 'P' && *p != 'W';
            const char* newline = static_cast<const char*>(std::memchr(p, '\n', end - p));
            const char* next = newline == nullptr ? end : newline + 1;
            if (keep && std::fwrite(p, 1, next - p, stdout) != static_cast<std::size_t>(next - p)) {
                throw std::runtime_error("cannot write");
            }
            line_start = newline != nullptr;
            p = next;
        }
    }
    if (std::ferror(stdin) || std::fflush(stdout) != 0) throw std::runtime_error("read or write error");
}

}  // namespace

int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    const std::string command = argc > 1 ? argv[1] : "";
    try {
        if (command == "stats" && argc == 3) {
            stats(argv[2]);
        } else if (command == "describe" && argc == 3) {
            describe(argv[2]);
        } else if (command == "strip" && argc == 2) {
            strip();
        } else {
            std::cerr << "usage: gfa_tool stats graph.gfa | describe graph.gfa < pairs | strip < graph.gfa\n";
            return 1;
        }
    } catch (const std::exception& error) {
        std::cerr << "gfa_tool: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
