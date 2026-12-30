#include "bubble_index/bubble_file.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <type_traits>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "graph/packed_graph.h"

namespace bubblegun::bubble_index {

namespace {

constexpr char file_magic[8] = {'B', 'G', 'U', 'N', 'B', 'B', 'X', '\0'};
constexpr std::uint32_t file_version = 1;

struct FileHeader {
    char magic[8] = {};
    std::uint32_t version = file_version;
    std::uint32_t node_count = 0;
    std::uint32_t block_count = 0;
    std::uint32_t bubble_count = 0;
    std::uint32_t extra_count = 0;
    std::uint32_t types_size = 0;
    std::uint64_t types_offset = 0;
    std::uint64_t blocks_offset = 0;
    std::uint64_t bubbles_offset = 0;
    std::uint64_t extras_offset = 0;
    std::uint64_t file_size = 0;
};

struct BlockRecord {
    std::uint64_t names_offset = 0;
    std::uint32_t first = 0;
    std::uint32_t reserved = 0;
};

static_assert(sizeof(FileHeader) == 72 && sizeof(BlockRecord) == 16 && sizeof(BubbleRecord) == 20 &&
              sizeof(ExtraRecord) == 16);

// BubbleRecord::info: the type in the low byte, then four bits for each end:
// two for its place and one for its side, then what complex bubbles and hairpins
// contain. The top bit marks bubbles whose inside is given by extra records.
enum Place : std::uint32_t { absent = 0, before = 1, after = 2, elsewhere = 3 };
constexpr std::uint32_t with_cycle = 1U << 16U;
constexpr std::uint32_t with_inversion = 1U << 17U;
constexpr std::uint32_t in_pieces = 1U << 31U;

std::uint32_t end_bits(std::uint32_t end, Place place, bool is_end_side) {
    return (place | (is_end_side ? 4U : 0U)) << (8U + 4U * end);
}
Place end_place(std::uint32_t info, std::uint32_t end) { return static_cast<Place>((info >> (8U + 4U * end)) & 3U); }
bool end_side(std::uint32_t info, std::uint32_t end) { return ((info >> (8U + 4U * end)) & 4U) != 0; }

std::string compress_text(const std::string& text) {
    uLongf size = compressBound(static_cast<uLong>(text.size()));
    std::string out(size, '\0');
    if (compress2(reinterpret_cast<Bytef*>(out.data()), &size, reinterpret_cast<const Bytef*>(text.data()),
                  static_cast<uLong>(text.size()), 6) != Z_OK) {
        throw std::runtime_error("Could not compress node names");
    }
    out.resize(size);
    return out;
}

std::string decompress_text(const unsigned char* data, std::size_t size) {
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
        throw std::runtime_error("Could not start zlib");
    }
    std::string text(size * 4 + 256, '\0');
    stream.next_in = const_cast<Bytef*>(data);
    stream.avail_in = static_cast<uInt>(size);
    int status = Z_OK;
    std::size_t used = 0;
    while (status == Z_OK) {
        if (used == text.size()) {
            text.resize(text.size() * 2);
        }
        stream.next_out = reinterpret_cast<Bytef*>(text.data() + used);
        stream.avail_out = static_cast<uInt>(text.size() - used);
        status = inflate(&stream, Z_NO_FLUSH);
        used = text.size() - stream.avail_out;
    }
    inflateEnd(&stream);
    if (status != Z_STREAM_END) {
        throw std::runtime_error("The bubble index is damaged");
    }
    text.resize(used);
    return text;
}

class Writer {
public:
    explicit Writer(const std::string& path) : path_(path), out_(path, std::ios::binary) {
        if (!out_) {
            throw std::runtime_error("Could not open bubble index file: " + path);
        }
    }

    template <typename T>
    void write(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        write(reinterpret_cast<const char*>(&value), sizeof(T));
    }
    void write(const char* data, std::size_t size) {
        out_.write(data, static_cast<std::streamsize>(size));
        offset_ += size;
    }
    void align() {
        while (offset_ % 8 != 0) {
            write("", 1);
        }
    }
    [[nodiscard]] std::uint64_t offset() const { return offset_; }
    void seek(std::uint64_t offset) {
        out_.seekp(static_cast<std::streamoff>(offset));
        offset_ = offset;
    }
    void close() {
        out_.close();
        if (!out_) {
            throw std::runtime_error("Could not write " + path_);
        }
    }

private:
    std::string path_;
    std::ofstream out_;
    std::uint64_t offset_ = 0;
};

}  // namespace

