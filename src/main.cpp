#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include <argparse/argparse.hpp>

#include "bchains/bchains.h"
#include "bubble_index/build_index.h"
#include "graph/packed_graph.h"
#ifdef BUBBLEGUN_WITH_GFAIDX
#include "bubble_index/extract.h"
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

template <typename T>
T positive_option(const argparse::ArgumentParser& command, const std::string& name) {
    const auto value = command.get<std::uint64_t>(name);
    if (value == 0 || value > std::numeric_limits<T>::max()) {
        throw std::runtime_error(name + " must be between 1 and " + std::to_string(std::numeric_limits<T>::max()));
    }
    return static_cast<T>(value);
}

void add_index_arguments(argparse::ArgumentParser& command) {
    const bubblegun::bubble_index::BuildOptions defaults;
    command.add_description("Index a graph with gfaidx and add an index of its bubbles (.bbx) for extract");
    command.add_argument("out_gfa").help("Indexed graph to write, such as graph.indexed.gfa.gz; the index files go beside it");
    command.add_argument("--cyclic")
        .default_value(false)
        .implicit_value(true)
        .help("Also index complex bubbles (with cycles or inversions inside) and hairpins");
    command.add_argument("--only_bubbles")
        .default_value(false)
        .implicit_value(true)
        .help("Only add the bubble index to a graph that gfaidx has already indexed");
    command.add_argument("--bubble_blocks")
        .default_value(false)
        .implicit_value(true)
        .help("Divide the graph into blocks along its bubbles instead of gfaidx's communities");
    command.add_argument("--max_block_nodes")
        .default_value(std::uint64_t{defaults.limits.max_nodes})
        .scan<'u', std::uint64_t>()
        .help("With --bubble_blocks, the most nodes in a block; only larger bubbles are split. 0 chooses it from the "
              "size of the graph");
    command.add_argument("--max_block_bp")
        .default_value(std::uint64_t{defaults.limits.max_bp})
        .scan<'u', std::uint64_t>()
        .help("With --bubble_blocks, the most sequence in a block, unless one node is longer");
    command.add_argument("--threads")
        .default_value(std::uint64_t{1})
        .scan<'u', std::uint64_t>()
        .help("Threads for reading the graph and for the path index of gfaidx");
    command.add_argument("--no_paths")
        .default_value(false)
        .implicit_value(true)
        .help("Leave out the P and W lines");
    command.add_argument("--gfaidx").default_value(defaults.gfaidx).help("The gfaidx program");
    command.add_argument("--tmp_dir")
        .default_value(std::string(""))
        .help("Folder for the temporary files of gfaidx");
    command.add_argument("--keep_tmp")
        .default_value(false)
        .implicit_value(true)
        .help("Keep the messages of gfaidx and the table of --bubble_blocks");
}

void run_index(const std::string& input_graph, const argparse::ArgumentParser& command, bubblegun::util::Logger& logger) {
    bubblegun::bubble_index::BuildOptions options;
    if (command.get<std::uint64_t>("--max_block_nodes") != 0) {
        options.limits.max_nodes = positive_option<std::uint32_t>(command, "--max_block_nodes");
    }
    options.limits.max_bp = positive_option<std::uint64_t>(command, "--max_block_bp");
    options.threads = positive_option<std::uint16_t>(command, "--threads");
    options.no_paths = command.get<bool>("--no_paths");
    options.cyclic = command.get<bool>("--cyclic");
    options.only_bubbles = command.get<bool>("--only_bubbles");
    options.bubble_blocks = command.get<bool>("--bubble_blocks");
    if (!options.bubble_blocks && (command.is_used("--max_block_nodes") || command.is_used("--max_block_bp"))) {
        throw std::runtime_error("--max_block_nodes and --max_block_bp need --bubble_blocks");
    }
    options.keep_tmp = command.get<bool>("--keep_tmp");
    options.gfaidx = command.get<std::string>("--gfaidx");
    options.tmp_dir = command.get<std::string>("--tmp_dir");
    bubblegun::bubble_index::build_index(input_graph, command.get<std::string>("out_gfa"), options, &logger);
}

