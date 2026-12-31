#include "bchains/bchains.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "graph/packed_graph.h"
#include "util/Timer.h"
#include "util/logger.h"
#include "util/parallel.h"

namespace bubblegun::bchains {

using bubblegun::graph::PackedGraph;

namespace {

constexpr std::uint32_t npos = std::numeric_limits<std::uint32_t>::max();

// Silent without a logger, as in the library.
void log_progress(util::Logger* logger, const std::string& message) {
    if (logger != nullptr) {
        std::cout << '[' << util::get_time() << "] " << message << '\n';
        logger->info(message);
    }
}

// Which bubble faces each side of the nodes; at most one does.
class EndSides {
public:
    EndSides(const bubbles::BubbleList& bubbles, std::size_t node_count) : bubble_at_(node_count * 2, npos) {
        for (std::uint32_t index = 0; index < bubbles.size(); ++index) {
            const Bubble& bubble = bubbles[index];
            const std::uint32_t source = source_side(bubble);
            const std::uint32_t sink = sink_side(bubble);
            if (bubble_at_[source] != npos || bubble_at_[sink] != npos) {
                throw std::runtime_error("Two bubbles end at the same side of a node");
            }
            bubble_at_[source] = index;
            bubble_at_[sink] = index;
        }
    }

    static std::uint32_t source_side(const Bubble& bubble) { return bubble.source * 2 + (bubble.source_is_end ? 1 : 0); }
    static std::uint32_t sink_side(const Bubble& bubble) { return bubble.sink * 2 + (bubble.sink_is_end ? 1 : 0); }

    [[nodiscard]] std::uint32_t bubble_at(std::uint32_t side) const { return bubble_at_[side]; }

