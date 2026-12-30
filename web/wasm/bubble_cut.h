#ifndef BUBBLEGUN_WEB_BUBBLE_CUT_H
#define BUBBLEGUN_WEB_BUBBLE_CUT_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "gfa_index.h"

namespace bubblegun::web {

// Cuts bubbles out of a GFA: the lines of their nodes and links, and every
// piece of a path or walk that runs through them. Of the two end nodes, only
// the side facing the bubble counts, so links and steps that leave the bubble
// are not followed. A path that passes a bubble again gives another piece.
class BubbleCut {
public:
    BubbleCut(const GfaIndex& index, const std::vector<const bubbles::Bubble*>& chosen);

    // The blocks that have to be read, in file order.
    [[nodiscard]] const std::vector<std::uint32_t>& blocks() const {
        return blocks_;
    }
    // The text of blocks()[i], for i = 0, 1, 2, ...
    void read_block(std::size_t i, std::string_view text);
    void finish();

    // Output so far, to be moved away by the caller. In a GFA the segments go
    // first, then the links, then the paths.
    std::string segments;
    std::string links;
    std::string paths;

    std::size_t segment_count = 0;
    std::size_t link_count = 0;
    std::size_t path_count = 0;

private:
    void read_line(std::string_view line);
    void read_step(std::uint32_t node, bool is_reverse, std::string_view name);
    [[nodiscard]] std::uint32_t overlap(std::uint32_t from, std::uint32_t to) const;
    void end_piece();

    const GfaIndex& index_;
    StepFinder finder_;
    // Per node: whether links on its start side (1) and end side (2) are part
    // of a bubble, and whether it is inside one (4).
    std::vector<std::uint8_t> parts_;
    std::vector<std::uint32_t> blocks_;

    // The path being read and the piece that is open, if any.
    std::uint32_t path_ = none;
    std::uint32_t last_block_ = none;
    std::uint64_t position_ = 0;
    // Oriented node (node * 2, plus 1 for reverse) of the last step.
    std::uint32_t last_step_ = none;
    std::string piece_;
    std::size_t piece_steps_ = 0;
    std::uint64_t piece_start_ = 0;
    std::uint64_t piece_end_ = 0;
    bool piece_has_inside_ = false;
};

}  // namespace bubblegun::web

#endif  // BUBBLEGUN_WEB_BUBBLE_CUT_H
