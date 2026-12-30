#include "bubble_cut.h"

#include <algorithm>

namespace bubblegun::web {

namespace {

constexpr std::uint8_t start_side = 1;
constexpr std::uint8_t end_side = 2;
constexpr std::uint8_t is_inside = 4;

// The side of an oriented node that a path leaves it by, or enters it by.
std::uint8_t exit_side(bool is_reverse) {
    return is_reverse ? start_side : end_side;
}
std::uint8_t entry_side(bool is_reverse) {
    return is_reverse ? end_side : start_side;
}

}  // namespace

BubbleCut::BubbleCut(const GfaIndex& index, const std::vector<const bubbles::Bubble*>& chosen)
    : index_(index), finder_(index.names()), parts_(index.names().size(), 0) {
    for (const bubbles::Bubble* bubble : chosen) {
        parts_[bubble->source] |= bubble->source_is_end ? end_side : start_side;
        parts_[bubble->sink] |= bubble->sink_is_end ? end_side : start_side;
        for (const std::uint32_t node : bubble->inside) {
            parts_[node] |= start_side | end_side | is_inside;
        }
    }
    std::vector<std::uint32_t> nodes;
    for (std::uint32_t node = 0; node < parts_.size(); ++node) {
        if (parts_[node] != 0) {
            nodes.push_back(node);
        }
    }

    const auto& blocks = index.blocks();
    std::size_t path_begin = 0;
    for (std::uint32_t i = 0; i < blocks.size(); ++i) {
        const Block& block = blocks[i];
        if (i == 0 || block.path == none || block.path != blocks[i - 1].path) {
            path_begin = i;
        }
        const auto first = std::lower_bound(nodes.begin(), nodes.end(), block.min_node);
        if (first == nodes.end() || *first > block.max_node) {
            continue;
        }
        if (block.path != none && !index.has_positions()) {
            // Positions have to be counted from the start of the path.
            const std::size_t read = blocks_.empty() ? 0 : blocks_.back() + 1;
            for (std::size_t before = std::max(path_begin, read); before < i; ++before) {
                blocks_.push_back(static_cast<std::uint32_t>(before));
            }
        }
        blocks_.push_back(i);
    }
}

void BubbleCut::read_block(std::size_t i, std::string_view text) {
    const std::uint32_t block_index = blocks_[i];
    const Block& block = index_.blocks()[block_index];

    if (block.path == none) {
        while (!text.empty()) {
            const std::size_t stop = text.find('\n');
            read_line(text.substr(0, stop));
            text = stop == std::string_view::npos ? std::string_view{} : text.substr(stop + 1);
        }
        return;
    }

    if (block.path != path_ || block_index != last_block_ + 1) {
        end_piece();
        last_step_ = none;
        position_ = index_.has_positions() ? block.position : index_.paths()[block.path].start;
        path_ = block.path;
    }
    last_block_ = block_index;

    // The last step ends with the text, so it is given a character to end at.
    std::string steps(text);
    steps.push_back('\n');
    read_steps(steps.data(), steps.data() + steps.size(), index_.paths()[path_].is_walk,
               [&](std::string_view name, bool is_reverse, const char*, const char*) {
                   read_step(finder_.find(name), is_reverse, name);
               });
}

void BubbleCut::read_line(std::string_view line) {
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    if (line.empty() || (line.front() != 'S' && line.front() != 'L')) {
        return;
    }
    std::string_view rest = line;
    next_field(rest);
    const std::uint32_t node = index_.names().find(next_field(rest));
    if (line.front() == 'S') {
        if (parts_[node] != 0) {
            segments.append(line).push_back('\n');
            ++segment_count;
        }
        return;
    }
    if (parts_[node] == 0) {
        return;
    }
    const bool from_reverse = next_field(rest) == "-";
    const std::uint32_t to = index_.names().find(next_field(rest));
    const bool to_reverse = next_field(rest) == "-";
    if ((parts_[node] & exit_side(from_reverse)) != 0 && (parts_[to] & entry_side(to_reverse)) != 0) {
        links.append(line).push_back('\n');
        ++link_count;
    }
}

void BubbleCut::read_step(std::uint32_t node, bool is_reverse, std::string_view name) {
    const std::uint32_t step = (node << 1U) | static_cast<std::uint32_t>(is_reverse);
    const bool linked = last_step_ != none && (parts_[last_step_ >> 1U] & exit_side((last_step_ & 1U) != 0)) != 0 &&
                        (parts_[node] & entry_side(is_reverse)) != 0;
    if (last_step_ != none && index_.has_overlaps()) {
        position_ -= std::min<std::uint64_t>(position_, overlap(last_step_, step));
    }
    last_step_ = step;

    if (!linked) {
        end_piece();
    }
    const std::uint32_t length = index_.graph().node_length(node);
    if (parts_[node] != 0) {
        if (piece_steps_ == 0) {
            piece_start_ = position_;
        }
        if (index_.paths()[path_].is_walk) {
            piece_.push_back(is_reverse ? '<' : '>');
            piece_.append(name);
        } else {
            if (piece_steps_ != 0) {
                piece_.push_back(',');
            }
            piece_.append(name).push_back(is_reverse ? '-' : '+');
        }
        ++piece_steps_;
        piece_end_ = position_ + length;
        piece_has_inside_ = piece_has_inside_ || (parts_[node] & is_inside) != 0;
    }
    position_ += length;
}

std::uint32_t BubbleCut::overlap(std::uint32_t from, std::uint32_t to) const {
    const graph::PackedGraph& graph = index_.graph();
    const std::uint32_t entered = graph.make_side(to >> 1U, (to & 1U) != 0);
    std::uint32_t found = 0;
    graph.for_each_edge_on_side(from >> 1U, (from & 1U) == 0, [&](std::uint32_t side, std::uint32_t length) {
        if (side == entered) {
            found = length;
        }
    });
    return found;
}

void BubbleCut::end_piece() {
    // A path that only touches an end node from outside does not run through.
    if (piece_steps_ > 1 || piece_has_inside_) {
        const Path& path = index_.paths()[path_];
        const std::string start = std::to_string(piece_start_);
        const std::string end = std::to_string(piece_end_);
        if (path.is_walk) {
            paths += "W\t" + path.name + '\t' + start + '\t' + end + '\t' + piece_ + '\n';
        } else {
            paths += "P\t" + path.name + ':' + start + '-' + end + '\t' + piece_ + "\t*\n";
        }
        ++path_count;
    }
    piece_.clear();
    piece_steps_ = 0;
    piece_has_inside_ = false;
}

void BubbleCut::finish() {
    end_piece();
}

}  // namespace bubblegun::web
