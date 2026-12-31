#include "ordered/ordered_gfa.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

#include "fs/Reader.h"
#include "fs/gfa_line_parsers.h"
#include "graph/packed_graph.h"

namespace bubblegun::ordered {

namespace {

using bchains::Bubble;
using graph::PackedGraph;

constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();

// Lines kept back to back in one string.
class LineStore {
public:
    void add(std::string_view line) {
        text_.append(line);
        text_.push_back('\n');
        offsets_.push_back(text_.size());
    }
    [[nodiscard]] std::size_t size() const { return offsets_.size() - 1; }
    [[nodiscard]] std::string_view operator[](std::size_t i) const {
        return std::string_view(text_).substr(offsets_[i], offsets_[i + 1] - offsets_[i]);
    }

private:
    std::string text_;
    std::vector<std::uint64_t> offsets_ = {0};
};

struct Range {
    std::uint64_t first_line = 0;
    std::uint64_t last_line = 0;
    std::uint64_t start_byte = 0;
    std::uint64_t end_byte = 0;
    std::uint32_t depth = 0;
    bool written = false;
    bool continuous = true;
};

class OrderedWriter {
public:
    OrderedWriter(const PackedGraph& graph, const bubbles::BubbleList& bubbles, std::ostream& out)
        : graph_(graph),
          bubbles_(bubbles),
          out_(out),
          owner_(graph.node_count(), none),
          ends_(graph.node_count(), {none, none}),
          written_(graph.node_count(), false),
          ranges_(bubbles.size()) {
        find_owners();
    }

    void read_lines(const std::string& path, LineStore& headers) {
        fs::Reader reader(fs::Reader::Options{64 * 1024, false, 0});
        if (!reader.open(path)) {
            throw std::runtime_error("Could not open graph file: " + path);
        }
        std::vector<std::uint32_t> link_bubble;
        std::string_view line;
        fs::LinkFields link;
        while (reader.read_line(line)) {
            if (line.empty()) {
                continue;
            }
            if (line.front() == 'S') {
                segments_.add(line);
            } else if (line.front() == 'H') {
                headers.add(line);
            } else if (line.front() == 'L') {
                if (!fs::parse_link_line(line, link)) {
                    throw std::runtime_error("Malformed link line in " + path);
                }
                links_.add(line);
                link_bubble.push_back(innermost_bubble(graph_.find_node(link.from_id), graph_.find_node(link.to_id)));
            }
        }
        if (segments_.size() != graph_.node_count()) {
            throw std::runtime_error("The graph does not match " + path);
        }
        group_links(link_bubble);
    }

    void write_line(std::string_view line) {
        out_ << line;
        byte_ += line.size();
        ++line_;
    }

    void write_graph() {
        for (std::uint32_t node = 0; node < graph_.node_count(); ++node) {
            if (owner_[node] == none) {
                place(node, 0);
            }
        }
        write_links(static_cast<std::uint32_t>(bubbles_.size()));
        if (std::find(written_.begin(), written_.end(), false) != written_.end()) {
            throw std::logic_error("Ordered GFA output missed a node");
        }
    }

    [[nodiscard]] const std::vector<Range>& ranges() const { return ranges_; }
    [[nodiscard]] std::uint32_t parent_of(std::uint32_t bubble) const { return owner_[bubbles_[bubble].source]; }
    [[nodiscard]] std::size_t links_outside() const {
        return link_offsets_[bubbles_.size() + 1] - link_offsets_[bubbles_.size()];
    }

private:
    // The owner of a node is the smallest bubble with the node inside it. A
    // node is an end of at most two bubbles, one on each side.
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
            for (const std::uint32_t node : {bubbles_[index].source, bubbles_[index].sink}) {
                auto& ends = ends_[node];
                if (ends[0] == none) {
                    ends[0] = index;
                } else if (ends[1] == none) {
                    ends[1] = index;
                } else {
                    throw std::runtime_error("Node " + graph_.node_id(node) + " is an end of more than two bubbles");
                }
            }
        }
    }

    [[nodiscard]] bool is_end(std::uint32_t bubble, std::uint32_t node) const {
        return bubbles_[bubble].source == node || bubbles_[bubble].sink == node;
    }

