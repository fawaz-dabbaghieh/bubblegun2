#ifndef BUBBLEGUN_CPP_GRAPH_NODE_NAMES_H
#define BUBBLEGUN_CPP_GRAPH_NODE_NAMES_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "graph/text_table.h"

namespace bubblegun::graph {

// The names of the nodes, and the way back from a name to its node.
//
// Names that are plain numbers are kept as numbers. While they ascend, as in
// most pangenome graphs, only the start of every run of consecutive numbers is
// stored; otherwise one number per node. The first name of any other kind
// ("s12", "007", 2^31 and up) turns all of them into text.
class NodeNames {
public:
    using index_t = std::uint32_t;
    // Stands for a name while a file is read, maybe before the node itself is:
    // the number, or for text its rank in order of appearance.
    using key_t = std::uint32_t;

    static constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::uint32_t key_limit = std::uint32_t{1} << 31U;

    // The name as a number, or none if it has to be kept as text.
    [[nodiscard]] static std::uint32_t parse_number(std::string_view name);

    [[nodiscard]] std::size_t size() const { return count_; }
    [[nodiscard]] std::string operator[](index_t node) const;
    void append_to(std::string& text, index_t node) const;

    // The node with this name, or none. Needs finish(true).
    [[nodiscard]] index_t find(std::string_view name) const;

    // Adds the next node without checking for duplicates; find() will not work.
    void append(std::string_view name);

    // For reading a file. Duplicate names throw, for numbers in index_numbers.
    [[nodiscard]] bool is_text() const { return kind_ == Kind::Text; }
    void add_number(std::uint32_t number);
    void add_text(std::string_view name);
    [[nodiscard]] key_t text_key(std::string_view name);
    // From here on keys are those of text_key; the keys of nodes that are
    // already there become their indices.
    void turn_into_text();
    // Prepares find_key. False if the numbers are spread too far for a table
    // and have to be turned into text.
    [[nodiscard]] bool index_numbers();
    // Near keys are found faster with the same `hint`, 0 at first.
    [[nodiscard]] index_t find_key(key_t key, std::size_t& hint) const;
    [[nodiscard]] std::string key_name(key_t key) const;

    // Call after the last node; keys are no longer valid.
    void finish(bool keep_index);

private:
    enum class Kind { Runs, Numbers, Text };

    struct Run {
        std::uint32_t first_number = 0;
        index_t first_node = 0;
    };

    struct Slot {
        std::uint32_t hash = 0;
        std::uint32_t key = none;
    };

    static constexpr unsigned block_bits = 8;

    [[nodiscard]] std::uint32_t number_of(index_t node) const;
    void store_as_text();
    void grow_slots();
    [[nodiscard]] std::size_t find_slot(std::string_view name, std::uint32_t hash) const;
    [[nodiscard]] index_t find_in_runs(std::uint32_t number, std::size_t& near_run) const;

    Kind kind_ = Kind::Runs;
    std::size_t count_ = 0;
    bool has_index_ = false;

    std::vector<Run> runs_;
    std::uint32_t last_number_ = 0;
    std::vector<std::uint32_t> run_of_block_;  // for every 2^block_bits nodes

    std::vector<std::uint32_t> numbers_;
    std::vector<index_t> node_of_number_;
    std::uint32_t smallest_number_ = 0;

    TextTable text_;                     // by key, and by node after finish
    std::vector<index_t> node_of_key_;   // empty while they are the same
    std::vector<Slot> slots_;            // open addressing, a power of two
};

}  // namespace bubblegun::graph

#endif  // BUBBLEGUN_CPP_GRAPH_NODE_NAMES_H
