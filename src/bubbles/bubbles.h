#ifndef BUBBLEGUN_CPP_BUBBLES_BUBBLES_H
#define BUBBLEGUN_CPP_BUBBLES_BUBBLES_H

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bubblegun::graph {
class PackedGraph;
}

namespace bubblegun::bubbles {

inline constexpr std::uint32_t no_parent = std::numeric_limits<std::uint32_t>::max();

// Complex and Hairpin only come up with DetectOptions::cyclic; see
// docs/definitions.md for all of them.
enum class BubbleType : std::uint8_t {
    Simple,
    Super,
    Insertion,
    Complex,  // like a superbubble, but with cycles or inversions inside
    Hairpin,  // has a single end: walks come back out of it reversed
};

// Nodes that are stored elsewhere, for bubbles in their BubbleList.
class NodeRange {
public:
    using const_iterator = const std::uint32_t*;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    NodeRange() = default;
    NodeRange(const std::uint32_t* nodes, std::uint32_t size) : nodes_(nodes), size_(size) {}

    [[nodiscard]] std::size_t size() const { return size_; }
    [[nodiscard]] bool empty() const { return size_ == 0; }
    [[nodiscard]] std::uint32_t operator[](std::size_t i) const { return nodes_[i]; }
    [[nodiscard]] const_iterator begin() const { return nodes_; }
    [[nodiscard]] const_iterator end() const { return nodes_ + size_; }
    [[nodiscard]] const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
    [[nodiscard]] const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

private:
    const std::uint32_t* nodes_ = nullptr;
    std::uint32_t size_ = 0;
};

// Large graphs have tens of millions of these, so they are kept small.
struct Bubble {
    // In topological order from the source. Complex bubbles and hairpins have
    // no such order, only one close to it.
    NodeRange inside;
    // Node indices in the PackedGraph; graph.node_id() gives their names.
    // Both ends of a hairpin are the same.
    std::uint32_t source = 0;
    std::uint32_t sink = 0;
    // Index (in the returned list) of the smallest superbubble, complex bubble
    // or hairpin whose inside holds this bubble's ends and inside, or no_parent
    // at the top level.
    // Following parents gives the full nesting stack, innermost first.
    std::uint32_t parent = no_parent;
    // Whether each end faces the bubble with its end side ('>source' in a walk
    // through the bubble if source_is_end) or its start side.
    bool source_is_end : 1;
    bool sink_is_end : 1;
    // What sets complex bubbles and hairpins apart; false for the others.
    bool has_cycle : 1;
    bool has_inversion : 1;
    BubbleType type = BubbleType::Super;

    Bubble() : source_is_end(false), sink_is_end(false), has_cycle(false), has_inversion(false) {}
};

// Bubbles and the nodes inside them.
class BubbleList {
public:
    using const_iterator = std::vector<Bubble>::const_iterator;
    using iterator = std::vector<Bubble>::iterator;

    BubbleList() = default;
    BubbleList(BubbleList&&) = default;
    BubbleList& operator=(BubbleList&&) = default;
    // A copy would point to the nodes of the original.
    BubbleList(const BubbleList&) = delete;
    BubbleList& operator=(const BubbleList&) = delete;

    [[nodiscard]] std::size_t size() const { return bubbles_.size(); }
    [[nodiscard]] bool empty() const { return bubbles_.empty(); }
    [[nodiscard]] const Bubble& operator[](std::size_t i) const { return bubbles_[i]; }
    [[nodiscard]] Bubble& operator[](std::size_t i) { return bubbles_[i]; }
    [[nodiscard]] const Bubble& at(std::size_t i) const { return bubbles_.at(i); }
    [[nodiscard]] const_iterator begin() const { return bubbles_.begin(); }
    [[nodiscard]] const_iterator end() const { return bubbles_.end(); }
    [[nodiscard]] iterator begin() { return bubbles_.begin(); }
    [[nodiscard]] iterator end() { return bubbles_.end(); }

    // Adds the bubble with a copy of `inside` as the nodes inside it.
    void add(Bubble bubble, const std::vector<std::uint32_t>& inside);
    // Moves the bubbles of the lists to the end of this one, in that order.
    void append(std::vector<BubbleList>& lists);

    template <typename Predicate>
    void remove_if(Predicate&& predicate) {
        std::size_t kept = 0;
        for (const Bubble& bubble : bubbles_) {
            if (!predicate(bubble)) {
                bubbles_[kept++] = bubble;
            }
        }
        bubbles_.resize(kept);
    }

private:
    std::vector<Bubble> bubbles_;
    // The nodes inside, in blocks that never move.
    std::vector<std::unique_ptr<std::uint32_t[]>> blocks_;
    std::uint32_t* free_ = nullptr;
    std::size_t free_size_ = 0;
    std::size_t next_block_ = 256;
};

struct DetectOptions {
    bool only_simple = false;
    bool only_super = false;
    // Also find complex bubbles and hairpins. Not with the options above.
    bool cyclic = false;
    // For the search; the result does not depend on it.
    unsigned threads = 1;
    // Free the links of the graph as soon as all bubbles are found.
    bool drop_links = false;
};

// Finds every bubble independently (no chaining) and fills in the nesting.
BubbleList find_bubbles(graph::PackedGraph& graph, const DetectOptions& options = {});

// For graphs that are only partly in memory, such as a few communities of a
// gfaidx index. One search starts from one side of a node.
struct SearchSide {
    std::uint32_t node = 0;
    bool is_end = false;
};

struct StoppedSearch {
    SearchSide start;
    std::uint32_t unloaded_node = 0;
};

// Runs the given searches and appends the bubbles they find to `found`.
// `unloaded` flags the nodes whose links are not all in the graph. A search
// that reaches one is stopped and returned, to be repeated once the node is
// loaded; the others give the same answer as on the whole graph.
std::vector<StoppedSearch> search_partial(graph::PackedGraph& graph,
                                          const std::vector<std::uint8_t>& unloaded,
                                          const std::vector<SearchSide>& searches,
                                          BubbleList& found);

// Drops the second copy of bubbles found from both ends and assigns parents.
void merge_and_nest(BubbleList& bubbles);

std::string bubble_type_name(BubbleType type);

}  // namespace bubblegun::bubbles

#endif  // BUBBLEGUN_CPP_BUBBLES_BUBBLES_H
