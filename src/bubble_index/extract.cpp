#include "bubble_index/extract.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <ostream>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include <gfaidx/gfaidx.hpp>

#include "bubble_index/build_index.h"
#include "fs/gfa_line_parsers.h"

namespace bubblegun::bubble_index {

namespace {

// The bubbles that the two sides of an end node face, among those extracted:
// [0] for the start side of the node and [1] for its end side.
using FacedBubbles = std::array<std::uint32_t, 2>;
using EndNodes = std::unordered_map<std::string_view, FacedBubbles>;

// Whether a link or path step between two sides belongs to an extracted
// bubble. Only ends can have links that lead out.
bool joins_inside(const EndNodes& ends, std::string_view from, bool from_side, std::string_view to, bool to_side) {
    const auto from_end = ends.find(from);
    const auto to_end = ends.find(to);
    if (from_end != ends.end() && to_end != ends.end()) {
        return from_end->second[from_side] != none && from_end->second[from_side] == to_end->second[to_side];
    }
    if (from_end != ends.end()) {
        return from_end->second[from_side] != none;
    }
    return to_end == ends.end() || to_end->second[to_side] != none;
}

struct Step {
    std::string_view node;
    bool reverse = false;
};

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> fields;
    for (std::size_t begin = 0;;) {
        const std::size_t end = text.find(separator, begin);
        fields.push_back(text.substr(begin, end - begin));
        if (end == std::string_view::npos) {
            return fields;
        }
        begin = end + 1;
    }
}

std::uint64_t to_number(std::string_view text) {
    std::uint64_t value = 0;
    const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || ptr != text.data() + text.size()) {
        throw std::runtime_error("Unexpected coordinate in a path from gfaidx: " + std::string(text));
    }
    return value;
}

// Splits a P or W line from gfaidx where the path leaves the bubbles through
// the outer side of an end, and gives each piece its own coordinates.
class PathSplitter {
public:
    PathSplitter(const EndNodes& ends, const std::unordered_map<std::string, std::uint32_t>& lengths)
        : ends_(ends), lengths_(lengths) {}

    // Calls write(line) for every piece.
    template <typename Write>
    void split_line(std::string_view line, bool coordinates, Write&& write) const {
        const auto fields = split(line, '\t');
        const bool walk = fields[0] == "W";
        const std::vector<Step> steps = walk ? walk_steps(fields.at(6)) : path_steps(fields.at(2));

        std::vector<std::size_t> cuts = {0};
        for (std::size_t i = 1; i < steps.size(); ++i) {
            // A step leaves a node by its end side if it goes forward.
            if (!joins_inside(ends_, steps[i - 1].node, !steps[i - 1].reverse, steps[i].node, steps[i].reverse)) {
                cuts.push_back(i);
            }
        }
        if (cuts.size() == 1) {
            write(line);
            return;
        }
        cuts.push_back(steps.size());

        // The name (or walk) without its interval, and where the line starts.
        std::string_view name = walk ? fields[3] : fields[1];
        const bool by_step = !coordinates || (walk && fields[4] == "*") || name.find("#subpath_") != name.npos;
        std::uint64_t at = 0;
        if (by_step) {
            const std::size_t suffix = name.rfind("#subpath_");
            at = to_number(split(name.substr(suffix + 9), '_').front());
            name = name.substr(0, suffix);
        } else if (walk) {
            at = to_number(fields[4]);
        } else {
            const std::size_t colon = name.rfind(':');
            at = to_number(split(name.substr(colon + 1), '-').front());
            name = name.substr(0, colon);
        }

        const auto overlaps = walk ? std::vector<std::string_view>{} : split(fields.at(3), ',');
        for (std::size_t piece = 0; piece + 1 < cuts.size(); ++piece) {
            const std::size_t begin = cuts[piece];
            const std::size_t end = cuts[piece + 1];
            std::uint64_t next = at;
            for (std::size_t i = begin; i < end; ++i) {
                next += by_step ? 1 : lengths_.at(std::string(steps[i].node));
            }
            if (end - begin > 1) {  // a single step here is only an end
                write(piece_line(fields, walk, by_step, name, at, next, steps, begin, end, overlaps));
            }
            at = next;
        }
    }

private:
    static std::vector<Step> walk_steps(std::string_view text) {
        std::vector<Step> steps;
        for (std::size_t begin = 0; begin < text.size();) {
            const std::size_t end = std::min(text.find_first_of("<>", begin + 1), text.size());
            steps.push_back({text.substr(begin + 1, end - begin - 1), text[begin] == '<'});
            begin = end;
        }
        return steps;
    }

