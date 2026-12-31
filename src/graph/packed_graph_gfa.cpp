#include "graph/packed_graph.h"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "fs/ChunkSource.h"
#include "fs/gfa_line_parsers.h"
#include "graph/chunked_buffer.h"
#include "util/parallel.h"

namespace bubblegun::graph {

using bubblegun::fs::LinkFields;
using bubblegun::fs::SegmentFields;

namespace {

// Reads a name up to the next tab, if it is a number that can be a node key.
// Returns the position of the tab, or null.
const char* read_number(const char* p, const char* end, std::uint32_t& number) {
    const char* const begin = p;
    std::uint64_t value = 0;
    for (; p != end && static_cast<unsigned char>(*p - '0') < 10; ++p) {
        value = value * 10 + static_cast<std::uint64_t>(*p - '0');
    }
    const std::ptrdiff_t digits = p - begin;
    if (p == end || *p != '\t' || digits == 0 || digits > 10 || (*begin == '0' && digits != 1) ||
        value >= NodeNames::key_limit) {
        return nullptr;
    }
    number = static_cast<std::uint32_t>(value);
    return p;
}

// The next two read the lines most graphs consist of in one go. They return
// false for all others, which are left to fs::parse_segment_line and
// fs::parse_link_line.

// S lines with a numeric name.
bool parse_plain_segment(std::string_view line, std::uint32_t& number, SegmentFields& fields) {
    line = bubblegun::fs::without_cr(line);
    const char* p = line.data();
    const char* const end = p + line.size();
    if (end - p < 2 || p[1] != '\t' || (p = read_number(p + 2, end, number)) == nullptr) {
        return false;
    }
    fields.sequence = std::string_view(p + 1, static_cast<std::size_t>(end - p - 1));
    fields.optional_fields = {};
    const std::size_t tab = fields.sequence.find('\t');
    if (tab != std::string_view::npos) {
        fields.optional_fields = fields.sequence.substr(tab + 1);
        fields.sequence = fields.sequence.substr(0, tab);
    }
    return true;
}

struct PlainLink {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    char from_orient = '+';
    char to_orient = '+';
};

// L lines between numeric names, with an overlap of 0M or *.
bool parse_plain_link(std::string_view line, PlainLink& link) {
    line = bubblegun::fs::without_cr(line);
    const char* p = line.data();
    const char* const end = p + line.size();
    if (end - p < 2 || p[1] != '\t' || (p = read_number(p + 2, end, link.from)) == nullptr || end - p < 4 ||
        p[2] != '\t') {
        return false;
    }
    link.from_orient = p[1];
    if ((p = read_number(p + 3, end, link.to)) == nullptr || end - p < 4 || p[2] != '\t') {
        return false;
    }
    link.to_orient = p[1];
    p += 3;
    if (*p == '0' && end - p > 1 && p[1] == 'M') {
        ++p;
    } else if (*p != '*') {
        return false;
    }
    return p + 1 == end || p[1] == '\t';
}

}  // namespace

// Builds a graph in one pass over the file. Links are kept as the keys of
// their nodes until all segments are known, as they can come before them.
class GfaLoader {
public:
    GfaLoader(const std::string& path, const PackedGraph::LoadOptions& options) : path_(path), options_(options) {}

    PackedGraph load() {
        read_file();
        if (!names_.index_numbers()) {
            turn_into_text();
        }
        if (malformed_segment_) {
            throw std::runtime_error("Malformed segment line in " + path_);
        }
        resolve_links();
        if (malformed_link_) {
            throw std::runtime_error("Malformed link line in " + path_);
        }

        names_.finish(options_.index_node_ids);
        graph_.node_lengths_ = lengths_.take();
        graph_.sequences_.shrink_to_fit();
        graph_.optional_fields_.shrink_to_fit();
        std::vector<std::uint32_t> overlaps = overlaps_.take();
        graph_.set_links(links_.size(), !overlaps.empty(), [&](auto&& add_link) {
            std::size_t i = 0;
            links_.for_each([&](const Link& link) {
                add_link(link.source, link.target, overlaps.empty() ? 0U : overlaps[i]);
                ++i;
            });
        });
        return std::move(graph_);
    }

private:
    // Node keys, later indices, shifted by one with the side in the last bit.
    struct Link {
        std::uint32_t source = 0;
        std::uint32_t target = 0;
    };

    // What is known about a chunk of the file before the chunks are put
    // together again: the lines that begin and end in it.
    struct ParsedChunk {
        // Before this is the end of a line from an earlier chunk, or all of the
        // chunk if no line ends in it. After `rest`, a line that goes on.
        std::size_t first_line = 0;
        std::size_t rest = 0;
        // Whether all S and L lines between those are in the vectors below. Set
        // if they are as in most graphs, see parse_plain_segment and -_link.
        bool plain = false;
        std::vector<std::uint32_t> numbers;
        std::vector<std::uint32_t> lengths;
        std::vector<Link> links;
    };

