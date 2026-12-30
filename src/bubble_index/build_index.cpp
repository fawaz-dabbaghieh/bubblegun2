#include "bubble_index/build_index.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>

#include "bubble_index/bubble_file.h"
#include "bubbles/bubbles.h"
#include "graph/packed_graph.h"
#include "util/Timer.h"
#include "util/logger.h"

extern char** environ;

namespace bubblegun::bubble_index {

namespace {

using graph::PackedGraph;

void log_progress(util::Logger* logger, const std::string& message) {
    std::cout << '[' << util::get_time() << "] " << message << std::endl;
    if (logger != nullptr) {
        logger->info(message);
    }
}

// Removes temporary files when the build ends, also after an error.
class TemporaryFiles {
public:
    explicit TemporaryFiles(bool keep) : keep_(keep) {}
    TemporaryFiles(const TemporaryFiles&) = delete;
    TemporaryFiles& operator=(const TemporaryFiles&) = delete;
    ~TemporaryFiles() {
        for (const std::string& path : paths_) {
            std::error_code error;
            if (!keep_) {
                std::filesystem::remove(path, error);
            }
        }
    }
    std::string add(std::string path) {
        paths_.push_back(path);
        return path;
    }

private:
    bool keep_;
    std::vector<std::string> paths_;
};

BuildSummary summarize(const PackedGraph& graph,
                       const std::vector<bubbles::Bubble>& bubbles,
                       const Layout& layout,
                       const std::vector<std::uint32_t>& block_starts) {
    std::vector<std::uint32_t> block_of(layout.order.size());
    for (std::uint32_t block = 0; block + 1 < block_starts.size(); ++block) {
        std::fill(block_of.begin() + block_starts[block], block_of.begin() + block_starts[block + 1], block);
    }
    BuildSummary summary;
    summary.nodes = graph.node_count();
    summary.bubbles = bubbles.size();
    summary.blocks = block_starts.size() - 1;
    summary.links = graph.edge_count();
    for (std::uint32_t node = 0; node < graph.node_count(); ++node) {
        for (const bool is_end : {false, true}) {
            graph.for_each_edge_on_side(node, is_end, [&](std::uint32_t target, std::uint32_t) {
                const std::uint32_t other = target >> 1U;
                if (node < other && block_of[layout.position[node]] != block_of[layout.position[other]]) {
                    ++summary.links_between_blocks;
                }
            });
        }
    }
    for (const PlacedBubble& placed : layout.bubbles) {
        const std::uint32_t block = block_of[layout.position[bubbles[placed.bubble].source]];
        const auto in_block = [&](std::uint32_t position) { return block_of[position] == block; };
        summary.bubbles_in_pieces += placed.continuous ? 0 : 1;
        if (placed.continuous && in_block(layout.position[bubbles[placed.bubble].sink]) &&
            (placed.count == 0 || (in_block(placed.first) && in_block(placed.first + placed.count - 1)))) {
            ++summary.bubbles_in_one_block;
        }
    }
    return summary;
}

void write_communities(const std::string& path,
                       const PackedGraph& graph,
                       const Layout& layout,
                       const std::vector<std::uint32_t>& block_starts) {
    std::ofstream out(path);
    for (std::uint32_t block = 0; block + 1 < block_starts.size(); ++block) {
        const std::string ending = '\t' + std::to_string(block) + '\n';
        for (std::uint32_t position = block_starts[block]; position < block_starts[block + 1]; ++position) {
            out << graph.node_id(layout.order[position]) << ending;
        }
    }
    out.close();
    if (!out) {
        throw std::runtime_error("Could not write " + path);
    }
}

// Runs a program with its output going to a file, and throws with the last
// lines of that file if it fails.
void run_program(std::vector<std::string> arguments, const std::string& output_path) {
    std::vector<char*> argv;
    for (std::string& argument : arguments) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, output_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    pid_t process = 0;
    const int error = posix_spawnp(&process, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (error != 0) {
        throw std::runtime_error("Could not run " + arguments[0] + " (" + std::strerror(error) +
                                 "); give its path with --gfaidx");
    }
    int status = 0;
    while (waitpid(process, &status, 0) == -1) {
        if (errno != EINTR) {
            throw std::runtime_error("Lost track of " + arguments[0]);
        }
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        return;
    }
    std::string message = arguments[0] + " failed; its last messages were:";
    std::ifstream in(output_path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    for (std::size_t i = lines.size() > 5 ? lines.size() - 5 : 0; i < lines.size(); ++i) {
        message += "\n  " + lines[i];
    }
    if (std::any_of(lines.begin(), lines.end(), [](const std::string& line) {
            return line.find("Unknown argument: --communities") != std::string::npos;
        })) {
        message += "\nThis gfaidx cannot take blocks from a table. Run gfaidx index_gfa without bubblegun, "
                   "then add the bubbles with --only_bubbles";
    }
    throw std::runtime_error(message);
}

}  // namespace

std::string bubble_file_path(const std::string& indexed_gfa) {
    return indexed_gfa + ".bbx";
}

BuildSummary build_index(const std::string& input_gfa,
                         const std::string& output_gfa,
                         const BuildOptions& options,
                         util::Logger* logger) {
    if (std::filesystem::exists(output_gfa) != options.only_bubbles) {
        throw std::runtime_error(options.only_bubbles ? "There is no indexed graph " + output_gfa
                                                      : output_gfa + " already exists");
    }
    const std::string bubble_path = bubble_file_path(output_gfa);
    if (std::filesystem::exists(bubble_path)) {
        throw std::runtime_error(bubble_path + " already exists");
    }
    TemporaryFiles temporary(options.keep_tmp);
    const std::string communities = temporary.add(output_gfa + ".communities.tmp");
    const std::string new_bubbles = temporary.add(bubble_path + ".tmp");

    BuildSummary summary;
    {
        util::Timer timer;
        const auto elapsed = [&] {
            const std::string text = util::format_elapsed(timer.elapsed());
            timer.reset();
            return text;
        };
        log_progress(logger, "Reading graph from " + input_gfa + "...");
        PackedGraph graph = PackedGraph::load_from_gfa(input_gfa, PackedGraph::LoadOptions{});
        if (graph.empty()) {
            throw std::runtime_error("There are no segments in " + input_gfa);
        }
        log_progress(logger, "Read " + std::to_string(graph.node_count()) + " nodes and " +
                                 std::to_string(graph.edge_count()) + " links in " + elapsed() + '.');
        bubbles::DetectOptions detect;
        detect.cyclic = options.cyclic;
        const std::vector<bubbles::Bubble> bubbles = bubbles::find_bubbles(graph, detect);
        log_progress(logger, "Found " + std::to_string(bubbles.size()) + " bubbles in " + elapsed() + '.');

        const Layout layout = make_layout(graph, bubbles);
        const std::vector<std::uint32_t> block_starts = plan_blocks(graph, layout, options.limits);
        summary = summarize(graph, bubbles, layout, block_starts);
        write_bubble_file(new_bubbles, graph, bubbles, layout, block_starts);
        if (!options.only_bubbles) {
            write_communities(communities, graph, layout, block_starts);
        }
        log_progress(logger, "Planned " + std::to_string(summary.blocks) + " blocks in " + elapsed() + ": " +
                                 std::to_string(summary.bubbles_in_one_block) + " bubbles lie in one block, " +
                                 std::to_string(summary.links_between_blocks) + " links are between blocks.");
    }  // frees the graph before gfaidx starts

    if (!options.only_bubbles) {
        util::Timer timer;
        std::vector<std::string> arguments = {options.gfaidx, "index_gfa", input_gfa, output_gfa,
                                              "--communities", communities, "--threads",
                                              std::to_string(options.threads)};
        if (!options.tmp_dir.empty()) {
            arguments.insert(arguments.end(), {"--tmp_dir", options.tmp_dir});
        }
        if (options.no_paths) {
            arguments.emplace_back("--no_paths");
        }
        log_progress(logger, "Running gfaidx index_gfa...");
        run_program(arguments, temporary.add(output_gfa + ".gfaidx.log.tmp"));
        log_progress(logger, "gfaidx finished in " + util::format_elapsed(timer.elapsed()) + '.');
    }
    std::filesystem::rename(new_bubbles, bubble_path);
    return summary;
}

}  // namespace bubblegun::bubble_index
