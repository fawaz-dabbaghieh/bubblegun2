#include <charconv>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <argparse/argparse.hpp>

#include "bchains/bchains.h"
#include "graph/packed_graph.h"
#ifdef BUBBLEGUN_WITH_GFAIDX
#include "indexed/indexed_bubbles.h"
#endif
#include "ordered/ordered_gfa.h"
#include "util/Timer.h"
#include "util/logger.h"

namespace {

std::string join_argv(int argc, char** argv) {
    std::ostringstream out;
    for (int i = 0; i < argc; ++i) {
        if (i != 0) {
            out << ' ';
        }
        out << argv[i];
    }
    return out.str();
}

void log_progress(bubblegun::util::Logger* logger, const std::string& message) {
    std::cout << '[' << bubblegun::util::get_time() << "] " << message << '\n';
    if (logger != nullptr) {
        logger->info(message);
    }
}

#ifdef BUBBLEGUN_WITH_GFAIDX
// "chr22:1000-2000"; the last ':' splits, as P line names can contain others.
bubblegun::indexed::RegionOptions parse_region(const std::string& region) {
    const std::size_t colon = region.rfind(':');
    const std::size_t dash = region.rfind('-');
    bubblegun::indexed::RegionOptions options;
    if (colon == std::string::npos || colon == 0 || dash == std::string::npos || dash < colon) {
        throw std::runtime_error("--region must look like sequence:start-end");
    }
    const auto parse = [&](std::size_t from, std::size_t to) {
        std::uint64_t value = 0;
        const char* end = region.data() + to;
        const auto [ptr, error] = std::from_chars(region.data() + from, end, value);
        if (error != std::errc{} || ptr != end) {
            throw std::runtime_error("--region must look like sequence:start-end");
        }
        return value;
    };
    options.sequence = region.substr(0, colon);
    options.begin = parse(colon + 1, dash);
    options.end = parse(dash + 1, region.size());
    return options;
}

int run_region(const std::string& input_graph,
               const bubblegun::indexed::RegionOptions& options,
               const std::string& json_path,
               bubblegun::util::Logger& logger) {
    bubblegun::util::Timer timer;
    auto region = bubblegun::indexed::find_region_bubbles(input_graph, options);
    const auto result = bubblegun::bchains::chain_bubbles(region.graph, std::move(region.bubbles), &logger);
    log_progress(&logger,
                 "Found " + std::to_string(result.bubbles.size()) + " bubbles in " +
                     std::to_string(result.chains.size()) + " chains around " + std::to_string(region.region_nodes) +
                     " region nodes in " + bubblegun::util::format_elapsed(timer.elapsed()) + ", reading " +
                     std::to_string(region.communities_loaded) + " of " + std::to_string(region.communities_total) +
                     " communities.");
    if (region.unresolved_searches != 0) {
        log_progress(&logger,
                     "Warning: " + std::to_string(region.unresolved_searches) + " of " +
                         std::to_string(2 * region.region_nodes) +
                         " searches were given up at the community limit, so bubbles may be missing. "
                         "Raise --max_communities to resolve them.");
    }
    if (!json_path.empty()) {
        bubblegun::bchains::write_json(region.graph, result, json_path);
    }
    return 0;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    constexpr const char* version = "0.1.0";

    argparse::ArgumentParser program("bubblegun_cpp", version);
    program.add_description("BubbleGun C++ rewrite focused on bubble-chain detection.");

    program.add_argument("-g", "--in_graph")
        .default_value(std::string(""))
        .help("Input GFA graph");

    program.add_argument("-v", "--version")
        .default_value(false)
        .implicit_value(true)
        .help("Print the program version");

    program.add_argument("--log_file")
        .default_value(std::string("log.log"))
        .help("Path to the log file");

    program.add_argument("--log")
        .default_value(std::string("INFO"))
        .help("Accepted for compatibility; the current implementation always writes info-level logs");

    argparse::ArgumentParser bchains_cmd("bchains");
    bchains_cmd.add_description("Detect bubble chains");
    bchains_cmd.add_argument("--bubble_json")
        .default_value(std::string(""))
        .help("Write the detected chains as JSON");
    bchains_cmd.add_argument("--only_simple")
        .default_value(false)
        .implicit_value(true)
        .help("Keep only simple bubbles");
    bchains_cmd.add_argument("--only_super")
        .default_value(false)
        .implicit_value(true)
        .help("Keep only superbubbles");
    bchains_cmd.add_argument("--cyclic")
        .default_value(false)
        .implicit_value(true)
        .help("Also report complex bubbles (with cycles or inversions inside) and hairpins");
    bchains_cmd.add_argument("--save_memory")
        .default_value(false)
        .implicit_value(true)
        .help("Skip sequence-heavy outputs and suppress coverage statistics");
    bchains_cmd.add_argument("--chains_gfa")
        .default_value(std::string(""))
        .help("Write only chain nodes and edges as a GFA");

    bchains_cmd.add_argument("--ordered_gfa")
        .default_value(std::string(""))
        .help("Write the whole graph with every bubble as one continuous stretch of lines, and the stretches to <file>.bubbles.tsv");
    bchains_cmd.add_argument("--threads")
        .default_value(1)
        .scan<'i', int>()
        .help("Threads for reading the graph; more than one helps with .gz files, most with those from bgzip");
#ifdef BUBBLEGUN_WITH_GFAIDX
    bchains_cmd.add_argument("--region")
        .default_value(std::string(""))
        .help("Find only the bubbles with an end in sequence:start-end; the input must be indexed by gfaidx");
    bchains_cmd.add_argument("--reference")
        .default_value(std::string(""))
        .help("Reference sample of --region, for graphs with W lines");
    bchains_cmd.add_argument("--max_communities")
        .default_value(64)
        .scan<'i', int>()
        .help("Most communities --region may read before giving up the unfinished searches");
#endif

    program.add_subparser(bchains_cmd);

    if (argc == 1) {
        std::cout << "You did not provide any arguments\nTry to use -h or --help for help\n";
        return 1;
    }

    if (argc == 2 && std::string(argv[1]) == "bchains") {
        std::cerr << bchains_cmd;
        return 1;
    }

    try {
        program.parse_args(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n' << program;
        return 1;
    }

    if (program.get<bool>("--version")) {
        std::cout << "bubblegun_cpp version " << version << '\n';
        return 0;
    }

    if (!program.is_subcommand_used("bchains")) {
        std::cerr << program;
        return 1;
    }

    const std::string input_graph = program.get<std::string>("--in_graph");
    if (input_graph.empty()) {
        std::cout << "You need to provide an input graph with -g\n";
        return 1;
    }

    const bool only_simple = bchains_cmd.get<bool>("--only_simple");
    const bool only_super = bchains_cmd.get<bool>("--only_super");
    const bool cyclic = bchains_cmd.get<bool>("--cyclic");
    const bool low_memory = bchains_cmd.get<bool>("--save_memory");
    const std::string json_path = bchains_cmd.get<std::string>("--bubble_json");
    const std::string chains_gfa = bchains_cmd.get<std::string>("--chains_gfa");
    const std::string ordered_gfa = bchains_cmd.get<std::string>("--ordered_gfa");
    const int threads = bchains_cmd.get<int>("--threads");

    if (only_simple && only_super) {
        std::cout << "You can't mix both only_super and only_simple, choose one or not add these arguments to detect both\n";
        return 1;
    }
    if (threads < 1) {
        std::cout << "--threads must be at least 1\n";
        return 1;
    }
    if (cyclic && (only_simple || only_super)) {
        std::cout << "You can't combine --cyclic with --only_simple or --only_super\n";
        return 1;
    }
    if (cyclic && !ordered_gfa.empty()) {
        std::cout << "--ordered_gfa does not support --cyclic yet\n";
        return 1;
    }
    if (low_memory && !chains_gfa.empty()) {
        std::cout << "You cannot combine memory saving with --chains_gfa\n";
        return 1;
    }

    bubblegun::util::Logger logger(program.get<std::string>("--log_file"));
    logger.info(std::string("argument given: ") + join_argv(argc, argv));
    bubblegun::util::Timer total_timer;

    try {
#ifdef BUBBLEGUN_WITH_GFAIDX
        const std::string region = bchains_cmd.get<std::string>("--region");
        if (!region.empty()) {
            if (only_simple || only_super || cyclic || !chains_gfa.empty() || !ordered_gfa.empty()) {
                throw std::runtime_error("--region only works with --bubble_json");
            }
            const int max_communities = bchains_cmd.get<int>("--max_communities");
            if (max_communities < 1) {
                throw std::runtime_error("--max_communities must be at least 1");
            }
            auto options = parse_region(region);
            options.reference = bchains_cmd.get<std::string>("--reference");
            options.max_communities = static_cast<std::size_t>(max_communities);
            return run_region(input_graph, options, json_path, logger);
        }
#endif
        bubblegun::util::Timer graph_timer;
        log_progress(&logger, std::string("Reading graph from ") + input_graph + "...");
        bubblegun::graph::PackedGraph::LoadOptions load_options;
        load_options.store_sequences = !chains_gfa.empty();
        load_options.store_optional_fields = !chains_gfa.empty();
        load_options.store_overlaps = !chains_gfa.empty();
        load_options.index_node_ids = !ordered_gfa.empty();
        load_options.threads = static_cast<unsigned>(threads);

        bubblegun::graph::PackedGraph graph =
            bubblegun::graph::PackedGraph::load_from_gfa(input_graph, load_options);
        log_progress(&logger,
                     std::string("Finished reading graph in ") +
                         bubblegun::util::format_elapsed(graph_timer.elapsed()) +
                         " (" + std::to_string(graph.node_count()) + " nodes, " +
                         std::to_string(graph.edge_count()) + " edges).");

        bubblegun::util::Timer analysis_timer;
        log_progress(&logger, "Starting bubble detection and chain construction...");
        bubblegun::bchains::Options options;
        options.only_simple = only_simple;
        options.only_super = only_super;
        options.cyclic = cyclic;
        bubblegun::bchains::Result result = bubblegun::bchains::run(graph, options, &logger);
        log_progress(&logger,
                     std::string("Finished bubble detection and chain construction in ") +
                         bubblegun::util::format_elapsed(analysis_timer.elapsed()) +
                         " (" + std::to_string(result.bubbles.size()) + " bubbles, " +
                         std::to_string(result.chains.size()) + " chains).");

        std::cout << "The number of Simple Bubbles is " << result.stats.simple_bubbles << '\n'
                  << "The number of Superbubbles is " << result.stats.superbubbles << '\n'
                  << "The number of insertions is " << result.stats.insertions << '\n';
        if (cyclic) {
            std::cout << "The number of complex bubbles is " << result.stats.complex_bubbles << " ("
                      << result.stats.complex_with_cycle << " with a cycle, " << result.stats.complex_with_inversion
                      << " with an inversion)\n"
                      << "The number of hairpins is " << result.stats.hairpins << " ("
                      << result.stats.hairpins_with_cycle << " with a cycle)\n";
        }

        if (!low_memory && !result.bubbles.empty()) {
            std::cout << std::setprecision(15)
                      << "Sequence coverage of the bubble chains is " << result.stats.sequence_coverage_pct << "%\n"
                      << "Node coverage of the bubble chains is " << result.stats.node_coverage_pct << "%\n"
                      << "The longest chain seq-wise has " << result.stats.longest_chain_sequence_bp << " bp\n"
                      << "The longest chain bubble_wise has " << result.stats.longest_chain_bubbles << " bubbles\n";
        }

        if (!json_path.empty()) {
            bubblegun::util::Timer json_timer;
            log_progress(&logger, std::string("Writing bubble-chain JSON to ") + json_path + "...");
            bubblegun::bchains::write_json(graph, result, json_path);
            log_progress(&logger,
                         std::string("Finished writing bubble-chain JSON in ") +
                             bubblegun::util::format_elapsed(json_timer.elapsed()) + '.');
        }

        if (!chains_gfa.empty()) {
            bubblegun::util::Timer gfa_timer;
            log_progress(&logger, std::string("Writing bubble-chain GFA to ") + chains_gfa + "...");
            bubblegun::bchains::write_chain_gfa(graph, result, chains_gfa);
            log_progress(&logger,
                         std::string("Finished writing bubble-chain GFA in ") +
                             bubblegun::util::format_elapsed(gfa_timer.elapsed()) + '.');
        }

        if (!ordered_gfa.empty()) {
            bubblegun::util::Timer ordered_timer;
            log_progress(&logger, std::string("Writing bubble-ordered GFA to ") + ordered_gfa + "...");
            const auto summary = bubblegun::ordered::write_ordered_gfa(
                graph, result, input_graph, ordered_gfa, ordered_gfa + ".bubbles.tsv");
            log_progress(&logger,
                         std::string("Finished writing bubble-ordered GFA in ") +
                             bubblegun::util::format_elapsed(ordered_timer.elapsed()) + " (" +
                             std::to_string(summary.bubbles - summary.broken) + " of " +
                             std::to_string(summary.bubbles) + " bubbles continuous, " +
                             std::to_string(summary.links_outside_bubbles) + " links outside bubbles).");
        }

        log_progress(&logger,
                     std::string("Run completed in ") +
                         bubblegun::util::format_elapsed(total_timer.elapsed()) + '.');
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        logger.error(error.what());
        return 1;
    }

    return 0;
}
