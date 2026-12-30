#ifndef BUBBLEGUN_CPP_BUBBLE_INDEX_BUBBLE_FILE_H
#define BUBBLEGUN_CPP_BUBBLE_INDEX_BUBBLE_FILE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bubble_index/layout.h"

namespace bubblegun::bubble_index {

// The .bbx file next to an indexed graph: its bubbles, and the node names in
// layout order, one compressed piece per block. Little-endian:
//
//   header   FileHeader (bubble_file.cpp)
//   types    bubble type names, one per line
//   blocks   per block, and once more after the last: offset of its names
//            (u64), its first position (u32), 0 (u32)
//   bubbles  BubbleRecord per bubble, in layout order; the id of a bubble is its
//            place in this table, counted from 1
//   extras   ExtraRecord for ends and pieces that BubbleRecord cannot express
//   names    per block, a zlib stream with the names of its nodes, one per line
struct BubbleRecord {
    std::uint32_t first = 0;  // the inside is the positions [first, first + count)
    std::uint32_t count = 0;
    std::uint32_t parent = none;  // row of the smallest bubble around it
    std::uint32_t bp = 0;         // sequence inside
    std::uint32_t info = 0;       // type, cycle and inversion, and where the ends are
};

struct ExtraRecord {
    std::uint32_t row = 0;
    std::uint32_t kind = 0;  // 0 or 1: position a of that end; 2: a piece [a, b) of the inside
    std::uint32_t a = 0;
    std::uint32_t b = 0;
};

struct BubbleEnd {
    std::uint32_t position = none;
    bool is_end_side = false;  // the side of the node that faces the bubble
};

struct Stretch {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
};

struct IndexedBubble {
    std::uint32_t row = 0;  // id - 1
    std::uint32_t type = 0;
    std::uint32_t parent = none;
    std::uint32_t count = 0;
    std::uint32_t bp = 0;
    bool has_cycle = false;
    bool has_inversion = false;
    std::vector<BubbleEnd> ends;  // two in layout order, or one for a hairpin
    std::vector<Stretch> inside;  // one stretch, or none if no node is inside
};

void write_bubble_file(const std::string& path,
                       const graph::PackedGraph& graph,
                       const std::vector<bubbles::Bubble>& bubbles,
                       const Layout& layout,
                       const std::vector<std::uint32_t>& block_starts);

// The names of one block.
class BlockNames {
public:
    explicit BlockNames(std::string text);
    [[nodiscard]] std::uint32_t size() const { return static_cast<std::uint32_t>(offsets_.size() - 1); }
    [[nodiscard]] std::string_view operator[](std::uint32_t i) const {
        return std::string_view(text_).substr(offsets_[i], offsets_[i + 1] - offsets_[i] - 1);
    }

private:
    std::string text_;
    std::vector<std::uint32_t> offsets_;
};

// Reads a .bbx file through a memory map, so a query only touches the parts it
// needs.
class BubbleFile {
public:
    explicit BubbleFile(const std::string& path);
    ~BubbleFile();
    BubbleFile(const BubbleFile&) = delete;
    BubbleFile& operator=(const BubbleFile&) = delete;

    [[nodiscard]] std::uint32_t node_count() const { return node_count_; }
    [[nodiscard]] std::uint32_t block_count() const { return block_count_; }
    [[nodiscard]] std::uint32_t bubble_count() const { return bubble_count_; }
    [[nodiscard]] const std::string& type_name(std::uint32_t type) const { return types_.at(type); }

    [[nodiscard]] IndexedBubble bubble(std::uint32_t row) const;
    [[nodiscard]] std::uint32_t parent(std::uint32_t row) const;
    // One past the last bubble nested in this one; they follow it directly.
    [[nodiscard]] std::uint32_t nested_end(std::uint32_t row) const;
    // The smallest bubble with the position inside, or none.
    [[nodiscard]] std::uint32_t innermost(std::uint32_t position) const;
    // The bubbles that have the node at a position as an end.
    [[nodiscard]] std::vector<std::uint32_t> bubbles_ending_at(std::uint32_t position) const;

    [[nodiscard]] std::uint32_t block_of(std::uint32_t position) const;
    [[nodiscard]] std::uint32_t block_begin(std::uint32_t block) const;
    [[nodiscard]] BlockNames names(std::uint32_t block) const;

private:
    [[nodiscard]] BubbleRecord record(std::uint32_t row) const;
    [[nodiscard]] ExtraRecord extra(std::uint32_t index) const;
    // The first row whose inside starts at the position or later.
    [[nodiscard]] std::uint32_t first_row_from(std::uint32_t position) const;

    const unsigned char* data_ = nullptr;
    std::size_t size_ = 0;
    std::uint32_t node_count_ = 0;
    std::uint32_t block_count_ = 0;
    std::uint32_t bubble_count_ = 0;
    std::uint32_t extra_count_ = 0;
    std::uint64_t blocks_offset_ = 0;
    std::uint64_t bubbles_offset_ = 0;
    std::uint64_t extras_offset_ = 0;
    std::vector<std::string> types_;
};

}  // namespace bubblegun::bubble_index

#endif  // BUBBLEGUN_CPP_BUBBLE_INDEX_BUBBLE_FILE_H
