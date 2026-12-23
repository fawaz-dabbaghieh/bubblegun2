#include "indexed/indexed_bubbles.h"

#include <charconv>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <gfaidx/gfaidx.hpp>

namespace bubblegun::indexed {

namespace {

using graph::PackedGraph;

std::uint32_t node_length(const gfaidx::Node& node) {
    for (const std::string& tag : node.tags) {
        if (tag.rfind("LN:i:", 0) == 0) {
            std::uint32_t length = 0;
            std::from_chars(tag.data() + 5, tag.data() + tag.size(), length);
            return length;
        }
    }
    return 0;
}

// The communities read so far. The nodes across their borders are in it too,
// as placeholders without their other links ("unloaded").
class PartialGraph {
public:
    explicit PartialGraph(const gfaidx::IndexedGraph& index) : index_(index) {
        for (gfaidx::Edge& edge : index.cross_community_edges()) {
            const std::uint32_t from = index.community_id(edge.from.node_id);
            const std::uint32_t to = index.community_id(edge.to.node_id);
            cross_edges_by_community_[from].push_back(cross_edges_.size());
            if (to != from) {
                cross_edges_by_community_[to].push_back(cross_edges_.size());
            }
            cross_edges_.push_back(std::move(edge));
        }
        cross_edge_added_.assign(cross_edges_.size(), false);
    }

    void load(std::uint32_t community) {
        if (!loaded_.insert(community).second) {
            return;
        }
        const gfaidx::Graph members = index_.get_community(community, false);
        for (const gfaidx::Node& node : members.nodes()) {
            const std::uint32_t i = node_index(node.id);
            lengths_[i] = node_length(node);
            unloaded_[i] = 0;
        }
        for (const gfaidx::Edge& edge : members.edges()) {
            add_edge(edge);
        }
        for (const std::size_t i : cross_edges_by_community_[community]) {
            if (!cross_edge_added_[i]) {
                cross_edge_added_[i] = true;
                add_edge(cross_edges_[i]);
            }
        }
    }

    // Node indices stay the same as more communities are loaded.
    std::uint32_t node_index(const std::string& id) {
        const auto [found, added] = indices_.emplace(id, static_cast<std::uint32_t>(ids_.size()));
        if (added) {
            ids_.push_back(id);
            lengths_.push_back(0);
            unloaded_.push_back(1);
        }
        return found->second;
    }

    [[nodiscard]] PackedGraph build() const { return PackedGraph::from_edges(ids_, lengths_, edges_); }
    [[nodiscard]] const std::vector<std::uint8_t>& unloaded() const { return unloaded_; }
    [[nodiscard]] const std::string& id(std::uint32_t node) const { return ids_[node]; }
    [[nodiscard]] std::size_t loaded_count() const { return loaded_.size(); }

private:
    void add_edge(const gfaidx::Edge& edge) {
        PackedGraph::Edge added;
        added.from = node_index(edge.from.node_id);
        added.from_reverse = edge.from.reverse;
        added.to = node_index(edge.to.node_id);
        added.to_reverse = edge.to.reverse;
        edges_.push_back(added);
    }

    const gfaidx::IndexedGraph& index_;
    std::vector<gfaidx::Edge> cross_edges_;
    std::vector<bool> cross_edge_added_;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> cross_edges_by_community_;
    std::unordered_set<std::uint32_t> loaded_;
    std::unordered_map<std::string, std::uint32_t> indices_;
    std::vector<std::string> ids_;
    std::vector<std::uint32_t> lengths_;
    std::vector<std::uint8_t> unloaded_;
    std::vector<PackedGraph::Edge> edges_;
};

std::vector<std::string> region_nodes(const gfaidx::IndexedGraph& index, const RegionOptions& options) {
    gfaidx::RegionOptions query;
    query.mode = gfaidx::RegionMode::all_haplotypes;
    query.include_paths = false;
    std::vector<std::string> ids;
    index.stream_region(
        options.reference, options.sequence, options.begin, options.end,
        [&](std::string_view line) {
            if (line.substr(0, 2) == "S\t") {
                line.remove_prefix(2);
                ids.emplace_back(line.substr(0, line.find('\t')));
            }
            return true;
        },
        query);
    return ids;
}

}  // namespace

RegionResult find_region_bubbles(const std::string& indexed_gfa, const RegionOptions& options) {
    const gfaidx::IndexedGraph index(indexed_gfa);
    const std::vector<std::string> ids = region_nodes(index, options);

    std::set<std::uint32_t> wanted;
    for (const std::string& id : ids) {
        wanted.insert(index.community_id(id));
    }
    if (wanted.size() > options.max_communities) {
        throw std::runtime_error("The region alone spans " + std::to_string(wanted.size()) +
                                 " communities, more than the limit of " + std::to_string(options.max_communities));
    }

    PartialGraph partial(index);
    std::vector<bubbles::SearchSide> searches;
    searches.reserve(ids.size() * 2);
    for (const std::string& id : ids) {
        const std::uint32_t node = partial.node_index(id);
        searches.push_back({node, false});
        searches.push_back({node, true});
    }

    RegionResult result;
    result.region_nodes = ids.size();
    result.communities_total = index.community_count();
    while (true) {
        for (const std::uint32_t community : wanted) {
            partial.load(community);
        }
        result.graph = partial.build();
        const auto stopped = bubbles::search_partial(result.graph, partial.unloaded(), searches, result.bubbles);

        searches.clear();
        wanted.clear();
        for (const bubbles::StoppedSearch& search : stopped) {
            searches.push_back(search.start);
            wanted.insert(index.community_id(partial.id(search.unloaded_node)));
        }
        if (searches.empty()) {
            break;
        }
        // Load what fits; the searches still stopped after that stay unresolved.
        const std::size_t room = options.max_communities - partial.loaded_count();
        if (room == 0) {
            result.unresolved_searches = searches.size();
            break;
        }
        while (wanted.size() > room) {
            wanted.erase(std::prev(wanted.end()));
        }
    }
    result.communities_loaded = partial.loaded_count();
    bubbles::merge_and_nest(result.bubbles);
    return result;
}

}  // namespace bubblegun::indexed
