#ifndef BUBBLEGUN_CPP_BUBBLE_INDEX_BUILD_INDEX_H
#define BUBBLEGUN_CPP_BUBBLE_INDEX_BUILD_INDEX_H

#include <cstddef>
#include <cstdint>
#include <string>

#include "bubble_index/layout.h"

namespace bubblegun::util {
class Logger;
}

namespace bubblegun::bubble_index {

// Name of the bubble index next to an indexed graph.
std::string bubble_file_path(const std::string& indexed_gfa);

struct BuildOptions {
    BlockLimits limits;
    std::string gfaidx = "gfaidx";  // the program, looked up in PATH
    std::string tmp_dir;            // for gfaidx; empty for the folder of the output
    unsigned threads = 1;
    bool no_paths = false;
    bool cyclic = false;  // also index complex bubbles and hairpins
    // The output was already indexed by gfaidx: only add the bubble index.
    bool only_bubbles = false;
    bool keep_tmp = false;
};

struct BuildSummary {
    std::size_t nodes = 0;
    std::size_t bubbles = 0;
    std::size_t blocks = 0;
    std::size_t links = 0;
    std::size_t links_between_blocks = 0;
    // Bubbles with their ends and inside in one block.
    std::size_t bubbles_in_one_block = 0;
    // Bubbles whose inside is not one stretch of the node order.
    std::size_t bubbles_in_pieces = 0;
};

// Finds the bubbles of a GFA, decides which nodes share a block, lets
// `gfaidx index_gfa --communities` write the indexed graph with these blocks,
// and writes the bubble index beside it.
BuildSummary build_index(const std::string& input_gfa,
                         const std::string& output_gfa,
                         const BuildOptions& options,
                         util::Logger* logger = nullptr);

}  // namespace bubblegun::bubble_index

#endif  // BUBBLEGUN_CPP_BUBBLE_INDEX_BUILD_INDEX_H