void write_bubble_file(const std::string& path,
                       const graph::PackedGraph& graph,
                       const std::vector<bubbles::Bubble>& bubbles,
                       const Layout& layout,
                       const std::vector<std::uint32_t>& block_starts) {
    std::vector<std::string> types;
    std::vector<ExtraRecord> extras;
    std::vector<std::uint32_t> pieces;
    const auto make_record = [&](std::uint32_t row) {
        const PlacedBubble& placed = layout.bubbles[row];
        const bubbles::Bubble& bubble = bubbles[placed.bubble];
        BubbleRecord record;
        record.first = placed.first;
        record.count = placed.count;
        record.parent = placed.parent;
        std::uint64_t bp = 0;
        for (const std::uint32_t node : bubble.inside) {
            bp += graph.node_length(node);
        }
        record.bp = static_cast<std::uint32_t>(std::min<std::uint64_t>(bp, std::numeric_limits<std::uint32_t>::max()));

        const std::string type = bubbles::bubble_type_name(bubble.type);
        const auto known = std::find(types.begin(), types.end(), type);
        record.info = static_cast<std::uint32_t>(known - types.begin());
        if (known == types.end()) {
            types.push_back(type);
        }
        record.info |= (bubble.has_cycle ? with_cycle : 0U) | (bubble.has_inversion ? with_inversion : 0U);

        EndSides ends = end_sides(bubble);
        if (ends.second != none && layout.position[ends.second >> 1U] < layout.position[ends.first >> 1U]) {
            std::swap(ends.first, ends.second);
        }
        std::uint32_t end = 0;
        for (const std::uint32_t side : {ends.first, ends.second}) {
            if (side == none) {
                continue;
            }
            const std::uint32_t position = layout.position[side >> 1U];
            Place place = elsewhere;
            if (placed.continuous && position + 1 == placed.first) {
                place = before;
            } else if (placed.continuous && position == placed.first + placed.count) {
                place = after;
            } else {
                extras.push_back({row, end, position, 0});
            }
            record.info |= end_bits(end, place, (side & 1U) != 0);
            ++end;
        }
        if (!placed.continuous) {
            record.info |= in_pieces;
            pieces.clear();
            for (const std::uint32_t node : bubble.inside) {
                pieces.push_back(layout.position[node]);
            }
            std::sort(pieces.begin(), pieces.end());
            for (std::size_t i = 0; i < pieces.size();) {
                std::size_t j = i + 1;
                while (j < pieces.size() && pieces[j] == pieces[j - 1] + 1) {
                    ++j;
                }
                extras.push_back({row, 2, pieces[i], pieces[j - 1] + 1});
                i = j;
            }
        }
        return record;
    };
    std::vector<BubbleRecord> records;
    records.reserve(layout.bubbles.size());
    for (std::uint32_t row = 0; row < layout.bubbles.size(); ++row) {
        records.push_back(make_record(row));
    }
    if (types.size() > 256) {
        throw std::runtime_error("Too many bubble types for a bubble index");
    }

    FileHeader header;
    std::memcpy(header.magic, file_magic, sizeof(file_magic));
    header.node_count = static_cast<std::uint32_t>(layout.order.size());
    header.block_count = static_cast<std::uint32_t>(block_starts.size() - 1);
    header.bubble_count = static_cast<std::uint32_t>(records.size());
    header.extra_count = static_cast<std::uint32_t>(extras.size());

    Writer out(path);
    out.write(header);
    header.types_offset = out.offset();
    for (const std::string& type : types) {
        out.write(type.data(), type.size());
        out.write("\n", 1);
    }
    header.types_size = static_cast<std::uint32_t>(out.offset() - header.types_offset);
    out.align();
    header.blocks_offset = out.offset();
    std::vector<BlockRecord> blocks(block_starts.size());
    for (const BlockRecord& block : blocks) {
        out.write(block);  // filled in below
    }
    header.bubbles_offset = out.offset();
    out.write(reinterpret_cast<const char*>(records.data()), records.size() * sizeof(BubbleRecord));
    out.align();
    header.extras_offset = out.offset();
    out.write(reinterpret_cast<const char*>(extras.data()), extras.size() * sizeof(ExtraRecord));

    std::string text;
    for (std::size_t block = 0; block < block_starts.size(); ++block) {
        blocks[block].names_offset = out.offset();
        blocks[block].first = block_starts[block];
        if (block + 1 < block_starts.size()) {
            text.clear();
            for (std::uint32_t position = block_starts[block]; position < block_starts[block + 1]; ++position) {
                text += graph.node_id(layout.order[position]);
                text.push_back('\n');
            }
            const std::string compressed = compress_text(text);
            out.write(compressed.data(), compressed.size());
        }
    }
    header.file_size = out.offset();

    out.seek(0);
    out.write(header);
    out.seek(header.blocks_offset);
    out.write(reinterpret_cast<const char*>(blocks.data()), blocks.size() * sizeof(BlockRecord));
    out.close();
}