    // Called by several threads at a time.
    void parse_chunk(std::string_view chunk, ParsedChunk& parsed) const {
        parsed.numbers.clear();
        parsed.lengths.clear();
        parsed.links.clear();
        parsed.plain = !options_.store_sequences && !options_.store_optional_fields;
        const std::size_t newline = chunk.find('\n');
        parsed.first_line = newline == std::string_view::npos ? chunk.size() : newline + 1;
        parsed.rest = parsed.first_line;
        for_each_line(chunk, parsed.first_line, [&](std::string_view line, std::size_t next) {
            parsed.rest = next;
            if (parsed.plain && line.front() == 'S') {
                SegmentFields fields;
                std::uint32_t number = 0;
                parsed.plain = parse_plain_segment(line, number, fields);
                parsed.numbers.push_back(number);
                parsed.lengths.push_back(bubblegun::fs::segment_length(fields.sequence, fields.optional_fields));
            } else if (parsed.plain && line.front() == 'L') {
                PlainLink link;
                parsed.plain = parse_plain_link(line, link);
                parsed.links.push_back(make_link(link.from, link.from_orient, link.to, link.to_orient));
            }
        });
    }

    // Calls `use` with every line that ends in the chunk and is not empty, and
    // the position after it.
    template <typename Use>
    static void for_each_line(std::string_view chunk, std::size_t begin, Use&& use) {
        while (begin < chunk.size()) {
            const std::size_t newline = chunk.find('\n', begin);
            if (newline == std::string_view::npos) {
                return;
            }
            use(chunk.substr(begin, std::max<std::size_t>(newline - begin, 1)), newline + 1);
            begin = newline + 1;
        }
    }

    void read_file() {
        bubblegun::fs::ChunkSource source;
        std::vector<ParsedChunk> parsed(bubblegun::fs::ChunkSource::slot_count(options_.threads));
        const auto prepare = [&](std::string_view chunk, std::size_t slot) { parse_chunk(chunk, parsed[slot]); };
        if (!source.open(path_, options_.reader_buffer_size, options_.threads, prepare)) {
            throw std::runtime_error("Could not open graph file: " + path_);
        }

        // As the segments are needed to check the links, errors in segments
        // are reported first, wherever they are.
        std::string_view chunk;
        while (!malformed_segment_ && source.next(chunk)) {
            const ParsedChunk& now = parsed[source.slot()];
            add_to_line(chunk.substr(0, now.first_line));
            if (chunk[now.first_line - 1] != '\n') {
                continue;
            }
            end_line();
            if (now.plain && !names_.is_text() && overlaps_.empty()) {
                add_parsed(now);
            } else {
                for_each_line(chunk, now.first_line, [&](std::string_view line, std::size_t) { read_line(line); });
            }
            add_to_line(chunk.substr(now.rest));
        }
        if (source.error() != 0) {
            throw std::runtime_error("Could not read all of " + path_ + ": " +
                                     (source.error() == EIO ? "the file is corrupt or cut off"
                                                            : std::strerror(source.error())));
        }
        end_line();
    }

    // A line that is spread over several chunks. Other lines than S and L can
    // have many megabytes, and are not put together.
    void add_to_line(std::string_view part) {
        if (part.empty()) {
            return;
        }
        if (!in_line_) {
            in_line_ = true;
            line_.clear();
        }
        if (line_.empty() ? part.front() == 'S' || part.front() == 'L' : line_.front() != skipped) {
            line_.append(part);
        } else {
            line_.assign(1, skipped);
        }
    }

    void end_line() {
        if (in_line_ && line_.front() != skipped) {
            if (line_.back() == '\n') {
                line_.pop_back();
            }
            read_line(line_);
        }
        in_line_ = false;
    }

    void read_line(std::string_view line) {
        if (malformed_segment_) {
            return;
        }
        if (line.front() == 'S') {
            read_segment(line);
        } else if (line.front() == 'L' && !malformed_link_) {
            read_link(line);
        }
    }

    void add_parsed(const ParsedChunk& parsed) {
        check_graph_size(names_.size() + parsed.numbers.size(), links_.size() + parsed.links.size());
        for (const std::uint32_t number : parsed.numbers) {
            names_.add_number(number);
        }
        for (const std::uint32_t length : parsed.lengths) {
            graph_.total_sequence_length_ += length;
        }
        lengths_.append(parsed.lengths);
        links_.append(parsed.links);
    }