    [[nodiscard]] std::uint32_t innermost_bubble(std::uint32_t a, std::uint32_t b) const {
        for (const std::uint32_t bubble : ends_[a]) {
            if (bubble != none && (owner_[b] == bubble || (a != b && is_end(bubble, b)))) {
                return bubble;
            }
        }
        for (const std::uint32_t bubble : ends_[b]) {
            if (bubble != none && owner_[a] == bubble) {
                return bubble;
            }
        }
        if (owner_[a] == owner_[b] && owner_[a] != none) {
            return owner_[a];
        }
        return static_cast<std::uint32_t>(bubbles_.size());  // outside every bubble
    }

    // Counting sort of the links by bubble, keeping their input order.
    void group_links(const std::vector<std::uint32_t>& link_bubble) {
        link_offsets_.assign(bubbles_.size() + 2, 0);
        for (const std::uint32_t bubble : link_bubble) {
            ++link_offsets_[bubble + 1];
        }
        std::partial_sum(link_offsets_.begin(), link_offsets_.end(), link_offsets_.begin());
        link_order_.resize(link_bubble.size());
        std::vector<std::uint64_t> cursor(link_offsets_.begin(), link_offsets_.end() - 1);
        for (std::uint32_t link = 0; link < link_bubble.size(); ++link) {
            link_order_[cursor[link_bubble[link]]++] = link;
        }
    }

    void write_links(std::uint32_t bubble) {
        for (std::uint64_t i = link_offsets_[bubble]; i < link_offsets_[bubble + 1]; ++i) {
            write_line(links_[link_order_[i]]);
        }
    }

    void write_node(std::uint32_t node) {
        write_line(segments_[node]);
        written_[node] = true;
    }

    [[nodiscard]] std::uint32_t other_end(std::uint32_t bubble, std::uint32_t node) const {
        return bubbles_[bubble].source == node ? bubbles_[bubble].sink : bubbles_[bubble].source;
    }

    [[nodiscard]] std::uint32_t next_bubble(std::uint32_t node, std::uint32_t previous) const {
        return ends_[node][0] == previous ? ends_[node][1] : ends_[node][0];
    }

    // Writes a node and, if it is on a chain, the whole chain.
    void place(std::uint32_t node, std::uint32_t depth) {
        if (written_[node]) {
            return;
        }
        std::uint32_t bubble = ends_[node][0];
        if (bubble == none) {
            write_node(node);
            return;
        }

        // Start from an end of the chain, or anywhere on a circular one.
        std::uint32_t start = node;
        if (ends_[node][1] != none) {
            std::uint32_t current = node;
            std::uint32_t via = none;
            for (std::uint32_t next = bubble; next != none; next = next_bubble(current, via)) {
                current = other_end(next, current);
                via = next;
                if (current == node) {
                    break;
                }
            }
            start = current;
            bubble = (start == node) ? ends_[node][0] : via;
        }

        write_node(start);
        for (std::uint32_t current = start; bubble != none && !ranges_[bubble].written;) {
            write_bubble(bubble, current, depth);
            current = other_end(bubble, current);
            bubble = next_bubble(current, bubble);
        }
    }

    // Writes a bubble entered at `entry`, whose S line was the last one written.
    void write_bubble(std::uint32_t index, std::uint32_t entry, std::uint32_t depth) {
        const Bubble& bubble = bubbles_[index];
        Range& range = ranges_[index];
        range.written = true;
        range.depth = depth;
        range.first_line = line_;
        range.start_byte = byte_ - segments_[entry].size();

        // inside is in topological order from the source, so nested chains are
        // met at the end facing the source, and at the other end in reverse.
        const auto place_inside = [&](std::uint32_t node) {
            if (owner_[node] == index) {
                place(node, depth + 1);
            }
        };
        if (entry == bubble.source) {
            std::for_each(bubble.inside.begin(), bubble.inside.end(), place_inside);
        } else {
            std::for_each(bubble.inside.rbegin(), bubble.inside.rend(), place_inside);
        }
        write_links(index);

        const std::uint32_t exit = other_end(index, entry);
        if (written_[exit]) {
            range.continuous = false;
        } else {
            write_node(exit);
        }
        range.last_line = line_;
        range.end_byte = byte_;
    }