BlockNames::BlockNames(std::string text) : text_(std::move(text)) {
    offsets_.push_back(0);
    for (std::size_t end = text_.find('\n'); end != std::string::npos; end = text_.find('\n', end + 1)) {
        offsets_.push_back(static_cast<std::uint32_t>(end + 1));
    }
}

BubbleFile::BubbleFile(const std::string& path) {
    const int file = ::open(path.c_str(), O_RDONLY);
    if (file < 0) {
        throw std::runtime_error("Could not open the bubble index " + path +
                                 "; build it with the index subcommand");
    }
    struct stat status {};
    FileHeader header;
    if (::fstat(file, &status) == 0 && static_cast<std::size_t>(status.st_size) >= sizeof(header)) {
        size_ = static_cast<std::size_t>(status.st_size);
        void* mapping = ::mmap(nullptr, size_, PROT_READ, MAP_SHARED, file, 0);
        data_ = mapping == MAP_FAILED ? nullptr : static_cast<const unsigned char*>(mapping);
    }
    ::close(file);
    if (data_ != nullptr) {
        std::memcpy(&header, data_, sizeof(header));
    }
    if (data_ == nullptr || std::memcmp(header.magic, file_magic, sizeof(file_magic)) != 0 ||
        header.version != file_version || header.file_size != size_) {
        if (data_ != nullptr) {
            ::munmap(const_cast<unsigned char*>(data_), size_);
        }
        throw std::runtime_error(path + " is not a complete bubble index of this version of bubblegun");
    }
    node_count_ = header.node_count;
    block_count_ = header.block_count;
    bubble_count_ = header.bubble_count;
    extra_count_ = header.extra_count;
    blocks_offset_ = header.blocks_offset;
    bubbles_offset_ = header.bubbles_offset;
    extras_offset_ = header.extras_offset;
    const std::string_view types(reinterpret_cast<const char*>(data_ + header.types_offset), header.types_size);
    for (std::size_t begin = 0; begin < types.size();) {
        const std::size_t end = types.find('\n', begin);
        types_.emplace_back(types.substr(begin, end - begin));
        begin = end + 1;
    }
}

BubbleFile::~BubbleFile() {
    ::munmap(const_cast<unsigned char*>(data_), size_);
}

BubbleRecord BubbleFile::record(std::uint32_t row) const {
    if (row >= bubble_count_) {
        throw std::out_of_range("The index has no bubble " + std::to_string(static_cast<std::uint64_t>(row) + 1));
    }
    BubbleRecord record;
    std::memcpy(&record, data_ + bubbles_offset_ + static_cast<std::uint64_t>(row) * sizeof(record), sizeof(record));
    return record;
}

ExtraRecord BubbleFile::extra(std::uint32_t index) const {
    ExtraRecord extra;
    std::memcpy(&extra, data_ + extras_offset_ + static_cast<std::uint64_t>(index) * sizeof(extra), sizeof(extra));
    return extra;
}

