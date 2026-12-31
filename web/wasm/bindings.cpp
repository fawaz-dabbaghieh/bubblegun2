// What the page's worker (src/worker) calls: read a graph, list its bubbles,
// and cut some of them out as a GFA. All functions that can fail return an
// error message, or an empty string if all went well.

#include <emscripten/bind.h>
#include <emscripten/heap.h>
#include <emscripten/val.h>

#include <algorithm>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bubble_cut.h"
#include "gfa_index.h"
#include "gzip_reader.h"

using namespace emscripten;

namespace bubblegun::web {

namespace {

// A typed_memory_view points into WebAssembly memory, which can move, so the
// arrays given to JavaScript are copies.
template <typename T>
val copy_of(const std::vector<T>& values) {
    return val(typed_memory_view(values.size(), values.data())).template call<val>("slice");
}

val bytes_of(std::string_view text) {
    return val(typed_memory_view(text.size(), reinterpret_cast<const std::uint8_t*>(text.data())))
        .call<val>("slice");
}

template <typename Run>
std::string error_of(Run&& run) {
    try {
        run();
        return {};
    } catch (const std::bad_alloc&) {
        return "out of memory";
    } catch (const std::length_error&) {
        return "out of memory";
    } catch (const std::exception& error) {
        return error.what();
    }
}

}  // namespace

class Session {
public:
    // Room for the next piece of the file, valid until the next call.
    val input(std::size_t size) {
        input_.resize(size);
        return val(typed_memory_view(size, reinterpret_cast<std::uint8_t*>(input_.data())));
    }

    std::string readGraph() {
        return error_of([&] {
            if (!started_) {
                started_ = true;
                is_gzip_ = input_.size() > 1 && input_[0] == '\x1f' && input_[1] == '\x8b';
                if (is_gzip_) {
                    gzip_ = std::make_unique<GzipReader>();
                }
            }
            if (is_gzip_) {
                gzip_->read(input_, [&](std::string_view text) { index_.read(text); });
            } else {
                index_.read(input_);
            }
        });
    }

    std::string finishGraph() {
        return error_of([&] {
            if (is_gzip_) {
                gzip_->finish();
                gzip_.reset();
            }
            index_.finish();
        });
    }

    std::string findBubbles() {
        return error_of([&] {
            bubbles::DetectOptions options;
            options.cyclic = true;
            result_ = bchains::chain_bubbles(index_.graph(), bubbles::find_bubbles(index_.graph(), options));
        });
    }

    [[nodiscard]] bool isGzip() const {
        return is_gzip_;
    }

    [[nodiscard]] val graphSummary() const;
    [[nodiscard]] val bubbleTable() const;
    [[nodiscard]] val chainTable() const;
    // The bubbles a node is an end of or inside of.
    [[nodiscard]] val bubblesWithNode(const std::string& name) const;

    std::string startCut(const val& bubbleIndices) {
        return error_of([&] {
            std::vector<const bubbles::Bubble*> chosen;
            for (const std::uint32_t i : convertJSArrayToNumberVector<std::uint32_t>(bubbleIndices)) {
                chosen.push_back(&result_.bubbles.at(i));
            }
            cut_ = std::make_unique<BubbleCut>(index_, chosen);
            next_block_ = 0;
            cut_offset_ = 0;
            block_text_.clear();
            if (is_gzip_) {
                gzip_ = std::make_unique<GzipReader>();
            }
        });
    }

    // The parts of a plain file to read, in order: offset, size, offset, ...
    [[nodiscard]] val cutRanges() const {
        constexpr double small_gap = 16 * 1024;
        constexpr double largest = 4 * 1024 * 1024;
        std::vector<double> ranges;
        for (const std::uint32_t i : cut_->blocks()) {
            const Block& block = index_.blocks()[i];
            const auto begin = static_cast<double>(block.offset);
            const double end = begin + block.size;
            if (!ranges.empty()) {
                const double last_begin = ranges[ranges.size() - 2];
                if (begin - (last_begin + ranges.back()) <= small_gap && end - last_begin <= largest) {
                    ranges.back() = end - last_begin;
                    continue;
                }
            }
            ranges.push_back(begin);
            ranges.push_back(block.size);
        }
        return copy_of(ranges);
    }

