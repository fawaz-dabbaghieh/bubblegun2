#include "graph/node_names.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <functional>
#include <numeric>
#include <stdexcept>

namespace bubblegun::graph {

namespace {

std::uint32_t hash_name(std::string_view name) {
    const std::uint64_t hash = std::hash<std::string_view>{}(name);
    return static_cast<std::uint32_t>(hash ^ (hash >> 32U));
}

[[noreturn]] void throw_duplicate(const std::string& name) {
    throw std::runtime_error("Duplicate node id in graph: " + name);
}

template <typename T>
void release(std::vector<T>& values) {
    std::vector<T>().swap(values);
}

}  // namespace

std::uint32_t NodeNames::parse_number(std::string_view name) {
    if (name.empty() || name.size() > 10 || (name.front() == '0' && name.size() != 1)) {
        return none;
    }
    std::uint64_t number = 0;
    for (const char c : name) {
        if (c < '0' || c > '9') {
            return none;
        }
        number = number * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return number < key_limit ? static_cast<std::uint32_t>(number) : none;
}

std::string NodeNames::operator[](index_t node) const {
    return kind_ == Kind::Text ? std::string(text_[node]) : std::to_string(number_of(node));
}

void NodeNames::append_to(std::string& text, index_t node) const {
    if (kind_ == Kind::Text) {
        text.append(text_[node]);
        return;
    }
    std::array<char, 10> digits{};
    const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), number_of(node)).ptr;
    text.append(digits.data(), end);
}

std::uint32_t NodeNames::number_of(index_t node) const {
    if (kind_ == Kind::Numbers) {
        return numbers_[node];
    }
    const std::size_t block = node >> block_bits;
    const std::size_t first = block < run_of_block_.size() ? run_of_block_[block] : 0;
    const std::size_t last = block + 1 < run_of_block_.size() ? run_of_block_[block + 1] + std::size_t{1} : runs_.size();
    const auto next = std::upper_bound(runs_.begin() + static_cast<std::ptrdiff_t>(first),
                                       runs_.begin() + static_cast<std::ptrdiff_t>(last), node,
                                       [](index_t value, const Run& run) { return value < run.first_node; });
    const Run& run = *(next - 1);
    return run.first_number + (node - run.first_node);
}

NodeNames::index_t NodeNames::find(std::string_view name) const {
    if (!has_index_) {
        throw std::logic_error("The graph was built without an index of its node ids");
    }
    if (kind_ == Kind::Text) {
        return slots_.empty() ? none : slots_[find_slot(name, hash_name(name))].key;
    }
    const std::uint32_t number = parse_number(name);
    if (number == none) {
        return none;
    }
    if (kind_ == Kind::Numbers) {
        const std::uint32_t offset = number - smallest_number_;
        return number >= smallest_number_ && offset < node_of_number_.size() ? node_of_number_[offset] : none;
    }
    std::size_t near_run = 0;
    return find_in_runs(number, near_run);
}

void NodeNames::append(std::string_view name) {
    const std::uint32_t number = is_text() ? none : parse_number(name);
    if (number != none) {
        add_number(number);
        return;
    }
    if (!is_text()) {
        store_as_text();
    }
    text_.add(name);
    ++count_;
}

void NodeNames::add_number(std::uint32_t number) {
    if (kind_ == Kind::Runs) {
        if (count_ == 0 || number > last_number_) {
            if (count_ == 0 || number != last_number_ + 1) {
                runs_.push_back({number, static_cast<index_t>(count_)});
            }
            last_number_ = number;
            ++count_;
            return;
        }
        numbers_.reserve(count_ + 1);
        for (std::size_t i = 0; i < runs_.size(); ++i) {
            const std::size_t end = i + 1 < runs_.size() ? runs_[i + 1].first_node : count_;
            std::uint32_t next = runs_[i].first_number;
            while (numbers_.size() < end) {
                numbers_.push_back(next++);
            }
        }
        release(runs_);
        kind_ = Kind::Numbers;
    }
    numbers_.push_back(number);
    ++count_;
}

// Fills text_ from the numbers.
void NodeNames::store_as_text() {
    for (index_t node = 0; node < count_; ++node) {
        text_.add((*this)[node]);
    }
    release(runs_);
    release(numbers_);
    kind_ = Kind::Text;
}

void NodeNames::turn_into_text() {
    store_as_text();
    // Adding them again, now with a look at the ones before.
    TextTable names;
    std::swap(names, text_);
    count_ = 0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        add_text(names[i]);
    }
}

// The slot with this name, or the empty one where it belongs.
std::size_t NodeNames::find_slot(std::string_view name, std::uint32_t hash) const {
    const std::size_t mask = slots_.size() - 1;
    std::size_t i = hash & mask;
    while (slots_[i].key != none && (slots_[i].hash != hash || text_[slots_[i].key] != name)) {
        i = (i + 1) & mask;
    }
    return i;
}

void NodeNames::grow_slots() {
    std::vector<Slot> old(std::max<std::size_t>(slots_.size() * 2, 1024));
    old.swap(slots_);
    const std::size_t mask = slots_.size() - 1;
    for (const Slot& slot : old) {
        if (slot.key == none) {
            continue;
        }
        std::size_t i = slot.hash & mask;
        while (slots_[i].key != none) {
            i = (i + 1) & mask;
        }
        slots_[i] = slot;
    }
}