IndexedBubble BubbleFile::bubble(std::uint32_t row) const {
    const BubbleRecord record = this->record(row);
    IndexedBubble bubble;
    bubble.row = row;
    bubble.type = record.info & 0xffU;
    bubble.parent = record.parent;
    bubble.count = record.count;
    bubble.bp = record.bp;
    bubble.has_cycle = (record.info & with_cycle) != 0;
    bubble.has_inversion = (record.info & with_inversion) != 0;
    bool has_extras = (record.info & in_pieces) != 0;
    for (std::uint32_t end = 0; end < 2; ++end) {
        const Place place = end_place(record.info, end);
        if (place == absent) {
            continue;
        }
        BubbleEnd& added = bubble.ends.emplace_back();
        added.is_end_side = end_side(record.info, end);
        if (place == before) {
            added.position = record.first - 1;
        } else if (place == after) {
            added.position = record.first + record.count;
        } else {
            has_extras = true;
        }
    }
    if ((record.info & in_pieces) == 0 && record.count != 0) {
        bubble.inside.push_back({record.first, record.first + record.count});
    }
    if (has_extras) {
        std::uint32_t low = 0;
        std::uint32_t high = extra_count_;
        while (low < high) {
            const std::uint32_t middle = low + (high - low) / 2;
            if (extra(middle).row < row) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        for (; low < extra_count_ && extra(low).row == row; ++low) {
            const ExtraRecord found = extra(low);
            if (found.kind < 2) {
                bubble.ends.at(found.kind).position = found.a;
            } else {
                bubble.inside.push_back({found.a, found.b});
            }
        }
    }
    return bubble;
}

std::uint32_t BubbleFile::parent(std::uint32_t row) const {
    return record(row).parent;
}

std::uint32_t BubbleFile::first_row_from(std::uint32_t position) const {
    std::uint32_t low = 0;
    std::uint32_t high = bubble_count_;
    while (low < high) {
        const std::uint32_t middle = low + (high - low) / 2;
        if (record(middle).first < position) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

std::uint32_t BubbleFile::nested_end(std::uint32_t row) const {
    const BubbleRecord outer = record(row);
    const std::uint32_t end = first_row_from(outer.first + outer.count);
    return std::max(end, row + 1);
}

std::uint32_t BubbleFile::innermost(std::uint32_t position) const {
    std::uint32_t row = first_row_from(position + 1);
    row = row == 0 ? none : row - 1;
    while (row != none) {
        const BubbleRecord candidate = record(row);
        if ((candidate.info & in_pieces) == 0 && position < candidate.first + candidate.count) {
            break;
        }
        row = candidate.parent;
    }
    return row;
}

std::vector<std::uint32_t> BubbleFile::bubbles_ending_at(std::uint32_t position) const {
    std::vector<std::uint32_t> rows;
    const auto add = [&](std::uint32_t row) {
        const IndexedBubble candidate = bubble(row);
        const bool ends_here = std::any_of(candidate.ends.begin(), candidate.ends.end(),
                                           [&](const BubbleEnd& end) { return end.position == position; });
        if (ends_here && std::find(rows.begin(), rows.end(), row) == rows.end()) {
            rows.push_back(row);
        }
    };
    // Bubbles right after the node or with nothing inside, then those right
    // before it, and elsewhere.
    for (std::uint32_t row = first_row_from(position); row < bubble_count_ && record(row).first <= position + 1; ++row) {
        add(row);
    }
    if (position > 0) {
        for (std::uint32_t row = innermost(position - 1); row != none; row = parent(row)) {
            add(row);
        }
    }
    for (std::uint32_t i = 0; i < extra_count_; ++i) {
        if (extra(i).kind < 2 && extra(i).a == position) {
            add(extra(i).row);
        }
    }
    return rows;
}

std::uint32_t BubbleFile::block_begin(std::uint32_t block) const {
    BlockRecord record;
    std::memcpy(&record, data_ + blocks_offset_ + static_cast<std::uint64_t>(block) * sizeof(record), sizeof(record));
    return record.first;
}

std::uint32_t BubbleFile::block_of(std::uint32_t position) const {
    std::uint32_t low = 0;
    std::uint32_t high = block_count_;
    while (high - low > 1) {
        const std::uint32_t middle = low + (high - low) / 2;
        if (block_begin(middle) <= position) {
            low = middle;
        } else {
            high = middle;
        }
    }
    return low;
}

BlockNames BubbleFile::names(std::uint32_t block) const {
    if (block >= block_count_) {
        throw std::out_of_range("The bubble index has no block " + std::to_string(block));
    }
    BlockRecord range[2];
    std::memcpy(range, data_ + blocks_offset_ + static_cast<std::uint64_t>(block) * sizeof(BlockRecord), sizeof(range));
    return BlockNames(decompress_text(data_ + range[0].names_offset, range[1].names_offset - range[0].names_offset));
}

}  // namespace bubblegun::bubble_index