    // The next piece of the file is in input(). For a plain file, it is the
    // range that starts at offset; for a gzip file, all pieces are needed.
    std::string readCut(double offset) {
        return error_of([&] {
            if (is_gzip_) {
                gzip_->read(input_, [&](std::string_view text) {
                    cut_text(text, cut_offset_);
                    cut_offset_ += text.size();
                });
            } else {
                cut_text(input_, static_cast<std::uint64_t>(offset));
            }
        });
    }

    [[nodiscard]] bool cutIsComplete() const {
        return next_block_ == cut_->blocks().size();
    }

    // What was cut out since the last call, as [segments, links, paths].
    val takeCut() {
        val parts = val::array();
        for (std::string* part : {&cut_->segments, &cut_->links, &cut_->paths}) {
            parts.call<void>("push", bytes_of(*part));
            *part = {};
        }
        return parts;
    }

    val finishCut() {
        cut_->finish();
        val result = val::object();
        result.set("rest", takeCut());
        result.set("header", bytes_of(index_.header_lines()));
        result.set("nodes", cut_->segment_count);
        result.set("links", cut_->link_count);
        result.set("paths", cut_->path_count);
        cut_.reset();
        gzip_.reset();
        block_text_ = {};
        return result;
    }

private:
    // Hands the needed blocks in this stretch of the file's text to the cut.
    void cut_text(std::string_view text, std::uint64_t offset) {
        const std::uint64_t end = offset + text.size();
        while (!cutIsComplete()) {
            const Block& block = index_.blocks()[cut_->blocks()[next_block_]];
            const std::uint64_t block_end = block.offset + block.size;
            if (block.offset >= end) {
                return;
            }
            const std::uint64_t from = std::max(block.offset, offset);
            const std::string_view part = text.substr(from - offset, std::min(block_end, end) - from);
            if (block_end > end) {
                block_text_.append(part);
                return;
            }
            if (block_text_.empty()) {
                cut_->read_block(next_block_, part);
            } else {
                block_text_.append(part);
                cut_->read_block(next_block_, block_text_);
                block_text_.clear();
            }
            ++next_block_;
        }
    }

    // The stretch of a reference path that a hairpin's inside takes up, or an
    // empty one at `otherwise` if the path does not go inside.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> inside_on_reference(const bubbles::Bubble& bubble,
                                                                             std::uint32_t path,
                                                                             std::uint32_t otherwise) const {
        std::uint32_t start = none;
        std::uint32_t end = 0;
        for (const std::uint32_t node : bubble.inside) {
            if (index_.reference_path(node) == path) {
                start = std::min(start, index_.reference_position(node));
                end = std::max(end, index_.reference_position(node) + index_.graph().node_length(node));
            }
        }
        return start == none ? std::pair{otherwise, otherwise} : std::pair{start, end};
    }

    std::string input_;
    bool started_ = false;
    bool is_gzip_ = false;
    std::unique_ptr<GzipReader> gzip_;
    GfaIndex index_;
    bchains::Result result_;

    std::unique_ptr<BubbleCut> cut_;
    std::size_t next_block_ = 0;
    std::uint64_t cut_offset_ = 0;
    std::string block_text_;
};