    static std::vector<Step> path_steps(std::string_view text) {
        std::vector<Step> steps;
        for (const std::string_view step : split(text, ',')) {
            steps.push_back({step.substr(0, step.size() - 1), step.back() == '-'});
        }
        return steps;
    }

    static std::string piece_line(const std::vector<std::string_view>& fields, bool walk, bool by_step,
                                  std::string_view name, std::uint64_t from, std::uint64_t to,
                                  const std::vector<Step>& steps, std::size_t begin, std::size_t end,
                                  const std::vector<std::string_view>& overlaps) {
        std::string line(fields[0]);
        const auto add = [&](std::string_view field) {
            line.push_back('\t');
            line.append(field);
        };
        std::string interval = by_step ? "#subpath_" + std::to_string(from) + '_' + std::to_string(to - 1)
                                       : ':' + std::to_string(from) + '-' + std::to_string(to);
        std::size_t tags = 4;
        if (walk) {
            tags = 7;
            add(fields[1]);
            add(fields[2]);
            add(std::string(name) + (by_step ? interval : std::string{}));
            add(by_step ? "*" : std::to_string(from));
            add(by_step ? "*" : std::to_string(to));
            line.push_back('\t');
            for (std::size_t i = begin; i < end; ++i) {
                line.push_back(steps[i].reverse ? '<' : '>');
                line.append(steps[i].node);
            }
        } else {
            add(std::string(name) + interval);
            line.push_back('\t');
            for (std::size_t i = begin; i < end; ++i) {
                line.append(i == begin ? "" : ",");
                line.append(steps[i].node);
                line.push_back(steps[i].reverse ? '-' : '+');
            }
            line.push_back('\t');
            if (overlaps.size() + 1 < steps.size()) {
                line.push_back('*');
            } else {
                for (std::size_t i = begin; i + 1 < end; ++i) {
                    line.append(i == begin ? "" : ",");
                    line.append(overlaps[i]);
                }
            }
        }
        for (std::size_t i = tags; i < fields.size(); ++i) {
            add(fields[i]);
        }
        return line;
    }

    const EndNodes& ends_;
    const std::unordered_map<std::string, std::uint32_t>& lengths_;
};

}  // namespace

BubbleExtractor::BubbleExtractor(const std::string& indexed_gfa)
    : graph_(std::make_unique<gfaidx::IndexedGraph>(indexed_gfa)), bubbles_(bubble_file_path(indexed_gfa)) {
    if (graph_->node_count() != bubbles_.node_count()) {
        throw std::runtime_error("The bubble index does not belong to " + indexed_gfa);
    }
}

BubbleExtractor::~BubbleExtractor() = default;

const BlockNames& BubbleExtractor::block_names(std::uint32_t block) {
    const auto found = names_.find(block);
    if (found != names_.end()) {
        return found->second;
    }
    if (names_.size() >= 64) {
        names_.clear();
    }
    return names_.emplace(block, bubbles_.names(block)).first->second;
}

std::string BubbleExtractor::name(std::uint32_t position) {
    const std::uint32_t block = bubbles_.block_of(position);
    return std::string(block_names(block)[position - bubbles_.block_begin(block)]);
}

