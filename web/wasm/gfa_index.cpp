#include "gfa_index.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstring>
#include <stdexcept>

namespace bubblegun::web {

namespace {

constexpr std::uint32_t block_size = 16 * 1024;
constexpr std::size_t max_header_bytes = 1 << 20;

bool parse_number(std::string_view text, std::uint64_t& value) {
    const auto [stop, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && error == std::errc{} && stop == text.data() + text.size();
}

// Bases of the first node that an overlap such as "30M" or "10M2D5M" covers.
std::uint32_t overlap_length(std::string_view cigar) {
    std::uint32_t total = 0;
    std::uint32_t number = 0;
    for (const char c : cigar) {
        if (c >= '0' && c <= '9') {
            number = number * 10 + static_cast<std::uint32_t>(c - '0');
        } else {
            if (c == 'M' || c == 'D' || c == 'N' || c == '=' || c == 'X') {
                total += number;
            }
            number = 0;
        }
    }
    return total + number;
}

std::string quoted(std::string_view text) {
    constexpr std::size_t longest = 60;
    std::string result = "\"" + std::string(text.substr(0, longest));
    return result + (text.size() > longest ? "...\"" : "\"");
}

// Reads "name:start-end" and "name[start-end]" as a name and its start.
void split_coordinates(Path& path) {
    std::string_view text = path.name;
    const bool brackets = !text.empty() && text.back() == ']';
    if (brackets) {
        text.remove_suffix(1);
    }
    const std::size_t open = text.rfind(brackets ? '[' : ':');
    const std::size_t dash = text.rfind('-');
    if (open == 0 || open == std::string_view::npos || dash == std::string_view::npos || dash < open) {
        return;
    }
    std::uint64_t start = 0;
    std::uint64_t end = 0;
    if (parse_number(text.substr(open + 1, dash - open - 1), start) && parse_number(text.substr(dash + 1), end) &&
        end > start) {
        path.start = start;
        path.name.resize(open);
    }
}

bool contains_ignoring_case(std::string_view text, std::string_view lowercase) {
    return std::search(text.begin(), text.end(), lowercase.begin(), lowercase.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == b;
           }) != text.end();
}

}  // namespace

std::size_t NodeNames::slot_of(std::string_view name) const {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char c : name) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
    }
    hash ^= hash >> 32U;
    return static_cast<std::size_t>(hash) & (table_.size() - 1);
}

std::uint32_t NodeNames::find(std::string_view name) const {
    if (table_.empty()) {
        return none;
    }
    for (std::size_t slot = slot_of(name); table_[slot] != none; slot = (slot + 1) & (table_.size() - 1)) {
        if ((*this)[table_[slot]] == name) {
            return table_[slot];
        }
    }
    return none;
}

std::uint32_t NodeNames::find_or_add(std::string_view name) {
    const std::uint32_t found = find(name);
    if (found != none) {
        return found;
    }
    const std::uint32_t node = size();
    text_.insert(text_.end(), name.begin(), name.end());
    offsets_.push_back(static_cast<std::uint32_t>(text_.size()));
    if (static_cast<std::size_t>(size()) * 3 > table_.size() * 2) {
        grow();
    } else {
        std::size_t slot = slot_of(name);
        while (table_[slot] != none) {
            slot = (slot + 1) & (table_.size() - 1);
        }
        table_[slot] = node;
    }
    return node;
}

void NodeNames::grow() {
    const std::size_t slots = std::max<std::size_t>(1024, table_.size() * 2);
    table_ = {};
    table_.assign(slots, none);
    for (std::uint32_t node = 0; node < size(); ++node) {
        std::size_t slot = slot_of((*this)[node]);
        while (table_[slot] != none) {
            slot = (slot + 1) & (slots - 1);
        }
        table_[slot] = node;
    }
}