    // The side of a node that a chain starts from, or npos if bubbles face both
    // of its sides or none.
    [[nodiscard]] std::uint32_t only_side(std::uint32_t node) const {
        const bool at_start = bubble_at_[node * 2] != npos;
        const bool at_end = bubble_at_[node * 2 + 1] != npos;
        return at_start == at_end ? npos : node * 2 + (at_end ? 1 : 0);
    }

private:
    std::vector<std::uint32_t> bubble_at_;
};

// Bubbles that share an end node follow each other in a chain, which stops at a
// hairpin, as that has a single end.
void build_chains(Result& result, std::uint32_t node_count, util::Logger* logger) {
    const bubbles::BubbleList& bubbles = result.bubbles;
    const EndSides ends(bubbles, node_count);
    std::size_t start_count = 0;
    for (std::uint32_t node = 0; node < node_count; ++node) {
        start_count += ends.only_side(node) != npos ? 1 : 0;
    }
    log_progress(logger, "Identified " + std::to_string(start_count) + " chain start nodes.");

    result.by_id.reserve(bubbles.size());
    std::vector<bool> in_chain(bubbles.size(), false);
    const auto add_chain = [&](std::uint32_t start_side) {
        if (in_chain[ends.bubble_at(start_side)]) {
            return;
        }
        BubbleChain chain;
        chain.first_id = static_cast<std::uint32_t>(result.by_id.size()) + 1;
        std::uint32_t side = start_side;
        std::uint32_t index = ends.bubble_at(side);
        while (index != npos && !in_chain[index]) {
            in_chain[index] = true;
            result.by_id.push_back(index);
            const Bubble& bubble = bubbles[index];
            side = EndSides::source_side(bubble) == side ? EndSides::sink_side(bubble) : EndSides::source_side(bubble);
            side ^= 1U;  // over the end node
            index = ends.bubble_at(side);
        }
        chain.bubble_count = static_cast<std::uint32_t>(result.by_id.size()) + 1 - chain.first_id;
        const std::uint32_t first = start_side / 2;
        const std::uint32_t last = side / 2;
        for (const std::uint32_t end : {first, last}) {
            if (ends.only_side(end) != npos && (chain.end_count == 0 || first != last)) {
                chain.ends[chain.end_count++] = end;
            }
        }
        result.chains.push_back(chain);
    };

    for (std::uint32_t node = 0; node < node_count; ++node) {
        if (const std::uint32_t side = ends.only_side(node); side != npos) {
            add_chain(side);
        }
    }
    // What is left has no ends: hairpins on both sides, or a circle.
    for (const Bubble& bubble : bubbles) {
        if (bubble.type == BubbleType::Hairpin) {
            add_chain(EndSides::source_side(bubble));
        }
    }
    for (std::uint32_t node = 0; node < node_count && result.by_id.size() < bubbles.size(); ++node) {
        if (ends.bubble_at(node * 2) != npos) {
            add_chain(node * 2);
        }
    }
}

// find_bubbles already gives each bubble its parent; this turns that into the
// ids of the parents of the chains.
void assign_parents(Result& result) {
    std::vector<std::uint32_t> id(result.bubbles.size());
    for (std::uint32_t i = 0; i < result.by_id.size(); ++i) {
        id[result.by_id[i]] = i + 1;
    }
    for (BubbleChain& chain : result.chains) {
        for (std::uint32_t i = 0; i < chain.bubble_count && chain.parent_sb == 0; ++i) {
            const std::uint32_t parent = result.bubble_with_id(chain.first_id + i).parent;
            if (parent != bubbles::no_parent) {
                chain.parent_sb = id[parent];
                const auto next = std::upper_bound(
                    result.chains.begin(), result.chains.end(), chain.parent_sb,
                    [](std::uint32_t value, const BubbleChain& other) { return value < other.first_id; });
                chain.parent_chain = static_cast<std::uint32_t>(next - result.chains.begin());
            }
        }
    }
}

BChainStats compute_stats(const PackedGraph& graph, const Result& result) {
    BChainStats stats;
    if (result.chains.empty()) {
        return stats;
    }

    // The last chain each node was counted in; chain ids start at 1.
    std::vector<std::uint32_t> last_chain(graph.node_count(), 0);
    std::uint64_t chain_sequence_bp = 0;
    std::size_t chain_node_count = 0;

    for (std::uint32_t chain_id = 1; chain_id <= result.chains.size(); ++chain_id) {
        const BubbleChain& chain = result.chains[chain_id - 1];
        stats.longest_chain_bubbles = std::max<std::size_t>(stats.longest_chain_bubbles, chain.bubble_count);
        std::uint64_t this_chain_bp = 0;

        for (std::uint32_t i = 0; i < chain.bubble_count; ++i) {
            const Bubble& bubble = result.bubble_with_id(chain.first_id + i);
            switch (bubble.type) {
                case BubbleType::Simple:
                    ++stats.simple_bubbles;
                    break;
                case BubbleType::Super:
                    ++stats.superbubbles;
                    break;
                case BubbleType::Insertion:
                    ++stats.insertions;
                    break;
                case BubbleType::Complex:
                    ++stats.complex_bubbles;
                    stats.complex_with_cycle += bubble.has_cycle ? 1 : 0;
                    stats.complex_with_inversion += bubble.has_inversion ? 1 : 0;
                    break;
                case BubbleType::Hairpin:
                    ++stats.hairpins;
                    stats.hairpins_with_cycle += bubble.has_cycle ? 1 : 0;
                    break;
            }

            const auto mark_node = [&](std::uint32_t node_index) {
                if (last_chain[node_index] == chain_id) {
                    return;
                }
                this_chain_bp += graph.node_length(node_index);
                if (last_chain[node_index] == 0) {
                    ++chain_node_count;
                    chain_sequence_bp += graph.node_length(node_index);
                }
                last_chain[node_index] = chain_id;
            };

            mark_node(bubble.source);
            mark_node(bubble.sink);
            for (const std::uint32_t node_index : bubble.inside) {
                mark_node(node_index);
            }
        }
        stats.longest_chain_sequence_bp = std::max(stats.longest_chain_sequence_bp, this_chain_bp);
    }

    if (graph.total_sequence_length() != 0) {
        stats.sequence_coverage_pct =
            (static_cast<double>(chain_sequence_bp) * 100.0) / static_cast<double>(graph.total_sequence_length());
    }
    if (graph.node_count() != 0) {
        stats.node_coverage_pct =
            (static_cast<double>(chain_node_count) * 100.0) / static_cast<double>(graph.node_count());
    }

    return stats;
}

// Appends the name of a node as a JSON string, after `before`.
void append_name(const PackedGraph& graph, std::uint32_t node, std::string_view before, std::string& text) {
    text += '"';
    text += before;
    const std::size_t begin = text.size();
    graph.append_node_id(node, text);
    const auto special = [](char ch) { return ch == '\\' || ch == '"' || ch == '\n' || ch == '\r' || ch == '\t'; };
    if (std::any_of(text.begin() + static_cast<std::ptrdiff_t>(begin), text.end(), special)) {
        const std::string name = text.substr(begin);
        text.resize(begin);
        for (const char ch : name) {
            switch (ch) {
                case '\\':
                    text += "\\\\";
                    break;
                case '"':
                    text += "\\\"";
                    break;
                case '\n':
                    text += "\\n";
                    break;
                case '\r':
                    text += "\\r";
                    break;
                case '\t':
                    text += "\\t";
                    break;
                default:
                    text += ch;
                    break;
            }
        }
    }
    text += '"';
}

void append_number(std::uint32_t number, std::string& text) {
    std::array<char, 10> digits{};
    text.append(digits.data(), std::to_chars(digits.data(), digits.data() + digits.size(), number).ptr);
}

void append_bubble(const PackedGraph& graph, const Bubble& bubble, std::uint32_t id, std::string& text) {
    text += "{\"type\":\"";
    text += bubble_type_name(bubble.type);
    text += "\",\"id\":";
    append_number(id, text);
    if (bubble.type == BubbleType::Complex || bubble.type == BubbleType::Hairpin) {
        text += bubble.has_cycle ? ",\"cycle\":true" : ",\"cycle\":false";
        text += bubble.has_inversion ? ",\"inversion\":true" : ",\"inversion\":false";
        // As in a walk that enters at the first end and leaves at the second.
        text += ",\"walk_ends\":[";
        append_name(graph, bubble.source, bubble.source_is_end ? ">" : "<", text);
        text += ',';
        append_name(graph, bubble.sink, bubble.sink_is_end ? "<" : ">", text);
        text += ']';
    }
    text += ",\"ends\":[";
    append_name(graph, bubble.source, {}, text);
    text += ',';
    append_name(graph, bubble.sink, {}, text);
    text += "],\"inside\":[";
    for (std::size_t i = 0; i < bubble.inside.size(); ++i) {
        if (i != 0) {
            text += ',';
        }
        append_name(graph, bubble.inside[i], {}, text);
    }
    text += "]}";
}

// The JSON of the bubbles with ids from first_id up to last_id, and of the
// start and end of their chains.
void append_bubbles(const PackedGraph& graph, const Result& result, std::uint32_t first_id, std::uint32_t last_id,
                    std::string& text) {
    auto chain = std::upper_bound(result.chains.begin(), result.chains.end(), first_id,
                                  [](std::uint32_t id, const BubbleChain& other) { return id < other.first_id; }) - 1;
    for (std::uint32_t id = first_id; id <= last_id; ++id) {
        if (id == chain->first_id) {
            const auto chain_id = static_cast<std::uint32_t>(chain - result.chains.begin()) + 1;
            text += id == 1 ? "\n  \"" : ",\n  \"";
            append_number(chain_id, text);
            text += "\": {\"chain_id\":";
            append_number(chain_id, text);
            text += ",\"ends\":[";
            for (std::uint32_t i = 0; i < chain->end_count; ++i) {
                if (i != 0) {
                    text += ',';
                }
                append_name(graph, chain->ends[i], {}, text);
            }
            text += "],\"bubbles\":[";
        } else {
            text += ',';
        }
        append_bubble(graph, result.bubble_with_id(id), id, text);
        if (id + 1 == chain->first_id + chain->bubble_count) {
            text += ']';
            if (chain->parent_sb != 0) {
                text += ",\"parent_sb\":";
                append_number(chain->parent_sb, text);
                text += ",\"parent_chain\":";
                append_number(chain->parent_chain, text);
            }
            text += '}';
            ++chain;
        }
    }
}

}  // namespace

Result run(PackedGraph& graph, const Options& options, util::Logger* logger) {
    util::Timer total_timer;

    util::Timer detect_timer;
    log_progress(logger, "Finding bubbles...");
    bubbles::DetectOptions detect_options;
    detect_options.only_simple = options.only_simple;
    detect_options.only_super = options.only_super;
    detect_options.cyclic = options.cyclic;
    detect_options.threads = options.threads;
    detect_options.drop_links = options.drop_links;
    bubbles::BubbleList found = bubbles::find_bubbles(graph, detect_options);
    log_progress(logger,
                 std::string("Found ") + std::to_string(found.size()) +
                     " bubbles in " + util::format_elapsed(detect_timer.elapsed()) + '.');

    Result result = chain_bubbles(graph, std::move(found), logger);
    log_progress(logger,
                 std::string("Done finding chains in ") +
                     util::format_elapsed(total_timer.elapsed()) + '.');
    return result;
}

Result chain_bubbles(const PackedGraph& graph, bubbles::BubbleList found, util::Logger* logger) {
    Result result;
    result.bubbles = std::move(found);

    util::Timer chain_timer;
    log_progress(logger, "Connecting bubbles into chains...");
    build_chains(result, static_cast<std::uint32_t>(graph.node_count()), logger);
    log_progress(logger,
                 std::string("Connected bubbles into ") + std::to_string(result.chains.size()) +
                     " chains in " + util::format_elapsed(chain_timer.elapsed()) + '.');

    util::Timer relation_timer;
    log_progress(logger, "Assigning nested parent information...");
    assign_parents(result);
    log_progress(logger,
                 std::string("Assigned nested parent information in ") +
                     util::format_elapsed(relation_timer.elapsed()) + '.');

    util::Timer stats_timer;
    log_progress(logger, "Computing chain statistics...");
    result.stats = compute_stats(graph, result);
    log_progress(logger,
                 std::string("Computed chain statistics in ") +
                     util::format_elapsed(stats_timer.elapsed()) + '.');

    return result;
}

void write_json(const PackedGraph& graph, const Result& result, const std::string& output_path, unsigned threads) {
    std::ofstream out(output_path);
    if (!out) {
        throw std::runtime_error("Could not open JSON output file: " + output_path);
    }

    constexpr std::size_t part_size = 8192;  // bubbles
    const std::size_t count = result.by_id.size();
    out << '{';
    util::write_in_order(
        threads, (count + part_size - 1) / part_size,
        [&](std::size_t part, std::string& text) {
            append_bubbles(graph, result, static_cast<std::uint32_t>(part * part_size + 1),
                           static_cast<std::uint32_t>(std::min(count, (part + 1) * part_size)), text);
        },
        [&](const std::string& text) { out.write(text.data(), static_cast<std::streamsize>(text.size())); });
    out << (count == 0 ? "}\n" : "\n}\n");
    out.close();
    if (!out) {
        throw std::runtime_error("Could not write " + output_path);
    }
}

void write_chain_gfa(const PackedGraph& graph, const Result& result, const std::string& output_path) {
    if (!graph.has_sequences()) {
        throw std::runtime_error("Chain GFA output requires stored node sequences");
    }

    std::vector<std::uint8_t> included(graph.node_count(), 0);
    std::vector<std::uint32_t> node_order;
    for (const Bubble& bubble : result.bubbles) {
        const auto include = [&](std::uint32_t node_index) {
            if (included[node_index] == 0) {
                included[node_index] = 1;
                node_order.push_back(node_index);
            }
        };
        include(bubble.source);
        include(bubble.sink);
        for (const std::uint32_t node_index : bubble.inside) {
            include(node_index);
        }
    }

    std::sort(node_order.begin(), node_order.end());

    std::ofstream out(output_path);
    if (!out) {
        throw std::runtime_error("Could not open chain GFA output file: " + output_path);
    }

    for (const std::uint32_t node_index : node_order) {
        const std::string_view sequence = graph.node_sequence(node_index);
        const std::string_view optional_fields = graph.node_optional_fields(node_index);

        out << "S\t" << graph.node_id(node_index) << '\t' << sequence;
        if (optional_fields.find("LN") == std::string_view::npos) {
            out << "\tLN:i:" << graph.node_length(node_index);
        }
        if (!optional_fields.empty()) {
            out << '\t' << optional_fields;
        }
        out << '\n';

        for (const bool is_end : {false, true}) {
            const char from_sign = is_end ? '+' : '-';
            graph.for_each_edge_on_side(node_index, is_end, [&](PackedGraph::side_t target_side, std::uint32_t overlap) {
                const std::uint32_t target_node = graph.side_to_node(target_side);
                if (included[target_node] == 0) {
                    return;
                }
                const char to_sign = graph.side_is_end(target_side) ? '-' : '+';
                out << "L\t"
                    << graph.node_id(node_index)
                    << '\t'
                    << from_sign
                    << '\t'
                    << graph.node_id(target_node)
                    << '\t'
                    << to_sign
                    << '\t'
                    << overlap
                    << "M\n";
            });
        }
    }
}

}  // namespace bubblegun::bchains
