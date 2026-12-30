#ifndef BUBBLEGUN_WEB_GFA_INDEX_H
#define BUBBLEGUN_WEB_GFA_INDEX_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bubblegun.h"

namespace bubblegun::web {

inline constexpr std::uint32_t none = 0xFFFFFFFFU;

// Node names in one block of memory, with a hash table to find them.
class NodeNames {
public:
    [[nodiscard]] std::uint32_t size() const {
        return static_cast<std::uint32_t>(offsets_.size() - 1);
    }
    [[nodiscard]] std::string_view operator[](std::uint32_t node) const {
        return {text_.data() + offsets_[node], offsets_[node + 1] - offsets_[node]};
    }
    [[nodiscard]] std::uint32_t find(std::string_view name) const;
    std::uint32_t find_or_add(std::string_view name);

    [[nodiscard]] const std::vector<char>& text() const {
        return text_;
    }
    [[nodiscard]] const std::vector<std::uint32_t>& offsets() const {
        return offsets_;
    }

private:
    [[nodiscard]] std::size_t slot_of(std::string_view name) const;
    void grow();

    std::vector<char> text_;
    std::vector<std::uint32_t> offsets_{0};
    std::vector<std::uint32_t> table_;
};

// Finds the nodes of a path. Neighbouring steps mostly have neighbouring
// numbers for names, in the order of the S lines, so the place of the next name
// can be guessed, which saves nearly every lookup in the hash table.
class StepFinder {
public:
    explicit StepFinder(const NodeNames& names) : names_(names) {}
    [[nodiscard]] std::uint32_t find(std::string_view name);

private:
    const NodeNames& names_;
    std::uint64_t last_number_ = 0;
    std::uint32_t last_node_ = 0;
};

// One P or W line, without its steps.
struct Path {
    bool is_walk = false;
    // P: the name without the coordinates it may end in. W: "sample\thaplotype\tcontig".
    std::string name;
    // Position of the first step: from the W line, or from a P name like
    // "chr1:100-200" or "chr1[100-200]"; 0 when there is none.
    std::uint64_t start = 0;
};

// A stretch of the file's text (about 16 kb) and the nodes it can matter for,
// so that a bubble is cut out by reading only the few stretches it needs.
struct Block {
    std::uint64_t offset = 0;
    std::uint32_t size = 0;
    // Nodes of its S lines, first nodes of its L lines, or nodes of its steps.
    std::uint32_t min_node = none;
    std::uint32_t max_node = 0;
    // The path its steps belong to, or none for S and L lines.
    std::uint32_t path = none;
    // Position of its first step on the path.
    std::uint64_t position = 0;
};

// Splits off the text before the next tab.
inline std::string_view next_field(std::string_view& line) {
    const std::size_t tab = line.find('\t');
    const std::string_view field = line.substr(0, tab);
    line = tab == std::string_view::npos ? std::string_view{} : line.substr(tab + 1);
    return field;
}

// Calls on_step(name, is_reverse, begin, end) for every step that is complete,
// i.e. followed by another character. Returns where it stopped: at the start of
// an incomplete step, or at the tab or line end after the last step.
template <typename OnStep>
const char* read_steps(const char* at, const char* end, bool is_walk, OnStep&& on_step) {
    const auto ends_line = [](char c) { return c == '\t' || c == '\n' || c == '\r'; };
    while (at != end && !ends_line(*at)) {
        const char* stop = at + 1;
        if (is_walk) {
            while (stop != end && *stop != '>' && *stop != '<' && !ends_line(*stop)) {
                ++stop;
            }
        } else {
            while (stop != end && *stop != ',' && *stop != ';' && !ends_line(*stop)) {
                ++stop;
            }
        }
        if (stop == end) {
            return at;
        }
        const auto length = static_cast<std::size_t>(stop - at);
        if (length > 1) {
            if (is_walk) {
                on_step(std::string_view(at + 1, length - 1), *at == '<', at, stop);
            } else {
                on_step(std::string_view(at, length - 1), stop[-1] == '-', at, stop);
            }
        }
        at = (!is_walk && !ends_line(*stop)) ? stop + 1 : stop;
    }
    return at;
}

// Reads a GFA in pieces of any size, keeping the graph's topology and where
// everything is in the file, but no sequences and no steps.
class GfaIndex {
public:
    GfaIndex() = default;
    GfaIndex(const GfaIndex&) = delete;
    GfaIndex& operator=(const GfaIndex&) = delete;

    void read(std::string_view text);
    // After the last piece. Checks the graph and builds graph().
    void finish();

    // Not const because the bubble search keeps its marks in the graph.
    [[nodiscard]] graph::PackedGraph& graph() {
        return graph_;
    }
    [[nodiscard]] const graph::PackedGraph& graph() const {
        return graph_;
    }
    [[nodiscard]] const NodeNames& names() const {
        return names_;
    }
    [[nodiscard]] const std::vector<Block>& blocks() const {
        return blocks_;
    }
    [[nodiscard]] const std::vector<Path>& paths() const {
        return paths_;
    }
    [[nodiscard]] const std::string& header_lines() const {
        return header_lines_;
    }
    // Whether Block::position can be used. It can't when links have overlaps,
    // or when paths come before the segments they pass.
    [[nodiscard]] bool has_positions() const {
        return !has_overlaps_ && !path_before_segment_;
    }
    [[nodiscard]] bool has_overlaps() const {
        return has_overlaps_;
    }

    // Where the nodes are on the reference: the first sample of the header's RS
    // tag, else CHM13, else GRCh38, else the sample of the first path. The path
    // is `none` for a node that is not on it.
    [[nodiscard]] std::uint32_t reference_path(std::uint32_t node) const {
        return reference_path_.empty() ? none : reference_path_[node];
    }
    [[nodiscard]] std::uint32_t reference_position(std::uint32_t node) const {
        return reference_position_[node];
    }

private:
    enum class State { LineStart, Line, PathStart, Steps, PathRest };
    struct Link {
        // Oriented nodes: node * 2, plus 1 for '-'.
        std::uint32_t from = 0;
        std::uint32_t to = 0;
    };

    void read_line(std::string_view line);
    void read_segment(std::string_view line);
    void read_link(std::string_view line);
    void read_header(std::string_view line);
    void start_path(std::string_view fields);
    void read_step(std::string_view name, std::uint64_t begin, std::uint64_t end);
    void add_to_block(std::uint32_t node, std::uint64_t begin, std::uint64_t end);
    void close_block();
    void use_as_reference(const Path& path);

    State state_ = State::LineStart;
    std::uint64_t offset_ = 0;
    std::uint64_t line_offset_ = 0;
    // The start of a line or step cut off at the end of the last piece.
    std::string pending_;
    std::uint32_t tabs_left_ = 0;
    bool any_line_ = false;

    NodeNames names_;
    std::vector<std::uint32_t> lengths_;
    std::uint32_t segments_ = 0;
    std::vector<Link> links_;
    std::vector<std::uint32_t> overlaps_;
    bool has_overlaps_ = false;
    bool path_before_segment_ = false;

    std::string header_lines_;
    std::vector<Path> paths_;
    std::vector<Block> blocks_;
    Block block_;
    std::uint64_t position_ = 0;
    StepFinder finder_{names_};

    std::string header_reference_;
    std::string reference_sample_;
    int reference_rank_ = -1;
    bool on_reference_ = false;
    std::vector<std::uint32_t> reference_path_;
    std::vector<std::uint32_t> reference_position_;

    graph::PackedGraph graph_;
};

}  // namespace bubblegun::web

#endif  // BUBBLEGUN_WEB_GFA_INDEX_H
