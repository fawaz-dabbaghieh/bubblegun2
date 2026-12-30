#include "bchains/bchains.h"

#include <algorithm>
#include <array>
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

namespace bubblegun::bchains {

using bubblegun::graph::PackedGraph;

namespace {

constexpr std::uint32_t npos = std::numeric_limits<std::uint32_t>::max();

// The bubbles a node is an end of, at most one on each side.
struct EndpointSlots {
    std::uint32_t first = npos;
    std::uint32_t second = npos;

    [[nodiscard]] bool only_one() const { return first != npos && second == npos; }
    [[nodiscard]] std::uint32_t other(std::uint32_t bubble) const { return first == bubble ? second : first; }
};

// Silent without a logger, as in the library.
void log_progress(util::Logger* logger, const std::string& message) {
    if (logger != nullptr) {
        std::cout << '[' << util::get_time() << "] " << message << '\n';
        logger->info(message);
    }
}

bool is_hairpin(const Bubble& bubble) {
    return bubble.type == BubbleType::Hairpin;
}

// Bubbles that share an end node follow each other in a chain, which stops at a
// hairpin, as that has a single end.
std::vector<BubbleChain> build_chains(const std::vector<Bubble>& bubbles,
                                      std::uint32_t node_count,
                                      util::Logger* logger) {
    std::vector<EndpointSlots> endpoints(node_count);
    for (std::uint32_t bubble_index = 0; bubble_index < bubbles.size(); ++bubble_index) {
        const Bubble& bubble = bubbles[bubble_index];
        for (const std::uint32_t node_index : {bubble.source, bubble.sink}) {
            auto& slots = endpoints[node_index];
            if (slots.first == npos) {
                slots.first = bubble_index;
            } else if (slots.second == npos) {
                slots.second = bubble_index;
            } else {
                throw std::runtime_error("A bubble endpoint was attached to more than two chains");
            }
            if (is_hairpin(bubble)) {
                break;  // both ends are the same
            }
        }
    }

    const auto start_count = std::count_if(endpoints.begin(), endpoints.end(),
                                           [](const EndpointSlots& slots) { return slots.only_one(); });
    log_progress(logger, "Identified " + std::to_string(start_count) + " chain start nodes.");

    std::vector<bool> in_chain(bubbles.size(), false);
    std::vector<BubbleChain> chains;
    const auto add_chain = [&](std::uint32_t start_node, std::uint32_t bubble) {
        BubbleChain chain;
        std::uint32_t node = start_node;
        while (bubble != npos && !in_chain[bubble]) {
            in_chain[bubble] = true;
            chain.bubble_indices.push_back(bubble);
            node = (bubbles[bubble].source == node) ? bubbles[bubble].sink : bubbles[bubble].source;
            bubble = endpoints[node].other(bubble);
        }
        for (const std::uint32_t end : {start_node, node}) {
            if (endpoints[end].only_one() && (chain.ends.empty() || chain.ends.back() != end)) {
                chain.ends.push_back(end);
            }
        }
        chain.sorted_bubble_indices = chain.bubble_indices;
        chains.push_back(std::move(chain));
    };

    for (std::uint32_t node = 0; node < node_count; ++node) {
        if (endpoints[node].only_one() && !in_chain[endpoints[node].first]) {
            add_chain(node, endpoints[node].first);
        }
    }
    // What is left has no ends: hairpins on both sides, or a circle.
    for (std::uint32_t bubble = 0; bubble < bubbles.size(); ++bubble) {
        if (is_hairpin(bubbles[bubble]) && !in_chain[bubble]) {
            add_chain(bubbles[bubble].source, bubble);
        }
    }
    for (std::uint32_t node = 0; node < node_count; ++node) {
        if (endpoints[node].first != npos && !in_chain[endpoints[node].first]) {
            add_chain(node, endpoints[node].first);
        }
    }
    return chains;
}

void assign_ids(std::vector<Bubble>& bubbles, std::vector<BubbleChain>& chains) {
    std::size_t bubble_id = 1;
    for (std::size_t chain_index = 0; chain_index < chains.size(); ++chain_index) {
        BubbleChain& chain = chains[chain_index];
        chain.id = chain_index + 1;
        for (const std::size_t bubble_index : chain.sorted_bubble_indices) {
            Bubble& bubble = bubbles[bubble_index];
            bubble.id = bubble_id++;
            bubble.chain_id = chain.id;
        }
    }
}

// find_bubbles already gives each bubble its parent; this turns that into the
// chain-numbered ids the JSON uses.
void assign_parents(std::vector<Bubble>& bubbles, std::vector<BubbleChain>& chains) {
    for (Bubble& bubble : bubbles) {
        if (bubble.parent != bubbles::no_parent) {
            bubble.parent_sb = bubbles[bubble.parent].id;
            bubble.parent_chain = bubbles[bubble.parent].chain_id;
        }
    }

    for (BubbleChain& chain : chains) {
        for (const std::size_t bubble_index : chain.bubble_indices) {
            if (bubbles[bubble_index].parent_sb != 0) {
                chain.parent_sb = bubbles[bubble_index].parent_sb;
                chain.parent_chain = bubbles[bubble_index].parent_chain;
                break;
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

    for (const BubbleChain& chain : result.chains) {
        stats.longest_chain_bubbles = std::max(stats.longest_chain_bubbles, chain.bubble_indices.size());
        std::uint64_t this_chain_bp = 0;

        for (const std::size_t bubble_index : chain.bubble_indices) {
            const Bubble& bubble = result.bubbles[bubble_index];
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
                if (last_chain[node_index] == chain.id) {
                    return;
                }
                this_chain_bp += graph.node_length(node_index);
                if (last_chain[node_index] == 0) {
                    ++chain_node_count;
                    chain_sequence_bp += graph.node_length(node_index);
                }
                last_chain[node_index] = static_cast<std::uint32_t>(chain.id);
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

std::string json_escape(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size() + 4);
    for (const char ch : text) {
        switch (ch) {
            case '\\':
                escaped += "\\\\";
                break;
            case '"':
                escaped += "\\\"";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            default:
                escaped.push_back(ch);
                break;
        }
    }
    return escaped;
}

template <typename Range, typename Formatter>
void write_json_array(std::ostream& out, const Range& range, Formatter formatter) {
    out << '[';
    bool first = true;
    for (const auto& value : range) {
        if (!first) {
            out << ',';
        }
        first = false;
        formatter(value);
    }
    out << ']';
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
    std::vector<bubbles::Bubble> found = bubbles::find_bubbles(graph, detect_options);
    log_progress(logger,
                 std::string("Found ") + std::to_string(found.size()) +
                     " bubbles in " + util::format_elapsed(detect_timer.elapsed()) + '.');

    Result result = chain_bubbles(graph, std::move(found), logger);
    log_progress(logger,
                 std::string("Done finding chains in ") +
                     util::format_elapsed(total_timer.elapsed()) + '.');
    return result;
}

Result chain_bubbles(const PackedGraph& graph, std::vector<bubbles::Bubble> found, util::Logger* logger) {
    Result result;
    result.bubbles.reserve(found.size());
    for (bubbles::Bubble& found_bubble : found) {
        Bubble bubble;
        static_cast<bubbles::Bubble&>(bubble) = std::move(found_bubble);
        result.bubbles.push_back(std::move(bubble));
    }

    util::Timer chain_timer;
    log_progress(logger, "Connecting bubbles into chains...");
    result.chains = build_chains(result.bubbles, static_cast<std::uint32_t>(graph.node_count()), logger);
    log_progress(logger,
                 std::string("Connected bubbles into ") + std::to_string(result.chains.size()) +
                     " chains in " + util::format_elapsed(chain_timer.elapsed()) + '.');

    util::Timer relation_timer;
    log_progress(logger, "Assigning chain ids and nested parent information...");
    assign_ids(result.bubbles, result.chains);
    assign_parents(result.bubbles, result.chains);
    log_progress(logger,
                 std::string("Assigned chain ids and nested parent information in ") +
                     util::format_elapsed(relation_timer.elapsed()) + '.');

    util::Timer stats_timer;
    log_progress(logger, "Computing chain statistics...");
    result.stats = compute_stats(graph, result);
    log_progress(logger,
                 std::string("Computed chain statistics in ") +
                     util::format_elapsed(stats_timer.elapsed()) + '.');

    return result;
}

void write_json(const PackedGraph& graph, const Result& result, const std::string& output_path) {
    std::ofstream out(output_path);
    if (!out) {
        throw std::runtime_error("Could not open JSON output file: " + output_path);
    }

    out << '{';
    bool first_chain = true;
    for (const BubbleChain& chain : result.chains) {
        if (!first_chain) {
            out << ',';
        }
        first_chain = false;

        out << '\n'
            << "  \"" << chain.id << "\": {"
            << "\"chain_id\":" << chain.id << ','
            << "\"ends\":";
        write_json_array(out, chain.ends, [&](std::uint32_t node_index) {
            out << '"' << json_escape(graph.node_id(node_index)) << '"';
        });
        out << ",\"bubbles\":";
        write_json_array(out, chain.sorted_bubble_indices, [&](std::size_t bubble_index) {
            const Bubble& bubble = result.bubbles[bubble_index];
            out << '{'
                << "\"type\":\"" << bubble_type_name(bubble.type) << "\","
                << "\"id\":" << bubble.id << ',';
            if (bubble.type == BubbleType::Complex || bubble.type == BubbleType::Hairpin) {
                out << "\"cycle\":" << (bubble.has_cycle ? "true" : "false") << ','
                    << "\"inversion\":" << (bubble.has_inversion ? "true" : "false") << ','
                    // As in a walk that enters at the first end and leaves at the second.
                    << "\"walk_ends\":[\"" << (bubble.source_is_end ? '>' : '<')
                    << json_escape(graph.node_id(bubble.source)) << "\",\"" << (bubble.sink_is_end ? '<' : '>')
                    << json_escape(graph.node_id(bubble.sink)) << "\"],";
            }
            out << "\"ends\":";
            const std::array<std::uint32_t, 2> ends = {bubble.source, bubble.sink};
            write_json_array(out, ends, [&](std::uint32_t node_index) {
                out << '"' << json_escape(graph.node_id(node_index)) << '"';
            });
            out << ",\"inside\":";
            write_json_array(out, bubble.inside, [&](std::uint32_t node_index) {
                out << '"' << json_escape(graph.node_id(node_index)) << '"';
            });
            out << '}';
        });

        if (chain.parent_sb != 0) {
            out << ",\"parent_sb\":" << chain.parent_sb << ",\"parent_chain\":" << chain.parent_chain;
        }
        out << '}';
    }
    if (!result.chains.empty()) {
        out << '\n';
    }
    out << "}\n";
}

void write_chain_gfa(const PackedGraph& graph, const Result& result, const std::string& output_path) {
    if (!graph.has_sequences()) {
        throw std::runtime_error("Chain GFA output requires stored node sequences");
    }

    std::vector<std::uint8_t> included(graph.node_count(), 0);
    std::vector<std::uint32_t> node_order;
    for (const BubbleChain& chain : result.chains) {
        for (const std::size_t bubble_index : chain.bubble_indices) {
            const Bubble& bubble = result.bubbles[bubble_index];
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
