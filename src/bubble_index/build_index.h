#ifndef BUBBLEGUN_CPP_BUBBLE_INDEX_BUILD_INDEX_H
#define BUBBLEGUN_CPP_BUBBLE_INDEX_BUILD_INDEX_H

#include <string>

#include "bubble_index/layout.h"

namespace bubblegun::util {
class Logger;
}

namespace bubblegun::bubble_index {

// Name of the bubble index next to an indexed graph.
std::string bubble_file_path(const std::string& indexed_gfa);

struct BuildOptions {
    // Give gfaidx blocks made from the bubbles, within the limits, instead of
    // letting it divide the graph. Needs a gfaidx with index_gfa --communities.
    bool bubble_blocks = false;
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

// Finds the bubbles of a GFA, lets `gfaidx index_gfa` write the indexed graph,
// and writes the bubble index beside it.
void build_index(const std::string& input_gfa,
                 const std::string& output_gfa,
                 const BuildOptions& options,
                 util::Logger* logger = nullptr);

}  // namespace bubblegun::bubble_index

#endif  // BUBBLEGUN_CPP_BUBBLE_INDEX_BUILD_INDEX_H