std::uint32_t StepFinder::find(std::string_view name) {
    std::uint64_t number = 0;
    if (!parse_number(name, number)) {
        return names_.find(name);
    }
    const std::uint64_t guess = last_node_ + (number - last_number_);
    if (guess < names_.size() && names_[static_cast<std::uint32_t>(guess)] == name) {
        last_node_ = static_cast<std::uint32_t>(guess);
        last_number_ = number;
        return last_node_;
    }
    const std::uint32_t node = names_.find(name);
    if (node != none) {
        last_node_ = node;
        last_number_ = number;
    }
    return node;
}

void GfaIndex::read(std::string_view text) {
    const char* at = text.data();
    const char* const end = at + text.size();
    const auto offset_of = [&](const char* place) {
        return offset_ + static_cast<std::uint64_t>(place - text.data());
    };

    while (at != end) {
        switch (state_) {
            case State::LineStart:
                if (*at == '\n' || *at == '\r') {
                    ++at;
                    break;
                }
                if (!any_line_ && std::strchr("HSLCPWJEFGOU#", *at) == nullptr) {
                    throw std::runtime_error("This does not look like a GFA file.");
                }
                any_line_ = true;
                line_offset_ = offset_of(at);
                pending_.clear();
                if (*at == 'P' || *at == 'W') {
                    close_block();
                    tabs_left_ = *at == 'W' ? 6 : 2;
                    state_ = State::PathStart;
                } else {
                    state_ = State::Line;
                }
                break;

            case State::Line: {
                const char* stop = static_cast<const char*>(std::memchr(at, '\n', static_cast<std::size_t>(end - at)));
                if (stop == nullptr) {
                    pending_.append(at, end);
                    at = end;
                    break;
                }
                std::string_view line(at, static_cast<std::size_t>(stop - at));
                if (!pending_.empty()) {
                    pending_.append(line);
                    line = pending_;
                }
                read_line(line);
                pending_.clear();
                at = stop + 1;
                state_ = State::LineStart;
                break;
            }

            case State::PathStart: {
                const char* stop = at;
                while (stop != end && tabs_left_ != 0 && *stop != '\n') {
                    tabs_left_ -= static_cast<std::uint32_t>(*stop == '\t');
                    ++stop;
                }
                pending_.append(at, stop);
                at = stop;
                if (tabs_left_ == 0) {
                    start_path(pending_);
                    pending_.clear();
                    state_ = State::Steps;
                } else if (at != end) {
                    throw std::runtime_error("This path line is incomplete: " + quoted(pending_));
                }
                break;
            }

            case State::Steps: {
                const bool is_walk = paths_.back().is_walk;
                if (!pending_.empty()) {
                    // The rest of a step that began in the last piece.
                    const std::uint64_t begin = offset_of(at) - pending_.size();
                    const char* stop = at;
                    while (stop != end && std::strchr(is_walk ? "<>\t\r\n" : ",;\t\r\n", *stop) == nullptr) {
                        ++stop;
                    }
                    pending_.append(at, stop);
                    at = stop;
                    if (at == end) {
                        break;
                    }
                    const std::uint64_t length = pending_.size();
                    pending_.push_back(*at);
                    read_steps(pending_.data(), pending_.data() + pending_.size(), is_walk,
                               [&](std::string_view name, bool, const char*, const char*) {
                                   read_step(name, begin, begin + length);
                               });
                    pending_.clear();
                    at += static_cast<int>(*at == ',' || *at == ';');
                }
                at = read_steps(at, end, is_walk, [&](std::string_view name, bool, const char* from, const char* to) {
                    read_step(name, offset_of(from), offset_of(to));
                });
                if (at != end && (*at == '\t' || *at == '\r' || *at == '\n')) {
                    close_block();
                    state_ = State::PathRest;
                } else {
                    pending_.assign(at, end);
                    at = end;
                }
                break;
            }

            case State::PathRest: {
                const char* stop = static_cast<const char*>(std::memchr(at, '\n', static_cast<std::size_t>(end - at)));
                at = stop == nullptr ? end : stop + 1;
                state_ = stop == nullptr ? State::PathRest : State::LineStart;
                break;
            }
        }
    }
    offset_ += text.size();
}