NodeNames::key_t NodeNames::text_key(std::string_view name) {
    if (text_.size() >= slots_.size() / 4 * 3) {
        grow_slots();
    }
    const std::uint32_t hash = hash_name(name);
    Slot& slot = slots_[find_slot(name, hash)];
    if (slot.key == none) {
        if (text_.size() >= key_limit) {
            throw std::runtime_error("The graph has too many node ids");
        }
        if (node_of_key_.empty()) {
            node_of_key_.resize(count_);
            std::iota(node_of_key_.begin(), node_of_key_.end(), index_t{0});
        }
        node_of_key_.push_back(none);
        slot = {hash, static_cast<key_t>(text_.size())};
        text_.add(name);
    }
    return slot.key;
}

void NodeNames::add_text(std::string_view name) {
    const auto node = static_cast<index_t>(count_);
    if (node_of_key_.empty()) {
        // Every name so far is a node, so this one has to be new.
        if (text_.size() >= slots_.size() / 4 * 3) {
            grow_slots();
        }
        const std::uint32_t hash = hash_name(name);
        Slot& slot = slots_[find_slot(name, hash)];
        if (slot.key != none) {
            throw_duplicate(std::string(name));
        }
        slot = {hash, node};
        text_.add(name);
    } else {
        index_t& known = node_of_key_[text_key(name)];
        if (known != none) {
            throw_duplicate(std::string(name));
        }
        known = node;
    }
    ++count_;
}

bool NodeNames::index_numbers() {
    if (kind_ != Kind::Numbers) {
        return true;  // runs are searched, and text always has its index
    }
    const auto [smallest, largest] = std::minmax_element(numbers_.begin(), numbers_.end());
    const std::uint64_t span = std::uint64_t{*largest} - *smallest + 1;
    if (span > std::uint64_t{count_} * 8 + 1024) {
        return false;
    }
    smallest_number_ = *smallest;
    node_of_number_.assign(static_cast<std::size_t>(span), none);
    for (index_t node = 0; node < count_; ++node) {
        index_t& known = node_of_number_[numbers_[node] - smallest_number_];
        if (known != none) {
            throw_duplicate(std::to_string(numbers_[node]));
        }
        known = node;
    }
    return true;
}

// Links mostly join nodes that are close in the file, so the search starts at
// the run of the one before.
NodeNames::index_t NodeNames::find_in_runs(std::uint32_t number, std::size_t& near_run) const {
    if (runs_.empty() || number < runs_.front().first_number) {
        return none;
    }
    std::size_t first = 0;  // the run is in [first, last)
    std::size_t last = runs_.size();
    std::size_t step = 1;
    if (runs_[near_run].first_number <= number) {
        first = near_run;
        while (first + step < last && runs_[first + step].first_number <= number) {
            first += step;
            step *= 2;
        }
        last = std::min(last, first + step);
    } else {
        last = near_run;
        while (step < last && runs_[last - step].first_number > number) {
            last -= step;
            step *= 2;
        }
        first = step < last ? last - step : 0;
    }
    while (last - first > 1) {
        const std::size_t middle = first + (last - first) / 2;
        (runs_[middle].first_number <= number ? first : last) = middle;
    }
    near_run = first;
    const std::size_t node = std::size_t{runs_[first].first_node} + (number - runs_[first].first_number);
    const std::size_t end = first + 1 < runs_.size() ? runs_[first + 1].first_node : count_;
    return node < end ? static_cast<index_t>(node) : none;
}

NodeNames::index_t NodeNames::find_key(key_t key, std::size_t& hint) const {
    switch (kind_) {
        case Kind::Runs:
            return find_in_runs(key, hint);
        case Kind::Numbers: {
            const std::uint32_t offset = key - smallest_number_;
            return key >= smallest_number_ && offset < node_of_number_.size() ? node_of_number_[offset] : none;
        }
        case Kind::Text:
            break;
    }
    return node_of_key_.empty() ? key : node_of_key_[key];
}

std::string NodeNames::key_name(key_t key) const {
    return kind_ == Kind::Text ? std::string(text_[key]) : std::to_string(key);
}

void NodeNames::finish(bool keep_index) {
    has_index_ = keep_index;
    if (!keep_index) {
        release(slots_);
        release(node_of_number_);
    }

    if (kind_ == Kind::Runs) {
        for (std::size_t run = 0; run < runs_.size(); ++run) {
            // The run of the first node of each block.
            const std::size_t end = run + 1 < runs_.size() ? runs_[run + 1].first_node : count_;
            while ((run_of_block_.size() << block_bits) < end) {
                run_of_block_.push_back(static_cast<std::uint32_t>(run));
            }
        }
        runs_.shrink_to_fit();
        run_of_block_.shrink_to_fit();
    } else if (kind_ == Kind::Numbers) {
        numbers_.shrink_to_fit();
    } else {
        if (!node_of_key_.empty()) {
            // From order of appearance to node order.
            std::vector<key_t> key_of_node(count_, none);
            for (key_t key = 0; key < node_of_key_.size(); ++key) {
                if (node_of_key_[key] != none) {
                    key_of_node[node_of_key_[key]] = key;
                }
            }
            TextTable by_node;
            for (const key_t key : key_of_node) {
                by_node.add(text_[key]);
            }
            text_ = std::move(by_node);
            for (Slot& slot : slots_) {
                if (slot.key != none) {
                    slot.key = node_of_key_[slot.key];
                }
            }
            release(node_of_key_);
        }
        text_.shrink_to_fit();
    }
}

}  // namespace bubblegun::graph