val Session::graphSummary() const {
    std::unordered_set<std::string_view> haplotypes;
    val path_names = val::array();
    for (const Path& path : index_.paths()) {
        const std::string_view name = path.name;
        const char separator = path.is_walk ? '\t' : '#';
        // Sample and haplotype, for PanSN names and W lines.
        const std::size_t sample_end = name.find(separator);
        const std::size_t end = sample_end == std::string_view::npos ? sample_end : name.find(separator, sample_end + 1);
        haplotypes.insert(end == std::string_view::npos ? name.substr(0, sample_end) : name.substr(0, end));

        std::string shown(name);
        std::replace(shown.begin(), shown.end(), '\t', '#');
        path_names.call<void>("push", shown);
    }

    val summary = val::object();
    summary.set("nodes", index_.graph().node_count());
    summary.set("links", static_cast<double>(index_.graph().edge_count()));
    summary.set("bp", static_cast<double>(index_.graph().total_sequence_length()));
    summary.set("pathNames", path_names);
    summary.set("haplotypes", haplotypes.size());
    summary.set("nodesInBubblesPct", result_.stats.node_coverage_pct);
    summary.set("bpInBubblesPct", result_.stats.sequence_coverage_pct);
    summary.set("nodeNames", copy_of(index_.names().text()));
    summary.set("nodeNameOffsets", copy_of(index_.names().offsets()));
    return summary;
}

val Session::bubbleTable() const {
    const auto& bubbles = result_.bubbles;
    const graph::PackedGraph& graph = index_.graph();
    const std::size_t count = bubbles.size();

    std::vector<std::uint8_t> type(count), has_cycle(count), has_inversion(count);
    std::vector<std::uint32_t> source(count), sink(count), chain(count), inside_nodes(count);
    std::vector<double> inside_bp(count);
    std::vector<std::int32_t> parent(count), ref_path(count, -1);
    std::vector<std::uint32_t> ref_start(count, 0), ref_end(count, 0);
    for (std::size_t i = 0; i < count; ++i) {
        const bchains::Bubble& bubble = bubbles[i];
        type[i] = static_cast<std::uint8_t>(bubble.type);
        has_cycle[i] = static_cast<std::uint8_t>(bubble.has_cycle);
        has_inversion[i] = static_cast<std::uint8_t>(bubble.has_inversion);
        source[i] = bubble.source;
        sink[i] = bubble.sink;
        parent[i] = bubble.parent == bubbles::no_parent ? -1 : static_cast<std::int32_t>(bubble.parent);
        inside_nodes[i] = static_cast<std::uint32_t>(bubble.inside.size());
        for (const std::uint32_t node : bubble.inside) {
            inside_bp[i] += graph.node_length(node);
        }

        // On the reference, the stretch between the two ends, which are put in
        // its order.
        const std::uint32_t path = index_.reference_path(bubble.source);
        if (path != none && path == index_.reference_path(bubble.sink)) {
            std::uint32_t first = bubble.source;
            std::uint32_t last = bubble.sink;
            if (index_.reference_position(first) > index_.reference_position(last)) {
                std::swap(first, last);
            }
            source[i] = first;
            sink[i] = last;
            ref_path[i] = static_cast<std::int32_t>(path);
            ref_start[i] = index_.reference_position(first);
            // A hairpin that faces the start of its only end begins there.
            if (first != last || bubble.source_is_end) {
                ref_start[i] += graph.node_length(first);
            }
            ref_end[i] = std::max(ref_start[i], index_.reference_position(last));
            if (first == last) {
                std::tie(ref_start[i], ref_end[i]) = inside_on_reference(bubble, path, ref_start[i]);
            }
        }
    }

    for (std::uint32_t id = 1; id <= result_.chains.size(); ++id) {
        const bchains::BubbleChain& bubble_chain = result_.chains[id - 1];
        for (std::uint32_t i = 0; i < bubble_chain.bubble_count; ++i) {
            chain[result_.by_id[bubble_chain.first_id + i - 1]] = id;
        }
    }

    // Parents can come before or after their children, so each depth is found
    // by walking up to the first bubble whose depth is known.
    std::vector<std::uint16_t> depth(count, 0);
    std::vector<std::uint8_t> known(count, 0);
    std::vector<std::uint32_t> unknown;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t at = i;
        while (at != bubbles::no_parent && known[at] == 0) {
            unknown.push_back(at);
            at = bubbles[at].parent;
        }
        std::uint16_t level = at == bubbles::no_parent ? 0 : static_cast<std::uint16_t>(depth[at] + 1);
        for (; !unknown.empty(); unknown.pop_back()) {
            depth[unknown.back()] = level++;
            known[unknown.back()] = 1;
        }
    }

    val table = val::object();
    table.set("type", copy_of(type));
    table.set("hasCycle", copy_of(has_cycle));
    table.set("hasInversion", copy_of(has_inversion));
    table.set("source", copy_of(source));
    table.set("sink", copy_of(sink));
    table.set("parent", copy_of(parent));
    table.set("depth", copy_of(depth));
    table.set("chain", copy_of(chain));
    table.set("insideNodes", copy_of(inside_nodes));
    table.set("insideBp", copy_of(inside_bp));
    table.set("refPath", copy_of(ref_path));
    table.set("refStart", copy_of(ref_start));
    table.set("refEnd", copy_of(ref_end));
    return table;
}