#ifdef BUBBLEGUN_WITH_GFAIDX
void add_extract_arguments(argparse::ArgumentParser& command) {
    command.add_description("Extract bubbles from a graph indexed with index, with the pieces of the P and W lines "
                            "through them");
    command.add_argument("--id").nargs(argparse::nargs_pattern::at_least_one).help("Bubble ids, as in --table");
    command.add_argument("--ends")
        .nargs(1, 2)
        .help("The two end nodes of a bubble, or the only one of a hairpin");
    command.add_argument("--region")
        .default_value(std::string(""))
        .help("The outermost bubbles that a path passes in sequence:start-end (0-based, end excluded)");
    command.add_argument("--reference")
        .default_value(std::string(""))
        .help("Reference sample of --region, for graphs with W lines");
    command.add_argument("--contained")
        .default_value(false)
        .implicit_value(true)
        .help("With --region, only bubbles that begin and end in the region");
    command.add_argument("--nested")
        .default_value(false)
        .implicit_value(true)
        .help("Also list, and with --out_dir write, every bubble nested in the chosen ones");
    command.add_argument("-o", "--out_gfa")
        .default_value(std::string(""))
        .help("Write the chosen bubbles to one GFA");
    command.add_argument("--out_dir")
        .default_value(std::string(""))
        .help("Write every bubble to its own GFA, <folder>/bubble_<id>.gfa");
    command.add_argument("--table")
        .default_value(std::string(""))
        .help("Write a table of the bubbles; without a choice, of all bubbles");
    command.add_argument("--no_paths").default_value(false).implicit_value(true).help("Leave out the P and W lines");
    command.add_argument("--no_coords")
        .default_value(false)
        .implicit_value(true)
        .help("Name path pieces by their steps instead of their coordinates");
    command.add_argument("--threads")
        .default_value(std::uint64_t{1})
        .scan<'u', std::uint64_t>()
        .help("Threads for writing the path pieces");
}

std::vector<std::uint32_t> choose_bubbles(bubblegun::bubble_index::BubbleExtractor& extractor,
                                          const argparse::ArgumentParser& command) {
    const std::string region_text = command.get<std::string>("--region");
    if (static_cast<int>(command.is_used("--id")) + static_cast<int>(command.is_used("--ends")) +
            static_cast<int>(!region_text.empty()) > 1) {
        throw std::runtime_error("Use only one of --id, --ends and --region");
    }
    std::vector<std::uint32_t> rows;
    if (command.is_used("--id")) {
        for (const std::string& text : command.get<std::vector<std::string>>("--id")) {
            std::uint32_t id = 0;
            const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), id);
            if (error != std::errc{} || ptr != text.data() + text.size() || id == 0 ||
                id > extractor.bubbles().bubble_count()) {
                throw std::runtime_error("There is no bubble " + text + "; ids go from 1 to " +
                                         std::to_string(extractor.bubbles().bubble_count()));
            }
            rows.push_back(id - 1);
        }
    } else if (command.is_used("--ends")) {
        rows = extractor.find_by_ends(command.get<std::vector<std::string>>("--ends"));
        if (rows.empty()) {
            throw std::runtime_error("No bubble has these end nodes");
        }
    } else if (!region_text.empty()) {
        const auto parsed = parse_region(region_text);
        rows = extractor.find_by_region({command.get<std::string>("--reference"), parsed.sequence, parsed.begin, parsed.end},
                                        command.get<bool>("--contained"));
        if (rows.empty()) {
            throw std::runtime_error("No bubble in this region");
        }
    } else {
        rows.resize(extractor.bubbles().bubble_count());
        std::iota(rows.begin(), rows.end(), 0U);
        return rows;
    }
    return command.get<bool>("--nested") ? extractor.with_nested(rows) : rows;
}