void GfaIndex::read_line(std::string_view line) {
    if (line.back() == '\r') {
        line.remove_suffix(1);
    }
    switch (line.front()) {
        case 'S':
            read_segment(line);
            break;
        case 'L':
            read_link(line);
            break;
        case 'H':
            read_header(line);
            break;
        case 'E':
            throw std::runtime_error("This is a GFA 2 file. BubbleGun2 reads GFA 1.");
        default:
            break;
    }
}

void GfaIndex::read_header(std::string_view line) {
    if (header_lines_.size() + line.size() < max_header_bytes) {
        header_lines_.append(line).push_back('\n');
    }
    while (!line.empty()) {
        const std::string_view field = next_field(line);
        if (field.substr(0, 6) == "VN:Z:2") {
            throw std::runtime_error("This is a GFA 2 file. BubbleGun2 reads GFA 1.");
        }
        if (field.substr(0, 5) == "RS:Z:" && header_reference_.empty()) {
            header_reference_ = field.substr(5, field.find(' ') - 5);
        }
    }
}

void GfaIndex::read_segment(std::string_view line) {
    std::string_view rest = line;
    next_field(rest);
    const std::string_view name = next_field(rest);
    const bool has_sequence = !rest.empty();
    const std::string_view sequence = next_field(rest);
    if (name.empty() || !has_sequence) {
        throw std::runtime_error("This segment line is incomplete: " + quoted(line));
    }

    std::uint64_t length = sequence.size();
    if (sequence == "*") {
        length = 0;
        while (!rest.empty()) {
            const std::string_view tag = next_field(rest);
            if (tag.substr(0, 5) == "LN:i:") {
                parse_number(tag.substr(5), length);
            }
        }
    }

    const std::uint32_t node = names_.find_or_add(name);
    lengths_.resize(names_.size(), none);
    if (lengths_[node] != none) {
        throw std::runtime_error("Two segments have the same name: " + quoted(name));
    }
    lengths_[node] = static_cast<std::uint32_t>(length);
    ++segments_;
    add_to_block(node, line_offset_, line_offset_ + line.size());
}

void GfaIndex::read_link(std::string_view line) {
    std::string_view rest = line;
    std::array<std::string_view, 6> fields;
    for (std::string_view& field : fields) {
        field = next_field(rest);
    }
    const auto is_strand = [](std::string_view text) { return text == "+" || text == "-"; };
    if (fields[1].empty() || !is_strand(fields[2]) || fields[3].empty() || !is_strand(fields[4])) {
        throw std::runtime_error("This link line is incomplete: " + quoted(line));
    }

    Link link;
    const std::uint32_t from = names_.find_or_add(fields[1]);
    link.from = (from << 1U) | static_cast<std::uint32_t>(fields[2] == "-");
    link.to = (names_.find_or_add(fields[3]) << 1U) | static_cast<std::uint32_t>(fields[4] == "-");
    links_.push_back(link);

    const std::uint32_t overlap = overlap_length(fields[5]);
    has_overlaps_ = has_overlaps_ || overlap != 0;
    if (has_overlaps_) {
        overlaps_.resize(links_.size(), 0);
        overlaps_.back() = overlap;
    }
    add_to_block(from, line_offset_, line_offset_ + line.size());
}

void GfaIndex::start_path(std::string_view fields) {
    fields.remove_suffix(1);
    Path path;
    path.is_walk = fields.front() == 'W';
    next_field(fields);
    if (path.is_walk) {
        const std::size_t name_end = fields.find('\t', fields.find('\t', fields.find('\t') + 1) + 1);
        path.name = fields.substr(0, name_end);
        fields.remove_prefix(name_end + 1);
        parse_number(next_field(fields), path.start);
    } else {
        path.name = fields;
        split_coordinates(path);
    }
    use_as_reference(path);
    paths_.push_back(std::move(path));
    position_ = paths_.back().start;
}

