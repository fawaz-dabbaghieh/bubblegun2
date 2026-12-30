#ifndef BUBBLEGUN_CPP_GRAPH_TEXT_TABLE_H
#define BUBBLEGUN_CPP_GRAPH_TEXT_TABLE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bubblegun::graph {

// Many short texts kept back to back in one string.
class TextTable {
public:
    void add(std::string_view text) {
        text_.append(text);
        ends_.push_back(text_.size());
    }

    [[nodiscard]] std::size_t size() const { return ends_.size(); }

    [[nodiscard]] std::string_view operator[](std::size_t i) const {
        const std::uint64_t begin = i == 0 ? 0 : ends_[i - 1];
        return std::string_view(text_).substr(static_cast<std::size_t>(begin),
                                              static_cast<std::size_t>(ends_[i] - begin));
    }

    void shrink_to_fit() {
        text_.shrink_to_fit();
        ends_.shrink_to_fit();
    }

private:
    std::string text_;
    std::vector<std::uint64_t> ends_;
};

}  // namespace bubblegun::graph

#endif  // BUBBLEGUN_CPP_GRAPH_TEXT_TABLE_H