    void read_segment(std::string_view line) {
        check_graph_size(names_.size() + 1, 0);
        SegmentFields fields;
        std::uint32_t number = NodeNames::none;
        if (names_.is_text() || !parse_plain_segment(line, number, fields)) {
            if (!parse_segment_line(line, fields)) {
                malformed_segment_ = true;
                return;
            }
            number = names_.is_text() ? NodeNames::none : NodeNames::parse_number(fields.id);
        }
        if (number != NodeNames::none) {
            names_.add_number(number);
        } else {
            turn_into_text();
            names_.add_text(fields.id);
        }

        const std::uint32_t length = bubblegun::fs::segment_length(fields.sequence, fields.optional_fields);
        lengths_.push_back(length);
        graph_.total_sequence_length_ += length;

        if (options_.store_sequences) {
            graph_.sequences_.add(fields.sequence);
        }
        if (options_.store_optional_fields) {
            graph_.optional_fields_.add(fields.optional_fields);
        }
    }

    void read_link(std::string_view line) {
        PlainLink plain;
        if (!names_.is_text() && overlaps_.empty() && parse_plain_link(line, plain)) {
            add_link(make_link(plain.from, plain.from_orient, plain.to, plain.to_orient));
            return;
        }

        LinkFields fields;
        if (!parse_link_line(line, fields)) {
            malformed_link_ = true;
            return;
        }
        std::uint32_t from = NodeNames::none;
        std::uint32_t to = NodeNames::none;
        if (!names_.is_text()) {
            from = NodeNames::parse_number(fields.from_id);
            to = NodeNames::parse_number(fields.to_id);
            if (from == NodeNames::none || to == NodeNames::none) {
                turn_into_text();
            }
        }
        if (names_.is_text()) {
            from = names_.text_key(fields.from_id);
            to = names_.text_key(fields.to_id);
        }

        if (options_.store_overlaps && (fields.overlap != 0 || !overlaps_.empty())) {
            while (overlaps_.size() < links_.size()) {
                overlaps_.push_back(0);
            }
            overlaps_.push_back(fields.overlap);
        }
        add_link(make_link(from, fields.from_orient, to, fields.to_orient));
    }

    // A '+' source is left from its end, a '-' target entered at its end.
    static Link make_link(NodeNames::key_t from, char from_orient, NodeNames::key_t to, char to_orient) {
        return {from << 1U | static_cast<std::uint32_t>(from_orient == '+'),
                to << 1U | static_cast<std::uint32_t>(to_orient == '-')};
    }

    void add_link(const Link& link) {
        check_graph_size(0, links_.size() + 1);
        links_.push_back(link);
    }

    void turn_into_text() {
        if (names_.is_text()) {
            return;
        }
        names_.turn_into_text();
        links_.for_each([&](Link& link) {
            for (std::uint32_t* side : {&link.source, &link.target}) {
                *side = names_.text_key(std::to_string(*side >> 1U)) << 1U | (*side & 1U);
            }
        });
    }

    // From keys to nodes.
    void resolve_links() {
        std::atomic<std::size_t> next{0};
        std::mutex mutex;
        std::size_t missing_part = links_.part_count();
        std::uint32_t missing_key = NodeNames::none;
        util::run_on_threads(options_.threads, [&] {
            std::size_t hint = 0;
            for (std::size_t i = next++; i < links_.part_count(); i = next++) {
                std::uint32_t missing = NodeNames::none;
                for (Link& link : links_.part(i)) {
                    for (std::uint32_t* side : {&link.source, &link.target}) {
                        const std::uint32_t node = names_.find_key(*side >> 1U, hint);
                        if (node == NodeNames::none && missing == NodeNames::none) {
                            missing = *side >> 1U;
                        }
                        *side = node << 1U | (*side & 1U);
                    }
                }
                const std::lock_guard<std::mutex> lock(mutex);
                if (missing != NodeNames::none && i < missing_part) {
                    missing_part = i;
                    missing_key = missing;
                }
            }
        });
        if (missing_key != NodeNames::none) {
            throw std::runtime_error("Link references missing node id: " + names_.key_name(missing_key));
        }
    }

    static constexpr char skipped = '-';

    const std::string& path_;
    const PackedGraph::LoadOptions& options_;
    PackedGraph graph_;
    NodeNames& names_ = graph_.names_;
    ChunkedBuffer<std::uint32_t> lengths_;
    ChunkedBuffer<Link> links_;
    ChunkedBuffer<std::uint32_t> overlaps_;
    std::string line_;  // see add_to_line; `skipped` if it is not needed
    bool in_line_ = false;
    bool malformed_segment_ = false;
    bool malformed_link_ = false;
};

PackedGraph PackedGraph::load_from_gfa(const std::string& gfa_path, const LoadOptions& options) {
    return GfaLoader(gfa_path, options).load();
}

PackedGraph::node_index_t PackedGraph::find_node(std::string_view node_id) const {
    const node_index_t node = names_.find(node_id);
    if (node == NodeNames::none) {
        throw std::runtime_error("Link references missing node id: " + std::string(node_id));
    }
    return node;
}

}  // namespace bubblegun::graph