std::vector<std::uint32_t> BubbleExtractor::positions(const std::vector<std::string>& names) {
    std::vector<std::uint32_t> found(names.size(), none);
    std::unordered_multimap<std::string_view, std::size_t> wanted;
    // With blocks from the index subcommand, a gfaidx community is a block here.
    std::vector<std::uint32_t> blocks;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!graph_->node_exists(names[i])) {
            throw std::runtime_error("There is no node " + names[i] + " in the graph");
        }
        wanted.emplace(names[i], i);
        blocks.push_back(graph_->community_id(names[i]));
    }
    std::sort(blocks.begin(), blocks.end());
    blocks.erase(std::unique(blocks.begin(), blocks.end()), blocks.end());

    std::size_t missing = names.size();
    const auto search = [&](std::uint32_t block) {
        const BlockNames block_names = bubbles_.names(block);
        for (std::uint32_t i = 0; i < block_names.size() && missing != 0; ++i) {
            const auto [begin, end] = wanted.equal_range(block_names[i]);
            for (auto match = begin; match != end; ++match) {
                found[match->second] = bubbles_.block_begin(block) + i;
                --missing;
            }
        }
    };
    if (graph_->community_count() == bubbles_.block_count()) {
        std::for_each(blocks.begin(), blocks.end(), search);
    }
    // Other blocks, as in a graph that gfaidx divided itself: look everywhere.
    if (missing != 0) {
        missing = names.size();
        for (std::uint32_t block = 0; block < bubbles_.block_count() && missing != 0; ++block) {
            search(block);
        }
    }
    if (missing != 0) {
        throw std::runtime_error("The bubble index does not belong to " + graph_->graph_path());
    }
    return found;
}

std::vector<std::uint32_t> BubbleExtractor::outermost(std::vector<std::uint32_t> rows) const {
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    const std::unordered_set<std::uint32_t> chosen(rows.begin(), rows.end());
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [&](std::uint32_t row) {
                                  for (row = bubbles_.parent(row); row != none; row = bubbles_.parent(row)) {
                                      if (chosen.count(row) != 0) {
                                          return true;
                                      }
                                  }
                                  return false;
                              }),
               rows.end());
    return rows;
}

std::vector<std::uint32_t> BubbleExtractor::find_by_ends(const std::vector<std::string>& ends) {
    const auto distinct = [](std::vector<std::uint32_t> values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    };
    const std::vector<std::uint32_t> wanted = distinct(positions(ends));
    std::vector<std::uint32_t> rows;
    for (const std::uint32_t row : bubbles_.bubbles_ending_at(wanted.at(0))) {
        std::vector<std::uint32_t> found;
        for (const BubbleEnd& end : bubbles_.bubble(row).ends) {
            found.push_back(end.position);
        }
        if (distinct(std::move(found)) == wanted) {
            rows.push_back(row);
        }
    }
    return rows;
}

std::vector<std::uint32_t> BubbleExtractor::find_by_region(const Region& region, bool contained) {
    // A context of 0 bases selects the nodes of the interval and no others.
    gfaidx::RegionOptions query;
    query.mode = gfaidx::RegionMode::bfs;
    query.context = 0;
    query.include_paths = false;
    std::vector<std::string> names;
    graph_->stream_region(
        region.reference, region.sequence, region.begin, region.end,
        [&](std::string_view line) {
            fs::SegmentFields segment;
            if (line.substr(0, 2) == "S\t" && fs::parse_segment_line(line, segment)) {
                names.emplace_back(segment.id);
            }
            return true;
        },
        query);
    std::vector<std::uint32_t> on_reference = positions(names);
    std::sort(on_reference.begin(), on_reference.end());

    std::vector<std::uint32_t> rows;
    for (const std::uint32_t position : on_reference) {
        // The reference can also go from one end straight to the other.
        for (const std::uint32_t row : bubbles_.bubbles_ending_at(position)) {
            const auto ends = bubbles_.bubble(row).ends;
            if (std::all_of(ends.begin(), ends.end(), [&](const BubbleEnd& end) {
                    return std::binary_search(on_reference.begin(), on_reference.end(), end.position);
                })) {
                rows.push_back(row);
            }
        }
        if (!contained) {
            const std::uint32_t row = bubbles_.innermost(position);
            if (row != none && (rows.empty() || rows.back() != row)) {
                rows.push_back(row);
            }
        }
    }
    if (!contained) {
        for (std::uint32_t& row : rows) {
            while (bubbles_.parent(row) != none) {
                row = bubbles_.parent(row);
            }
        }
    }
    return outermost(std::move(rows));
}