    const PackedGraph& graph_;
    const bubbles::BubbleList& bubbles_;
    std::ostream& out_;
    std::vector<std::uint32_t> owner_;
    std::vector<std::array<std::uint32_t, 2>> ends_;
    std::vector<bool> written_;
    std::vector<Range> ranges_;
    LineStore segments_;
    LineStore links_;
    std::vector<std::uint64_t> link_offsets_;
    std::vector<std::uint32_t> link_order_;
    std::uint64_t line_ = 0;
    std::uint64_t byte_ = 0;
};

void write_index(const PackedGraph& graph,
                 const bchains::Result& result,
                 const OrderedWriter& writer,
                 const std::string& path) {
    std::ofstream out(path);
    if (!out) {
        throw std::runtime_error("Could not open bubble index file: " + path);
    }

    std::vector<std::uint32_t> order(result.bubbles.size());
    std::iota(order.begin(), order.end(), 0U);
    const auto& ranges = writer.ranges();
    std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        return ranges[a].first_line != ranges[b].first_line ? ranges[a].first_line < ranges[b].first_line
                                                            : ranges[a].last_line > ranges[b].last_line;
    });
    std::vector<std::uint32_t> row(order.size());
    for (std::uint32_t i = 0; i < order.size(); ++i) {
        row[order[i]] = i + 1;
    }

    std::vector<std::uint32_t> json_id(order.size());
    for (std::uint32_t i = 0; i < result.by_id.size(); ++i) {
        json_id[result.by_id[i]] = i + 1;
    }

    out << "#row\tjson_id\ttype\tend1\tend2\tn_inside\tdepth\tparent_row\tfirst_line\tlast_line\tstart_byte\tn_bytes"
           "\tcontinuous\n";
    for (const std::uint32_t index : order) {
        const Bubble& bubble = result.bubbles[index];
        const Range& range = ranges[index];
        const std::uint32_t parent = writer.parent_of(index);
        out << row[index] << '\t' << json_id[index] << '\t' << bubbles::bubble_type_name(bubble.type) << '\t'
            << graph.node_id(bubble.source) << '\t' << graph.node_id(bubble.sink) << '\t' << bubble.inside.size()
            << '\t' << range.depth << '\t' << (parent == none ? 0 : row[parent]) << '\t' << range.first_line << '\t'
            << range.last_line << '\t' << range.start_byte << '\t' << range.end_byte - range.start_byte << '\t'
            << (range.continuous ? 1 : 0) << '\n';
    }
    out.close();
    if (!out) {
        throw std::runtime_error("Could not write " + path);
    }
}

}  // namespace

Summary write_ordered_gfa(const PackedGraph& graph,
                          const bchains::Result& result,
                          const std::string& input_gfa,
                          const std::string& output_gfa,
                          const std::string& index_path) {
    std::error_code error;
    if (std::filesystem::equivalent(input_gfa, output_gfa, error)) {
        throw std::runtime_error("The ordered GFA output cannot be the input graph");
    }
    std::ofstream out(output_gfa, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Could not open ordered GFA output file: " + output_gfa);
    }

    OrderedWriter writer(graph, result.bubbles, out);
    LineStore headers;
    writer.read_lines(input_gfa, headers);
    for (std::size_t i = 0; i < headers.size(); ++i) {
        writer.write_line(headers[i]);
    }
    writer.write_graph();

    // P and W lines can be far larger than the graph, so they are streamed.
    fs::Reader reader(fs::Reader::Options{64 * 1024, false, 0});
    if (!reader.open(input_gfa)) {
        throw std::runtime_error("Could not open graph file: " + input_gfa);
    }
    std::string_view line;
    while (reader.read_line(line)) {
        if (!line.empty() && line.front() != 'S' && line.front() != 'L' && line.front() != 'H') {
            out << line << '\n';
        }
    }
    out.close();
    if (!out) {
        throw std::runtime_error("Could not write " + output_gfa);
    }

    write_index(graph, result, writer, index_path);

    Summary summary;
    summary.bubbles = result.bubbles.size();
    summary.links_outside_bubbles = writer.links_outside();
    for (const Range& range : writer.ranges()) {
        summary.broken += range.continuous ? 0 : 1;
    }
    return summary;
}

}  // namespace bubblegun::ordered