void run_extract(const std::string& input_graph,
                 const argparse::ArgumentParser& command,
                 bubblegun::util::Logger& logger) {
    const std::string gfa_path = command.get<std::string>("--out_gfa");
    const std::string folder = command.get<std::string>("--out_dir");
    const std::string table_path = command.get<std::string>("--table");
    if (gfa_path.empty() && folder.empty() && table_path.empty()) {
        throw std::runtime_error("Nothing to write: use --out_gfa, --out_dir or --table");
    }
    if ((!gfa_path.empty() || !folder.empty()) && !command.is_used("--id") && !command.is_used("--ends") &&
        !command.is_used("--region")) {
        throw std::runtime_error("Choose bubbles with --id, --ends or --region");
    }
    bubblegun::bubble_index::ExtractOptions options;
    options.paths = !command.get<bool>("--no_paths");
    options.coordinates = !command.get<bool>("--no_coords");
    options.threads = positive_option<std::uint8_t>(command, "--threads");

    bubblegun::util::Timer timer;
    bubblegun::bubble_index::BubbleExtractor extractor(input_graph);
    const std::vector<std::uint32_t> rows = choose_bubbles(extractor, command);
    const auto open = [](const std::string& path) {
        std::ofstream out(path);
        if (!out) {
            throw std::runtime_error("Could not open " + path);
        }
        return out;
    };
    if (!table_path.empty()) {
        std::ofstream out = open(table_path);
        extractor.write_table(rows, out);
    }
    if (!gfa_path.empty()) {
        std::ofstream out = open(gfa_path);
        const auto summary = extractor.write_gfa(rows, options, out);
        log_progress(&logger, "Wrote " + std::to_string(summary.nodes) + " nodes, " + std::to_string(summary.links) +
                                  " links and " + std::to_string(summary.path_pieces) + " path pieces to " + gfa_path + '.');
    }
    if (!folder.empty()) {
        std::filesystem::create_directories(folder);
        for (const std::uint32_t row : rows) {
            std::ofstream out = open((std::filesystem::path(folder) / ("bubble_" + std::to_string(row + 1) + ".gfa")).string());
            extractor.write_gfa({row}, options, out);
        }
    }
    log_progress(&logger, "Finished " + std::to_string(rows.size()) + " bubbles in " +
                              bubblegun::util::format_elapsed(timer.elapsed()) + '.');
}
#endif

}  // namespace

int main(int argc, char** argv) {
    constexpr const char* version = "0.1.0";
#ifdef __GLIBC__
    // Give large blocks back to the system as soon as they are free. Setting a
    // size keeps glibc from raising it.
    mallopt(M_MMAP_THRESHOLD, 256 * 1024);
#endif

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
        .help("Threads for reading the graph, finding bubbles and writing the JSON");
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

    argparse::ArgumentParser index_cmd("index");
    add_index_arguments(index_cmd);
    program.add_subparser(index_cmd);
#ifdef BUBBLEGUN_WITH_GFAIDX
    argparse::ArgumentParser extract_cmd("extract");
    add_extract_arguments(extract_cmd);
    program.add_subparser(extract_cmd);
#endif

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

    const bool index_used = program.is_subcommand_used("index");
#ifdef BUBBLEGUN_WITH_GFAIDX
    const bool extract_used = program.is_subcommand_used("extract");
#else
    const bool extract_used = false;
#endif
    if (!program.is_subcommand_used("bchains") && !index_used && !extract_used) {
        std::cerr << program;
        return 1;
    }

    const std::string input_graph = program.get<std::string>("--in_graph");
    if (input_graph.empty()) {
        std::cout << "You need to provide an input graph with -g\n";
        return 1;
    }

    if (index_used || extract_used) {
        bubblegun::util::Logger logger(program.get<std::string>("--log_file"));
        logger.info(std::string("argument given: ") + join_argv(argc, argv));
        try {
#ifdef BUBBLEGUN_WITH_GFAIDX
            if (extract_used) {
                run_extract(input_graph, extract_cmd, logger);
                return 0;
            }
#endif
            run_index(input_graph, index_cmd, logger);
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            logger.error(error.what());
            return 1;
        }
        return 0;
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
        options.threads = static_cast<unsigned>(threads);
        options.drop_links = chains_gfa.empty();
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
            bubblegun::bchains::write_json(graph, result, json_path, static_cast<unsigned>(threads));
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