std::vector<std::uint32_t> BubbleExtractor::with_nested(const std::vector<std::uint32_t>& rows) const {
    std::vector<std::uint32_t> all;
    for (const std::uint32_t row : outermost(rows)) {
        for (std::uint32_t nested = row; nested < bubbles_.nested_end(row); ++nested) {
            all.push_back(nested);
        }
    }
    return all;
}

ExtractSummary BubbleExtractor::write_gfa(const std::vector<std::uint32_t>& rows,
                                          const ExtractOptions& options,
                                          std::ostream& out) {
    // Bubbles nested in another one asked for are part of it already.
    std::vector<Stretch> stretches;
    std::unordered_map<std::string, FacedBubbles> ends;
    for (const std::uint32_t row : outermost(rows)) {
        const IndexedBubble bubble = bubbles_.bubble(row);
        stretches.insert(stretches.end(), bubble.inside.begin(), bubble.inside.end());
        for (const BubbleEnd& end : bubble.ends) {
            stretches.push_back({end.position, end.position + 1});
            FacedBubbles& faced = ends.try_emplace(name(end.position), FacedBubbles{none, none}).first->second;
            faced[end.is_end_side ? 1 : 0] = row;
        }
    }
    ExtractSummary summary;
    if (stretches.empty()) {
        return summary;
    }
    EndNodes end_nodes;
    for (const auto& [node, faced] : ends) {
        end_nodes.emplace(node, faced);
    }

    std::sort(stretches.begin(), stretches.end(),
              [](const Stretch& a, const Stretch& b) { return a.begin < b.begin; });
    std::vector<std::string> nodes;
    std::uint32_t next = 0;
    for (const Stretch& stretch : stretches) {
        std::uint32_t position = std::max(next, stretch.begin);
        while (position < stretch.end) {
            const std::uint32_t block = bubbles_.block_of(position);
            const std::uint32_t begin = bubbles_.block_begin(block);
            const BlockNames& names = block_names(block);
            for (; position < stretch.end && position - begin < names.size(); ++position) {
                nodes.emplace_back(names[position - begin]);
            }
        }
        next = std::max(next, stretch.end);
    }

    gfaidx::ExtractionOptions query;
    query.max_nodes = static_cast<std::uint32_t>(nodes.size());  // the given nodes and no neighbors
    query.include_paths = options.paths;
    query.include_coordinates = options.paths && options.coordinates;
    query.threads = options.threads;
    gfaidx::QueryCallbacks callbacks;
    // The same warning can come for every path piece.
    std::string first_warning;
    std::size_t warnings = 0;
    callbacks.warning = [&](std::string_view message) {
        if (warnings++ == 0) {
            first_warning = message;
        }
    };

    std::unordered_map<std::string, std::uint32_t> lengths;
    const PathSplitter splitter(end_nodes, lengths);
    bool has_outer_links = false;
    const auto write_path = [&](std::string_view line) {
        out << line << '\n';
        ++summary.path_pieces;
    };
    graph_->stream_subgraph(
        nodes,
        [&](std::string_view line) {
            if (line.empty()) {
                return true;
            }
            if (line.front() == 'S') {
                fs::SegmentFields segment;
                if (!fs::parse_segment_line(line, segment)) {
                    throw std::runtime_error("Malformed segment line in " + graph_->graph_path());
                }
                lengths.emplace(segment.id, fs::segment_length(segment.sequence, segment.optional_fields));
                ++summary.nodes;
            } else if (line.front() == 'L') {
                fs::LinkFields link;
                if (!fs::parse_link_line(line, link)) {
                    throw std::runtime_error("Malformed link line in " + graph_->graph_path());
                }
                if (!joins_inside(end_nodes, link.from_id, link.from_orient == '+', link.to_id, link.to_orient == '-')) {
                    has_outer_links = true;
                    return static_cast<bool>(out);
                }
                ++summary.links;
            } else if (line.front() == 'P' || line.front() == 'W') {
                // Paths follow links, so without outer links there is nothing to split.
                if (has_outer_links) {
                    splitter.split_line(line, options.coordinates, write_path);
                } else {
                    write_path(line);
                }
                return static_cast<bool>(out);
            }
            out << line << '\n';
            return static_cast<bool>(out);
        },
        query, callbacks);

    // gfaidx leaves out pieces of one step. For a node inside a bubble, such a
    // piece is a whole path.
    if (options.paths && graph_->capabilities().paths) {
        for (const gfaidx::PathDescriptor& path : graph_->paths()) {
            if (path.step_count != 1) {
                continue;
            }
            const std::string node = graph_->path_steps(path.key, 0, 1).at(0).node_id;
            if (lengths.count(node) == 0 || end_nodes.count(node) != 0) {
                continue;
            }
            graph_->stream_path_subgraph(
                path.key,
                [&](std::string_view line) {
                    if (line.front() == 'P' || line.front() == 'W') {
                        write_path(line);
                    }
                    return true;
                },
                0, 1, query, callbacks);
        }
    }
    if (warnings != 0) {
        std::cerr << "gfaidx gave " << warnings << " warnings, the first: " << first_warning << '\n';
    }
    if (!out) {
        throw std::runtime_error("Could not write the extracted graph");
    }
    return summary;
}

