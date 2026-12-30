#ifndef BUBBLEGUN_CPP_GRAPH_CHUNKED_BUFFER_H
#define BUBBLEGUN_CPP_GRAPH_CHUNKED_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bubblegun::graph {

// Grows without copying what it holds, so filling it needs no more memory than
// its contents, unlike a vector.
template <typename T>
class ChunkedBuffer {
public:
    void push_back(const T& value) {
        if (chunks_.empty() || chunks_.back().size() == chunk_size) {
            chunks_.emplace_back();
            chunks_.back().reserve(chunk_size);
        }
        chunks_.back().push_back(value);
    }

    [[nodiscard]] std::uint64_t size() const {
        return chunks_.empty() ? 0 : std::uint64_t{chunks_.size() - 1} * chunk_size + chunks_.back().size();
    }

    [[nodiscard]] bool empty() const { return chunks_.empty(); }

    template <typename Callback>
    void for_each(Callback&& callback) {
        for (std::vector<T>& chunk : chunks_) {
            for (T& value : chunk) {
                callback(value);
            }
        }
    }

    // Moves the contents to a vector of exactly their size.
    [[nodiscard]] std::vector<T> take() {
        std::vector<T> all;
        all.reserve(static_cast<std::size_t>(size()));
        for (std::vector<T>& chunk : chunks_) {
            all.insert(all.end(), chunk.begin(), chunk.end());
            std::vector<T>().swap(chunk);
        }
        chunks_.clear();
        return all;
    }

private:
    static constexpr std::size_t chunk_size = std::size_t{1} << 18U;

    std::vector<std::vector<T>> chunks_;
};

}  // namespace bubblegun::graph

#endif  // BUBBLEGUN_CPP_GRAPH_CHUNKED_BUFFER_H