void GfaIndex::use_as_reference(const Path& path) {
    const std::string_view sample = std::string_view(path.name).substr(0, path.name.find(path.is_walk ? '\t' : '#'));
    int rank = 0;
    if (sample == header_reference_) {
        rank = 3;
    } else if (contains_ignoring_case(sample, "chm13")) {
        rank = 2;
    } else if (contains_ignoring_case(sample, "grch38")) {
        rank = 1;
    }
    if (rank > reference_rank_) {
        reference_rank_ = rank;
        reference_sample_ = sample;
        reference_path_.clear();
        reference_position_.clear();
    }
    on_reference_ = sample == reference_sample_;
}

void GfaIndex::read_step(std::string_view name, std::uint64_t begin, std::uint64_t end) {
    std::uint32_t node = finder_.find(name);
    if (node == none) {
        node = names_.find_or_add(name);
        lengths_.resize(names_.size(), none);
    }
    if (block_.size == 0) {
        block_.path = static_cast<std::uint32_t>(paths_.size() - 1);
        block_.position = position_;
    }
    add_to_block(node, begin, end);

    if (on_reference_) {
        if (node >= reference_path_.size()) {
            reference_path_.resize(names_.size(), none);
            reference_position_.resize(names_.size(), 0);
        }
        if (reference_path_[node] == none) {
            reference_path_[node] = static_cast<std::uint32_t>(paths_.size() - 1);
            reference_position_[node] = static_cast<std::uint32_t>(position_);
        }
    }
    if (lengths_[node] == none) {
        path_before_segment_ = true;
    } else {
        position_ += lengths_[node];
    }
}

void GfaIndex::add_to_block(std::uint32_t node, std::uint64_t begin, std::uint64_t end) {
    if (block_.size == 0) {
        block_.offset = begin;
    }
    block_.size = static_cast<std::uint32_t>(end - block_.offset);
    block_.min_node = std::min(block_.min_node, node);
    block_.max_node = std::max(block_.max_node, node);
    if (block_.size >= block_size) {
        close_block();
    }
}

void GfaIndex::close_block() {
    if (block_.size != 0) {
        blocks_.push_back(block_);
        block_ = {};
    }
}

void GfaIndex::finish() {
    if (state_ != State::LineStart) {
        read("\n");
    }
    close_block();
    if (segments_ == 0) {
        throw std::runtime_error("This file has no segments (S lines), so there is no graph to search.");
    }
    lengths_.resize(names_.size(), none);
    if (segments_ != names_.size()) {
        const auto missing = std::find(lengths_.begin(), lengths_.end(), none) - lengths_.begin();
        throw std::runtime_error("A link or path uses node " + quoted(names_[static_cast<std::uint32_t>(missing)]) +
                                 ", but the file has no S line for it.");
    }
    if (!has_positions()) {
        reference_path_ = {};
        reference_position_ = {};
    } else if (!reference_path_.empty()) {
        reference_path_.resize(names_.size(), none);
        reference_position_.resize(names_.size(), 0);
    }

    std::vector<graph::PackedGraph::Edge> edges;
    edges.reserve(links_.size());
    for (std::size_t i = 0; i < links_.size(); ++i) {
        const Link& link = links_[i];
        edges.push_back({link.from >> 1U, (link.from & 1U) != 0, link.to >> 1U, (link.to & 1U) != 0,
                         has_overlaps_ ? overlaps_[i] : 0});
    }
    links_ = {};
    overlaps_ = {};
    // The names stay here, so those in the graph are left empty.
    graph_ = graph::PackedGraph::from_edges(std::vector<std::string>(names_.size()), std::move(lengths_), edges);
}

}  // namespace bubblegun::web