void BubbleExtractor::write_table(const std::vector<std::uint32_t>& rows, std::ostream& out) {
    out << "#id\ttype\tend1\tend2\tnodes_inside\tbp_inside\tdepth\tparent\tfirst_block\tlast_block\tcycle\tinversion\n";
    for (const std::uint32_t row : rows) {
        const IndexedBubble bubble = bubbles_.bubble(row);
        std::uint32_t depth = 0;
        for (std::uint32_t parent = bubble.parent; parent != none; parent = bubbles_.parent(parent)) {
            ++depth;
        }
        std::uint32_t low = bubble.ends.at(0).position;
        std::uint32_t high = low;
        for (const BubbleEnd& end : bubble.ends) {
            low = std::min(low, end.position);
            high = std::max(high, end.position);
        }
        for (const Stretch& stretch : bubble.inside) {
            low = std::min(low, stretch.begin);
            high = std::max(high, stretch.end - 1);
        }
        out << row + 1 << '\t' << bubbles_.type_name(bubble.type) << '\t';
        // A walk enters by the first end and leaves by the second.
        const BubbleEnd& entry = bubble.ends.front();
        const BubbleEnd& exit = bubble.ends.back();  // the same for a hairpin
        out << (entry.is_end_side ? '>' : '<') << name(entry.position) << '\t'
            << (exit.is_end_side ? '<' : '>') << name(exit.position);
        out << '\t' << bubble.count << '\t' << bubble.bp << '\t' << depth << '\t'
            << (bubble.parent == none ? 0 : bubble.parent + 1) << '\t' << bubbles_.block_of(low) << '\t'
            << bubbles_.block_of(high) << '\t' << bubble.has_cycle << '\t' << bubble.has_inversion << '\n';
    }
}

}  // namespace bubblegun::bubble_index
