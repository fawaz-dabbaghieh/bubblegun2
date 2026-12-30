#ifndef BUBBLEGUN_CPP_BUBBLE_INDEX_EXTRACT_H
#define BUBBLEGUN_CPP_BUBBLE_INDEX_EXTRACT_H

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "bubble_index/bubble_file.h"

namespace gfaidx {
class IndexedGraph;
}

namespace bubblegun::bubble_index {

struct Region {
    std::string reference;  // sample of the W lines, empty for P lines and rGFA
    std::string sequence;
    std::uint64_t begin = 0;  // 0-based, half-open
    std::uint64_t end = 0;
};

struct ExtractOptions {
    bool paths = true;
    bool coordinates = true;
    unsigned threads = 1;
};

struct ExtractSummary {
    std::size_t nodes = 0;
    std::size_t links = 0;
    std::size_t path_pieces = 0;
};

// Pulls bubbles out of a graph indexed by gfaidx, using the bubble index beside
// it. Bubbles are named by their row in the bubble index (id - 1).
class BubbleExtractor {
public:
    explicit BubbleExtractor(const std::string& indexed_gfa);
    ~BubbleExtractor();

    [[nodiscard]] const BubbleFile& bubbles() const { return bubbles_; }

    // The bubbles with exactly these end nodes; for a hairpin, its end once or
    // twice. Two bubbles of a circle can share both ends.
    [[nodiscard]] std::vector<std::uint32_t> find_by_ends(const std::vector<std::string>& ends);

    // The outermost bubbles that the reference passes through in a region. With
    // contained, the outermost of those with all ends on the reference inside
    // the region.
    [[nodiscard]] std::vector<std::uint32_t> find_by_region(const Region& region, bool contained);

    // The bubbles together with all those nested in them.
    [[nodiscard]] std::vector<std::uint32_t> with_nested(const std::vector<std::uint32_t>& rows) const;

    // Writes one GFA with the segments, the links and the pieces of the P and W
    // lines of the bubbles. Links and path steps on the outer side of an end
    // are not part of a bubble, so a path that passes a bubble several times
    // gives one piece for each pass.
    ExtractSummary write_gfa(const std::vector<std::uint32_t>& rows, const ExtractOptions& options, std::ostream& out);

    // One line per bubble: id, type, ends (as the steps of a walk through the
    // bubble), size, depth, parent, and if it has a cycle or inversion.
    void write_table(const std::vector<std::uint32_t>& rows, std::ostream& out);

private:
    [[nodiscard]] std::string name(std::uint32_t position);
    [[nodiscard]] const PageNames& page_names(std::uint32_t page);
    // Layout positions of the given nodes, in the same order.
    [[nodiscard]] std::vector<std::uint32_t> positions(const std::vector<std::string>& names);
    [[nodiscard]] std::vector<std::uint32_t> outermost(std::vector<std::uint32_t> rows) const;

    std::unique_ptr<gfaidx::IndexedGraph> graph_;
    BubbleFile bubbles_;
    std::unordered_map<std::uint32_t, PageNames> pages_;  // the last ones read
};

}  // namespace bubblegun::bubble_index

#endif  // BUBBLEGUN_CPP_BUBBLE_INDEX_EXTRACT_H