val Session::chainTable() const {
    const graph::PackedGraph& graph = index_.graph();
    const std::size_t count = result_.chains.size();
    std::vector<std::uint32_t> bubble_count(count), from(count), to(count);
    std::vector<double> bp(count);
    // Neighbouring bubbles share an end, which is counted once.
    std::vector<std::uint32_t> counted_in(graph.node_count(), none);
    for (std::uint32_t i = 0; i < count; ++i) {
        const bchains::BubbleChain& chain = result_.chains[i];
        const auto count_node = [&](std::uint32_t node) {
            if (counted_in[node] != i) {
                counted_in[node] = i;
                bp[i] += graph.node_length(node);
            }
        };
        for (std::uint32_t j = 0; j < chain.bubble_count; ++j) {
            const bchains::Bubble& bubble = result_.bubble_with_id(chain.first_id + j);
            count_node(bubble.source);
            count_node(bubble.sink);
            std::for_each(bubble.inside.begin(), bubble.inside.end(), count_node);
        }
        bubble_count[i] = chain.bubble_count;
        // One end if the chain runs into a hairpin, none if it is circular or
        // has hairpins on both sides.
        from[i] = chain.end_count == 0 ? none : chain.ends.front();
        to[i] = chain.end_count == 0 ? none : chain.ends[chain.end_count - 1];
    }
    val table = val::object();
    table.set("bubbles", copy_of(bubble_count));
    table.set("from", copy_of(from));
    table.set("to", copy_of(to));
    table.set("bp", copy_of(bp));
    return table;
}

val Session::bubblesWithNode(const std::string& name) const {
    std::vector<std::uint32_t> found;
    const std::uint32_t node = index_.names().find(name);
    if (node != none) {
        for (std::size_t i = 0; i < result_.bubbles.size(); ++i) {
            const bchains::Bubble& bubble = result_.bubbles[i];
            if (bubble.source == node || bubble.sink == node ||
                std::find(bubble.inside.begin(), bubble.inside.end(), node) != bubble.inside.end()) {
                found.push_back(static_cast<std::uint32_t>(i));
            }
        }
    }
    return copy_of(found);
}

}  // namespace bubblegun::web

EMSCRIPTEN_BINDINGS(bubblegun) {
    using bubblegun::web::Session;
    // Bytes of memory taken so far. WebAssembly never gives memory back.
    function("memoryUsed", +[] { return static_cast<double>(emscripten_get_heap_size()); });
    class_<Session>("Session")
        .constructor<>()
        .function("input", &Session::input)
        .function("readGraph", &Session::readGraph)
        .function("finishGraph", &Session::finishGraph)
        .function("findBubbles", &Session::findBubbles)
        .function("isGzip", &Session::isGzip)
        .function("graphSummary", &Session::graphSummary)
        .function("bubbleTable", &Session::bubbleTable)
        .function("chainTable", &Session::chainTable)
        .function("bubblesWithNode", &Session::bubblesWithNode)
        .function("startCut", &Session::startCut)
        .function("cutRanges", &Session::cutRanges)
        .function("readCut", &Session::readCut)
        .function("cutIsComplete", &Session::cutIsComplete)
        .function("takeCut", &Session::takeCut)
        .function("finishCut", &Session::finishCut);
}
